"""Exports the finished film and checks the exported files, not the plans."""
from __future__ import annotations

import csv
import datetime
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
from fractions import Fraction

import numpy as np
import soundfile as sf
from scipy.signal import resample_poly

from . import clean, mix, places, sync
from .dialogue import _gated
from .media import MediaError, find_tool, run_tool
from .render import mixdown

SR = mix.SR
MP4 = ("h264", "hevc", "av1", "mpeg4", "vp9")
MKV = ("vp8", "theora", "vc1", "wmv1", "wmv2", "wmv3", "flv1")      # neither MP4 nor MOV holds these
TELEVISION = ("h264", "hevc", "prores", "dnxhd", "mpeg2video", "mjpeg")     # copied as they are when the rate is right
STEMS = {"DX": "Dialogue", "MX": "Music", "FX": "Effects", "VO": "Narration", "DME": "DME-no-narrator"}


@dataclass
class Check:
    code: str
    status: str                     # pass, warn, fail, info
    values: dict = field(default_factory=dict)


@dataclass
class Delivery:
    folder: str = ""
    version: int = 1
    files: dict = field(default_factory=dict)       # TV, WEB, VIDEO, TVVIDEO, DX, MX, FX, VO, DME, CUES -> path
    checks: list = field(default_factory=list)
    mix: mix.Mix | None = None
    listen: tuple = ()
    cues: list = field(default_factory=list)
    own: dict = field(default_factory=dict)         # measured from the finished files
    place: places.Place = places.BUILT_IN[0]
    rate: Fraction = Fraction(0)                    # of the picture for television

    @property
    def status(self):
        found = {c.status for c in self.checks}
        return "fail" if "fail" in found else "warn" if "warn" in found else "pass"


def place(timeline, reference, result):
    """(first sample, number of samples) of the export: exactly the picture when there is one."""
    end = round(float(timeline.length) * SR)
    if reference is None:
        return 0, end
    first = round(-result.offset * SR)
    frames = round((reference.picture or reference.duration) * SR)
    # A picture that stops before the sound does would cut the film's end off.
    if first + frames < end - SR:
        timeline.add_issue("warning", "picture-short", "The picture ends before the sound. The files are as long as the sound.",
                           detail=f"{(end - first - frames) / SR:.1f}")
        frames = end - first
    return first, frames


def work(timeline, edited, speech, reference, result, out, name, progress=lambda f, m: None, where="") -> Delivery:
    """`where` is a place from places.txt. Without one the sound for television follows the film's own frame rate."""
    d = Delivery()
    d.place, asked = places.choose(where, reference.fps if reference else timeline.fps)
    first, frames = place(timeline, reference, result)
    if frames <= 0:
        return d
    d.mix = plan = mix.plan(edited, speech, first, frames, lambda f, m: progress(0.42 * f, m), d.place.loudness, d.place.peak)
    if plan.tv is None:
        timeline.add_issue("error", "nothing-to-hear", "The film has no sound that could be exported.")
        return d
    while os.path.exists(os.path.join(out, f"Final v{d.version}")):
        d.version += 1
    d.folder = os.path.join(out, f"Final v{d.version}")
    stems = os.path.join(d.folder, "Stems")
    need = frames * 2 * 3 * 7 + (os.path.getsize(reference.path) * (3 if asked else 1) if reference else 0)
    free = __import__("shutil").disk_usage(out).free
    if need + 1e9 > free:
        raise MediaError(f"Not enough disk space: the finished files need {need / 1e9:.1f} GB.")
    stem = f"{name}_v{d.version}_{datetime.date.today():%Y%m%d}"
    d.files = {"TV": os.path.join(d.folder, f"{stem}_FullMix_{d.place.name.replace(" ", "")}_Stereo_{plan.tv.target:.0f}LUFS.wav"),
               "WEB": os.path.join(d.folder, f"{stem}_FullMix_YouTube_Stereo_{plan.web.target:.0f}LUFS.wav")}
    mixed = all(c.finished for _, c in edited.clips())      # one sound with everything in it has no stems
    parts = [k for k in STEMS if not mixed and ( k == "DME" or any(c.role in mix.BUSES[k] for _, c in edited.clips() if not c.mute))]
    os.makedirs(stems if parts else d.folder, exist_ok=True)
    for k in parts:
        d.files[k] = os.path.join(stems, f"{stem}_{STEMS[k]}_Stereo.wav")
    start = max(0, round((float(timeline.start_seconds) + first / SR) * SR))
    mix.export(edited, plan, d.files, start, name, lambda f, m: progress(0.42 + 0.23 * f, m))
    progress(0.65, "Putting the sound on the picture")
    coded = _picture(d, reference, timeline, stem, edited, start, name)
    if asked and reference is not None:
        _television(d, reference, timeline, stem, lambda f: progress(0.67 + 0.08 * f, f"Making the picture for {d.place.name}"))
    progress(0.75, "Checking the finished files")
    d.checks = _check(timeline, edited, d, reference, result, coded, start, progress)
    d.cues = cues(timeline, edited, first / SR)
    if d.cues:
        d.files["CUES"] = os.path.join(d.folder, f"{stem}_MusicCueList.csv")
        with open(d.files["CUES"], "w", encoding="utf-8-sig", newline="") as f:
            w = csv.writer(f, delimiter=";")
            w.writerow(["No", "In", "Out", "Length", "Music", "File"])
            w.writerows(d.cues)
    progress(0.97, "Writing files to compare")
    d.listen = _listen(timeline, edited, d, first, os.path.join(out, "Listen"))
    return d


def _picture(d, reference, timeline, stem, edited, start, name):
    """The reference picture with the YouTube sound. Returns (loudness, true peak) after the AAC coder."""
    if reference is None:
        return None
    ext = ".mp4" if reference.codec in MP4 else ".mkv" if reference.codec in MKV else ".mov"
    path = os.path.join(d.folder, f"{stem}_with new sound{ext}")
    for attempt in range(3):
        part = path + ".part" + ext
        try:
            run_tool([find_tool("ffmpeg"), "-v", "error", "-y", "-i", reference.path, "-i", d.files["WEB"], "-map", "0:v:0",
                      "-map", "1:a:0", "-c:v", "copy", "-c:a", "aac", "-b:a", "384k", "-ar", "48000", "-movflags", "+faststart", part])
        except MediaError as e:
            if os.path.exists(part):
                os.remove(part)
            timeline.add_issue("warning", "no-mux", "The new sound could not be put on the picture. Use the WAV file.", detail=str(e)[-120:])
            return None
        measured = second_meter(part)
        if measured[1] <= -1.0 or attempt == 2:
            break
        # The coder raised a peak. YouTube's limit counts after it.
        mix.lower_web_peak(d.mix, measured[1] + 1.0 + 0.2)
        mix.export(edited, d.mix, {"WEB": d.files["WEB"]}, start, name)
    os.replace(part, path)
    d.files["VIDEO"] = path
    return measured


def _television(d, reference, timeline, stem, progress):
    """The picture at a rate this television takes, with its own mix as 24-bit sound. A picture that already fits is copied."""
    d.rate = d.place.rate_for(reference.fps)
    copy = d.rate == reference.fps and not reference.variable and reference.codec in TELEVISION
    if reference.hdr and not copy:
        timeline.add_issue("warning", "hdr", "The picture is HDR and was not converted. Ask the editor for an export at the right rate.",
                           detail=f"{float(d.rate):.5g}")
        return
    path = os.path.join(d.folder, f"{stem}_{d.place.name.replace(' ', '')}_{float(d.rate):.5g}fps.mov")
    part = path + ".part.mov"
    begin = [find_tool("ffmpeg"), "-v", "error", "-y", "-progress", "pipe:1", "-nostats", "-i", reference.path, "-i", d.files["TV"], "-map", "0:v:0", "-map", "1:a:0"]
    end = ["-c:a", "pcm_s24le", "-movflags", "+faststart", part]
    # Frames are repeated or left out, never blended: the length and the sync stay, and nothing smears.
    change = ["-vf", ("bwdif=mode=send_frame:deint=interlaced," if reference.interlaced else "") + f"fps={d.rate},format=yuv420p,scale=trunc(iw/2)*2:trunc(ih/2)*2",
              "-r", str(d.rate)]
    ways = [["-c:v", "copy"]] if copy else [change + ["-c:v", "h264_nvenc", "-preset", "p5", "-rc", "vbr", "-cq", "17", "-b:v", "0"],
                                            change + ["-c:v", "libx264", "-preset", "veryfast", "-crf", "15"]]
    for way in ways:
        if _run_with_progress(begin + way + end, reference.picture, progress):
            os.replace(part, path)
            d.files["TVVIDEO"] = path
            break
    else:
        timeline.add_issue("warning", "no-tv-picture", "The picture for television could not be made. Use the WAV file.")
        return
    if not copy:
        timeline.add_issue("info" if abs(float(reference.fps / d.rate) - 1) < 0.002 and not reference.variable else "warning", "rate-changed",
                           "The picture's frame rate was changed. Movement can look less even.",
                           detail=f"{float(reference.fps):.5g} > {float(d.rate):.5g}")


def _run_with_progress(args, seconds, progress):
    """Runs ffmpeg and leaves no half file, also when somebody presses Stop."""
    with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL,
                          creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)) as p:
        try:
            for line in p.stdout:
                m = re.match(rb"out_time_us=(\d+)", line)
                if m:
                    progress(min(1.0, int(m[1]) / 1e6 / max(seconds, 1)))
            good = p.wait() == 0
        except BaseException:
            p.kill()
            p.wait()
            if os.path.exists(args[-1]):
                os.remove(args[-1])
            raise
    if not good and os.path.exists(args[-1]):
        os.remove(args[-1])
    return good


def second_meter(path):
    """(integrated loudness, true peak) by ffmpeg, which shares no code with this tool."""
    r = subprocess.run([find_tool("ffmpeg"), "-hide_banner", "-nostats", "-i", path, "-map", "0:a:0", "-af", "ebur128=peak=true:framelog=quiet",
                        "-f", "null", "-"], capture_output=True, stdin=subprocess.DEVNULL,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    text = r.stderr.decode("utf-8", "replace")
    text = text[text.rfind("Summary:"):]
    loud, peak = re.search(r"I:\s+(-?[\d.]+|-?inf|nan) LUFS", text), re.search(r"Peak:\s+(-?[\d.]+|-?inf) dBFS", text)
    if r.returncode or not loud or not peak:
        raise MediaError("The finished file could not be measured.")
    return float(loud[1]), float(peak[1])


# ------------------------------------------------------------------------- checks

def _check(timeline, edited, d, reference, result, coded, start, progress):
    m, out = d.mix, []
    with ThreadPoolExecutor(3) as pool:
        own = {k: pool.submit(mix.measure, d.files[k]) for k in ("TV", "WEB")}
        other = {k: pool.submit(second_meter, d.files[k]) for k in ("TV", "WEB")}
        whole = _read_all(edited, d)
        own, other = ({k: f.result() for k, f in x.items()} for x in (own, other))
    progress(0.9, "Checking the finished files")
    d.own = own
    tv, tv2 = own["TV"], other["TV"]
    good = abs(tv["loudness"] - m.tv.target) <= 0.2 and abs(tv2[0] - m.tv.target) <= 0.25
    out.append(Check("tv-loudness", "pass" if good else "fail", dict(own=tv["loudness"], other=tv2[0], target=m.tv.target, place=d.place.name)))
    out.append(Check("tv-peak", "pass" if max(tv["peak"], tv2[1]) <= d.place.peak + 0.05 else "fail", dict(own=tv["peak"], other=tv2[1], limit=d.place.peak, place=d.place.name)))
    web, web2 = own["WEB"], other["WEB"]
    good = abs(web["loudness"] - m.web.target) <= 0.3
    out.append(Check("web-loudness", "pass" if good else "fail", dict(own=web["loudness"], other=web2[0], target=m.web.target,
                                                                    limiting=m.web.limiting)))
    peak = coded[1] if coded else web["peak"]
    out.append(Check("web-peak", "pass" if peak <= -1.0 + 0.05 else "fail", dict(own=peak, coded=bool(coded))))
    if d.mix.speech > -70:
        gap = tv["loudness"] - m.speech
        out.append(Check("speech-level", "pass" if abs(gap) <= 5 else "warn", dict(speech=m.speech, gap=gap)))
    out.append(Check("range", "pass" if tv["range"] <= 15 else "warn", dict(own=tv["range"])))
    if "DME" in d.files:
        out.append(Check("stems", "pass" if max(whole["dme"], whole["full"]) < -80 else "fail", dict(dme=whole["dme"], full=whole["full"])))
    if "DME" not in d.files:
        out.append(Check("stems", "info", {}))
    elif "VO" in d.files:
        out.append(Check("no-narrator", "pass" if whole["leak"] < -30 else "fail", dict(own=whole["leak"])))
    else:
        out.append(Check("no-narrator", "info", {}))
    out.append(_lengths(d, reference, start))
    out += _output_sync(d, reference, result)
    out.append(Check("clipping", "pass" if not whole["over"] else "fail", dict(count=whole["over"])))
    for code, places in (("silence", whole["silence"]), ("clicks", whole["clicks"]), ("mono", whole["mono"])):
        out.append(Check(code, "warn" if places else "pass", dict(count=len(places))))
        for at in places[:25]:
            timeline.add_issue("warning", "out-" + code, {"silence": "Digital silence inside a scene.", "clicks": "A click at a cut.",
                               "mono": "This part gets much weaker in mono."}[code], _exact(at + m.first / SR), detail="")
    out.append(Check("words", "warn" if m.hard else "pass", dict(count=len(m.hard))))
    for a, b, above in sorted(m.hard, key=lambda x: x[2])[:25]:
        timeline.add_issue("warning", "hard-line", f"Speech is only {above:.0f} LU above the rest here.", _exact(a), detail=f"{above:.0f}")
    return out


def _exact(seconds):
    from fractions import Fraction
    return max(Fraction(0), Fraction(round(seconds * 1000), 1000))


def _read_all(edited, d):
    """Reads the files next to each other once: do they add up, and is anything wrong inside them."""
    m = d.mix
    names = [k for k in ("TV", "DX", "MX", "FX", "VO", "DME") if k in d.files]
    files = {k: sf.SoundFile(d.files[k]) for k in names}
    total = dict(dme=0.0, dme_ref=1e-12, full=0.0, full_ref=1e-12, vv=1e-12, vd=0.0)
    over, mono, quiet = 0, [], []
    edges = sorted({round((float(t) - m.first / SR) * SR) for _, c in edited.clips() if not c.mute and c.sources for t in (c.start, c.end)})
    edges, clicks, e = np.array([x for x in edges if 0 < x < m.frames], dtype=np.int64), [], 0
    tail = np.zeros((0, 2), np.float32)
    try:
        for at in range(0, m.frames, mix.WINDOW):
            x = {k: f.read(mix.WINDOW, dtype="float32", always_2d=True) for k, f in files.items()}
            n = len(x["TV"])
            zero = np.zeros((n, 2), np.float32)
            dme = x.get("DX", zero) + x.get("MX", zero) + x.get("FX", zero)
            x.setdefault("DME", zero)
            total["dme"] += float(np.sum((dme - x["DME"]) ** 2, dtype=np.float64))
            total["dme_ref"] += float(np.sum(x["DME"] ** 2, dtype=np.float64))
            t = (np.arange(at, at + n) + m.first) / SR
            dip = mix._at(m.lines["DME"], t)[:, None] if m.lines["DME"] else 1.0
            total["full"] += float(np.sum((x["DME"] * dip + x.get("VO", zero) - x["TV"]) ** 2, dtype=np.float64))
            total["full_ref"] += float(np.sum(x["TV"] ** 2, dtype=np.float64))
            if "VO" in x:
                v, w = x["VO"].mean(axis=1).astype(np.float64), x["DME"].mean(axis=1).astype(np.float64)
                total["vv"] += float(v @ v)
                total["vd"] += float(v @ w)
            over += int((np.abs(x["TV"]) >= 0.9999).sum())
            # Silence, in 10 ms steps
            k = n // 480
            p = np.abs(x["TV"][:k * 480]).max(axis=1).reshape(k, 480).max(axis=1) if k else np.zeros(0)
            quiet.append(p < 2e-5)
            for a in range(0, n - 5 * SR + 1, 5 * SR):
                y = x["TV"][a:a + 5 * SR]
                both, one = float(np.mean(y ** 2)), float(np.mean(y.mean(axis=1) ** 2))
                if both > 1e-6 and one < both * 10 ** -0.7:
                    mono.append((at + a) / SR)
            # Clicks: only around the cuts, where this tool could have made one
            joined = np.concatenate([tail, x["TV"]])
            base = at - len(tail)
            while e < len(edges) and edges[e] + 4800 <= base + len(joined):
                i = int(edges[e] - base)
                if i >= 4800:
                    piece = joined[i - 4800:i + 4800]
                    fixed, found = clean.repair_clicks(piece, SR)
                    if found and np.abs(fixed - piece)[4800 - 300:4800 + 300].max() > 0.02:
                        clicks.append(edges[e] / SR)
                e += 1
            tail = joined[-9600:]
    finally:
        for f in files.values():
            f.close()
    runs = clean.segments(np.concatenate(quiet), 0.01, 0, 0.04)
    end = m.frames / SR
    silence = [a for a, b in runs if a > 0.5 and b < end - 0.5 and b - a < 8 and _in_scene(edited, a + m.first / SR, b + m.first / SR)]

    def db(a, b):
        return float(10 * np.log10(a / b + 1e-15))
    return dict(dme=db(total["dme"], total["dme_ref"]), full=db(total["full"], total["full_ref"]), over=over, mono=_apart(mono),
                leak=float(20 * np.log10(abs(total["vd"]) / total["vv"] + 1e-9)), silence=_apart(silence), clicks=clicks)


def _in_scene(edited, a, b):
    """Speech clips stand right before and after it. Silence that the editor left between scenes is left alone."""
    spans = [(float(c.start), float(c.end)) for _, c in edited.clips() if c.role == "DX" and not c.mute]
    return any(e > a - 0.5 and s < a for s, e in spans) and any(s < b + 0.5 and e > b for s, e in spans)


def _apart(times, least=10.0):
    out = []
    for t in times:
        if not out or t - out[-1] >= least:
            out.append(t)
    return out


def _lengths(d, reference, start):
    want = d.mix.frames
    wrong = [k for k, p in d.files.items() if p.endswith(".wav") and sf.info(p).frames != want]
    if "VIDEO" in d.files:
        made = sync.probe(d.files["VIDEO"])
        if abs(made.picture - reference.picture) > 0.05:
            wrong.append("VIDEO")
    if "TVVIDEO" in d.files:
        made = sync.probe(d.files["TVVIDEO"])
        if abs(made.picture - reference.picture) > 1.5 / float(d.rate) + 0.02 or made.fps != d.rate or made.variable:
            wrong.append("TVVIDEO")
    return Check("length", "fail" if wrong else "pass", dict(seconds=want / SR, wrong=", ".join(wrong)))


def _output_sync(d, reference, result):
    """Finds pieces of the finished sound in the editor's own video sound."""
    if reference is None or not reference.has_audio or result.status == "none":
        return [Check("out-sync", "info", {})]
    if result.status == "failed":
        return [Check("out-sync", "fail", {"before": True})]
    results = []
    with ThreadPoolExecutor(3) as pool:
        ref, *finished = pool.map(sync.reference_audio, [reference.path] + ([d.files[k] for k in ("VIDEO", "TVVIDEO") if k in d.files] or [d.files["TV"]]))
    for made in finished:
        results.append(_compare(ref, made))
    order = ["info", "pass", "warn", "fail"]
    return [max(results, key=lambda c: order.index(c.status))]


def _compare(ref, made):
    n, errors, where = 8 * sync.SR, [], set()
    length = min(len(ref), len(made))
    for i in range(24):
        a = int((length - n) * i / 23) if length > n else 0
        piece = made[a:a + n]
        if len(piece) < sync.SR or np.sqrt(np.mean(piece ** 2)) < 1e-4:
            continue
        lag, height = sync._find(piece, ref, a)
        if height >= sync.SURE:
            errors.append(abs(lag))
            where.add(min(2, 3 * i // 24))
    if not errors:
        return Check("out-sync", "info", {})
    worst = float(max(errors))
    # One odd piece is a repeating sound; a real shift moves many.
    usual = float(np.median(errors))
    status = "pass" if worst <= sync.LIMIT and len(where) == 3 else "fail" if usual > sync.LIMIT else "warn"
    return Check("out-sync", status, dict(worst=worst * 1000, count=len(errors), usual=usual * 1000))


# --------------------------------------------------------------- cue list and listening

def cues(timeline, edited, first=0.0):
    """Every piece of music with its place and length, joined where the editor only cut it."""
    from fractions import Fraction
    found = {}
    for t in edited.tracks:
        for c in t.clips:
            if c.role == "MX" and c.sources and not c.mute and not t.mute:
                m = timeline.media.get(c.sources[0].media) or edited.media[c.sources[0].media]
                found.setdefault(m.source_path or m.path or m.name, [m, []])[1].append((c.start, c.end))
    rows = []
    for m, spans in found.values():
        joined = []
        for a, b in sorted(spans):
            if joined and a - joined[-1][1] < Fraction(1):
                joined[-1][1] = max(joined[-1][1], b)
            else:
                joined.append([a, b])
        file = os.path.basename(m.source_path or m.path)
        rows += [(a, b, os.path.splitext(file or m.name)[0], file) for a, b in joined]
    rows.sort(key=lambda r: r[0])
    return [[i + 1, timeline.timecode(a), timeline.timecode(b), f"{int(b - a) // 60}:{round(float(b - a)) % 60:02d}", title, file]
            for i, (a, b, title, file) in enumerate(rows)]


def _listen(timeline, edited, d, first, folder):
    """Up to three minutes of the film as the editor sent it and as it is now, equally loud."""
    os.makedirs(folder, exist_ok=True)
    length = d.mix.frames / SR
    spans = [(0.0, length)] if length <= 180 else [(length * (i + 0.5) / 3 - 30, 60.0) for i in range(3)]
    with sf.SoundFile(d.files["TV"]) as f:
        after = []
        for a, n in spans:
            f.seek(int(a * SR))
            after.append(f.read(int(n * SR), dtype="float32", always_2d=True))
    before = []
    for a, n in spans:
        at = a + first / SR
        lead = max(0, round(-at * SR))
        x = mixdown(timeline, SR, max(0.0, at), n - lead / SR)
        before.append(np.pad(x, ((lead, 0), (0, 0))))
    sounds = [np.concatenate(before), np.concatenate(after)]
    levels = [_gated(s, SR) for s in sounds]
    if min(levels) <= -70:
        return ()
    peaks = [20 * np.log10(np.abs(resample_poly(s, 4, 1, axis=0)).max() + 1e-9) for s in sounds]
    target = min(-20.0, *(lv - 1 - p for p, lv in zip(peaks, levels)))
    paths = []
    for title, s, lv in zip(("1 before", "2 after"), sounds, levels):
        path = os.path.join(folder, f"Film {title}.flac")
        sf.write(path, s * 10 ** ((target - lv) / 20), SR, subtype="PCM_24")
        paths.append(path)
    return tuple(paths)
