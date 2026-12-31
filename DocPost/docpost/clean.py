"""Cleans speech without moving it: every filter here is centred, so a cleaned file lines up with its source to the sample.

Everything is gentle on purpose. Noise is lowered, not removed, and no gate ever closes, so no word can be cut.
"""
from __future__ import annotations

from dataclasses import dataclass, field

import numpy as np
from scipy.ndimage import maximum_filter1d, uniform_filter1d
from scipy.signal import bilinear, butter, resample_poly, sosfilt, sosfiltfilt, tf2sos

VAD_SR, VAD_STEP = 16000, 512           # one decision per 32 ms


@dataclass
class Treatment:
    """How far each kind of speech is treated."""
    noise_db: float = 6.0               # most that noise is lowered
    low_cut: float = 70.0               # Hz
    sibilance_db: float = 5.0           # most that a sharp "s" is lowered
    match_db: float = 4.0               # most that the tone is moved towards the other recordings


TREATMENTS = {"VO": Treatment(), "DX": Treatment(), "AR": Treatment(3.0, 45.0, 0.0, 0.0)}


@dataclass
class Findings:
    """What was found in a recording and what was done about it."""
    noise_before: float = -120.0        # dBFS in the pauses
    noise_after: float = -120.0
    hum: float = 0.0                    # Hz of the mains, 0 if there is none
    clicks: int = 0
    kept_original: bool = False
    reduced: float = 0.0                # dB that the noise was allowed to go down
    clipped: int = 0                    # places where the recording itself is cut off flat
    tone: np.ndarray | None = field(default=None, repr=False)   # dB per TONE_BANDS


# ---------------------------------------------------------------- listening

def speech_curve(x: np.ndarray, sr: int, detector) -> np.ndarray:
    """Probability of speech for each 32 ms of mono sound."""
    if sr != VAD_SR:
        g = np.gcd(sr, VAD_SR)
        x = resample_poly(x, VAD_SR // g, sr // g)
    peak = np.max(np.abs(x)) if len(x) else 0
    if peak < 1e-5:
        return np.zeros(len(x) // VAD_STEP)
    return detector(np.asarray(x / peak * 0.7, dtype=np.float32))


def segments(mask: np.ndarray, step: float, join=0.0, least=0.0) -> list[tuple[float, float]]:
    """Runs of True as (start, end) in seconds. Runs closer than `join` become one; shorter than `least` are left out."""
    edges = np.flatnonzero(np.diff(np.concatenate([[False], mask, [False]]).astype(np.int8)))
    out = []
    for a, b in zip(edges[::2] * step, edges[1::2] * step):
        if out and a - out[-1][1] < join:
            out[-1] = (out[-1][0], b)
        else:
            out.append((a, b))
    return [s for s in out if s[1] - s[0] >= least]


def spread(mask: np.ndarray, frames: int) -> np.ndarray:
    """Makes every True run longer by `frames` on both sides."""
    return maximum_filter1d(mask.astype(np.uint8), 2 * frames + 1, mode="constant").astype(bool) if len(mask) else mask


def k_filter(sr: int) -> np.ndarray:
    """The loudness weighting of ITU-R BS.1770 at any sample rate."""
    # Shelf and high-pass, warped back so that they land where the standard puts them.
    def warp(f):
        return sr / np.pi * np.tan(np.pi * f / sr)
    gain = 10 ** (3.999843853973347 / 20)
    f, q = warp(1681.974450955533), 0.7071752369554196
    w = 2 * np.pi * f
    shelf = tf2sos(*bilinear([gain, gain ** 0.4996667741545416 * w / q, w * w], [1, w / q, w * w], sr))
    f, q = warp(38.13547087602444), 0.5003270373238773
    w = 2 * np.pi * f
    b, a = bilinear([1, 0, 0], [1, w / q, w * w], sr)
    return np.concatenate([shelf, tf2sos(b / b[0], a)])


def loudness(x: np.ndarray, sr: int, use: np.ndarray | None = None) -> float:
    """LUFS of (frames, channels), or of the samples marked in `use`. No gate: `use` says what counts."""
    y = sosfilt(k_filter(sr), x, axis=0) ** 2
    power = y.sum(axis=1)
    if use is not None:
        power = power[use[:len(power)]]
    return -0.691 + 10 * np.log10(power.mean() + 1e-12) if len(power) else -120.0


# --------------------------------------------------------------------- hum

def find_hum(quiet: np.ndarray, sr: int) -> float:
    """50 or 60 when the pauses hold a hum: at least three partials of the mains stand far out of the noise."""
    n = min(len(quiet), 8 * sr)
    if n < sr:
        return 0.0
    size = 1 << int(np.log2(2 * sr))                    # half a hertz fine
    x = quiet[:len(quiet) - len(quiet) % size] if len(quiet) >= size else np.pad(quiet, (0, size - len(quiet)))
    spec = (np.abs(np.fft.rfft(x.reshape(-1, size)[:16] * np.hanning(size), axis=1)) ** 2).mean(axis=0) + 1e-20
    best, name = 0, 0.0
    for mains in (50.0, 60.0):
        found = 0
        for k in range(1, 9):
            at = mains * k * size / sr
            near = spec[int(at - 2 * size / sr):int(at + 2 * size / sr) + 1].max()
            around = np.concatenate([spec[int(at - 15 * size / sr) if at > 15 * size / sr else 1:int(at - 5 * size / sr)],
                                     spec[int(at + 5 * size / sr):int(at + 15 * size / sr)]])
            found += near > 40 * np.median(around)      # 16 dB
        if found > best:
            best, name = found, mains
    return name if best >= 3 else 0.0


def remove_hum(x: np.ndarray, sr: int, mains: float) -> np.ndarray:
    """Notches a hertz or two wide at the mains and its partials. A voice glides through them unharmed."""
    from scipy.signal import iirnotch
    for k in range(1, 13):
        f = mains * k
        if f < 0.4 * sr:
            x = sosfiltfilt(tf2sos(*iirnotch(f, max(20.0, f / 2.0), sr)), x, axis=0)
    return x


# ------------------------------------------------------------------ clicks

def repair_clicks(x: np.ndarray, sr: int) -> tuple[np.ndarray, int]:
    """Finds isolated spikes shorter than 1.5 ms and draws the wave through them again. Channels are treated apart.

    The search is above 10 kHz. A "t" or "d" is a spike as well, but its strength lies lower; a click reaches all the way up.
    """
    out, count = x.copy(), 0
    top = butter(4, min(10000, 0.35 * sr), "highpass", fs=sr, output="sos")
    near, far = int(0.0015 * sr), int(0.012 * sr)
    for c in range(x.shape[1]):
        h = np.abs(sosfiltfilt(top, x[:, c]))
        # What it sounds like shortly before and after. A "t" or "k" goes on into noise, a click stands alone.
        around = np.zeros(len(h))
        for width in (far, far // 4):
            power = np.maximum(0, uniform_filter1d(h.astype(np.float64) ** 2, width, mode="nearest"))
            around = np.maximum(around, np.maximum(np.roll(power, near + width // 2), np.roll(power, -(near + width // 2))))
        around = np.sqrt(around) + 1e-5
        # The first pulse of a voice stands alone too, but the next one follows within 20 ms.
        reach = int(0.02 * sr)
        peaks = maximum_filter1d(h, reach, mode="nearest")
        peaks = np.maximum(np.roll(peaks, near + reach // 2), np.roll(peaks, -(near + reach // 2)))
        hits = np.flatnonzero((h > 12 * around) & (h > 3 * peaks) & (h > 0.005))
        hits = hits[(hits > 3 * far) & (hits < len(h) - 3 * far)]
        if not len(hits):
            continue
        groups = np.split(hits, np.flatnonzero(np.diff(hits) > near) + 1)
        for g in groups:
            a, b = g[0] - sr // 6000, g[-1] + sr // 6000 + 1
            if b - a <= near + sr // 3000:
                out[:, c] = _redraw(out[:, c], a, b)
                count += 1
    return out, count


def _redraw(x, a, b, order=32, context=1024):
    """Replaces x[a:b] so that it fits a linear prediction of its surroundings best (Janssen's method)."""
    lo, hi = max(0, a - context), min(len(x), b + context)
    y = x[lo:hi].astype(np.float64)
    a, b = a - lo, b - lo
    known = y.copy()
    known[a:b] = np.linspace(y[a - 1], y[b], b - a + 2)[1:-1]
    for _ in range(2):
        r = np.correlate(known, known, "full")[len(known) - 1:len(known) + order]
        r[0] *= 1 + 1e-9
        from scipy.linalg import solve_toeplitz
        try:
            p = np.concatenate([[1.0], -solve_toeplitz(r[:-1], r[1:])])
        except np.linalg.LinAlgError:
            break
        n = b - a
        first, last = max(order, a), min(len(y), b + order)
        m = np.zeros((last - first, n))
        rest = np.zeros(last - first)
        blank = known.copy()
        blank[a:b] = 0
        for i in range(first, last):
            for k in range(order + 1):
                if a <= i - k < b:
                    m[i - first, i - k - a] = p[k]
            rest[i - first] = np.dot(p, blank[i - order:i + 1][::-1])
        known[a:b] = np.linalg.lstsq(m, -rest, rcond=None)[0]
    result = x.copy()
    result[lo + a:lo + b] = known[a:b]
    return result


# ------------------------------------------------- noise, sibilance and tone

SIZE_SECONDS = 0.042
TONE_BANDS = 125.0 * 2.0 ** (np.arange(20) / 3)          # thirds of an octave, 125 Hz to 10 kHz


class Spectral:
    """Short-time spectrum with a perfect way back. Works in blocks, so an hour-long take needs little memory."""

    def __init__(self, sr):
        self.size = 1 << int(round(np.log2(SIZE_SECONDS * sr)))
        self.hop = self.size // 4
        self.window = np.sqrt(np.hanning(self.size + 1)[:-1]).astype(np.float32)
        self.scale = 1 / 2.0
        self.freqs = np.fft.rfftfreq(self.size, 1 / sr)
        self.sr = sr

    def frames(self, n):
        return n // self.hop + 4

    def times(self, n):
        """Middle of each frame in seconds."""
        return (np.arange(self.frames(n)) * self.hop - self.size + self.hop + self.size / 2) / self.sr

    def run(self, x, work=None, block=1500):
        """`work(spectrum, first frame)` gets (frames, bins, channels) and returns gains (frames, bins), or None."""
        n, ch = x.shape
        padded = np.concatenate([np.zeros((self.size - self.hop, ch), np.float32), x.astype(np.float32),
                                 np.zeros((self.size + self.hop, ch), np.float32)])
        out = np.zeros_like(padded)
        total = self.frames(n)
        for first in range(0, total, block):
            count = min(block, total - first)
            at = first * self.hop
            piece = padded[at:at + (count - 1) * self.hop + self.size]
            if len(piece) < (count - 1) * self.hop + self.size:
                piece = np.pad(piece, ((0, (count - 1) * self.hop + self.size - len(piece)), (0, 0)))
            cut = np.lib.stride_tricks.sliding_window_view(piece, self.size, axis=0)[::self.hop]    # frames, ch, size
            spec = np.fft.rfft(cut * self.window, axis=2).astype(np.complex64)
            gains = work(spec, first)
            if gains is None:
                continue
            back = np.fft.irfft(spec * gains[:, None, :], self.size, axis=2) * self.window * self.scale
            for k in range(4):                          # frames that do not touch each other are added at once
                part = back[k::4]
                start = at + k * self.hop
                flat = part.transpose(0, 2, 1).reshape(-1, ch)
                end = min(len(out), start + len(flat))
                out[start:end] += flat[:end - start]
        return out[self.size - self.hop:self.size - self.hop + n]


def analyse(x, sr, speech):
    """Noise over time and the average tone of the speech.

    `speech` is the detector's curve. Returns (noise per two seconds, tone in dB per TONE_BANDS, speech level per band).
    """
    s = Spectral(sr)
    t = s.times(len(x))
    p = np.interp(t, (np.arange(len(speech)) + 0.5) * VAD_STEP / VAD_SR, speech) if len(speech) else np.zeros(len(t))
    talk = spread(p > 0.35, max(1, int(0.15 * sr / s.hop)))
    inside = (t > s.size / sr) & (t < len(x) / sr - s.size / sr)
    quiet, sure = ~talk & inside, (p > 0.7) & inside
    per = max(1, int(2.0 * sr / s.hop))
    parts = -(-len(t) // per)
    noise = np.zeros((parts, len(s.freqs)))
    weight = np.zeros(parts)
    voice = np.zeros(len(s.freqs))
    everything = []

    def work(spec, first):
        nonlocal voice
        power = (np.abs(spec) ** 2).mean(axis=1)
        idx = np.arange(first, first + len(power))
        q = quiet[idx]
        np.add.at(noise, idx[q] // per, power[q])
        np.add.at(weight, idx[q] // per, 1)
        voice += power[sure[idx]].sum(axis=0)
        everything.append(np.percentile(power, 10, axis=0) if len(power) > 20 else power.min(axis=0))
        return None

    s.run(x, work)
    if weight.sum() < 0.3 * sr / s.hop:
        # Nobody ever stops talking: what is left between the syllables says how loud the noise is.
        profile = np.repeat(np.min(everything, axis=0)[None] * 4, parts, axis=0)
    else:
        profile = np.zeros_like(noise)
        for i in range(parts):                          # noise changes slowly; listen up to 20 s around
            reach = 1
            while weight[max(0, i - reach):i + reach + 1].sum() < 0.5 * sr / s.hop and reach < parts:
                reach += 1
            a, b = max(0, i - reach), i + reach + 1
            profile[i] = noise[a:b].sum(axis=0) / weight[a:b].sum()
    profile = uniform_filter1d(profile, 5, axis=1, mode="nearest")
    voice = voice / max(1, sure.sum())
    clean = np.maximum(voice - profile.mean(axis=0), voice * 0.05)
    tone = np.array([10 * np.log10(clean[(s.freqs >= f / 1.13) & (s.freqs < f * 1.13)].mean() + 1e-20)
                     if ((s.freqs >= f / 1.13) & (s.freqs < f * 1.13)).any() else 10 * np.log10(clean[np.argmin(abs(s.freqs - f))] + 1e-20)
                     for f in TONE_BANDS]) if sure.any() else None
    return profile, per, tone, p


def treat(x, sr, noise, per, speech, treatment: Treatment, match=None):
    """Lowers noise and sharp "s", and moves the tone by `match` (dB per TONE_BANDS)."""
    s = Spectral(sr)
    floor = 10 ** (-treatment.noise_db / 20)
    eq = np.ones(len(s.freqs))
    if match is not None:
        eq = 10 ** (np.interp(np.log2(np.maximum(s.freqs, 1)), np.log2(TONE_BANDS), match) / 20)
    hiss = np.interp(s.freqs, [4000, 5000, 9000, 11000], [0, 1, 1, 0.5])
    s_band, v_band = (s.freqs > 5000) & (s.freqs < 9500), (s.freqs > 300) & (s.freqs < 4000)
    state = {"prior": None, "sib": 0.0}

    # How sharp this voice normally is: only what goes well beyond its own vowels is lowered.
    levels = []
    if treatment.sibilance_db and s_band.any():
        def listen(spec, first):
            power = (np.abs(spec) ** 2).mean(axis=1)
            levels.append(np.stack([power[:, s_band].sum(axis=1), power[:, v_band].sum(axis=1)], axis=1))
        s.run(x, listen)
        levels = 10 * np.log10(np.concatenate(levels) + 1e-20)
        talking = speech > 0.5
        usual = np.percentile(levels[talking, 1], 60) if talking.any() else 0.0

    def work(spec, first):
        power = (np.abs(spec) ** 2).mean(axis=1)
        gains = np.empty_like(power)
        prior = state["prior"]
        for i in range(len(power)):
            n = noise[min(len(noise) - 1, (first + i) // per)] + 1e-20
            after = power[i] / n
            fresh = np.maximum(after - 1, 0)
            snr = fresh if prior is None else 0.94 * prior + 0.06 * fresh
            snr = np.maximum(snr, 0.25 * np.maximum(fresh - 3, 0))          # beginnings of words come through at once
            g = snr / (1 + snr)
            prior = g * g * after
            gains[i] = floor + (1 - floor) * g
        state["prior"] = prior
        if len(levels):
            sharp = levels[first:first + len(power), 0]
            over = np.maximum(0, sharp - (usual - 3.0)) * 0.7
            over = np.minimum(over, treatment.sibilance_db) * (speech[first:first + len(power)] > 0.2)
            over = uniform_filter1d(over, 3, mode="nearest")
            gains *= 10 ** (-over[:, None] * hiss[None] / 20)
        return (gains * eq).astype(np.float32)

    return s.run(x, work)


# An average voice in thirds of an octave (Byrne et al. 1994, both sexes), as density like `tone`.
_VOICE = np.array([57.7, 56.8, 60.2, 60.3, 59.0, 62.1, 62.1, 60.5, 56.8, 53.7, 53.0, 52.0, 48.7, 48.1, 46.8, 45.6, 44.5, 44.3, 43.7, 43.4])
USUAL_VOICE = _VOICE - 10 * np.log10(TONE_BANDS)


def unusual(tone, most=3.0, allowed=5.0):
    """dB per TONE_BANDS that take the worst off a muffled or boomy recording. Voices differ, so most get nothing."""
    off = (tone - tone[3:15].mean()) - (USUAL_VOICE - USUAL_VOICE[3:15].mean())
    off = np.convolve(np.pad(off, 2, mode="edge"), [0.1, 0.2, 0.4, 0.2, 0.1], "valid")
    fix = -np.sign(off) * np.maximum(0, np.abs(off) - allowed)
    fix[TONE_BANDS > 8500] = np.minimum(fix[TONE_BANDS > 8500], 0)       # up there is more hiss than voice
    return np.clip(fix, -most, most)


def count_clipped(x, sr):
    """Places where at least four samples in a row stand flat at the recording's own maximum."""
    count = 0
    for c in range(x.shape[1]):
        v = np.abs(x[:, c])
        top = v.max() if len(v) else 0
        if top < 0.5:
            continue
        for a, b in segments((v > top * 0.998), 1 / sr, 0.01):
            i, j = int(round(a * sr)), int(round(b * sr))
            flat = v[i:j] > top * 0.998
            run = np.diff(np.flatnonzero(np.concatenate([[True], ~flat, [True]]))) - 1
            count += bool(run.max() >= 4)
    return count


def level_db(x):
    return 10 * np.log10(np.mean(np.square(x, dtype=np.float64)) + 1e-12) if len(x) else -120.0


def quiet_samples(speech, sr, n, margin=0.15):
    """Marks samples where nobody talks."""
    talk = spread(speech > 0.35, int(np.ceil(margin * VAD_SR / VAD_STEP)))
    idx = np.minimum((np.arange(n) * (VAD_SR / sr / VAD_STEP)).astype(int), max(0, len(talk) - 1))
    return ~talk[idx] if len(talk) else np.ones(n, bool)


def prepare(x, sr, treatment: Treatment, detector):
    """First half of the work: what does not depend on the other recordings. Returns (sound, speech curve, findings)."""
    found = Findings()
    speech = speech_curve(x.mean(axis=1), sr, detector)
    quiet = quiet_samples(speech, sr, len(x))
    if quiet.any():
        found.noise_before = level_db(x[quiet])
        found.hum = find_hum(x[quiet].mean(axis=1), sr)
    y = sosfiltfilt(butter(2, treatment.low_cut, "highpass", fs=sr, output="sos"), x, axis=0) if len(x) > 1000 else x
    if found.hum:
        y = remove_hum(y, sr, found.hum)
    y, found.clicks = repair_clicks(y, sr)
    return y.astype(np.float32), speech, found


def is_safe(before, after, speech, sr, most=4.5) -> bool:
    """No word may get lost: in every fifth of a second of speech the voice band keeps its level."""
    band = butter(2, [300, min(3400, 0.45 * sr)], "bandpass", fs=sr, output="sos")
    n = int(0.2 * sr)
    count = len(before) // n
    if not count:
        return True
    a, b = (np.square(sosfiltfilt(band, v.mean(axis=1))[:count * n]).reshape(count, n).mean(axis=1) for v in (before, after))
    p = np.interp((np.arange(count) + 0.5) * 0.2, (np.arange(len(speech)) + 0.5) * VAD_STEP / VAD_SR, speech) if len(speech) else np.zeros(count)
    talk = (p > 0.8) & (a > 0.02 * a.max())
    return bool(np.all(10 * np.log10((b[talk] + 1e-12) / (a[talk] + 1e-12)) > -most))
