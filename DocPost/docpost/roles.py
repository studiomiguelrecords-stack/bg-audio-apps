"""Labels clips: narration, on-camera speech, music, effects or archive."""
from __future__ import annotations

import os
import re
from collections import Counter, defaultdict

import numpy as np
from scipy.ndimage import uniform_filter1d

from .model import Timeline
from .render import read_clip

ROLES = ("VO", "DX", "AR", "MX", "FX", "?")
ROLE_NAMES = {"VO": "Narration", "DX": "Dialogue", "AR": "Archive", "MX": "Music", "FX": "Effects", "?": "Unsorted"}
REVIEW_BELOW = 0.65
SR = 16000

# Whole words, or beginnings of words when they end in "*". Order matters: the first match wins.
HINTS = (
    ("VO", "vo voiceover voice-over narr* narrator commentary диктор* дикт diktor* глас-зад надпис задкадр* озвуч* дублаж vo1 vo2"),
    ("AR", "archive* archiv* arch архив* хроника arhiv* hronika"),
    ("MX", "mx music* muz* mus score song* soundtrack музик* муз muzik* pesen песен песни саундтрак"),
    ("FX", "fx sfx sound-fx effect* amb ambien* atmos* foley nat natsound whoosh* room-tone roomtone ефект* еф "
           "efekt* atmosfer* shum* атмос* амби* шум* интершум* фон"),
    ("DX", "dx dial* dia dlg interview* int intv sync sot boom lav lavalier радио-микрофон интервю* инт синхрон* "
           "синх диалог* реч intervyu* intervu* intervju* sinhron* rech петличка пушка"),
)


def hint(name: str) -> str:
    text = re.sub(r"\.(wav|aiff?|mp3|mxf|m4a|mov|mp4|flac)$", "", (name or "").lower())
    text = re.sub(r"([a-zа-я])(\d)", r"\1 \2", re.sub(r"[_.()\[\]#/\\]+", " ", text))
    words = re.findall(r"[a-zа-я]+(?:-[a-zа-я]+)*", text)
    words += [p for w in words if "-" in w for p in w.split("-")]
    words += ["-".join(p) for p in zip(words, words[1:])]
    for role, patterns in HINTS:
        for pattern in patterns.split():
            if any(w.startswith(pattern[:-1]) if pattern.endswith("*") else w == pattern for w in words):
                return role
    return ""


class SpeechDetector:
    """Silero VAD (MIT), run locally."""

    def __init__(self):
        import onnxruntime
        options = onnxruntime.SessionOptions()
        options.intra_op_num_threads = options.inter_op_num_threads = 1
        options.log_severity_level = 3
        path = os.path.join(os.path.dirname(__file__), "data", "silero_vad_16k_op15.onnx")
        self.session = onnxruntime.InferenceSession(path, options, providers=["CPUExecutionProvider"])

    def __call__(self, x: np.ndarray) -> np.ndarray:
        """Probability of speech for each 32 ms of 16 kHz mono."""
        state, context = np.zeros((2, 1, 128), np.float32), np.zeros((1, 64), np.float32)
        out = []
        for i in range(0, len(x) - 511, 512):
            chunk = np.concatenate([context, x[None, i:i + 512]], axis=1).astype(np.float32)
            p, state = self.session.run(None, {"input": chunk, "state": state, "sr": np.array(SR, dtype=np.int64)})
            context = chunk[:, -64:]
            out.append(float(p[0, 0]))
        return np.array(out)


def features(x: np.ndarray, detector) -> dict:
    """What a few seconds of mono sound look like."""
    peak = np.max(np.abs(x)) if len(x) else 0
    if peak < 1e-4 or len(x) < 8192:
        return {"silent": True, "speech": 0.0, "tonal": 0.0, "snr": 0.0}
    x = x / peak * 0.7
    speech = detector(x)
    frames = np.lib.stride_tricks.sliding_window_view(x, 1024)[::256] * np.hanning(1024)
    spec = np.abs(np.fft.rfft(frames, axis=1))[:, 4:320] + 1e-9        # 60 Hz - 5 kHz
    db = 20 * np.log10(spec)
    # Music holds its partials: bins that stand out of their neighbourhood and stay for 200 ms.
    # The frames compared share no samples; in noise, overlapping ones look alike.
    # Higher than both sides: rumble and wind have a slope, which is only higher than one.
    base = np.maximum(uniform_filter1d(db, 7, axis=1, mode="nearest", origin=3),
                      uniform_filter1d(db, 7, axis=1, mode="nearest", origin=-3))
    out = db - base > 5
    held = out[:-12] & out[4:-8] & out[8:-4] & out[12:]
    level = db.max(axis=1)
    loud = level[:-12] > level.max() - 35
    tonal = float((held.sum(axis=1)[loud] >= 2).mean()) if loud.any() else 0.0
    rms = np.sqrt(np.mean(frames ** 2, axis=1)) + 1e-9
    return {"silent": False, "speech": float((speech > 0.5).mean()) if len(speech) else 0.0, "tonal": tonal,
            "snr": float(20 * np.log10(np.percentile(rms, 90) / np.percentile(rms, 5)))}


def label(timeline: Timeline, progress=lambda f, m: None):
    detector = SpeechDetector()
    cache = {}
    everything = [(t, c) for t, c in timeline.clips() if c.sources]
    for i, (track, clip) in enumerate(everything):
        progress(i / max(1, len(everything)), f"Listening to {track.name}")
        media = timeline.media[clip.sources[0].media]
        if not media.path:
            clip.role = hint(track.name) or hint(clip.name) or "?"
            clip.confidence, clip.reason = 0.3, "file is missing"
            continue
        key = (media.key, clip.sources[0].channel, round(float(clip.offset)), round(float(clip.length)))
        if key not in cache:
            cache[key] = features(_sample(timeline, clip), detector)
        _decide(clip, track, media, cache[key])
    _agree(timeline)
    _join_stereo(timeline)
    _review(timeline)


def _sample(timeline, clip):
    """Up to 24 s: the beginning, the middle and the end of a clip."""
    length = float(clip.length)
    if length <= 24:
        return read_clip(timeline, clip, SR).mean(axis=1)
    return np.concatenate([read_clip(timeline, clip, SR, at, 8.0).mean(axis=1) for at in (0, length / 2 - 4, length - 8)])


def _decide(clip, track, media, f):
    by_track, by_clip = hint(track.name), hint(clip.name) or hint(media.name)
    speech, music = f["speech"] >= 0.3, f["tonal"] >= 0.5 and f["speech"] < 0.6
    name, certain = (by_track, 0.9) if by_track else (by_clip, 0.75)
    if f["silent"]:
        clip.role, clip.confidence, clip.reason = name or "?", 0.7 if name else 0.3, "silent"
    elif name:
        clip.role, clip.confidence, clip.reason = name, certain, "name"
        if by_track and by_clip and by_track != by_clip and {by_track, by_clip} != {"VO", "DX"}:
            clip.confidence, clip.reason = 0.55, f"track says {by_track}, file name says {by_clip}"
        elif name == "FX" and f["speech"] >= 0.5:
            clip.confidence, clip.reason = 0.5, "speech on an effects track"
        elif name == "MX" and f["speech"] >= 0.6 and f["tonal"] < 0.3:
            clip.confidence, clip.reason = 0.5, "speech on a music track"
        elif name == "VO" and f["speech"] < 0.05 and float(clip.length) > 1:
            clip.confidence, clip.reason = 0.55, "no speech on a narration track"
    elif speech and not music:
        clip.role, clip.confidence, clip.reason = "DX", 0.5, "speech, but nothing says if it is narration"
    elif music:
        clip.role, clip.confidence, clip.reason = "MX", 0.7 if media.channels != 1 else 0.6, "sounds like music"
    else:
        clip.role, clip.confidence, clip.reason = "FX", 0.6, "neither speech nor music"


def _agree(timeline):
    """On a track without a telling name, clips support each other."""
    for track in timeline.tracks:
        clips = [c for c in track.clips if c.sources]
        if hint(track.name) or len(clips) < 4:
            continue
        time = defaultdict(float)
        for c in clips:
            time[c.role] += float(c.length)
        role, most = max(time.items(), key=lambda x: x[1])
        if most < 0.85 * sum(time.values()):
            continue
        for c in clips:
            if c.role == role and role != "DX":
                c.confidence = max(c.confidence, 0.75)


def _join_stereo(timeline):
    """Music and effects whose left and right came on two tracks without panning would play in mono.

    Speech is left alone: there the two channels are two microphones.
    """
    for left, right in zip(timeline.tracks, timeline.tracks[1:]):
        if left.pan or right.pan or left.pan_envelope or right.pan_envelope or left.mute != right.mute:
            continue
        others = {(c.start, c.length, c.offset, c.sources[0].media): c for c in right.clips
                  if len(c.sources) == 1 and c.sources[0].channel == 2}
        joined = 0
        for a in left.clips:
            if len(a.sources) != 1 or a.sources[0].channel != 1 or a.role not in ("MX", "FX"):
                continue
            source = a.sources[0]
            b = others.get((a.start, a.length, a.offset, source.media))
            if b is None or timeline.media[source.media].channels != 2 or (a.gain, a.envelope, a.mute) != (b.gain, b.envelope, b.mute):
                continue
            source.channel = 0
            right.clips.remove(b)
            joined += 1
        if joined:
            timeline.add_issue("info", "stereo-joined", f"{joined} clips had left and right on two tracks and are now "
                               "one stereo clip.", track=left.name, detail=joined)


def _review(timeline):
    """One line per track and reason, so that the list stays short enough to read."""
    groups = defaultdict(list)
    for track, clip in timeline.clips():
        if clip.confidence < REVIEW_BELOW and clip.reason != "file is missing":
            groups[(track.name, clip.role, clip.reason)].append(clip)
    for (track, role, reason), clips in groups.items():
        first = min(clips, key=lambda c: c.start)
        timeline.add_issue("warning", "label", f"{len(clips)} clip(s) put under {ROLE_NAMES[role]}: {reason}.",
                           first.start, track, detail=f"{len(clips)}|{role}|{reason}")


def summary(timeline) -> Counter:
    return Counter(c.role for _, c in timeline.clips())
