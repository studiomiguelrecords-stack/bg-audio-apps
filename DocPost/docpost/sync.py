"""Proves sync by finding every clip's sound in the reference video."""
from __future__ import annotations

import json
from dataclasses import dataclass, field
from fractions import Fraction

import numpy as np

from .media import find_tool, run_tool
from .model import Timeline
from .render import read_clip

SR = 8000
LIMIT = 0.005           # seconds
SEARCH = 1.0            # seconds either side of where a clip should be
SURE = 9.0              # peak height, in standard deviations of the correlation


@dataclass
class VideoInfo:
    path: str
    fps: Fraction
    duration: float
    has_audio: bool
    width: int = 0
    height: int = 0
    picture: float = 0.0    # seconds of the picture alone
    codec: str = ""
    streams: int = 0        # of sound
    variable: bool = False  # phones and screen recorders change the rate while they record
    interlaced: bool = False
    hdr: bool = False


@dataclass
class SyncResult:
    status: str = "none"                # ok, shifted, failed, none
    offset: float = 0.0                 # how much later the sound is in the video than in the sequence
    checked: int = 0
    unsure: int = 0
    off: list = field(default_factory=list)      # (track, clip, seconds)
    regions: dict = field(default_factory=dict)  # start, middle, end -> (clips, largest error)
    drift: float = 0.0                  # seconds over the whole programme


RATES = [Fraction(n) for n in (12, 15, 24, 25, 30, 48, 50, 60, 100, 120, 240)] + [Fraction(n * 1000, 1001) for n in (24, 30, 48, 60, 120, 240)]


def frame_rate(stream) -> tuple:
    """(frames per second, whether it varies). The average is what plays; "r" is only the finest step of the clock."""
    def read(key):
        a, _, b = (stream.get(key) or "0/0").partition("/")
        return Fraction(int(a), int(b or 1)) if int(b or 1) else Fraction(0)
    average, step = read("avg_frame_rate"), read("r_frame_rate")
    rate = average or step
    if not rate:
        return Fraction(0), False
    near = min(RATES, key=lambda r: abs(r - rate))
    fields = step and abs(step / rate - 2) < 0.01               # interlaced files may count fields
    if step in RATES and abs(step / rate - 1) < 0.004 and (near == step or float(stream.get("duration") or 0) < 60):
        return step, False                                      # a short file's average is not exact
    if abs(near / rate - 1) < 0.0003 and (fields or not step or abs(step / rate - 1) < 0.004):
        return near, False
    if step and abs(step / rate - 1) < 0.0003:
        return step, False                                      # an unusual rate, but a steady one
    return (near if abs(near / rate - 1) < 0.03 else rate.limit_denominator(1001)), True


def probe(path: str) -> VideoInfo:
    data = json.loads(run_tool([find_tool("ffprobe"), "-v", "error", "-show_streams", "-show_format", "-of", "json", path]))
    video = next((s for s in data["streams"] if s["codec_type"] == "video"
                  and not s.get("disposition", {}).get("attached_pic")), None)
    rate, variable = frame_rate(video) if video else (Fraction(0), False)
    length = float(data["format"].get("duration", 0))
    return VideoInfo(path, rate, length, any(s["codec_type"] == "audio" for s in data["streams"]),
                     int(video.get("width", 0)) if video else 0, int(video.get("height", 0)) if video else 0,
                     float(video.get("duration", 0) or length) if video else 0.0, video.get("codec_name", "") if video else "",
                     sum(s["codec_type"] == "audio" for s in data["streams"]), variable,
                     bool(video) and video.get("field_order", "progressive") not in ("progressive", "unknown"),
                     bool(video) and video.get("color_transfer") in ("smpte2084", "arib-std-b67"))


def reference_audio(path: str) -> np.ndarray:
    # first_pts=0 keeps the distance between the start of the picture and a later start of the sound
    raw = run_tool([find_tool("ffmpeg"), "-v", "error", "-i", path, "-map", "0:a:0", "-ac", "1",
                    "-af", f"aresample={SR}:async=1:first_pts=0", "-f", "f32le", "-"], binary=True)
    return np.frombuffer(raw, dtype=np.float32)


def check(timeline: Timeline, video: str, progress=lambda f, m: None) -> SyncResult:
    result = SyncResult()
    ref = reference_audio(video)
    if not len(ref) or np.max(np.abs(ref)) < 1e-4:
        return result
    pieces, mix = [], np.zeros(int(float(timeline.length) * SR) + SR, dtype=np.float32)
    clips = [(t, c) for t, c in timeline.clips()
             if not c.mute and not t.mute and c.sources and timeline.media[c.sources[0].media].path]
    for i, (track, clip) in enumerate(clips):
        progress(0.7 * i / max(1, len(clips)), "Reading clips")
        data = _mono(timeline, clip)
        at = round(float(clip.start) * SR)
        n = min(len(data), len(mix) - at)
        mix[at:at + n] += data[:n]
        begin = _loudest(data, 10 * SR)
        piece = data[begin:begin + 10 * SR]
        if len(piece) >= SR // 2 and np.sqrt(np.mean(piece ** 2)) > 1e-4:
            pieces.append((track, clip, at + begin, piece))
    coarse = _coarse(mix, ref)
    found = []
    for i, (track, clip, at, piece) in enumerate(pieces):
        progress(0.7 + 0.3 * i / len(pieces), "Comparing with the video")
        lag, height = _find(piece, ref, at + round(coarse * SR))
        if height >= SURE:
            found.append((track, clip, coarse + lag))
        else:
            result.unsure += 1
    result.checked = len(found)
    if not found:
        return result
    result.offset = float(np.median([o for _, _, o in found]))
    if abs(result.offset) <= LIMIT:
        result.offset = 0.0
    result.off = [(t, c, o - result.offset) for t, c, o in found if abs(o - result.offset) > LIMIT]
    total = float(timeline.length) or 1
    for name, low, high in (("start", 0, 1 / 3), ("middle", 1 / 3, 2 / 3), ("end", 2 / 3, 1.01)):
        here = [abs(o - result.offset) for _, c, o in found if low <= float(c.start) / total < high]
        result.regions[name] = (len(here), max(here, default=0.0))
    if len(found) >= 4:
        x = np.array([float(c.start) for _, c, _ in found])
        y = np.array([o for _, _, o in found])
        slopes = [(y[b] - y[a]) / (x[b] - x[a]) for a in range(len(x)) for b in range(a + 1, len(x))
                  if x[b] - x[a] > total / 10] if len(x) <= 400 else [np.polyfit(x, y, 1)[0]]
        result.drift = float(np.median(slopes)) * total if slopes else 0.0
    result.status = "failed" if result.off else "shifted" if result.offset else "ok"
    return result


def _mono(timeline, clip, part=20):
    """A clip at 8 kHz, long ones in parts: an hour at full quality would fill the memory."""
    if clip.rate != 1 or clip.length < 3 * part:
        return read_clip(timeline, clip, SR).mean(axis=1)
    return np.concatenate([read_clip(timeline, clip, SR, float(a), float(part)).mean(axis=1) for a in range(0, int(np.ceil(clip.length)), part)])


def _loudest(data, n):
    if len(data) <= n:
        return 0
    energy = np.concatenate([[0], np.cumsum(data.astype(np.float64) ** 2)])
    starts = np.arange(0, len(data) - n, SR // 4)
    return int(starts[np.argmax(energy[starts + n] - energy[starts])])


def _coarse(mix, ref):
    """Offset of the whole programme from loudness curves, for a video with a leader or countdown."""
    hop = SR // 50

    def curve(x):
        x = x[:len(x) // hop * hop].reshape(-1, hop)
        level = np.log10(np.sqrt((x ** 2).mean(axis=1)) + 1e-4)
        return np.diff(level, prepend=level[0])

    a, b = curve(mix), curve(ref)
    n = 1 << int(np.ceil(np.log2(len(a) + len(b))))
    corr = np.fft.irfft(np.fft.rfft(b, n) * np.conj(np.fft.rfft(a, n)), n)
    reach = min(n // 2 - 1, 120 * 50)
    lags = np.arange(-reach, reach + 1)
    values = corr[lags]
    best = int(np.argmax(values))
    # Without a clear winner assume the video starts with the sequence.
    return lags[best] / 50 if values[best] > 8 * values.std() else 0.0


def _find(piece, ref, at):
    """(lag in seconds, peak height) of a clip around the place where it should be."""
    reach = int(SEARCH * SR)
    window = np.zeros(len(piece) + 2 * reach, dtype=np.float32)
    low, high = at - reach, at + len(piece) + reach
    if high <= 0 or low >= len(ref):
        return 0.0, 0.0
    window[max(0, -low):max(0, -low) + min(high, len(ref)) - max(0, low)] = ref[max(0, low):min(high, len(ref))]
    n = 1 << int(np.ceil(np.log2(len(window) + len(piece))))
    a, b = np.fft.rfft(piece, n), np.fft.rfft(window, n)
    # Flattening the clip's own spectrum keeps voices and music from matching themselves a few ms away.
    power = np.abs(a) ** 2
    smooth = np.convolve(power, np.ones(33) / 33, "same")
    corr = np.fft.irfft(b * np.conj(a) / (smooth + smooth.mean() * 1e-2 + 1e-20), n)[:2 * reach + 1]
    best = int(np.argmax(corr))
    height = corr[best] / (np.std(corr) + 1e-20)
    around = corr.copy()
    around[max(0, best - SR // 50):best + SR // 50] = -np.inf
    if height and np.max(around) > 0.8 * corr[best]:
        return 0.0, 0.0                 # two equally good places: a steady tone or a loop
    fine = 0.0
    if 0 < best < 2 * reach:
        l, c, r = corr[best - 1:best + 2]
        fine = 0.5 * (l - r) / (l - 2 * c + r) if l - 2 * c + r else 0.0
    return (best + fine - reach) / SR, float(height)
