"""Makes a small documentary with a known answer: AAF, loose WAV files and a reference video.

    python tests/make_film.py <output folder> <folder with speech WAV files> [minutes] [--shift-clip MS] [--leader SECONDS]

The video's sound is assembled here directly from the cut list. It does not use docpost, so it can prove docpost wrong.
"""
import argparse
import glob
import os
import subprocess
import sys

import aaf2
import numpy as np
import soundfile as sf
from scipy.signal import resample_poly

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from docpost.media import find_tool  # noqa: E402

SR, FPS = 48000, 25
FRAME = SR // FPS


def speech_file(sources, index, seconds, rng):
    out = []
    while sum(map(len, out)) < seconds * SR:
        x, sr = sf.read(sources[(index + len(out)) % len(sources)], dtype="float32", always_2d=True)
        out += [resample_poly(x[:, 0] * 0.5, SR, sr).astype(np.float32), np.zeros(SR // 3, np.float32)]
    x = np.concatenate(out)[:int(seconds * SR)]
    return x + rng.normal(0, 0.0015, len(x)).astype(np.float32)


def music_file(seconds, rng):
    t = np.arange(int(seconds * SR)) / SR
    x = np.zeros((len(t), 2))
    for start in np.arange(0, seconds, 2.0):
        root = 110 * 2 ** (rng.integers(0, 12) / 12)
        n0 = int(start * SR)
        seg = t[n0:n0 + 2 * SR] - start
        for k, ratio in enumerate((1, 1.26, 1.5, 2, 3)):
            tone = np.sin(2 * np.pi * root * ratio * seg) * np.exp(-seg * 0.7) * np.minimum(1, seg * 50) * 0.07
            x[n0:n0 + 2 * SR, 0] += tone * (1 - k * 0.1)
            x[n0:n0 + 2 * SR, 1] += tone * (0.5 + k * 0.1)
    return x.astype(np.float32)


def noise_file(seconds, rng):
    x = rng.normal(0, 1, (int(seconds * SR), 1))
    x = np.cumsum(x, axis=0) * 0.02 + x * 0.3
    x -= resample_poly(resample_poly(x, 1, 100, axis=0), 100, 1, axis=0)[:len(x)]
    swell = np.interp(np.arange(len(x)), np.linspace(0, len(x), 40), rng.uniform(0.2, 1, 40))
    return (x[:, 0] * swell * 0.06).astype(np.float32)[:, None]


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out")
    p.add_argument("speech")
    p.add_argument("minutes", nargs="?", type=float, default=1.5)
    p.add_argument("--shift-clip", type=float, default=0, help="move one clip in the video's sound by this many ms")
    p.add_argument("--leader", type=float, default=0, help="seconds of black before the film in the video")
    a = p.parse_args()
    rng = np.random.default_rng(7)
    media = os.path.join(a.out, "Media files")
    os.makedirs(media, exist_ok=True)
    sources = sorted(glob.glob(os.path.join(a.speech, "*.wav")))
    total = int(a.minutes * 60 * FPS)
    files = {}
    long = max(60, a.minutes * 60 / 8)
    for name, data in (("narrator_take_03.wav", speech_file(sources, 0, long, rng)[:, None]),
                       ("C0012.wav", np.stack([speech_file(sources, 3, long, rng)] * 2, axis=1) * [1, 0.4]),
                       ("theme.wav", music_file(long, rng)), ("wind field.wav", noise_file(long, rng))):
        sf.write(os.path.join(media, name), data, SR, subtype="PCM_24")
        files[name] = sf.read(os.path.join(media, name), dtype="float32", always_2d=True)[0]

    # (track, file, channel or 0, start, length, source offset, gain, fade in, fade out), all in frames
    cuts, pos, i = [], 50, 0
    limit = int(long * FPS)
    while pos < total - 200:
        n = int(rng.integers(100, 190))
        n = min(n, total - 60 - pos)
        off = int(rng.integers(10, limit - n - 10))
        if i % 3 == 0:
            cuts.append((0, "narrator_take_03.wav", 0, pos, n, off, 1.0, 0, 0))
        else:
            cuts += [(1, "C0012.wav", 1, pos, n, off, 0.8, 5, 5), (2, "C0012.wav", 2, pos, n, off, 1.0, 5, 5)]
        pos += n + int(rng.integers(5, 40))
        i += 1
    for start in range(0, total - 500, 1400):
        cuts.append((3, "theme.wav", 0, start, 450, 25 + start % 200, 0.35, 25, 50))
    for start in range(300, total - 700, 900):
        cuts.append((4, "wind field.wav", 0, start, 600, 40, 0.7, 25, 25))

    mix = np.zeros((total * FRAME, 2), np.float32)
    for k, (track, name, ch, start, n, off, gain, fi, fo) in enumerate(cuts):
        x = files[name][off * FRAME:(off + n) * FRAME] * gain
        x = x[:, ch - 1:ch] if ch else x
        env = np.ones(len(x))
        if fi:
            env[:fi * FRAME] *= np.arange(fi * FRAME) / (fi * FRAME)
        if fo:
            env[-fo * FRAME:] *= np.arange(fo * FRAME, 0, -1) / (fo * FRAME)
        at = start * FRAME + (int(a.shift_clip * SR / 1000) if k == 3 else 0)
        mix[at:at + len(x)] += (x * env[:, None]).astype(np.float32)
    guide = np.concatenate([np.zeros((int(a.leader * SR), 2), np.float32), mix])
    wav = os.path.join(a.out, "expected mix.flac")
    sf.write(wav, np.clip(mix, -1, 1), SR, subtype="PCM_24")
    temp = os.path.join(a.out, "guide.tmp.wav")
    sf.write(temp, np.clip(guide, -1, 1), SR, subtype="PCM_16")
    subprocess.run([find_tool("ffmpeg"), "-v", "error", "-y", "-f", "lavfi", "-i",
                    f"testsrc2=s=320x180:r={FPS}:d={len(guide) / SR}", "-i", temp, "-c:v", "libx264", "-preset",
                    "ultrafast", "-crf", "35", "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "128k",
                    os.path.join(a.out, "film_reference.mp4")], check=True)
    os.remove(temp)
    write_aaf(os.path.join(a.out, "film.aaf"), cuts, files, total)
    print(f"{len(cuts)} clips, {total / FPS:.0f} s")


def write_aaf(path, cuts, files, total):
    gain_id = "9d2ea894-0968-11d3-8a38-0050040ef7d2"
    amplitude = "e4962321-2267-11d3-8a4c-0050040ef7d2"
    with aaf2.open(path, "w") as f:
        gain_op = f.create.OperationDef(gain_id, "Mono Audio Gain", "")
        gain_op.media_kind = "sound"
        gain_op["NumberInputs"].value = 1
        f.dictionary.register_def(gain_op)
        dissolve_op = f.create.OperationDef("0c3bea41-fc05-11d2-8a29-0050040ef7d2", "Mono Audio Dissolve", "")
        dissolve_op.media_kind = "sound"
        dissolve_op["NumberInputs"].value = 2
        f.dictionary.register_def(dissolve_op)
        rational = f.dictionary.lookup_typedef("Rational")
        param = f.create.ParameterDef(amplitude, "Amplitude", "", rational)
        f.dictionary.register_def(param)
        masters = {}
        for name, data in files.items():
            src = f.create.SourceMob(name)
            desc = f.create.PCMDescriptor()
            desc["SampleRate"].value = desc["AudioSamplingRate"].value = SR
            desc["Channels"].value, desc["QuantizationBits"].value = data.shape[1], 24
            desc["BlockAlign"].value, desc["AverageBPS"].value = data.shape[1] * 3, data.shape[1] * 3 * SR
            desc["Length"].value = len(data)
            loc = f.create.NetworkLocator()
            loc["URLString"].value = "file:///E%3A/PROJECTS/Film/" + name.replace(" ", "%20")
            desc["Locator"].append(loc)
            src.descriptor = desc
            master = f.create.MasterMob(name)
            for ch in range(data.shape[1]):
                slot = src.create_timeline_slot(SR)
                slot["PhysicalTrackNumber"].value = ch + 1
                slot.segment = f.create.SourceClip(media_kind="sound", length=len(data))
                m = master.create_timeline_slot(SR)
                m.segment = src.create_source_clip(slot.slot_id, media_kind="sound", start=0, length=len(data))
            f.content.mobs.append(src)
            f.content.mobs.append(master)
            masters[name] = master
        comp = f.create.CompositionMob("Documentary test")
        comp.usage = "Usage_TopLevel"
        f.content.mobs.append(comp)
        tc = comp.create_timeline_slot(FPS)
        code = f.create.Timecode(FPS, drop=False)
        code.start, code.length = 10 * 3600 * FPS, total
        tc.segment = code

        def channel(name, ch, off, n):
            m = masters[name]
            slots = list(m.slots)
            clip = m.create_source_clip(slots[ch - 1].slot_id, media_kind="sound", start=off, length=n)
            clip.start = off
            return clip

        def with_gain(seg, gain, n):
            if gain == 1:
                return seg
            op = f.create.OperationGroup(gain_op, media_kind="sound")
            op.length = n
            op.parameters.append(f.create.ConstantValue(param, f"{round(gain * 1000)}/1000"))
            op.segments.append(seg)
            return op

        layout = [("VO", 0, 0), ("Audio 2", 1, 0), ("Audio 3", 2, 0), ("Music L", 3, 1), ("Music R", 3, 2), ("Audio 6", 4, 0)]
        for name, index, only in layout:
            slot = comp.create_timeline_slot(FPS)
            slot.name = name
            seq = f.create.Sequence(media_kind="sound")
            slot.segment = seq
            at = 0
            for _, file, ch, start, n, off, gain, fi, fo in sorted((c for c in cuts if c[0] == index), key=lambda c: c[3]):
                def dissolve(k):
                    t = f.create.Transition(media_kind="sound")
                    t.length = k
                    t["CutPoint"].value = k // 2
                    effect = f.create.OperationGroup(dissolve_op, media_kind="sound")
                    effect.length = k
                    t["OperationGroup"].value = effect
                    seq.components.append(t)
                seq.components.append(_filler(f, start - at + fi))
                if fi:
                    dissolve(fi)
                seq.components.append(with_gain(channel(file, only or ch or 1, off, n), gain, n))
                at = start + n
                if fo:
                    dissolve(fo)
                    seq.components.append(_filler(f, fo))
            seq.length = at


def _filler(f, n):
    return f.create.Filler("sound", int(n))


if __name__ == "__main__":
    main()
