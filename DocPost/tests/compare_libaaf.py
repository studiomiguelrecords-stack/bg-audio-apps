"""Compares the AAF reader, clip by clip, with LibAAF's published expected results.

    python tests/compare_libaaf.py <LibAAF checkout>/test

The files were exported by Premiere, Media Composer, Resolve and Pro Tools. Nothing from LibAAF is run.
"""
import glob
import math
import os
import re
import sys
from fractions import Fraction

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from docpost.aaf_reader import AafError, read_aaf  # noqa: E402
from docpost.model import frames_to_tc  # noqa: E402

TRACK = re.compile(r"^ AudioTrack\[(\d+)\]")
CLIP = re.compile(r"Clip \(\d+\):\s+Start: (\S+)\s+Len: (\S+)(?: \(out of range !\))?\s+End: \S+\s+SourceOffset: (\S+)\s+Channels: (\d+)(.*)")
XFADE = re.compile(r"X-FADE: (\w+)\s+Length: (\d+)")
# Files whose published results were made with "--samplerate"
OUTPUT_RATE = {"PT_WAV_External_same_directory": 44100, "PT_WAV_External_sub_directory": 44100,
               "PT_PCM_Internal": 44100, "DR_Stereo_Clip_Positioning": 48000,
               "DR_Multichannel_stereo_single_source": 44100}
SHAPES = {"CURV_LOG": "log", "CURV_LIN": "linear", "CURV_PWR": "power"}


def parse(path):
    text = open(path, encoding="utf-8").read()
    out = {"tracks": {}, "sr": int(re.search(r"Dominant Sample Rate\s*: (\d+)", text)[1]),
           "start": re.search(r"Composition Start  +: (\S+)", text)[1],
           "fps": re.search(r"TC EditRrate\s*: (\S+)", text)[1]}
    track = clip = pending = None
    for line in text.splitlines():
        if m := TRACK.search(line):
            track, clip, pending = out["tracks"].setdefault(int(m[1]), []), None, None
        elif track is not None and (m := XFADE.search(line)):
            clip["fade_out"] = pending = (m[1], int(m[2]))
        elif track is not None and (m := CLIP.search(line)):
            rest = m[5]
            clip = {"start": m[1], "len": m[2], "off": m[3], "ch": int(m[4]), "mute": "MUTE" in rest, "env": [],
                    "subclip": "ClipName" in rest}
            if g := re.search(r"Gain: ([+-][\d.]+)", rest):
                clip["gain"] = float(g[1])
            for key, label in (("fade_in", "FadeIn"), ("fade_out", "FadeOut")):
                if g := re.search(label + r": (\w+) \((\d+)\)", rest):
                    clip[key] = (g[1], int(g[2]))
            if pending:
                clip["fade_in"], pending = pending, None
            track.append(clip)
        elif clip is not None and (m := re.search(r"_time: ([\d.]+)\s+_value: ([\d.]+) \(", line)):
            clip["env"].append((float(m[1]), float(m[2])))
        elif line.startswith("Markers"):
            track = None
    out["markers"] = [(int(a), int(b)) for a, b in re.findall(r"Marker\[\d+\].*?Start: (\d+)\s+Length: (\d+)", text)]
    return out


merged = set()


def compare(aaf, expected):
    want, problems = parse(expected), []
    try:
        t = read_aaf(aaf)
    except AafError as e:
        return ([] if not any(want["tracks"].values()) else [str(e)]), 0
    name = os.path.basename(aaf)[:-4]
    sr = OUTPUT_RATE.get(name) or want["sr"] or 48000
    if (tc := frames_to_tc(t.tc_start, t.fps, t.drop)) != want["start"]:
        problems.append(f"start timecode {tc}, expected {want['start']}")
    start = t.start_seconds
    count = 0
    by_tc = any(":" in c["start"] for clips in want["tracks"].values() for c in clips)
    for number, clips in want["tracks"].items():
        track = next((x for x in t.tracks if x.number == number), None)
        got = track.clips if track else []
        if len(got) > len(clips) and name.startswith("PT_") and clips:
            # Published with Pro Tools' rendered fades rebuilt. They are kept here, so compare the extent.
            count += len(clips)
            merged.add(name)
            for what, g, w in (("start", got[0].start + start, clips[0]["start"]),
                               ("end", got[-1].end + start, int(clips[-1]["start"]) + int(clips[-1]["len"]))):
                if abs(float(g * sr) - int(w)) > sr / float(t.fps) + 1.5:
                    problems.append(f"track {number}: {what} off by {float(g * sr) - int(w):+.0f} samples")
            if any(b.start - a.end > Fraction(1, 1000) for a, b in zip(got, got[1:])) and len(clips) == 1:
                problems.append(f"track {number}: gap inside the clip")
            continue
        if len(got) != len(clips):
            problems.append(f"track {number}: {len(got)} clips, expected {len(clips)}")
            continue
        for i, (g, w) in enumerate(zip(got, clips), 1):
            count += 1
            where = f"track {number} clip {i}"
            if by_tc:
                if t.timecode(g.start) != w["start"]:
                    problems.append(f"{where}: starts {t.timecode(g.start)}, expected {w['start']}")
                continue
            for key, value in (("start", g.start + start), ("len", g.length), ("off", g.offset)):
                diff = float(value * sr) - int(w[key])
                if key == "off" and w["subclip"]:
                    continue             # LibAAF ignores where a subclip starts in its master clip
                # LibAAF rounds the offset of a clip with another frame rate to whole frames
                limit = sr / float(t.fps) if key == "off" and "Warp" in name else 1.5
                if abs(diff) > limit:
                    problems.append(f"{where}: {key} off by {diff:+.1f} samples at {sr} Hz")
            if len(g.sources) != w["ch"] and not (len(g.sources) == 1 and g.sources[0].channel == 0):
                problems.append(f"{where}: {len(g.sources)} channels, expected {w['ch']}")
            if g.mute != w["mute"]:
                problems.append(f"{where}: mute {g.mute}")
            if len({v for _, v in w["env"]}) == 1:       # a flat curve is the same thing as a fixed level
                w["gain"] = w.get("gain", 0.0) + 20 * math.log10(w["env"][0][1])
                w["env"] = []
            gain = 20 * math.log10(max(g.gain, 1e-9))
            if abs(gain - w.get("gain", 0.0)) > 0.06:
                problems.append(f"{where}: gain {gain:.2f} dB, expected {w.get('gain', 0.0)}")
            for key, length, shape in (("fade_in", g.fade_in, g.fade_in_shape), ("fade_out", g.fade_out, g.fade_out_shape)):
                kind, samples = w.get(key, ("", 0))
                if abs(float(length * sr) - samples) > 1.5:
                    problems.append(f"{where}: {key} {float(length * sr):.0f}, expected {samples}")
                elif samples and SHAPES.get(kind, shape) != shape:
                    problems.append(f"{where}: {key} shape {shape}, expected {kind}")
            if len(g.envelope) != len(w["env"]):
                problems.append(f"{where}: {len(g.envelope)} envelope points, expected {len(w['env'])}")
            else:
                for (gt, gv), (wt, wv) in zip(g.envelope, w["env"]):
                    if abs(float(gt / g.length) - wt) > 1e-4 or abs(gv - wv) > 1e-4:
                        problems.append(f"{where}: envelope point {float(gt / g.length):.4f}/{gv:.4f}, expected {wt}/{wv}")
                        break
    if len(t.markers) != len(want["markers"]) and want["markers"]:
        problems.append(f"{len(t.markers)} markers, expected {len(want['markers'])}")
    return problems, count


def main(root):
    files = sorted(glob.glob(os.path.join(root, "aaf", "*.aaf")))
    failed = clips = 0
    for aaf in files:
        problems, n = compare(aaf, os.path.join(root, "expected", os.path.basename(aaf) + ".expected"))
        clips += n
        failed += bool(problems)
        print(("FAIL " if problems else "ok   ") + f"{os.path.basename(aaf)} ({n} clips)")
        for p in problems[:6]:
            print("      ", p)
        if len(problems) > 6:
            print(f"       and {len(problems) - 6} more")
    print(f"{len(merged)} Pro Tools files keep rendered fades; only their extent was compared")
    print(f"{len(files) - failed} of {len(files)} files match, {clips} clips compared")
    return failed


if __name__ == "__main__":
    sys.exit(1 if main(sys.argv[1]) else 0)
