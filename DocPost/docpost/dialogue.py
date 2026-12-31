"""Stage 2: the speech. Cleans it, evens it out and fills the holes between clips.

The editor's timeline is never changed. A second one is made for the role folders, where speech clips point to cleaned
copies of the parts that are used. Places, lengths and speeds stay the same, so sync stays what stage 1 proved.
"""
from __future__ import annotations

import copy
import os
import re
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field, replace
from fractions import Fraction

import numpy as np
import soundfile as sf

from . import automix, clean, intake, styles
from .model import Clip, Media, Source, Timeline, Track
from .render import mixdown, read_clip

SPEECH = ("VO", "DX", "AR")
TARGET = -23.0              # LUFS while somebody talks
MOST_CHANGE = {"VO": 20.0, "DX": 20.0, "AR": 8.0}
PHRASE_CHANGE = {"VO": 3.0, "DX": 4.0, "AR": 2.0}
PEAK = -3.0                 # dBFS that no levelled clip goes above
HANDLE = 5.0                # seconds of source around what is used
LONGEST_REGION = 300.0      # seconds that are held in memory at once
NOISY = 24.0                # dB between speech and noise below which the noise goes down further
DEEPER = 4.0                # dB more, for the worst recordings
LONGEST_GAP = 8.0           # a longer pause is another scene
TONE_TRACK = "Room tone"
EDGE = Fraction(1, 200)     # 5 ms: a cut without a fade clicks
CROSS = Fraction(1, 100)    # how far touching clips reach over their cut


@dataclass
class Region:
    """A part of one microphone that the film uses."""
    media: str
    channel: int
    role: str
    start: int              # source samples
    end: int
    key: str = ""           # the cleaned copy
    speech: np.ndarray | None = field(default=None, repr=False)
    noise: tuple = ()
    findings: clean.Findings | None = None
    usual: float = -120.0   # loudness of all speech in it
    end_of_file: int = 0


@dataclass
class Result:
    """Numbers for the report."""
    clips: int = 0
    regions: list = field(default_factory=list)         # (role, name, findings)
    before: dict = field(default_factory=dict)          # role -> loudness of each clip
    after: dict = field(default_factory=dict)
    filled: int = 0
    unfilled: int = 0
    muted_doubles: int = 0
    closed: int = 0         # microphones that open and close with their speaker
    closed_seconds: float = 0.0
    style: styles.Style = styles.DOCUMENTARY
    listen: tuple = ()
    talk: list = field(default_factory=list)            # (start, end, role) of everything that is said, in film seconds


def work(timeline: Timeline, folder: str, progress=lambda f, m: None, style=styles.DOCUMENTARY):
    """Returns (edited timeline, Result)."""
    result = Result(style=style)
    edited = copy.copy(timeline)
    edited.tracks = copy.deepcopy(timeline.tracks)
    edited.media = timeline.media                       # shared: the project needs both sets
    intake.cut_long(edited)
    clips = [(t, c) for t in edited.tracks for c in t.clips
             if c.role in SPEECH and c.sources and timeline.media[c.sources[0].media].path]
    result.clips = len(clips)
    if not clips:
        return edited, result
    os.makedirs(folder, exist_ok=True)
    for name in os.listdir(folder):
        if name.startswith("part ") and name.endswith(".tmp.npy"):      # left over when the work was stopped
            os.remove(os.path.join(folder, name))
    regions = _regions(timeline, [c for _, c in clips])
    _clean(timeline, regions, folder, progress, result)
    for track, clip in clips:
        region = _region_of(regions, clip, timeline)
        clip.name = clip.name or timeline.media[region.media].name
        middle = float(clip.start + clip.length / 2)
        clip.track_gain = max(1e-3, track.gain * (np.interp(middle, [float(t) for t, _ in track.envelope],
                                                            [v for _, v in track.envelope]) if track.envelope else 1.0))
        source_rate = timeline.media[region.media].sample_rate
        clip.offset -= Fraction(region.start, source_rate)
        clip.sources = [Source(region.key, 0)]
        clip.region = region
        clip.away = []
    progress(0.85, "Choosing who is heard")
    closed = automix.find(edited, clips, read_clip, _clip_curve)
    _choose_microphones(edited, clips, result)
    if result.muted_doubles and closed:                 # the one that stays may have been closed for the one that went
        for _, clip in clips:
            clip.away = []
        closed = automix.find(edited, clips, read_clip, _clip_curve)
    progress(0.86, "Evening out the levels")
    for _, clip in clips:
        _level(edited, clip, result)
        if id(clip) in closed:                          # after the levels: a closed microphone must not be raised again
            _add_line(clip, automix.line(closed[id(clip)], float(clip.length)))
            result.closed += 1
            result.closed_seconds += sum(b - a for a, b in closed[id(clip)])
    progress(0.93, "Filling the pauses")
    _soften_edges(edited, clips)
    _fill(edited, clips, folder, result)
    result.talk = _talk(edited, clips)
    for _, clip in clips:
        del clip.region, clip.track_gain, clip.away
    progress(0.96, "Writing files to compare")
    result.listen = _listen(timeline, edited, os.path.join(os.path.dirname(os.path.dirname(folder)), "Listen"))
    return edited, result


def _talk(edited, clips):
    """Who is heard when: phrases of every clip that plays."""
    out = []
    for track, clip in clips:
        if clip.mute or track.mute:
            continue
        t, p = _clip_curve(edited, clip)
        step = clean.VAD_STEP / clean.VAD_SR / float(clip.rate)
        first = float(clip.start) + (t[0] - step / 2 if len(t) else 0)
        out += [(first + a, first + b, clip.role) for a, b in clean.segments(p > 0.5, step, 0.4, 0.25)]
    return sorted(out)


# ---------------------------------------------------------------- cleaning

def _regions(timeline, clips):
    """What each microphone is used for, joined where the parts are close. Unused material is not touched."""
    used = {}
    for c in clips:
        m = timeline.media[c.sources[0].media]
        rate = m.sample_rate or sf.info(m.path).samplerate
        m.sample_rate = rate
        a = (float(c.offset) - HANDLE) * rate
        b = (float(c.offset + c.length * c.rate) + HANDLE) * rate
        channel = c.sources[0].channel if m.channels != 1 else 0
        used.setdefault((m.key, channel, c.role), []).append((int(a), int(b) + 1))
    out = []
    for (key, channel, role), spans in used.items():
        frames = sf.info(timeline.media[key].path).frames
        joined = []
        for a, b in sorted((max(0, a), min(frames, b)) for a, b in spans):
            rate = timeline.media[key].sample_rate
            if joined and a <= joined[-1][1] + 10 * rate and (max(b, joined[-1][1]) - joined[-1][0] <= LONGEST_REGION * rate
                                                              or b <= joined[-1][1]):
                joined[-1][1] = max(joined[-1][1], b)
            else:
                joined.append([a, b])
        out += [Region(key, channel, role, a, b, end_of_file=frames) for a, b in joined if b > a]
    return out


def _region_of(regions, clip, timeline):
    s = clip.sources[0]
    m = timeline.media[s.media]
    at = float(clip.offset + clip.length * clip.rate / 2) * m.sample_rate
    channel = s.channel if m.channels != 1 else 0
    fitting = [r for r in regions if (r.media, r.channel, r.role) == (s.media, channel, clip.role)]
    # Long material is split into parts that overlap: take the one that holds the whole clip.
    begin, end = float(clip.offset) * m.sample_rate, float(clip.offset + clip.length * clip.rate) * m.sample_rate
    return min(fitting, key=lambda r: (max(0, r.start - begin) + max(0, min(end, r.end_of_file) - r.end),
                                       abs(at - (r.start + r.end) / 2)))


def _load(timeline, region):
    data, _ = sf.read(timeline.media[region.media].path, start=region.start, stop=region.end, dtype="float32", always_2d=True)
    if region.channel:
        data = data[:, min(region.channel, data.shape[1]) - 1:][:, :1]
    return data


def _clean(timeline, regions, folder, progress, result):
    from .roles import SpeechDetector
    seconds = [(r.end - r.start) / timeline.media[r.media].sample_rate for r in regions]
    total, done = sum(seconds), [0.0]
    temp = {}

    def first(item):
        region, length = item
        sr = timeline.media[region.media].sample_rate
        treatment = result.style.treatment(clean.TREATMENTS[region.role])
        raw = _load(timeline, region)
        sound, region.speech, region.findings = clean.prepare(raw, sr, treatment, SpeechDetector())
        region.findings.clipped = clean.count_clipped(raw, sr)
        noise, per, region.findings.tone, curve = clean.analyse(sound, sr, region.speech)
        region.noise = (noise, per, curve)
        temp[id(region)] = os.path.join(folder, f"part {regions.index(region)}.tmp.npy")
        np.save(temp[id(region)], sound)                # a long film does not fit in memory all at once
        done[0] += length
        progress(0.55 * done[0] / total, f"Listening to {timeline.media[region.media].name}")

    def second(item):
        region, length = item
        media = timeline.media[region.media]
        sr = media.sample_rate
        treatment = result.style.treatment(clean.TREATMENTS[region.role])
        before = _load(timeline, region)
        sound = np.load(temp[id(region)])
        os.remove(temp[id(region)])
        talk = _talk_samples(region.speech, sr, len(before))
        stands_out = clean.level_db(before[talk]) - region.findings.noise_before if talk.any() else NOISY
        deeper = float(np.clip((NOISY - stands_out) / 2, 0, DEEPER)) if region.role != "AR" else 0.0
        # As far as the words allow: if one would suffer, the same again more carefully.
        for noise_db in dict.fromkeys((treatment.noise_db + deeper, treatment.noise_db, treatment.noise_db / 2)):
            gentle = replace(treatment, noise_db=noise_db)
            after = clean.treat(sound, sr, *region.noise, gentle, matches.get(id(region)))
            reach = noise_db + treatment.match_db + 1.5
            if len(after) == len(before) and np.isfinite(after).all() and clean.is_safe(before, after, region.speech, sr, reach):
                region.findings.reduced = noise_db
                break
        else:
            after, region.findings.kept_original = before, True
        region.noise = ()
        quiet = clean.quiet_samples(region.speech, sr, len(after))
        region.findings.noise_after = clean.level_db(after[quiet]) if quiet.any() else -120.0
        region.usual = _loud(after, sr, talk) if talk.any() else -120.0
        region.key = _store(timeline, media, region, after, sr, folder)
        done[0] += length
        progress(0.55 + 0.3 * (done[0] - total) / total, f"Cleaning {media.name}")

    workers = max(1, min(4, (os.cpu_count() or 2) // 2, int(_free_memory() / 1.5e9)))    # each part needs about 1.2 GB
    jobs = sorted(zip(regions, seconds), key=lambda x: -x[1])
    with ThreadPoolExecutor(workers) as pool:
        list(pool.map(first, jobs))
        matches = _matches(regions, dict(zip(map(id, regions), seconds)))
        list(pool.map(second, jobs))
    result.regions = [(r.role, timeline.media[r.media].name, r.channel, r.findings) for r in regions]


def _free_memory():
    """Bytes that can be used without slowing the computer down."""
    import ctypes
    try:
        state = (ctypes.c_ulonglong * 8)()
        ctypes.cast(state, ctypes.POINTER(ctypes.c_ulong))[0] = ctypes.sizeof(state)
        return state[2] if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(state)) else 4e9
    except AttributeError:
        return 4e9                      # not Windows


def _matches(regions, seconds):
    """Recordings of one role move towards the tone that most of it has. Half of the way, and never far.

    What is far from any voice, muffled or boomy, moves a little towards a usual one as well.
    """
    out = {}
    for role in ("VO", "DX"):
        known = [r for r in regions if r.role == role and r.findings.tone is not None]
        for r in known:
            fix = clean.unusual(r.findings.tone)
            if np.abs(fix).max() > 0.5:
                out[id(r)] = fix
        if len({(r.media, r.channel) for r in known}) < 2:
            continue
        shape = {id(r): r.findings.tone - r.findings.tone[3:15].mean() for r in known}
        middle = np.average([shape[id(r)] for r in known], axis=0, weights=[seconds[id(r)] for r in known])
        most = clean.TREATMENTS[role].match_db
        for r in known:
            move = np.convolve(np.pad(middle - shape[id(r)], 2, mode="edge"), [0.1, 0.2, 0.4, 0.2, 0.1], "valid")
            out[id(r)] = np.clip(0.5 * move + out.get(id(r), 0), -most, most)
    return out


def _store(timeline, media, region, sound, sr, folder):
    stem = re.sub(r'[<>:"/\\|?*]', "_", os.path.splitext(media.name or os.path.basename(media.path))[0]).strip(". ")[:80] or "speech"
    channel = f" ch{region.channel}" if region.channel else ""
    name = f"{stem}{channel} {region.role} {region.start // sr}s clean"
    path, n = os.path.join(folder, name + ".wav"), 1
    while any(m.path == path for m in timeline.media.values()):
        n += 1
        path = os.path.join(folder, f"{name} {n}.wav")
    sf.write(path + ".part", np.clip(sound, -1, 1), sr, subtype="PCM_24", format="WAV")
    os.replace(path + ".part", path)
    key = f"clean|{media.key}|{region.channel}|{region.role}|{region.start}"
    timeline.media[key] = Media(key, os.path.basename(path), sample_rate=sr, channels=sound.shape[1], bits=24, path=path,
                                source_path=media.path, duration=Fraction(len(sound), sr))
    return key


# --------------------------------------------------------------- listening to clips

def _talk_samples(curve, sr, n):
    idx = np.minimum((np.arange(n) * (clean.VAD_SR / sr / clean.VAD_STEP)).astype(int), max(0, len(curve) - 1))
    return curve[idx] > 0.5 if len(curve) else np.zeros(n, bool)


def _loud(x, sr, use):
    """One channel plays from both speakers, which is 3 dB more."""
    return clean.loudness(x, sr, use) + (3.01 if x.shape[1] == 1 else 0.0)


def _clip_curve(timeline, clip):
    """The detector's curve during a clip: (times in clip seconds, probability)."""
    step = clean.VAD_STEP / clean.VAD_SR
    t = (np.arange(len(clip.region.speech)) + 0.5) * step
    t = (t - float(clip.offset)) / float(clip.rate)
    inside = (t >= 0) & (t < float(clip.length))
    t, p = t[inside], clip.region.speech[inside]
    if clip.away:                                       # somebody else's voice on this microphone
        p = p.copy()
        for a, b in clip.away:
            p[(t >= a) & (t < b)] = 0
    return t, p


def _clip_loudness(timeline, clip, sr=48000):
    """Loudness while somebody talks, with the levels of the clip and its track. -120 when nobody does for long enough."""
    t, p = _clip_curve(timeline, clip)
    if (p > 0.5).sum() * clean.VAD_STEP / clean.VAD_SR < 0.4:
        return -120.0
    x = read_clip(timeline, clip, sr)
    use = np.interp(np.arange(len(x)) / sr, t, p) > 0.5
    return _loud(x * clip.track_gain, sr, use) if use.any() else -120.0


def _choose_microphones(edited, clips, result):
    """Two microphones on the same voice sound hollow together. The cleaner one stays, the other is muted, not removed.

    It only happens when both hear the same thing all the time. A second person on the other microphone keeps both.
    """
    groups = {}
    for track, clip in clips:
        if clip.role == "DX" and not clip.mute and not track.mute:
            groups.setdefault((clip.start, clip.length), []).append((track, clip))
    for group in groups.values():
        while len(group) > 1:
            (_, a), (_, b) = group[0], group[1]
            # A microphone that somebody has for themselves is never a double, however much it hears of the others.
            both = all((_clip_curve(edited, c)[1] > 0.5).sum() * clean.VAD_STEP / clean.VAD_SR > 1 for c in (a, b)) and (a.away or b.away)
            better = None if both else _same_voice(edited, a, b)
            if better is None:
                group.pop(0)
                continue
            other = b if better is a else a
            other.mute = True
            result.muted_doubles += 1
            group = [g for g in group if g[1] is not other]


def _same_voice(timeline, a, b, sr=16000):
    """The better of two clips if they carry the same voice, else None."""
    x, y = (read_clip(timeline, c, sr).mean(axis=1) for c in (a, b))
    t, p = _clip_curve(timeline, a)
    _, q = _clip_curve(timeline, b)
    n = min(len(p), len(q))
    if n < 15 or not (np.maximum(p[:n], q[:n]) > 0.5).any():
        return None
    step = int(0.1 * sr)
    k = min(len(x), len(y)) // step
    ex, ey = (10 * np.log10(np.square(v[:k * step]).reshape(k, step).mean(axis=1) + 1e-10) for v in (x, y))
    talk = np.interp((np.arange(k) + 0.5) * 0.1, t[:n], np.maximum(p[:n], q[:n])) > 0.5
    if talk.sum() < 8:
        return None
    if np.corrcoef(ex[talk], ey[talk])[0, 1] < 0.85 or np.percentile(np.abs((ex - ey)[talk] - np.median((ex - ey)[talk])), 90) > 6:
        return None
    snr = [np.median(e[talk]) - (np.percentile(e[~talk], 30) if (~talk).any() else np.percentile(e, 3)) for e in (ex, ey)]
    return a if snr[0] >= snr[1] - 0.5 else b


# ------------------------------------------------------------------ levels

def _level(timeline, clip, result, sr=48000):
    """Brings a clip to the target, and the phrases inside it closer to each other with a line that can be edited."""
    before = _clip_loudness(timeline, clip)
    if clip.finished:                                   # music is in it too: speech can't be moved alone
        if before > -70:
            result.before.setdefault(clip.role, []).append(before)
            result.after.setdefault(clip.role, []).append(before)
        return
    if before <= -70:
        # Hardly any speech: as much as the rest of this recording would need.
        # With only other people's voices in it, there is nothing to raise.
        change = 0.0 if clip.away else TARGET - clip.region.usual - 20 * np.log10(max(clip.gain * clip.track_gain, 1e-3)) if clip.region.usual > -70 else 0.0
    else:
        change = TARGET - before
    change = float(np.clip(change, -MOST_CHANGE[clip.role], MOST_CHANGE[clip.role]))
    t, p = _clip_curve(timeline, clip)
    step = clean.VAD_STEP / clean.VAD_SR / float(clip.rate)
    phrases = clean.segments(p > 0.5, step, 0.35, 0.4)
    x = read_clip(timeline, clip, sr)
    length = float(clip.length)
    moves = []
    if before > -70 and len(phrases) > 1:
        for a, b in phrases:
            part = x[int(a * sr):int(b * sr)]
            use = np.interp(a + np.arange(len(part)) / sr, t, p) > 0.5
            most = PHRASE_CHANGE[clip.role] * result.style.phrases
            moves.append(float(np.clip(0.75 * (before - _loud(part * clip.track_gain, sr, use)), -most, most)) if use.any() else 0.0)
    if moves and max(abs(m) for m in moves) > 0.5:
        line = []
        for (a, b), m in zip(phrases, moves):
            line += [(max(0.0, a - 0.06), m), (min(length, b + 0.10), m)]
        _add_line(clip, line)
        now = _clip_loudness(timeline, clip)
        change += float(np.clip(before - now, -2, 2))   # the line must not change how loud the clip is as a whole
    peak = 20 * np.log10(np.max(np.abs(read_clip(timeline, clip, sr))) * clip.track_gain + 1e-9) if len(x) else -120
    change = min(change, max(PEAK - peak, 0.0) if change > 0 else change)
    clip.gain *= 10 ** (change / 20)
    if before > -70 and not clip.mute:
        result.before.setdefault(clip.role, []).append(before)
        result.after.setdefault(clip.role, []).append(_clip_loudness(timeline, clip))


def _add_line(clip, line):
    """Puts [(seconds, dB)] on top of the level line that a clip has."""
    own = clip.envelope
    times = sorted({round(v, 4) for v, _ in line} | {round(float(v), 4) for v, _ in own})
    dB = np.interp(times, [v for v, _ in line], [m for _, m in line])
    base = np.interp(times, [float(v) for v, _ in own], [g for _, g in own]) if own else np.ones(len(times))
    clip.envelope = [(Fraction(v).limit_denominator(10000), float(g * 10 ** (d / 20))) for v, g, d in zip(times, base, dB)]


# ---------------------------------------------------------- edges and pauses

def _soften_edges(edited, clips):
    """Hard cuts get a short fade, made of unused source: up to 0.2 s where nobody talks in it.

    Where two clips touch, both reach 10 ms past the cut and cross, so the room does not drop out for a moment.
    """
    ours = {id(c) for _, c in clips}
    for track in edited.tracks:
        line = sorted(track.clips, key=lambda c: c.start)
        ends = [(c.start, c.end) for c in line]
        for i, clip in enumerate(line):
            if id(clip) not in ours:
                continue
            left = ends[i][0] - ends[i - 1][1] if i else ends[i][0]
            right = ends[i + 1][0] - ends[i][1] if i + 1 < len(line) else Fraction(1)
            if not clip.fade_in:
                cross = i and left == 0 and id(line[i - 1]) in ours
                more = _spare(clip, -1, CROSS) if cross else _free(clip, -1, min(left / 2, Fraction(1, 5)))
                clip.start, clip.length, clip.offset = clip.start - more, clip.length + more, clip.offset - more * clip.rate
                clip.envelope = [(t + more, v) for t, v in clip.envelope]
                same = cross and _same_sound(line[i - 1], clip)
                clip.fade_in = min(2 * CROSS if cross and more else max(more, EDGE), clip.length / 4)
                clip.fade_in_shape = "linear" if same else "power"
            if not clip.fade_out:
                cross = right == 0 and id(line[i + 1]) in ours
                more = _spare(clip, 1, CROSS) if cross else _free(clip, 1, min(right / 2, Fraction(1, 5)))
                clip.length += more
                same = cross and _same_sound(line[i + 1], clip)
                clip.fade_out = min(2 * CROSS if cross and more else max(more, EDGE), clip.length / 4)
                clip.fade_out_shape = "linear" if same else "power"


def _same_sound(a, b):
    return (a.region.media, a.region.channel) == (b.region.media, b.region.channel)


def soften_rest(edited):
    """Hard cuts in music and effects get 5 ms, unless the sound simply goes on in the next clip."""
    for track in edited.tracks:
        line = sorted((c for c in track.clips if c.sources), key=lambda c: c.start)

        def goes_on(a, b):
            return a.end == b.start and a.rate == b.rate == 1 and a.sources[0].media == b.sources[0].media and \
                a.sources[0].channel == b.sources[0].channel and abs(a.offset + a.length - b.offset) < Fraction(1, 48000)
        for i, clip in enumerate(line):
            if clip.role in SPEECH:
                continue
            if not clip.fade_in and not (i and goes_on(line[i - 1], clip)):
                clip.fade_in = min(EDGE, clip.length / 4)
            if not clip.fade_out and not (i + 1 < len(line) and goes_on(clip, line[i + 1])):
                clip.fade_out = min(EDGE, clip.length / 4)


def _spare(clip, side, wanted):
    """`wanted` if the source has that much more on this side of the clip, else 0."""
    after = Fraction(len(clip.region.speech) * clean.VAD_STEP, clean.VAD_SR) - clip.offset - clip.length * clip.rate
    return wanted if (clip.offset if side < 0 else after) >= wanted * clip.rate else Fraction(0)


def _free(clip, side, wanted):
    """Seconds of source without speech right outside a clip, up to `wanted`."""
    if clip.rate <= 0 or wanted <= 0:
        return Fraction(0)
    step = clean.VAD_STEP / clean.VAD_SR
    curve = clip.region.speech
    at = float(clip.offset if side < 0 else clip.offset + clip.length * clip.rate)
    available = at if side < 0 else len(curve) * step - at
    i, free = int(at / step), 0.0
    while 0 <= i < len(curve) and curve[i] < 0.2 and free < float(wanted * clip.rate):
        i += side
        free += step
    seconds = min(free, available, float(wanted * clip.rate)) / float(clip.rate)
    return Fraction(max(0, int(seconds * 1000)), 1000)


def _fill(edited, clips, folder, result):
    """Puts the sound of the room under the pauses of a scene, so that it never falls into digital silence."""
    own = sorted((c for t, c in clips if c.role == "DX" and not c.mute and not t.mute), key=lambda c: c.start)
    if len(own) < 2:
        return
    gaps, last = [], own[0]
    for clip in own[1:]:
        if clip.start > last.end and float(clip.start - last.end) <= LONGEST_GAP:
            gaps.append((last, clip))
        if clip.end > last.end:
            last = clip
    tones, pieces = {}, []
    need = 2 * LONGEST_GAP
    for before, after in gaps:
        for c in (before, after):
            if id(c.region) not in tones:
                tones[id(c.region)] = _room_tone(edited, c.region, folder, need, len(tones))
        a, b = tones[id(before.region)], tones[id(after.region)]
        a, b = a or b, b or a
        if not a:
            result.unfilled += 1
            continue
        start, end = before.end - before.fade_out, after.start + after.fade_in
        gain_a, gain_b = _edge_gain(before, -1), _edge_gain(after, 0)
        if a == b and abs(20 * np.log10(gain_a / gain_b)) < 1:
            pieces.append((start, end, a, gain_a, before.fade_out, after.fade_in))
        else:
            cross = min(Fraction(1, 2), (end - start) / 3)
            middle = (start + end) / 2
            pieces.append((start, middle + cross / 2, a, gain_a, before.fade_out, cross))
            pieces.append((middle - cross / 2, end, b, gain_b, cross, after.fade_in))
        result.filled += 1
    if not pieces:
        return
    # Neighbours overlap where they cross, and REAPER wants overlapping clips on two tracks.
    number = max(t.number for t in edited.tracks) + 1
    for lane in (0, 1):
        track = Track(TONE_TRACK if not lane else TONE_TRACK + " 2", number + lane)
        for i, (start, end, key, gain, fade_in, fade_out) in enumerate(pieces[lane::2]):
            length = end - start
            room = edited.media[key].duration - length
            offset = Fraction(int(float(room) * ((i * 0.37 + lane * 0.5) % 1) * 1000), 1000) if room > 0 else Fraction(0)
            track.clips.append(Clip(start, length, offset, [Source(key, 0)], TONE_TRACK, gain, fade_in=min(fade_in, length / 2),
                                    fade_out=min(fade_out, length / 2), fade_in_shape="power", fade_out_shape="power",
                                    role="DX", confidence=1.0, reason="room tone"))
        if track.clips:
            edited.tracks.append(track)


def _edge_gain(clip, side):
    return clip.gain * clip.track_gain * (clip.envelope[side][1] if clip.envelope else 1.0)


def _room_tone(timeline, region, folder, seconds, number):
    """A file with nothing but the room, made of the quietest pauses. Empty when there are none."""
    media = timeline.media[region.key]
    sr = media.sample_rate
    x, _ = sf.read(media.path, dtype="float32", always_2d=True)
    step = clean.VAD_STEP / clean.VAD_SR
    talk = clean.spread(region.speech > 0.15, 5)
    pauses = [(a, b) for a, b in clean.segments(~talk, step, 0, 0.25) if a > 0.05 and b < len(x) / sr - 0.05]
    parts = [x[int(a * sr):int(b * sr)] for a, b in pauses]
    levels = [clean.level_db(p) for p in parts]
    parts = [p for p, v in zip(parts, levels) if v > -90]
    levels = [v for v in levels if v > -90]
    if not parts:
        return ""
    middle = np.median(levels)
    rng = np.random.default_rng(number)
    # A cough or a chair is louder than the room, and louder at one moment than at the others.
    good = [p for p, v in zip(parts, levels) if v < middle + 3 and
            np.max(np.abs(p)) < 14 * np.sqrt(np.mean(p ** 2)) and _is_even(p, sr)] or [parts[int(np.argmin(levels))]]
    want = int(seconds * sr)
    out = np.zeros((want + 2 * sr, x.shape[1]), np.float32)
    at, last = 0, -1
    while at < want:
        i = int(rng.integers(len(good)))
        if i == last and len(good) > 1:
            i = (i + 1) % len(good)
        p = good[i][:2 * sr]
        if rng.random() < 0.5:
            p = p[::-1]                                 # noise backwards is the same noise, and less of a loop
        fade = min(len(p) // 3, int(0.12 * sr))
        w = np.ones(len(p), np.float32)
        if at:
            w[:fade] = np.sin(np.pi / 2 * (np.arange(fade) + 0.5) / fade)
        w[-fade:] *= np.cos(np.pi / 2 * (np.arange(fade) + 0.5) / fade)
        out[at:at + len(p)] += p * w[:, None]
        at, last = at + len(p) - fade, i
    path = os.path.join(folder, f"Room tone {number + 1}.wav")
    sf.write(path, np.clip(out[:want], -1, 1), sr, subtype="PCM_24")
    key = f"tone|{region.key}"
    timeline.media[key] = Media(key, os.path.basename(path), sample_rate=sr, channels=x.shape[1], bits=24, path=path,
                                duration=Fraction(want, sr))
    return key


def _is_even(p, sr):
    n = int(0.05 * sr)
    k = len(p) // n
    if k < 3:
        return True
    e = 10 * np.log10(np.square(p[:k * n]).reshape(k, -1).mean(axis=1) + 1e-12)
    return e.max() - np.median(e) < 6


# ------------------------------------------------------------------- compare

def speech_only(timeline):
    only = copy.copy(timeline)
    only.tracks = []
    for t in timeline.tracks:
        t = copy.copy(t)
        t.clips = [c for c in t.clips if c.role in SPEECH]
        only.tracks.append(t)
    return only


def _listen(timeline, edited, folder, sr=48000):
    """The same speech before and after, equally loud, because louder always seems better. At most three minutes."""
    os.makedirs(folder, exist_ok=True)
    length = float(timeline.length)
    clips = [(float(c.start), float(c.end)) for t, c in edited.clips() if c.role in SPEECH and c.reason != "room tone" and not c.mute]
    if not clips:
        return ()
    if length <= 180:
        spans = [(0.0, length)]
    else:
        spans = []
        for part in range(3):                           # the busiest minute of each third
            lo, hi = length * part / 3, length * (part + 1) / 3 - 60
            starts = np.arange(lo, max(lo + 1, hi), 5.0)
            busy = [sum(max(0.0, min(e, s + 60) - max(b, s)) for b, e in clips) for s in starts]
            spans.append((float(starts[int(np.argmax(busy))]), 60.0))
    sounds = [np.concatenate([mixdown(speech_only(t), sr, a, n) for a, n in spans]) for t in (timeline, edited)]
    levels = [_gated(s, sr) for s in sounds]
    if min(levels) <= -70:
        return ()
    target = min(TARGET, *(lv - 1 - 20 * np.log10(np.max(np.abs(s)) + 1e-9) for s, lv in zip(sounds, levels)))
    paths = []
    for name, s, lv in zip(("1 before", "2 after"), sounds, levels):
        path = os.path.join(folder, f"Speech {name}.flac")
        sf.write(path, s * 10 ** ((target - lv) / 20), sr, subtype="PCM_24")
        paths.append(path)
    return tuple(paths)


def _gated(x, sr):
    """Integrated loudness by BS.1770."""
    from scipy.signal import sosfilt
    power = (sosfilt(clean.k_filter(sr), x, axis=0) ** 2).sum(axis=1)
    n = int(0.1 * sr)
    k = len(power) // n
    if k < 4:
        return -120.0
    tenth = power[:k * n].reshape(k, n).mean(axis=1)
    block = np.convolve(tenth, np.ones(4) / 4, "valid")
    loud = block[-0.691 + 10 * np.log10(block + 1e-12) > -70]
    if not len(loud):
        return -120.0
    loud = loud[loud > loud.mean() / 10]
    return float(-0.691 + 10 * np.log10(loud.mean()))
