"""Finds every audio file of a timeline and puts a playable copy in the project's Media folder.

The editor's files are only ever read.
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import wave
from fractions import Fraction
from urllib.parse import unquote

import aaf2
import soundfile as sf

from .model import Source, Timeline

NATIVE = (".wav", ".aif", ".aiff", ".aifc", ".flac", ".w64", ".rf64", ".bwf")
SEARCHED = NATIVE + (".mxf", ".mp3", ".m4a", ".aac", ".ogg", ".opus", ".mp4", ".mov", ".wma", ".ac3")
SPARE_BYTES = 2 * 1024 ** 3


class MediaError(Exception):
    pass


class MissingMedia(MediaError):
    def __init__(self, names):
        super().__init__(f"{len(names)} audio files are missing")
        self.names = names


def find_tool(name: str) -> str:
    """ffmpeg, ffprobe or yt-dlp: DOCPOST_FFMPEG folder, PATH, or the YT-Grab folder."""
    exe = name + (".exe" if os.name == "nt" else "")
    for folder in (os.environ.get("DOCPOST_FFMPEG", ""), os.path.join(os.environ.get("LOCALAPPDATA", ""), "YT-Grab")):
        if folder and os.path.isfile(os.path.join(folder, exe)):
            return os.path.join(folder, exe)
    found = shutil.which(name)
    if not found:
        package = "yt-dlp.yt-dlp" if name == "yt-dlp" else "Gyan.FFmpeg"
        raise MediaError(f"{name} was not found. Install it with: winget install {package}")
    return found


def run_tool(args, binary=False):
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    r = subprocess.run(args, capture_output=True, creationflags=flags, stdin=subprocess.DEVNULL)
    if r.returncode:
        raise MediaError(r.stderr.decode("utf-8", "replace").strip()[-600:] or "conversion failed")
    return r.stdout if binary else r.stdout.decode("utf-8", "replace")


def url_to_path(url: str) -> str:
    """file:///C%3a/a.wav, file://host/share/a.wav, file:///Volumes/x/a.wav -> a path."""
    path = url.strip()
    if path.lower().startswith("file:"):
        path = unquote(path[5:])
        if path.startswith("//"):
            host, _, rest = path[2:].partition("/")
            if host.lower() in ("", "localhost"):
                path = "/" + rest
            elif re.fullmatch(r"[A-Za-z][:|]", host):
                path = host + "/" + rest
            else:
                path = f"//{host}/{rest}"
    if re.match(r"^/+[A-Za-z][:|]", path):
        path = path.lstrip("/")
    if re.match(r"^[A-Za-z]\|", path):
        path = path[0] + ":" + path[2:]
    return path


class Finder:
    """Looks where the AAF says, then next to the AAF, then anywhere below its folder."""

    def __init__(self, folder: str, skip: str = ""):
        self.folder, self.skip = folder, os.path.normcase(os.path.abspath(skip)) if skip else ""
        self._index = None

    @property
    def index(self):
        if self._index is None:
            self._index = {}
            for root, dirs, files in os.walk(self.folder):
                dirs[:] = [d for d in dirs if os.path.normcase(os.path.abspath(os.path.join(root, d))) != self.skip]
                for name in files:
                    if name.lower().endswith(SEARCHED) and not name.startswith("._"):
                        self._index.setdefault(name.lower(), []).append(os.path.join(root, name))
        return self._index

    def find(self, media):
        """(path, ambiguous)"""
        for urls in (media.urls, media.original_urls):
            for url in urls:
                path = url_to_path(url)
                # A network address from someone else's machine would hang for a long time.
                if not path.startswith("//") and os.path.isfile(path):
                    return path, False
                parts = [p for p in re.split(r"[\\/]+", path) if p]
                for n in range(min(5, len(parts)), 0, -1):
                    near = os.path.join(self.folder, *parts[-n:]) if ":" not in "".join(parts[-n:]) else ""
                    if near and os.path.isfile(near):
                        return near, False
            for url in urls:
                hits = self.index.get(re.split(r"[\\/]+", url_to_path(url))[-1].lower(), [])
                if hits:
                    return self._best(hits, media)
        if media.name:
            for ext in ("",) + SEARCHED:
                hits = self.index.get((media.name + ext).lower(), [])
                if hits:
                    return self._best(hits, media)
        return "", False

    @staticmethod
    def _best(hits, media):
        if len(hits) == 1:
            return hits[0], False
        fitting = []
        for path in hits:
            try:
                info = sf.info(path)
                if (not media.sample_rate or info.samplerate == media.sample_rate) and \
                        (not media.channels or info.channels == media.channels):
                    fitting.append(path)
            except Exception:
                fitting.append(path)
        fitting = fitting or hits
        same = len({os.path.getsize(p) for p in fitting}) == 1
        return fitting[0], not same


def prepare(timeline: Timeline, aaf_path: str, media_dir: str, allow_missing=False, progress=lambda f, m: None):
    """Fills Media.path for everything the clips use."""
    os.makedirs(media_dir, exist_ok=True)
    folder = os.path.dirname(os.path.abspath(aaf_path))
    finder = Finder(folder, skip=os.path.dirname(media_dir))
    used = {s.media for _, c in timeline.clips() for s in c.sources}
    wanted = [m for k, m in timeline.media.items() if k in used]

    missing = []
    for m in wanted:
        if m.embedded:
            continue
        m.source_path, ambiguous = finder.find(m)
        if not m.source_path:
            missing.append(m)
        elif ambiguous:
            timeline.add_issue("warning", "ambiguous-media", f"Several different files are called \"{m.name}\". "
                               f"Used {m.source_path}", detail=m.source_path)
    if missing and not allow_missing:
        raise MissingMedia(sorted({_label(m) for m in missing}))
    for m in missing:
        times = [(c.start, t.name) for t, c in timeline.clips() if any(s.media == m.key for s in c.sources)]
        for start, track in times:
            timeline.add_issue("error", "missing-media", f"\"{_label(m)}\" is missing. This spot is silent.", start, track)

    sizes = {m.source_path: os.path.getsize(m.source_path) for m in wanted if m.source_path}
    if sum(sizes.values()) + SPARE_BYTES > shutil.disk_usage(media_dir).free:
        raise MediaError(f"Not enough disk space: {sum(sizes.values()) / 1e9:.1f} GB of audio has to be copied.")

    names, copied = {}, {}
    if any(m.embedded for m in wanted):
        with aaf2.open(aaf_path, "r") as f:
            mobs = {str(m.mob_id): m for m in f.content.sourcemobs()}
            for i, m in enumerate([m for m in wanted if m.embedded]):
                progress(0.5 * i / len(wanted), f"Extracting {m.name}")
                m.path = _extract(mobs[m.key], m, media_dir, names)
    for i, m in enumerate(wanted):
        progress(0.3 + 0.6 * i / max(1, len(wanted)), f"Copying {m.name}")
        if m.source_path:
            if m.source_path not in copied:
                copied[m.source_path] = _bring(m.source_path, media_dir, names)
            m.path = copied[m.source_path]
        if m.path:
            try:
                info = sf.info(m.path)
            except Exception as e:
                raise MediaError(f"\"{m.name}\" can't be read: {e}") from e
            m.sample_rate, m.channels, m.duration = info.samplerate, info.channels, Fraction(info.frames, info.samplerate)
    _join_channels(timeline, media_dir, names, progress)
    _check_clips(timeline)


def _label(m):
    url = (m.urls or m.original_urls or [m.name])[0]
    return re.split(r"[\\/]+", url_to_path(url))[-1] or m.name


def _target(media_dir, name, names, owner):
    """A file name that is free, and the same one again for the same owner."""
    stem, ext = os.path.splitext(re.sub(r'[<>:"/\\|?*\x00-\x1f]', "_", name).strip(". ") or "audio")
    stem = stem[:80]
    n = 1
    while True:
        candidate = f"{stem}{'' if n == 1 else f'_{n}'}{ext}"
        if names.setdefault(candidate.lower(), owner) == owner:
            return os.path.join(media_dir, candidate)
        n += 1


def _bring(source, media_dir, names):
    base, ext = os.path.splitext(os.path.basename(source))
    if ext.lower() in NATIVE:
        target = _target(media_dir, base + ext, names, source)
        have, want = os.stat(target) if os.path.isfile(target) else None, os.stat(source)
        # The editor may send a corrected file of the same length, so the date counts too.
        if have is None or have.st_size != want.st_size or abs(have.st_mtime - want.st_mtime) > 2:
            shutil.copyfile(source, target + ".part")
            os.utime(target + ".part", (want.st_atime, want.st_mtime))
            os.replace(target + ".part", target)
        return target
    target = _target(media_dir, base + ".wav", names, source)
    if not os.path.isfile(target) or os.path.getmtime(target) < os.path.getmtime(source):
        part = target + ".part.wav"
        run_tool([find_tool("ffmpeg"), "-v", "error", "-y", "-i", source, "-map", "0:a:0", "-c:a", "pcm_s24le",
                  "-rf64", "auto", part])
        os.replace(part, target)
    return target


def _extract(mob, m, media_dir, names):
    stream = mob.essence.open("r")
    head = bytes(stream.read(12))
    stream.seek(0)
    kind = ".wav" if head[:4] in (b"RIFF", b"RF64") else ".aif" if head[:4] == b"FORM" else ""
    base = os.path.splitext(m.name or "embedded")[0]
    target = _target(media_dir, base + (kind or ".wav"), names, m.key)
    part = target + ".part"
    if kind:
        with open(part, "wb") as out:
            shutil.copyfileobj(_Reader(stream), out, 1 << 20)
    else:
        if not (m.sample_rate and m.channels and m.bits in (16, 24, 32)):
            raise MediaError(f"\"{m.name}\" is embedded in a format this tool can't read.")
        with wave.open(part, "wb") as out:
            out.setparams((m.channels, m.bits // 8, m.sample_rate, 0, "NONE", ""))
            while data := bytes(stream.read(1 << 20)):
                out.writeframesraw(data)
    os.replace(part, target)
    return target


class _Reader:
    def __init__(self, stream):
        self.stream = stream

    def read(self, n=-1):
        return bytes(self.stream.read(n))


def _join_channels(timeline, media_dir, names, progress):
    """Media Composer and Pro Tools keep each channel in its own file; a clip should be one item."""
    made = {}
    for _, clip in timeline.clips():
        if len(clip.sources) < 2:
            continue
        sources = [timeline.media[s.media] for s in clip.sources]
        if any(not m.path for m in sources):
            continue
        first = sources[0]
        if len({m.path for m in sources}) == 1 and [s.channel for s in clip.sources] == list(range(1, first.channels + 1)):
            clip.sources = [Source(first.key, 0)]
            continue
        key = "+".join(f"{m.path}#{s.channel}" for m, s in zip(sources, clip.sources))
        if key not in made:
            if len({m.sample_rate for m in sources}) > 1:
                raise MediaError(f"The channels of \"{clip.name}\" have different sample rates.")
            progress(0.95, f"Joining {clip.name}")
            base = re.sub(r"[._ -]?(L|R|A\d+)$", "", os.path.splitext(os.path.basename(first.path))[0]) or "joined"
            path = _target(media_dir, f"{base} ({len(sources)}ch).wav", names, key)
            _interleave([(m.path, s.channel) for m, s in zip(sources, clip.sources)], path)
            info = sf.info(path)
            joined = type(first)(key=key, name=clip.name, path=path, sample_rate=info.samplerate, channels=info.channels,
                                 duration=Fraction(info.frames, info.samplerate), source_path=first.source_path)
            timeline.media[key] = joined
            made[key] = joined
        clip.sources = [Source(key, 0)]


def _interleave(parts, path):
    import numpy as np
    files = [(sf.SoundFile(p), c) for p, c in parts]
    try:
        subtype = "PCM_16" if all(f.subtype == "PCM_16" for f, _ in files) else \
            "FLOAT" if any(f.subtype in ("FLOAT", "DOUBLE") for f, _ in files) else "PCM_24"
        with sf.SoundFile(path + ".part", "w", files[0][0].samplerate, len(files), subtype, format="RF64"
                          if sum(f.frames for f, _ in files) * 4 > 3.9e9 else "WAV") as out:
            while True:
                blocks = [f.read(1 << 18, dtype="float64", always_2d=True)[:, max(0, c - 1)] for f, c in files]
                n = max(len(b) for b in blocks)
                if not n:
                    break
                out.write(np.stack([np.pad(b, (0, n - len(b))) for b in blocks], axis=1))
    finally:
        for f, _ in files:
            f.close()
    os.replace(path + ".part", path)


def _check_clips(timeline):
    frame = 1 / timeline.fps
    for track, clip in timeline.clips():
        m = timeline.media.get(clip.sources[0].media) if clip.sources else None
        if m is None or not m.path:
            continue
        over = clip.offset + clip.length * clip.rate - m.duration
        if over > frame:
            timeline.add_issue("warning", "beyond-end", f"\"{clip.name}\" runs {float(over):.2f} s past the end of its "
                               "file. That part is silent.", clip.start, track.name)
