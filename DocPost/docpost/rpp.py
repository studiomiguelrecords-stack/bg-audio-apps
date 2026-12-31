"""Writes the REAPER project."""
from __future__ import annotations

import os
import uuid
from fractions import Fraction

from .model import Timeline
from .roles import ROLE_NAMES, ROLES

COLORS = {"VO": (214, 92, 140), "DX": (205, 78, 70), "AR": (178, 128, 84), "MX": (88, 168, 96), "FX": (74, 130, 200),
          "?": (190, 180, 70)}
DME = "DME everything but the narrator"
FADE_SHAPE = {"linear": 0, "power": 7, "log": 1}         # measured: 7 is a quarter sine (equal power)


def write(timeline: Timeline, path: str, video: str = "", video_offset: float = 0.0, sample_rate=48000, edited=None, lines=None, length=0.0):
    """`video_offset` is how much later sound comes in the video than in the sequence.

    `edited` is what the role folders hold; the folder with the original always shows `timeline`.
    `lines` are the mix from mix.session_lines: (gain per role, gain line per role). The DME folder and the master get theirs too.
    """
    gains, curves = lines or ({}, {})
    w = _Writer()
    base = os.path.dirname(os.path.abspath(path))
    w.open('REAPER_PROJECT 0.1 "7.0/win64" 0')
    w.line("RIPPLE 0")
    w.line(f"PROJOFFS {_n(timeline.start_seconds)} 0 0")
    w.line("AUTOXFADE 129")
    w.line(_timemode(timeline))
    w.line("PANLAW 1")
    w.line(f"SAMPLERATE {sample_rate} 1 0")
    w.line("TEMPO 120 4 4")
    if lines:
        # Render is ready to press after a change: the same length and format as the exported mix.
        w.line('RENDER_FILE "Final from REAPER.wav"')
        w.line("RENDER_FMT 0 2 48000")
        w.line(f"RENDER_RANGE 0 {_n(max(0.0, -video_offset))} {_n(length)} 0 1000")
        w.open("RENDER_CFG")
        w.line("ZXZhdxgAAA==")
        w.close()
        w.line(f"MASTER_VOLUME {_n(gains.get('MASTER', 1.0))} 0 -1 -1 1")
        w.envelope("MASTERVOLENV2", curves.get("MASTER"))
    _markers(w, timeline)
    if video:
        w.open("TRACK " + _guid())
        w.line('NAME "REFERENCE VIDEO"')
        w.line("VOLPAN 1 0 -1 -1 1")
        w.line("MUTESOLO 1 0 0")
        from .sync import probe
        whole = probe(video).duration
        shift = max(0.0, video_offset)
        w.open("ITEM")
        w.line(f"POSITION {_n(max(0.0, -video_offset))}")
        w.line(f"LENGTH {_n(max(0.1, whole - shift))}")
        w.line("LOOP 0")
        w.line(f"IGUID {_guid()}")
        w.line(f"NAME {_q(os.path.basename(video))}")
        w.line(f"SOFFS {_n(shift)}")
        w.source("VIDEO", _relative(video, base))
        w.close()
        w.close()
    folders = []
    for role in ROLES:
        lanes = [(t, [c for c in t.clips if c.role == role and c.sources]) for t in (edited or timeline).tracks]
        lanes = [(t, clips) for t, clips in lanes if clips]
        if lanes:
            folders.append((role, lanes))
    inside = [f for f in folders if f[0] != "VO"] if lines else []
    if inside:
        # Everything but the narrator. Its line is the dip under the narrator; mute VO and that line for the version abroad.
        _head(w, DME, (150, 150, 158), line=curves.get("DME"))
    for i, (role, lanes) in enumerate(inside + [f for f in folders if f not in inside]):
        _folder(w, f"{role} {ROLE_NAMES[role]}" if role != "?" else "? Unsorted", COLORS[role], timeline, lanes, base,
                prefix=role + " ", gain=gains.get(role, 1.0), line=curves.get(role), closes=2 if i == len(inside) - 1 else 1)
    lanes = [(t, [c for c in t.clips if c.sources]) for t in timeline.tracks]
    _folder(w, "ORIGINAL from the editor (muted)", (110, 110, 110), timeline, [x for x in lanes if x[1]], base, mute=True)
    w.close()
    text = "\n".join(w.lines) + "\n"
    with open(path + ".part", "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    os.replace(path + ".part", path)


def _timemode(t):
    """Ruler in timecode at the sequence's frame rate."""
    nominal = round(t.fps)
    if t.fps.denominator == 1:
        kind = 0
    else:
        kind = 1 if t.drop else 2
    return f"TIMEMODE 1 5 -1 {nominal} {kind} 0 -1"


def _head(w, name, color, mute=False, gain=1.0, line=None):
    w.open("TRACK " + _guid())
    w.line(f"NAME {_q(name)}")
    w.line(f"PEAKCOL {_color(color)}")
    w.line(f"VOLPAN {_n(gain)} 0 -1 -1 1")
    w.line(f"MUTESOLO {int(mute)} 0 0")
    w.line("ISBUS 1 1")
    w.line(f"BUSCOMP {int(mute)} 0 0 0 0")
    w.line("NCHAN 2")
    w.envelope("VOLENV2", line)
    w.close()


def _folder(w, name, color, timeline, lanes, base, prefix="", mute=False, gain=1.0, line=None, closes=1):
    if not lanes:
        return
    _head(w, name, color, mute, gain, line)
    for i, (track, clips) in enumerate(lanes):
        channels = max([timeline.media[c.sources[0].media].channels if not c.sources[0].channel else 1 for c in clips])
        w.open("TRACK " + _guid())
        w.line(f"NAME {_q(track.name if track.name == prefix.strip() else prefix + track.name)}")
        w.line(f"PEAKCOL {_color(color)}")
        w.line(f"VOLPAN {_n(track.gain)} {_n(0 if track.pan_envelope else track.pan)} -1 -1 1")
        w.line(f"MUTESOLO {int(track.mute)} 0 0")
        w.line(f"ISBUS 2 -{closes}" if i == len(lanes) - 1 else "ISBUS 0 0")
        w.line(f"NCHAN {max(2, channels + channels % 2)}")
        w.envelope("VOLENV2", track.envelope)
        w.envelope("PANENV2", [(t, -v) for t, v in track.pan_envelope])
        for clip in clips:
            _item(w, timeline, clip, base, color)
        w.close()


def _item(w, timeline, clip, base, color):
    media = timeline.media[clip.sources[0].media]
    channel = clip.sources[0].channel
    w.open("ITEM")
    w.line(f"POSITION {_n(clip.start)}")
    w.line("SNAPOFFS 0")
    w.line(f"LENGTH {_n(clip.length)}")
    w.line("LOOP 0")
    w.line("ALLTAKES 0")
    for key, length, shape in (("FADEIN", clip.fade_in, clip.fade_in_shape), ("FADEOUT", clip.fade_out, clip.fade_out_shape)):
        s = FADE_SHAPE[shape]
        w.line(f"{key} {s} {_n(length)} 0 {s} 0 0 0")
    w.line(f"MUTE {int(clip.mute)} 0")
    if clip.confidence < 0.65:
        color = tuple(min(255, c + 60) for c in color)
    w.line(f"COLOR {_color(color)} B")
    w.line(f"IGUID {_guid()}")
    w.line(f"NAME {_q(clip.name or media.name)}")
    w.line(f"VOLPAN {_n(clip.gain)} 0 1 -1")
    # REAPER cuts the offset down to a whole source sample, so aim just past the nearest one.
    offset = clip.offset
    if media.sample_rate:
        offset = (round(offset * media.sample_rate) + Fraction(1, 100)) / media.sample_rate
    w.line(f"SOFFS {_n(offset if clip.offset else 0)}")
    w.line(f"PLAYRATE {_n(clip.rate)} 0 0 -1 0 0.0025")
    w.line(f"CHANMODE {channel + 2 if channel and media.channels > 1 else 0}")
    w.line(f"GUID {_guid()}")
    if media.path:
        kind = {".flac": "FLAC"}.get(os.path.splitext(media.path)[1].lower(), "WAVE")
        w.source(kind, _relative(media.path, base))
    else:
        w.open("SOURCE EMPTY")
        w.close()
    w.envelope("VOLENV", clip.envelope)
    w.close()


def _markers(w, timeline):
    n = 1
    for m in timeline.markers:
        color = _color(m.color) if m.color else 0
        text = m.name if not m.comment or m.comment == m.name else f"{m.name}: {m.comment}"
        n = _marker(w, n, m.start, m.length, text[:120], color)
    for issue in timeline.issues:
        if issue.time is not None and issue.level != "info":
            where = f" [{issue.track}]" if issue.track else ""
            n = _marker(w, n, issue.time, Fraction(0), f"REVIEW{where}: {issue.message}"[:160],
                        _color((230, 60, 40) if issue.level == "error" else (235, 160, 40)))


def _marker(w, n, start, length, name, color):
    region = int(length > 0)
    w.line(f"MARKER {n} {_n(start)} {_q(name)} {region} {color} 1 B {_guid()} 0")
    if region:
        w.line(f"MARKER {n} {_n(start + length)} \"\" 1")
    return n + 1


class _Writer:
    def __init__(self):
        self.lines, self.depth = [], 0

    def line(self, text):
        self.lines.append("  " * self.depth + text)

    def open(self, text):
        self.line("<" + text)
        self.depth += 1

    def close(self):
        self.depth -= 1
        self.line(">")

    def source(self, kind, path):
        self.open(f"SOURCE {kind}")
        self.line(f"FILE {_q(path)}")
        self.close()

    def envelope(self, name, points):
        if not points:
            return
        self.open(name)
        self.line("EGUID " + _guid())
        self.line("ACT 1 -1")
        self.line("VIS 1 1 1")
        self.line("LANEHEIGHT 0 0")
        self.line("ARM 0")
        self.line("DEFSHAPE 0 -1 -1")
        for t, v in points:
            self.line(f"PT {_n(t)} {_n(v)} 0")
        self.close()


def _n(x):
    """Enough digits that a 24 h position is still exact to a fraction of a sample."""
    text = f"{float(x):.14f}".rstrip("0").rstrip(".")
    return "0" if text in ("", "-0") else text


def _q(text):
    text = str(text).replace("\r", " ").replace("\n", " ")
    for quote in ('"', "'", "`"):
        if quote not in text:
            return quote + text + quote
    return '"' + text.replace('"', "'") + '"'


def _color(rgb):
    return 0x1000000 | rgb[0] | rgb[1] << 8 | rgb[2] << 16


def _guid():
    return "{" + str(uuid.uuid4()).upper() + "}"


def _relative(path, base):
    try:
        relative = os.path.relpath(path, base)
    except ValueError:
        return path
    return path if relative.startswith("..") else relative
