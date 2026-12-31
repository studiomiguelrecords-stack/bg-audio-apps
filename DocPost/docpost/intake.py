"""Films that come without an AAF: separate sound files, or nothing but the video."""
from __future__ import annotations

import os
from dataclasses import replace
from fractions import Fraction

import numpy as np
import soundfile as sf

from .aaf_reader import AafError
from .media import SEARCHED, find_tool, run_tool
from .model import Clip, Media, Source, Timeline, Track

SOUND = tuple(e for e in SEARCHED if e not in (".mp4", ".mov", ".mxf"))
SCENE = 240                     # seconds that a finished sound is worked on at a time


def sound_files(folder, video=None):
    """Sound files that can be layers of the whole film: about as long as the longest, or as the video."""
    found = []
    for name in sorted(os.listdir(folder)):
        path = os.path.join(folder, name)
        if name.lower().endswith(SOUND) and not name.startswith("._") and os.path.isfile(path):
            found.append((path, _length(path)))
    if not found:
        return [], []
    whole = video.duration if video else max(n for _, n in found)
    layers = [p for p, n in found if n >= 0.8 * whole and n <= 1.2 * whole + 60]
    return layers, [p for p, _ in found if p not in layers]


def _length(path):
    try:
        return sf.info(path).duration
    except Exception:
        try:
            return float(run_tool([find_tool("ffprobe"), "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", path]).strip())
        except Exception:
            return 0.0


def from_files(paths, video=None, left_out=()) -> Timeline:
    """Each file is a layer that begins with the film."""
    t = Timeline(name=os.path.basename(os.path.dirname(paths[0])), application="separate sound files")
    t.fps = video.fps if video else Fraction(25)
    for i, path in enumerate(paths):
        name = os.path.splitext(os.path.basename(path))[0]
        length = Fraction(round(_length(path) * 48000), 48000)
        t.media[path] = Media(path, name, urls=[path], source_path=path)
        t.tracks.append(Track(name, i + 1, [Clip(Fraction(0), length, Fraction(0), [Source(path, 0)], name)]))
    t.length = max(c.end for _, c in t.clips())
    if left_out:
        t.add_issue("warning", "left-out", "Sound files that are not as long as the film were not used.",
                    detail=", ".join(os.path.basename(p) for p in left_out)[:200])
    return t


def from_video(video) -> Timeline:
    """The sound inside the video, one track for each stream."""
    if not video.has_audio:
        raise AafError("The video has no sound, and there is no AAF or sound file next to it.")
    t = Timeline(name=os.path.splitext(os.path.basename(video.path))[0], application="video only", fps=video.fps)
    t.length = Fraction(round((video.picture or video.duration) * 48000), 48000)
    for i in range(video.streams):
        key = f"{video.path}|{i}"
        t.media[key] = Media(key, f"{t.name} sound {i + 1}", source_path=video.path)
        t.tracks.append(Track(f"Sound {i + 1}", i + 1, [Clip(Fraction(0), t.length, Fraction(0), [Source(key, 0)], t.name)]))
    return t


def extract(timeline, folder):
    """Writes the streams of a video as WAV files that begin with the picture."""
    os.makedirs(folder, exist_ok=True)
    for m in timeline.media.values():
        path, _, stream = m.key.rpartition("|")
        target = os.path.join(folder, "".join("_" if c in '<>:"/\\|?*' else c for c in m.name) + ".wav")
        if not os.path.isfile(target) or os.path.getmtime(target) < os.path.getmtime(path):
            part = target + ".part.wav"
            run_tool([find_tool("ffmpeg"), "-v", "error", "-y", "-i", path, "-map", f"0:a:{stream}", "-af",
                      "aresample=48000:async=1:first_pts=0", "-c:a", "pcm_s24le", "-rf64", "auto", part])
            os.replace(part, target)
        info = sf.info(target)
        m.path, m.sample_rate, m.channels, m.duration = target, info.samplerate, info.channels, Fraction(info.frames, info.samplerate)
    for t in timeline.tracks:
        for c in t.clips:
            c.length = min(c.length, timeline.media[c.sources[0].media].duration)


def know_a_finished_mix(timeline):
    """A single sound that holds everything is mixed already. It is treated as gently as archive, and its levels stay."""
    if timeline.application != "video only" or len(timeline.tracks) != 1:
        return
    for clip in timeline.tracks[0].clips:
        clip.role, clip.confidence, clip.finished, clip.reason = "AR", 1.0, True, "mixed already"
    timeline.add_issue("info", "mixed-already", "There was only the video, so speech, music and effects could not be "
                       "separated. The whole sound was cleaned lightly and brought to its loudness.")


def cut_long(timeline):
    """Cuts speech that runs for many minutes at its quietest places. Each part gets its own treatment, and fits in memory."""
    for track in timeline.tracks:
        out = []
        for clip in track.clips:
            media = timeline.media[clip.sources[0].media] if clip.sources else None
            if media is None or not media.path or clip.length < 1.5 * SCENE or clip.rate != 1 or clip.role not in ("VO", "DX", "AR"):
                out.append(clip)
                continue
            cuts = _quiet_places(media, clip)
            for a, b in zip([Fraction(0)] + cuts, cuts + [clip.length]):
                level = clip.envelope
                if level:
                    t, v = [float(x) for x, _ in level], [x for _, x in level]
                    level = [(Fraction(0), float(np.interp(float(a), t, v)))] + [(x - a, y) for x, y in level if a < x < b] + \
                        [(b - a, float(np.interp(float(b), t, v)))]
                out.append(replace(clip, start=clip.start + a, length=b - a, offset=clip.offset + a, envelope=level,
                                   sources=[Source(s.media, s.channel) for s in clip.sources],
                                   fade_in=min(clip.fade_in, b - a) if a == 0 else Fraction(0),
                                   fade_out=min(clip.fade_out, b - a) if b == clip.length else Fraction(0)))
        track.clips = out


def _quiet_places(media, clip):
    cuts, at = [], 0.0
    with sf.SoundFile(media.path) as f:
        sr = f.samplerate
        while float(clip.length) - at > 1.5 * SCENE:
            begin = at + SCENE - 20
            f.seek(int((float(clip.offset) + begin) * sr))
            x = f.read(40 * sr, dtype="float32", always_2d=True).mean(axis=1)
            n = sr // 10
            level = np.square(x[:len(x) // n * n]).reshape(-1, n).mean(axis=1)
            level = np.convolve(np.pad(level, 2, mode="edge"), np.ones(5) / 5, "valid")
            at = round(begin + (int(np.argmin(level)) + 0.5) / 10, 2) if len(level) else at + SCENE
            cuts.append(Fraction(round(at * 100), 100))
    return cuts
