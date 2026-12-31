"""Stage 3: the mix. Music and effects make room for speech, then the film is brought to its loudness and exported.

    DX (+ archive), MX, FX  ->  DME  -> dip under the narrator ->  + VO  ->  master line  ->  full mix

Every decision is a gain line, and REAPER gets the same lines, so the session plays what the files hold.
The dip under the narrator sits after the DME: the international version has no holes in the shape of our narration.
"""
from __future__ import annotations

import os
import struct
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
from fractions import Fraction

import numpy as np
import soundfile as sf
from scipy.ndimage import minimum_filter1d, uniform_filter1d
from scipy.signal import resample_poly, sosfilt

from . import clean, styles
from .dialogue import TARGET
from .render import read_clip

SR = 48000
HOP = SR // 10                      # loudness is followed in tenths of a second
MS = SR // 1000
WINDOW = 30 * SR                    # the film is worked through in half minutes
BUSES = {"VO": ("VO",), "DX": ("DX", "AR"), "MX": ("MX",), "FX": ("FX", "?")}

DEEPEST = {"MX": 24.0, "FX": 18.0, "DME": 24.0}         # dB, most that a line goes down
ALONE = -20.0                       # LUFS short-term that music and effects stay under when nobody talks
KEEP_BALANCE = (-10.0, 6.0)         # dB, how far music and effects follow the speech's change of level
JOIN = 2.5                          # s: shorter pauses do not bring the music back up
LEAD, TAIL = 0.9, 1.2               # s before and after a line
RAMP = 1.2

TV_TARGET, TV_PEAK = -23.0, -1.0
WEB_TARGETS, WEB_PEAK, WEB_LIMIT = (-14.0, -16.0), -2.0, 4.0    # the second target when the first needs more limiting
RF64_FROM = 0xFFFFFFFF            # bytes that a plain WAV can count
SPARE = 0.2                         # dB between the limiter and the true peak that is allowed


@dataclass
class Master:
    target: float
    ceiling: float
    gain: float = 1.0
    limiting: float = 0.0           # dB that is exceeded for a thousandth of the time
    deepest: float = 0.0
    times: np.ndarray | None = field(default=None, repr=False)      # seconds from the start of the export
    values: np.ndarray | None = field(default=None, repr=False)     # everything on top of `gain`


@dataclass
class Mix:
    first: int                      # sample of the sequence where the export begins; negative with a leader
    frames: int
    gains: dict = field(default_factory=dict)       # bus -> level that keeps the editor's balance
    lines: dict = field(default_factory=dict)       # MX, FX, DME -> [(seconds in the sequence, gain)]
    lowered: dict = field(default_factory=dict)     # MX, FX, DME -> median dip in dB while somebody talks
    tv: Master | None = None
    web: Master | None = None
    speech: float = -120.0          # LUFS of the speech in the TV mix
    hard: list = field(default_factory=list)        # (start, end, LU of speech above the rest) of lines that may drown
    range: float = 0.0


# ---------------------------------------------------------------- reading the buses

class _Stream:
    """A clip in pieces whose borders fall on whole samples before and after conversion, so that no seam is heard."""
    PIECE = 20

    def __init__(self, timeline, clip):
        self.timeline, self.clip = timeline, clip
        self.at, self.frames = round(float(clip.start) * SR), max(0, round(float(clip.length) * SR))
        rate = timeline.media[clip.sources[0].media].sample_rate or SR
        exact = clip.rate == 1 and Fraction(SR, rate).denominator <= 2000
        self.piece = self.PIECE * SR if exact else max(1, self.frames)
        self.number, self.data = -1, None

    def read(self, a, b):
        """Samples a..b of the clip."""
        out = []
        while a < b:
            k = a // self.piece
            if k != self.number:
                whole = self.piece >= self.frames
                self.data = read_clip(self.timeline, self.clip, SR, *(() if whole else (float(k * self.PIECE), float(self.PIECE))))
                self.number = k
            n = min(b, (k + 1) * self.piece) - a
            part = self.data[a - k * self.piece:a - k * self.piece + n]
            out.append(part if len(part) == n else np.pad(part, ((0, n - len(part)), (0, 0))))
            a += n
        return np.concatenate(out)


class Bus:
    """One of the four sums, read from beginning to end."""

    def __init__(self, timeline, roles):
        self.lanes = [(t, sorted((_Stream(timeline, c) for c in t.clips if c.role in roles and c.sources and not c.mute
                                  and timeline.media[c.sources[0].media].path), key=lambda s: s.at))
                      for t in timeline.tracks if not t.mute]
        self.lanes = [x for x in self.lanes if x[1]]

    def read(self, first, frames):
        out = np.zeros((frames, 2), np.float32)
        for track, clips in self.lanes:
            for s in clips:
                a, b = max(first, s.at), min(first + frames, s.at + s.frames)
                if a >= b:
                    if s.data is not None and s.at + s.frames <= first:
                        s.data, s.number = None, -1             # played: give the memory back
                    continue
                data = s.read(a - s.at, b - s.at)
                t = np.arange(a, b) / SR
                level = track.gain * (_at(track.envelope, t) if track.envelope else 1.0)
                pan = _at(track.pan_envelope, t) if track.pan_envelope else track.pan
                left, right = level * np.minimum(1, 1 - np.asarray(pan)), level * np.minimum(1, 1 + np.asarray(pan))
                out[a - first:b - first, 0] += (data[:, 0] * left).astype(np.float32)
                out[a - first:b - first, 1] += (data[:, 1 if data.shape[1] > 1 else 0] * right).astype(np.float32)
        return out


def _at(points, t):
    return np.interp(t, [float(a) for a, _ in points], [v for _, v in points])


def _windows(mix):
    for at in range(0, mix.frames, WINDOW):
        yield at, min(WINDOW, mix.frames - at)


class _Meter:
    """K-weighted power for each tenth of a second, or each `hop` samples, over blocks that follow each other."""

    def __init__(self, hop=HOP):
        self.hop = hop
        self.sos = clean.k_filter(SR)
        self.state, self.out = np.zeros((len(self.sos), 2, 2)), []

    def add(self, x):
        y, self.state = sosfilt(self.sos, x, axis=0, zi=self.state)
        power = (y ** 2).sum(axis=1)
        power = np.pad(power, (0, -len(power) % self.hop))
        self.out.append(power.reshape(-1, self.hop).mean(axis=1))

    def result(self):
        return np.concatenate(self.out) if self.out else np.zeros(0)


# ------------------------------------------------------------------------ loudness

def lufs(power):
    return -0.691 + 10 * np.log10(np.asarray(power) + 1e-12)


def integrated(power):
    """BS.1770 with both gates, from tenths of a second."""
    if len(power) < 4:
        return -120.0
    block = np.convolve(power, np.ones(4) / 4, "valid")
    loud = block[lufs(block) > -70]
    if not len(loud):
        return -120.0
    loud = loud[loud > loud.mean() / 10]
    return float(lufs(loud.mean()))


def short_term(power, frames=30):
    return lufs(uniform_filter1d(power, frames, mode="constant")) if len(power) else np.zeros(0)


def loudness_range(power):
    """LRA by EBU Tech 3342."""
    if len(power) < 30:
        return 0.0
    block = np.convolve(power, np.ones(30) / 30, "valid")
    loud = block[lufs(block) > -70]
    if not len(loud):
        return 0.0
    loud = lufs(loud[loud > loud.mean() / 100])
    return float(np.percentile(loud, 95) - np.percentile(loud, 10))


def true_peaks(x):
    """Highest of four times as many samples, for each millisecond. `x` has 32 extra samples on both sides."""
    y = np.abs(resample_poly(x, 4, 1, axis=0)).max(axis=1)[128:-128]
    y = np.pad(y, (0, -len(y) % (4 * MS)))
    return y.reshape(-1, 4 * MS).max(axis=1)


# ----------------------------------------------------------------------- the lines

def _blocks(talk, count, first, join=JOIN):
    """Marks the tenths of a second that belong to somebody's lines. `talk` is in seconds of the sequence."""
    mask = np.zeros(count, bool)
    joined = []
    for a, b in sorted(talk):
        if joined and a - joined[-1][1] < join:
            joined[-1][1] = max(joined[-1][1], b)
        else:
            joined.append([a, b])
    for a, b in joined:
        mask[max(0, int((a - first / SR) * 10)):max(0, int(np.ceil((b - first / SR) * 10)))] = True
    return mask


def _line(power, mask, below, deepest, alone):
    """Gain in dB for each tenth of a second: far enough down under speech, and never too loud between it."""
    loud = short_term(power, 10)
    need = np.where(mask, np.clip(below - loud, -deepest, 0), 0.0)
    # Hold it: a dip that followed every note would pump.
    need = np.where(mask, minimum_filter1d(need, 101, mode="constant"), 0.0)
    lead, tail = int(LEAD * 10), int(TAIL * 10)
    size = lead + tail + 1
    need = minimum_filter1d(need, size, mode="constant", origin=tail - size // 2)      # from `tail` ago to `lead` ahead
    if alone is not None:
        cap = np.clip(alone - short_term(power, 30), -12, 0)
        need = np.minimum(need, minimum_filter1d(cap, 61, mode="nearest"))
    k = np.hanning(int(RAMP * 10) + 3)[1:-1]
    return np.convolve(np.pad(need, len(k) // 2, mode="edge"), k / k.sum(), "valid")[:len(need)]


def _points(db, first, tolerance=0.4):
    """As few points as describe the line to a fraction of a decibel. The line is straight in gain, as in REAPER."""
    t = (np.arange(len(db)) * HOP + HOP / 2 + first) / SR
    v = 10 ** (db / 20)
    if not len(v) or np.min(db) > -0.1:
        return []
    keep, stack = {0, len(v) - 1}, [(0, len(v) - 1)]
    while stack:
        a, b = stack.pop()
        if b - a < 2:
            continue
        straight = v[a] + (v[b] - v[a]) * (np.arange(a + 1, b) - a) / (b - a)
        off = np.abs(20 * np.log10(straight / v[a + 1:b]))
        i = int(np.argmax(off))
        if off[i] > tolerance:
            keep.add(a + 1 + i)
            stack += [(a, a + 1 + i), (a + 1 + i, b)]
    keep = sorted(keep)
    line = [(float(t[i]), float(v[i])) for i in keep]
    if line[0][0] <= 0:
        # REAPER has no time before zero.
        line = [(0.0, float(np.interp(0.0, [a for a, _ in line], [b for _, b in line])))] + [p for p in line if p[0] > 0]
    return line


def _on_grid(line, count, first):
    return _at(line, (np.arange(count) * HOP + HOP / 2 + first) / SR) if line else np.ones(count)


def _finish(power, peaks, target, ceiling, rider=None):
    """The one gain that brings the film to its loudness, and the line that keeps every peak under the ceiling."""
    m = Master(target, ceiling)
    fine = np.pad(power, (0, -len(power) % 100)).reshape(-1, 100)       # thousandths: a limiter works on the loudest of them
    limit = 10 ** ((ceiling - SPARE) / 20)
    count = len(peaks)
    slow = np.ones(count) if rider is None else 10 ** (np.interp(np.arange(count), np.arange(len(rider)) * 100 + 50, rider) / 20)
    db, line = target - integrated(fine.mean(axis=1)), None
    k = np.hanning(63)[1:-1]
    k /= k.sum()
    for _ in range(12):
        gain = 10 ** (db / 20)
        need = np.minimum(1, limit / np.maximum(peaks * slow * gain, 1e-9))
        # Looks 30 ms ahead and back, so it bends smoothly and still gets there in time.
        held = minimum_filter1d(need, 2 * 31 + 1, mode="nearest")
        line = np.minimum(1, np.convolve(np.pad(held, 30, mode="edge"), k, "valid"))
        full = np.pad(line * slow, (0, fine.size - count), mode="edge").reshape(-1, 100)
        now = integrated((fine * full ** 2).mean(axis=1) * gain ** 2)
        if abs(target - now) < 0.01:
            break
        db += target - now
    m.gain = 10 ** (db / 20)
    m.limiting = float(-20 * np.log10(np.percentile(line, 0.1)))
    m.deepest = float(-20 * np.log10(line.min()))
    whole = line * slow
    grid = np.unique(np.concatenate([np.arange(0, count, 5), [max(0, count - 1)]]))
    v = whole[grid]
    # Leave out what lies on a straight line between its neighbours.
    keep = np.ones(len(grid), bool)
    if len(grid) > 2:
        same = (np.abs(v[1:-1] - v[:-2]) < 1e-6) & (np.abs(v[1:-1] - v[2:]) < 1e-6)
        keep[1:-1] = ~same
    m.times, m.values = grid[keep] / 1000, v[keep]
    return m


def _rider(power):
    """YouTube is heard on phones and in trams: quiet scenes come a little closer to loud ones, slowly."""
    middle = integrated(power)
    loud = short_term(power, 40)
    move = np.clip((middle - loud) * 0.3, -3, 3) * np.clip((loud - (middle - 22)) / 6, 0, 1)
    return uniform_filter1d(uniform_filter1d(move, 25, mode="nearest"), 25, mode="nearest")


# ------------------------------------------------------------------------ planning

def plan(timeline, speech, first, frames, progress=lambda f, m: None, target=TV_TARGET, peak=TV_PEAK) -> Mix:
    """Listens to the whole film twice and decides every level. Nothing is written."""
    mix = Mix(first, frames)
    buses = {name: Bus(timeline, roles) for name, roles in BUSES.items()}
    count = -(-frames // HOP)
    meters = {name: _Meter() for name in BUSES}
    with ThreadPoolExecutor(4) as pool:
        for at, n in _windows(mix):
            progress(0.45 * at / frames, "Listening to the whole film")
            list(pool.map(lambda name: meters[name].add(buses[name].read(first + at, n)), BUSES))
    power = {name: m.result()[:count] for name, m in meters.items()}

    # The editor balanced music against the raw speech. When the speech moves, they move along.
    change = [b - a for role in ("VO", "DX") for a, b in zip(speech.before.get(role, []), speech.after.get(role, []))] if speech else []
    follow = 10 ** (float(np.clip(np.median(change), *KEEP_BALANCE)) / 20) if change else 1.0
    mix.gains = {"VO": 1.0, "DX": 1.0}
    for name in ("MX", "FX"):
        # Up only as far as there is room: what is loud already stays.
        room = 10 ** (max(0.0, ALONE - integrated(power[name])) / 20)
        mix.gains[name] = min(follow, room) if follow > 1 else follow
    power = {name: p * mix.gains[name] ** 2 for name, p in power.items()}

    talk = speech.talk if speech else []
    under = (speech.style if speech else styles.DOCUMENTARY).under
    sync = _blocks([(a, b) for a, b, role in talk if role != "VO"], count, first)
    narrator = _blocks([(a, b) for a, b, role in talk if role == "VO"], count, first)
    for name in ("MX", "FX"):
        line = _line(power[name], sync, TARGET - under[name], DEEPEST[name], ALONE)
        mix.lines[name] = _points(line, first)
        power[name] = power[name] * _on_grid(mix.lines[name], count, first) ** 2
        heard = sync & (lufs(power[name]) > -60)
        mix.lowered[name] = float(-np.median(line[heard])) if heard.any() else 0.0
    dme = power["DX"] + power["MX"] + power["FX"]
    line = _line(dme, narrator, TARGET - under["DME"], DEEPEST["DME"], None)
    mix.lines["DME"] = _points(line, first)
    dip = _on_grid(mix.lines["DME"], count, first) ** 2
    heard = narrator & (lufs(dme) > -60)
    mix.lowered["DME"] = float(-np.median(line[heard])) if heard.any() else 0.0
    mix.hard = _hard_lines(talk, power, dip, first)

    meter, peaks = _Meter(MS), []
    before = np.zeros((32, 2), np.float32)
    ahead = None
    with ThreadPoolExecutor(4) as pool, ThreadPoolExecutor(3) as aside:
        for at, n in _windows(mix):
            progress(0.45 + 0.5 * at / frames, "Balancing speech, music and effects")
            full = ahead if ahead is not None else _full(mix, buses, at, n, pool)
            nxt = (at + n, min(WINDOW, frames - at - n))
            ahead = _full(mix, buses, *nxt, pool) if nxt[1] > 0 else None
            after = ahead[:32] if ahead is not None else np.zeros((32, 2), np.float32)
            after = np.pad(after, ((0, 32 - len(after)), (0, 0)))
            meter.add(full)
            peaks.append(aside.submit(true_peaks, np.concatenate([before, full, after])))
            if len(peaks) > 3:
                peaks[-4].result()                      # a few at a time, or they pile up in memory
            before = np.concatenate([before, full])[-32:]
    total, peaks = meter.result(), np.concatenate([p.result() for p in peaks])
    tenths = np.pad(total, (0, -len(total) % 100)).reshape(-1, 100).mean(axis=1)
    if integrated(tenths) <= -70:
        return mix                                      # nothing to hear, nothing to deliver
    progress(0.96, "Setting the loudness")
    mix.tv = _finish(total, peaks, target, peak)
    rider = _rider(tenths)
    for loud in WEB_TARGETS:
        mix.web = _finish(total, peaks, loud, WEB_PEAK, rider)
        if mix.web.limiting <= WEB_LIMIT:
            break
    mix._total, mix._peaks, mix._ride = total, peaks, rider
    talking = np.zeros(count, bool)
    for a, b, _ in talk:
        talking[max(0, int((a - first / SR) * 10)):max(0, int((b - first / SR) * 10))] = True
    voice = power["VO"] + power["DX"] * dip
    if talking.any():
        mix.speech = float(lufs(voice[talking].mean()) + 20 * np.log10(mix.tv.gain))
    mix.range = loudness_range(tenths)
    return mix


def lower_web_peak(mix, by):
    """The AAC coder made peaks higher than allowed: the same again with a lower ceiling."""
    mix.web = _finish(mix._total, mix._peaks, mix.web.target, mix.web.ceiling - by, mix._ride)


def _hard_lines(talk, power, dip, first):
    """Lines that stand less than 7 LU above everything else."""
    out = []
    for a, b, role in talk:
        i, j = max(0, int((a - first / SR) * 10)), int(np.ceil((b - first / SR) * 10))
        if j - i < 5 or i >= len(dip):
            continue
        rest = (power["MX"] + power["FX"])[i:j]
        if role == "VO":
            voice, rest = power["VO"][i:j], ((power["MX"] + power["FX"] + power["DX"]) * dip)[i:j]
        else:
            voice = power["DX"][i:j]
        above = float(lufs(voice.mean()) - lufs(rest.mean()))
        if above < 7:
            out.append((a, b, above))
    return out


def _parts(mix, buses, at, n, pool):
    """The buses with their own lines, and the dip that belongs to the narrator."""
    t = (np.arange(at, at + n) + mix.first) / SR

    def one(name):
        x = buses[name].read(mix.first + at, n)
        level = mix.gains[name] * (_at(mix.lines[name], t) if mix.lines.get(name) else 1.0)
        return (x * np.asarray(level).reshape(-1, 1)).astype(np.float32)
    parts = dict(zip(BUSES, pool.map(one, BUSES)))
    dip = _at(mix.lines["DME"], t)[:, None].astype(np.float32) if mix.lines["DME"] else np.float32(1)
    return parts, dip


def _full(mix, buses, at, n, pool):
    parts, dip = _parts(mix, buses, at, n, pool)
    return parts["VO"] + (parts["DX"] + parts["MX"] + parts["FX"]) * dip


# ---------------------------------------------------------------------- the export

class WavOut:
    """24-bit WAV with the start timecode inside. Turns into RF64 when it grows past 4 GB."""

    def __init__(self, path, channels=2, start=0, title=""):
        self.path, self.channels, self.bytes = path, channels, 0
        self.f = open(path + ".part", "wb")
        bext = struct.pack("<256s32s32s10s8sQH", title.encode("ascii", "replace")[:256], b"Doc Post", b"", b"", b"", max(0, start), 1)
        bext = bext.ljust(602, b"\0")
        fmt = struct.pack("<HHIIHH", 1, channels, SR, SR * channels * 3, channels * 3, 24)
        self.f.write(b"RIFF\0\0\0\0WAVE" + b"JUNK" + struct.pack("<I", 28) + bytes(28) + b"bext" + struct.pack("<I", 602) + bext +
                     b"fmt " + struct.pack("<I", 16) + fmt + b"data\0\0\0\0")
        self.data = self.f.tell()

    def write(self, x):
        y = np.clip(np.round(x.astype(np.float64) * 8388608), -8388608, 8388607).astype("<i4")
        raw = y.reshape(-1, 1).view(np.uint8).reshape(-1, 4)[:, :3].tobytes()
        self.f.write(raw)
        self.bytes += len(raw)

    def close(self):
        if self.bytes % 2:
            self.f.write(b"\0")
        size = self.f.tell() - 8
        if size < RF64_FROM:
            self.f.seek(4)
            self.f.write(struct.pack("<I", size))
            self.f.seek(self.data - 4)
            self.f.write(struct.pack("<I", self.bytes))
        else:
            self.f.seek(0)
            self.f.write(b"RF64\xff\xff\xff\xffWAVEds64" + struct.pack("<IQQQI", 28, size, self.bytes, self.bytes // (3 * self.channels), 0))
            self.f.seek(self.data - 4)
            self.f.write(b"\xff\xff\xff\xff")
        self.f.close()
        os.replace(self.path + ".part", self.path)

    def abandon(self):
        self.f.close()
        if os.path.exists(self.path + ".part"):
            os.remove(self.path + ".part")


def _master(m, at, n):
    return (m.gain * np.interp(np.arange(at, at + n) / SR, m.times, m.values)).astype(np.float32)[:, None]


def export(timeline, mix, paths, start=0, title="", progress=lambda f, m: None):
    """Writes what `paths` asks for: TV, WEB, DME and the stems DX, MX, FX, VO. All but WEB add up to TV."""
    buses = {name: Bus(timeline, roles) for name, roles in BUSES.items()}
    outs = {k: WavOut(p, start=start, title=f"{title} {k}") for k, p in paths.items()}
    try:
        with ThreadPoolExecutor(4) as pool, ThreadPoolExecutor(4) as writers:
            for at, n in _windows(mix):
                progress(at / mix.frames, "Writing the files")
                parts, dip = _parts(mix, buses, at, n, pool)
                dme = parts["DX"] + parts["MX"] + parts["FX"]
                full = parts["VO"] + dme * dip
                tv = _master(mix.tv, at, n)
                jobs = {"TV": lambda: full * tv, "DME": lambda: dme * tv, **{k: (lambda k=k: parts[k] * tv) for k in BUSES}}
                if "WEB" in outs:
                    web = _master(mix.web, at, n)
                    jobs["WEB"] = lambda: full * web
                list(writers.map(lambda k: outs[k].write(jobs[k]()), outs))
        for out in outs.values():
            out.close()
    except BaseException:
        for out in outs.values():
            out.abandon()
        raise


# ----------------------------------------------------------------- what the session needs

def session_lines(mix):
    """(gains per role, lines per role or "DME" or "MASTER") for the REAPER project."""
    gains, lines = {}, {}
    for bus, roles in BUSES.items():
        for role in roles:
            gains[role] = mix.gains.get(bus, 1.0)
            lines[role] = mix.lines.get(bus, [])
    lines["DME"] = mix.lines.get("DME", [])
    if mix.tv:
        shift = mix.first / SR
        line = [(float(t) + shift, float(v)) for t, v in zip(mix.tv.times, mix.tv.values)]
        if min(v for _, v in line) > 0.9999:
            line = []
        elif line[0][0] < 0:
            line = [(0.0, _at(line, 0.0))] + [p for p in line if p[0] > 0]
        lines["MASTER"] = line
        gains["MASTER"] = mix.tv.gain
    return gains, lines


def measure(path):
    """Loudness and true peak of a finished file, read back from the disk."""
    meter, peak = _Meter(), 0.0
    with sf.SoundFile(path) as f:
        before = np.zeros((32, 2), np.float32)
        while len(x := f.read(WINDOW, dtype="float32", always_2d=True)):
            x = np.repeat(x, 2, axis=1) if x.shape[1] == 1 else x[:, :2]
            meter.add(x)
            joined = np.concatenate([before, x])
            peak = max(peak, float(np.abs(resample_poly(joined, 4, 1, axis=0)).max()))
            before = joined[-64:]
    power = meter.result()
    st = short_term(power)
    return dict(loudness=integrated(power), peak=float(20 * np.log10(peak + 1e-9)), range=loudness_range(power),
                short=float(st.max()) if len(st) else -120.0)

