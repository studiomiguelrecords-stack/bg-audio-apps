"""Renders clips without REAPER: for the sync check, and as an independent reference for the tests."""
from __future__ import annotations

from fractions import Fraction

import numpy as np
import soundfile as sf
from scipy.signal import resample_poly

from .model import Clip, Timeline


def read_clip(timeline: Timeline, clip: Clip, sr: int, begin=0.0, length=None) -> np.ndarray:
    """Samples (frames, channels) of a clip with level, envelope and fades; `begin` is from the clip's start."""
    length = float(clip.length) - begin if length is None else min(length, float(clip.length) - begin)
    frames = max(0, round(length * sr))
    media = timeline.media[clip.sources[0].media]
    channel = clip.sources[0].channel
    channels = 1 if channel or media.channels == 1 else media.channels
    out = np.zeros((frames, channels), dtype=np.float32)
    if not media.path or not frames:
        return out
    rate = float(clip.rate)
    with sf.SoundFile(media.path) as f:
        ratio = (Fraction(sr) / (Fraction(f.samplerate) * clip.rate)).limit_denominator(2000)
        guard = -(-64 // ratio.denominator) * ratio.denominator     # keeps whole samples whole after conversion
        at = (float(clip.offset) + begin * rate) * f.samplerate
        first = int(np.floor(at)) - guard
        count = int(np.ceil(length * rate * f.samplerate)) + 2 * guard + 2
        lead = max(0, -first)
        f.seek(min(f.frames, max(0, first)))
        data = f.read(max(0, count - lead), dtype="float32", always_2d=True)
    data = np.pad(data, ((lead, max(0, count - lead - len(data))), (0, 0)))
    if channel:
        data = data[:, min(channel, data.shape[1]) - 1:][:, :1]
    if ratio != 1:
        data = resample_poly(data, ratio.numerator, ratio.denominator, axis=0)
    skip = (at - first) * float(ratio)
    start = int(round(skip))
    piece = data[start:start + frames]
    out[:len(piece)] = piece
    t = begin + np.arange(frames) / sr
    return out * _curve(clip, t)[:, None].astype(np.float32)


def _curve(clip, t):
    level = np.full(len(t), clip.gain)
    if clip.envelope:
        level = level * np.interp(t, [float(a) for a, _ in clip.envelope], [v for _, v in clip.envelope])
    if clip.fade_in:
        level = level * fade(t / float(clip.fade_in), clip.fade_in_shape)
    if clip.fade_out:
        level = level * fade((float(clip.length) - t) / float(clip.fade_out), clip.fade_out_shape)
    return level


def fade(x, shape):
    x = np.clip(x, 0, 1)
    return x if shape == "linear" else np.sin(np.pi / 2 * x) if shape == "power" else 1 - (1 - x) ** 2


def mixdown(timeline: Timeline, sr: int, begin=0.0, length=None) -> np.ndarray:
    """Stereo mix of what the editor would hear, with track level and pan (REAPER's default balance law)."""
    length = float(timeline.length) - begin if length is None else length
    out = np.zeros((round(length * sr), 2), dtype=np.float32)
    for track in timeline.tracks:
        if track.mute:
            continue
        for clip in track.clips:
            if clip.mute or not clip.sources or clip.end <= begin or clip.start >= begin + length:
                continue
            inside = max(0.0, begin - float(clip.start))
            data = read_clip(timeline, clip, sr, inside, begin + length - float(clip.start) - inside)
            pos = round((float(clip.start) + inside - begin) * sr)
            data = data[:len(out) - pos]
            stereo = np.repeat(data, 2, axis=1) if data.shape[1] == 1 else data[:, :2]
            t = begin + (pos + np.arange(len(stereo))) / sr
            level = np.full(len(t), track.gain)
            if track.envelope:
                level = level * np.interp(t, [float(a) for a, _ in track.envelope], [v for _, v in track.envelope])
            pan = np.interp(t, [float(a) for a, _ in track.pan_envelope], [v for _, v in track.pan_envelope]) \
                if track.pan_envelope else np.full(len(t), track.pan)
            gains = np.stack([level * np.minimum(1, 1 - pan), level * np.minimum(1, 1 + pan)], axis=1)
            out[pos:pos + len(stereo)] += (stereo * gains).astype(np.float32)
    return out
