"""Downloads one sound from a web page into the sound library, for the button in the browser and the window in REAPER.

The browser starts this program itself and talks to it over standard input and output (native messaging), so nothing listens
on the network and no other page can reach it. yt-dlp and ffmpeg do the work, the same two programs YT-Grab uses.
"""
from __future__ import annotations

import csv
import ctypes
import datetime
import html
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import urllib.request
from urllib.parse import urlsplit

import numpy as np
import soundfile as sf

from .media import MediaError, find_tool, run_tool

LONGEST = 600.0                 # seconds of sound in one download
LONGEST_PAGE = 3 * 3600.0       # the whole sound is fetched before it is cut
NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)
# What may be done with a sound. Everything that is not known to be free is "no".
FREE, CREDIT, LIMITED, UNKNOWN = "free", "credit", "limited", "no"


def library() -> str:
    """The sound folder: DOCPOST_SOUNDS, what the installer wrote, or Documents."""
    path = os.environ.get("DOCPOST_SOUNDS", "")
    note = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "sounds.txt")
    if not path and os.path.isfile(note):
        with open(note, encoding="utf-8-sig") as f:
            path = f.read().strip()
    if not path:
        path = os.path.join(os.path.expanduser("~"), "Documents", "Doc Post Sounds")
    os.makedirs(path, exist_ok=True)
    return path


def licence_of(text: str):
    """(what may be done, short name) from a licence's name or its address on creativecommons.org."""
    t = (text or "").lower()
    if "publicdomain/" in t or "creative commons 0" in t or "cc0" in t:
        return FREE, "CC0 / public domain"
    if "sampling+" in t or "-nc" in t or "noncommercial" in t:
        return LIMITED, "not for commercial use"
    if "-nd" in t or "-sa" in t:
        return LIMITED, "Creative Commons with conditions"
    if "licenses/by/" in t or "creative commons attribution" in t:
        return CREDIT, "Creative Commons, name the author"
    return UNKNOWN, "no free licence found"


def _licence(info):
    """yt-dlp reports YouTube's licence. Freesound's is only on the page."""
    if info.get("license"):
        return licence_of(info["license"])
    if info.get("extractor_key") == "Freesound":
        try:
            request = urllib.request.Request(info["webpage_url"], headers={"User-Agent": "Mozilla/5.0"})
            page = urllib.request.urlopen(request, timeout=15).read(3_000_000).decode("utf-8", "replace")
        except OSError:
            return licence_of("")
        links = set(re.findall(r"creativecommons\.org/[a-z/+-]+", html.unescape(page)))
        if len(links) == 1:
            return licence_of(links.pop())
    return licence_of("")


def check(url, start, end):
    parts = urlsplit(url if isinstance(url, str) else "")
    if parts.scheme not in ("http", "https") or not parts.hostname:
        raise MediaError("This is not a web page with a sound.")
    for value in (start, end):
        if value is not None and (isinstance(value, bool) or not isinstance(value, (int, float)) or not 0 <= value < 1e6):
            raise MediaError("The start or the end is not a time.")
    if start is not None and end is not None and end - start < 0.05:
        raise MediaError("The end has to be after the start.")


def _name(title):
    name = re.sub(r"\.(wav|mp3|aiff?|flac|ogg|m4a)$", "", title.strip(), flags=re.I)
    name = re.sub(r'[<>:"/\\|?*\x00-\x1f]', " ", name)
    name = "".join(c for c in name if c.isprintable() and ord(c) < 0x10000 and not 0x2190 <= ord(c) <= 0x2BFF)
    return re.sub(r"\s+", " ", name).strip(" .")[:70].strip(" .") or "Sound"


def _free_path(folder, name):
    path, n = os.path.join(folder, name + ".wav"), 2
    while os.path.exists(path):
        path, n = os.path.join(folder, f"{name} {n}.wav"), n + 1
    return path


def _reason(text):
    lines = [l for l in text.strip().splitlines() if l.startswith("ERROR")] or text.strip().splitlines()[-1:]
    return re.sub(r"^ERROR:\s*(\[[^\]]*\]\s*)?", "", lines[-1])[:240] if lines else "The download failed."


def grab(url, start=None, end=None, progress=lambda share, text: None):
    """Downloads the sound of a page, or a part of it. Returns what the window in REAPER needs to know."""
    check(url, start, end)
    tool, ffmpeg = find_tool("yt-dlp"), find_tool("ffmpeg")
    folder = library()
    common = [tool, "--ignore-config", "--no-playlist", "--no-warnings", "--encoding", "utf-8", "--ffmpeg-location", os.path.dirname(ffmpeg)]
    progress(0.02, "Looking at the page")
    r = subprocess.run(common + ["-j", "--playlist-items", "1", "--", url], capture_output=True, stdin=subprocess.DEVNULL, creationflags=NO_WINDOW, timeout=120)
    lines = r.stdout.decode("utf-8", "replace").splitlines()
    if r.returncode or not lines:
        raise MediaError(_reason(r.stderr.decode("utf-8", "replace")))
    info = json.loads(lines[0])
    if info.get("is_live"):
        raise MediaError("A live broadcast can't be downloaded.")
    length = info.get("duration") or 0
    if length > LONGEST_PAGE:
        raise MediaError("This is longer than three hours.")
    wanted = (end if end is not None else length or LONGEST) - (start or 0)
    if wanted > LONGEST:
        raise MediaError("That is over 10 minutes. Mark the start and the end of the sound first.")
    use, licence = _licence(info)

    work = tempfile.mkdtemp(prefix="docpost-")
    try:
        with open(os.path.join(work, "page.json"), "w", encoding="utf-8") as f:
            json.dump(info, f)
        p = subprocess.Popen(common + ["--load-info-json", os.path.join(work, "page.json"), "-f", "ba/b", "--newline", "--progress",
                                       "--progress-template", "download:%(progress._percent_str)s", "-o", os.path.join(work, "sound.%(ext)s")],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, creationflags=NO_WINDOW)
        said = []
        for line in p.stdout:
            line = line.decode("utf-8", "replace").strip()
            said.append(line)
            m = re.fullmatch(r"([\d.]+)%", line)
            if m:
                progress(0.1 + 0.75 * float(m[1]) / 100, "Downloading")
        found = [f for f in os.listdir(work) if f.startswith("sound.") and not f.endswith(".part")]
        if p.wait() or not found:
            raise MediaError(_reason("\n".join(said)))
        progress(0.9, "Making the WAV")
        cut = ["-ss", str(start or 0), "-t", str(end - (start or 0) if end is not None else LONGEST)]
        ready = os.path.join(work, "ready.wav")
        run_tool([ffmpeg, "-v", "error", "-y", "-i", os.path.join(work, found[0])] + cut +
                 ["-map", "0:a:0", "-ac", "2", "-ar", "48000", "-c:a", "pcm_s24le", ready])
        data, rate = sf.read(ready, dtype="float32", always_2d=True)
        if not len(data):
            raise MediaError("There is no sound in that part.")
        peak = float(20 * np.log10(max(float(np.abs(data).max()), 1e-6)))
        if peak < -90:
            raise MediaError("That part is silent.")
        title = info.get("title") or "Sound"
        path = _free_path(folder, _name(title))
        shutil.move(ready, path)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    made = {"path": path, "title": _name(title), "seconds": round(len(data) / rate, 3), "peak": round(peak, 1), "use": use, "licence": licence,
            "author": info.get("uploader") or info.get("channel") or "", "link": info.get("webpage_url") or url}
    _remember(folder, made)
    progress(1, "Done")
    return made


def _remember(folder, made):
    """Sounds.csv is for people, with where every sound came from. Sounds.txt is what the window in REAPER reads."""
    plain = {k: re.sub(r"[\t\r\n]+", " ", str(v)) for k, v in made.items()}
    book = os.path.join(folder, "Sounds.csv")
    new = not os.path.exists(book)
    # A spreadsheet would run a title that starts like a formula.
    safe = [("'" + v if v[:1] in "=+-@" else v) for v in (os.path.basename(plain["path"]), plain["title"], plain["author"], plain["licence"], plain["link"])]
    try:
        with open(book, "a", encoding="utf-8-sig" if new else "utf-8", newline="") as f:
            w = csv.writer(f, delimiter=";")
            if new:
                w.writerow(["Date", "File", "Title", "Author", "Licence", "Link"])
            w.writerow([datetime.date.today().isoformat()] + safe)
    except PermissionError:
        pass                    # open in Excel; Sounds.txt still has it
    with open(os.path.join(folder, "Sounds.txt"), "a", encoding="utf-8", newline="\n") as f:
        f.write("\t".join(plain[k] for k in ("path", "title", "seconds", "peak", "use", "licence", "author", "link")) + "\n")


# The browser's side ------------------------------------------------------------------------------

def read_message(stream):
    head = stream.read(4)
    if len(head) < 4:
        return None
    size = struct.unpack("<I", head)[0]
    if size > 65536:
        raise ValueError("too long")
    return json.loads(stream.read(size).decode("utf-8"))


def write_message(stream, message):
    data = json.dumps(message).encode("utf-8")
    stream.write(struct.pack("<I", len(data)) + data)
    stream.flush()


def serve(source=None, target=None):
    """One question from the browser, answers until the sound is there."""
    source, target = source or sys.stdin.buffer, target or sys.stdout.buffer
    try:
        ask = read_message(source)
        if not isinstance(ask, dict):
            return 1
        made = grab(ask.get("url"), ask.get("start"), ask.get("end"),
                    lambda share, text: write_message(target, {"state": "working", "share": round(share, 3), "text": text}))
        write_message(target, {"state": "done", "title": made["title"], "seconds": made["seconds"], "use": made["use"], "licence": made["licence"]})
        return 0
    except OSError:
        return 1                # the page was closed
    except (MediaError, ValueError, subprocess.TimeoutExpired) as e:
        write_message(target, {"state": "error", "text": str(e) if isinstance(e, MediaError) else "The page did not answer."})
        return 1
