"""Reads the audio timeline of an AAF exported by Premiere, Media Composer, Resolve or Pro Tools."""
from __future__ import annotations

from copy import copy
from dataclasses import dataclass
from fractions import Fraction

import aaf2
from aaf2 import components as C
from aaf2 import mobs as M

from .model import ONE, ZERO, Clip, Marker, Media, Source, Timeline, Track

# Operation and parameter ids from the AAF specification. Names can't be used: Pro Tools leaves them empty.
OP_GAIN = "9d2ea894-0968-11d3-8a38-0050040ef7d2"
OP_PAN = "9d2ea893-0968-11d3-8a38-0050040ef7d2"
OP_COMBINER = "6b46dd7a-132d-4856-ab21-8b751d8462ec"
OP_WARP = "f1db0f27-8d64-11d3-80df-006008143e6f"
OP_MOTION = "9d2ea890-0968-11d3-8a38-0050040ef7d2"
PARAM_AMPLITUDE = "e4962321-2267-11d3-8a4c-0050040ef7d2"
PARAM_AVID_CLIP_GAIN = "47c00f7d-fb55-11d3-9ff7-0004ac969f50"
PARAM_PAN = "e4962322-2267-11d3-8a4c-0050040ef7d2"
PARAM_SPEED = "72559a80-24d7-11d3-8a50-0050040ef7d2"
PARAM_LEVEL = "e4962320-2267-11d3-8a4c-0050040ef7d2"
PARAM_AVID_CURVE = "8134fc48-3bd6-4904-9520-7a6360cc7127"

# Descriptors that describe a tape or an import rather than a file that can be played
NOT_FILES = ("ImportDescriptor", "TapeDescriptor", "FilmDescriptor", "RecordingDescriptor", "AuxiliaryDescriptor",
             "CDCIDescriptor", "RGBADescriptor")


class AafError(Exception):
    """The file can't be used; the message is meant for the person running the tool."""


def read_aaf(path: str) -> Timeline:
    try:
        f = aaf2.open(path, "r")
    except Exception as e:
        raise AafError(f"This file can't be opened as an AAF: {e}") from e
    with f:
        return _Reader(f).read()


def _frac(value) -> Fraction:
    return Fraction(value.numerator, value.denominator) if hasattr(value, "numerator") else Fraction(str(value))


def _prop(obj, name, default=None):
    try:
        prop = obj.get(name)
        value = prop.value if prop is not None else None
    except Exception:
        return default
    return default if value is None else value


@dataclass
class _Ctx:
    """What surrounds the segment being walked."""
    rate: Fraction                  # edit units per second
    track: Track
    depth: int = 0
    in_bin_clip: bool = False       # inside a Media Composer subclip, whose gain is already in the sequence


class _Reader:
    def __init__(self, f):
        self.f = f
        self.t = Timeline()
        self.mobs = {m.mob_id: m for m in f.content.mobs}
        self.reported = set()

    # --- structure -----------------------------------------------------------------------------

    def read(self) -> Timeline:
        comp = self._composition()
        self.t.name = comp.name or ""
        self.t.application = self._application()
        self._timecode(comp)
        number = 0
        for slot in comp.slots:
            if not hasattr(slot, "edit_rate"):
                continue
            kind = self._kind(slot)
            if kind == "sound":
                number += 1
                self._track(slot, number)
            elif kind == "picture":
                self._check_picture(slot)
            self._markers(slot)
        if not self.t.tracks:
            raise AafError("This AAF has no audio tracks.")
        self.t.length = max([self.t.length] + [c.end for _, c in self.t.clips()])
        return self.t

    def _composition(self):
        comps = list(self.f.content.compositionmobs())
        top = [m for m in comps if "TopLevel" in str(m.usage or "")]
        if not top:
            used = set()
            for m in comps:
                for slot in m.slots:
                    self._collect_refs(slot.segment, used)
            top = [m for m in comps if m.mob_id not in used]
        if not top:
            raise AafError("This AAF has no sequence in it.")
        if len(top) > 1:
            top.sort(key=lambda m: -sum(1 for s in m.slots if self._kind(s) == "sound"))
            self.t.add_issue("warning", "several-sequences",
                             f"The AAF holds {len(top)} sequences. Used \"{top[0].name}\".")
        return top[0]

    def _collect_refs(self, seg, used, depth=0):
        if seg is None or depth > 30:
            return
        if isinstance(seg, C.SourceClip):
            used.add(seg.mob_id)
        for child in list(getattr(seg, "components", None) or []) + list(getattr(seg, "segments", None) or []):
            self._collect_refs(child, used, depth + 1)

    def _application(self):
        try:
            ident = list(self.f.header["IdentificationList"].value)[-1]
            return " ".join(str(_prop(ident, k, "")) for k in ("CompanyName", "ProductName")).strip()
        except Exception:
            return ""

    @staticmethod
    def _kind(slot):
        """sound, picture, timecode or other. Media Composer's master fader is "other"."""
        name = str(getattr(slot, "media_kind", "") or "").replace("DataDef_", "").lower()
        if name in ("sound", "legacysound"):
            return "sound"
        if name in ("picture", "legacypicture", "picturewithmatte"):
            return "picture"
        return "timecode" if "timecode" in name else "other"

    def _timecode(self, comp):
        found = []
        picture_rate = sound_rate = None
        for slot in comp.slots:
            if not hasattr(slot, "edit_rate"):
                continue
            rate, kind = _frac(slot.edit_rate), self._kind(slot)
            if kind == "picture" and picture_rate is None:
                picture_rate = rate
            if kind == "sound" and sound_rate is None:
                sound_rate = rate
            seg = slot.segment
            if isinstance(seg, C.Sequence):
                seg = next((c for c in seg.components if isinstance(c, C.Timecode)), None)
            if isinstance(seg, C.Timecode):
                found.append((_prop(slot, "PhysicalTrackNumber", 99) or 99, len(found), rate, seg))
        if found:
            _, _, rate, tc = min(found, key=lambda x: (x[0], x[1]))
            self.t.tc_start = int(tc.start)
            self.t.drop = bool(_prop(tc, "Drop", False))
            nominal = int(tc.fps)
            # The slot rate is exact (30000/1001); the timecode only knows "30".
            self.t.fps = rate if rate < 1000 and round(rate) == nominal else Fraction(nominal)
        elif picture_rate or (sound_rate and sound_rate < 1000):
            self.t.fps = picture_rate or sound_rate
            self.t.add_issue("warning", "no-timecode", "The AAF has no start timecode. Starting at 00:00:00:00.")
        else:
            self.t.add_issue("warning", "no-timecode",
                             "The AAF states neither timecode nor frame rate. Assuming 25 fps from 00:00:00:00.")

    def _check_picture(self, slot):
        rate = _frac(slot.edit_rate)
        if rate < 1000 and rate != self.t.fps:
            self.t.add_issue("warning", "picture-rate",
                             f"Picture runs at {float(rate):.3f} fps but the timecode at {float(self.t.fps):.3f} fps.")
        length = getattr(slot.segment, "length", None)
        if length:
            self.t.length = max(self.t.length, Fraction(length) / rate)

    # --- tracks --------------------------------------------------------------------------------

    def _track(self, slot, number):
        track = Track(name=(slot.name or "").strip() or f"A{number}", number=number)
        for tag in _prop(slot, "TimelineMobAttributeList", []) or []:
            if tag.name == "AudioMixerCompMute":
                track.mute = bool(tag.value)
            elif tag.name == "AudioMixerCompSolo":
                track.solo = bool(tag.value)
        rate = _frac(slot.edit_rate)
        seg = slot.segment
        # Pan and fader level that apply to the whole track wrap its sequence.
        while isinstance(seg, C.OperationGroup) and self._wraps_track(seg):
            self._track_effect(seg, track, rate)
            seg = list(seg.segments)[0]
        track.clips = self._walk(seg, ZERO, _Ctx(rate, track))
        track.clips.sort(key=lambda c: c.start)
        self.t.tracks.append(track)

    @staticmethod
    def _wraps_track(op):
        segs = list(op.segments)
        return len(segs) == 1 and isinstance(segs[0], (C.Sequence, C.OperationGroup)) \
            and str(op.operation.auid) in (OP_GAIN, OP_PAN)

    def _track_effect(self, op, track, rate):
        length = Fraction(op.length or 0) / rate
        if str(op.operation.auid) == OP_PAN:
            value, points = self._level(op, (PARAM_PAN,), length, default=0.5)
            track.pan = value * 2 - 1
            track.pan_envelope = [(t, v * 2 - 1) for t, v in points]
        else:
            value, points = self._level(op, (PARAM_AMPLITUDE, PARAM_AVID_CLIP_GAIN), length)
            track.gain *= value
            track.envelope = points

    # --- segments ------------------------------------------------------------------------------

    def _walk(self, seg, start: Fraction, ctx: _Ctx) -> list[Clip]:
        """Clips of a segment whose first edit unit sits at `start` seconds."""
        if seg is None or isinstance(seg, C.Filler):
            return []
        if ctx.depth > 40:
            raise AafError("The sequence is nested too deeply to read.")
        ctx = copy(ctx)
        ctx.depth += 1
        if isinstance(seg, C.Sequence):
            return self._sequence(seg, start, ctx)
        if isinstance(seg, C.SourceClip):
            return self._source_clip(seg, start, ctx)
        if isinstance(seg, C.OperationGroup):
            return self._operation(seg, start, ctx)
        if isinstance(seg, C.Selector):
            return self._selector(seg, start, ctx)
        if isinstance(seg, C.NestedScope):
            slots = list(_prop(seg, "Slots", []) or [])
            return self._walk(slots[-1], start, ctx) if slots else []
        if isinstance(seg, (C.Timecode, C.EdgeCode)):
            return []
        self._report("warning", "unknown-segment", f"{type(seg).__name__} was not converted.", start, ctx)
        return []

    def _sequence(self, seq, start, ctx):
        out, pos = [], Fraction(0)       # pos in edit units
        previous: list[Clip] = []
        pending = None                   # transition waiting for the segment after it
        for comp in seq.components:
            if isinstance(comp, C.Transition):
                # A transition overlaps the end of what came before and the start of what follows.
                length = Fraction(comp.length or 0)
                shape = self._fade_shape(comp)
                seconds = length / ctx.rate
                for clip in previous:
                    clip.fade_out, clip.fade_out_shape = min(seconds, clip.length), shape
                pos -= length
                pending = (seconds, shape)
                previous = []
                continue
            here = self._walk(comp, start + pos / ctx.rate, ctx)
            if pending:
                at = start + pos / ctx.rate
                for clip in here:
                    if clip.start == at:
                        clip.fade_in, clip.fade_in_shape = min(pending[0], clip.length), pending[1]
                pending = None
            pos += Fraction(comp.length or 0)
            at = start + pos / ctx.rate
            previous = [c for c in here if c.end == at]
            out += here
        return out

    @staticmethod
    def _fade_shape(transition):
        op = _prop(transition, "OperationGroup")
        for p in (op.parameters if op is not None else []):
            if str(p.auid) == PARAM_AVID_CURVE:
                return "power" if int(p.value) == 1 else "linear"
            if str(p.auid) == PARAM_LEVEL:
                name = str(getattr(getattr(p, "interpolation", None), "name", "") or "").lower()
                if "power" in name:
                    return "power"
                if "log" in name:
                    return "log"
        return "linear"

    def _selector(self, sel, start, ctx):
        """Media Composer writes a muted clip as selected silence with the clip as the alternate."""
        chosen = _prop(sel, "Selected")
        if chosen is not None and not isinstance(chosen, C.Filler):
            return self._walk(chosen, start, ctx)
        out = []
        for alt in _prop(sel, "Alternates", []) or []:
            out += self._walk(alt, start, ctx)
        for clip in out:
            clip.mute = True
        return out

    def _operation(self, op, start, ctx):
        auid = str(op.operation.auid) if op.operation else ""
        segs = list(op.segments)
        length = Fraction(op.length or 0) / ctx.rate
        if auid == OP_COMBINER:
            return self._combine([self._walk(s, start, ctx) for s in segs], start, length, ctx)
        if not segs:
            return []
        if auid in (OP_WARP, OP_MOTION):
            return self._warp(op, segs[0], start, length, ctx)
        inner = self._walk(segs[0], start, ctx)
        if len(inner) == 1 and length:
            inner[0].length = length     # the operation decides how much is used
        if auid == OP_GAIN:
            if not ctx.in_bin_clip:
                gain, points = self._level(op, (PARAM_AMPLITUDE, PARAM_AVID_CLIP_GAIN), length)
                self._apply_gain(inner, gain, points, start)
        elif auid == OP_PAN:
            value, points = self._level(op, (PARAM_PAN,), length, default=0.5)
            if points or abs(value - 0.5) > 1e-6:
                self._clip_pan(value, points, ctx, start)
        else:
            name = (op.operation.name if op.operation else "") or "unnamed effect"
            self._report("warning", "effect", f"Effect \"{name}\" was not converted. The clip plays without it.",
                         start, ctx)
        return inner

    def _clip_pan(self, value, points, ctx, start):
        """Premiere stores a track's pan on each clip."""
        track = ctx.track
        pan = value * 2 - 1
        if not points and (track.pan == pan or (track.pan == 0 and not track.clips and not track.pan_envelope)):
            track.pan = pan
        else:
            self._report("warning", "clip-pan", f"Clip pan {pan:+.2f} was not converted.", start, ctx)

    @staticmethod
    def _apply_gain(clips, gain, points, start):
        for clip in clips:
            clip.gain *= gain
            if not points:
                continue
            if clip.envelope:            # two envelopes on one clip: multiply them point by point
                times = sorted({t for t, _ in clip.envelope} | {t + start - clip.start for t, _ in points})
                shifted = [(t + start - clip.start, v) for t, v in points]
                clip.envelope = [(t, _at(clip.envelope, t) * _at(shifted, t)) for t in times]
            else:
                clip.envelope = [(t + start - clip.start, v) for t, v in points]

    def _level(self, op, ids, length, default=1.0):
        """Constant level and envelope points (seconds from the operation's start)."""
        value, points = default, []
        found = False
        for p in op.parameters:
            if str(p.auid) not in ids:
                continue
            found = True
            if hasattr(p, "pointlist"):
                pts = [(Fraction(str(pt.time)) if not hasattr(pt.time, "numerator") else _frac(pt.time),
                        float(pt.value)) for pt in p.pointlist]
                if not pts:
                    continue
                if max(v for _, v in pts) - min(v for _, v in pts) < 1e-6:
                    value = pts[0][1] if default != 1.0 else value * pts[0][1]
                else:
                    points = [(t * length, v) for t, v in pts]
            else:
                v = float(_frac(p.value))
                value = v if default != 1.0 else value * v
        return (value, points) if found else (default, [])

    def _combine(self, inputs, start, length, ctx):
        """Audio Channel Combiner: one input per channel, all with the same edits."""
        inputs = [i for i in inputs if i]
        if not inputs:
            return []
        first = inputs[0]
        for other in inputs[1:]:
            if len(other) != len(first):
                self._report("warning", "combiner", "Channels of a multichannel clip are edited differently. "
                             "Only the first was used.", start, ctx)
                return first
            for a, b in zip(first, other):
                a.sources += b.sources
        if len(first) == 1 and length:
            first[0].length = length     # Resolve writes shorter inputs than the combined clip
        return first

    def _warp(self, op, seg, start, length, ctx):
        """Speed change, or a clip whose own frame rate differs from the sequence."""
        ratio = ONE
        for p in op.parameters:
            if str(p.auid) == PARAM_SPEED:
                if hasattr(p, "pointlist"):
                    self._report("warning", "variable-speed", "Variable speed was not converted. "
                                 "The clip plays at normal speed.", start, ctx)
                else:
                    ratio = _frac(p.value)
        inner_ctx = copy(ctx)
        native = self._native_rate(seg)
        if native:
            inner_ctx.rate = native
        clips = self._walk(seg, start, inner_ctx)
        rate = abs(ctx.rate / inner_ctx.rate / ratio) if ratio else ONE
        if ratio < 0:
            self._report("warning", "reverse", "Reversed clip was not reversed.", start, ctx)
        for clip in clips:
            clip.start = start + (clip.start - start) / rate
            clip.length = clip.length / rate
            clip.rate = clip.rate * rate
            if clip.end > start + length:
                clip.length = start + length - clip.start
        clips = [c for c in clips if c.length > 0]
        if clips and rate == ONE and len(clips) == 1:
            clips[0].length = length
        if rate != ONE:
            self._report("warning", "speed", f"Clip plays at {float(rate) * 100:.1f}% speed.", start, ctx)
        return clips

    def _native_rate(self, seg):
        while isinstance(seg, C.Sequence):
            seg = next((c for c in seg.components if isinstance(c, C.SourceClip)), None)
        if isinstance(seg, C.SourceClip):
            slot = self._slot(seg)
            if slot is not None and hasattr(slot, "edit_rate"):
                rate = _frac(slot.edit_rate)
                return rate if rate < 1000 else None
        return None

    # --- sources -------------------------------------------------------------------------------

    def _slot(self, clip):
        mob = self.mobs.get(clip.mob_id)
        if mob is None:
            return None
        return next((s for s in mob.slots if s.slot_id == clip.slot_id), None)

    def _source_clip(self, clip, start, ctx):
        length = Fraction(clip.length or 0) / ctx.rate
        offset = Fraction(clip.start or 0) / ctx.rate
        mob = self.mobs.get(clip.mob_id)
        if mob is None:
            if clip.mob_id is None or int(getattr(clip.mob_id, "int", 0) or 0) == 0:
                return []
            self._report("error", "broken-reference", "A clip points to media the AAF does not describe.", start, ctx)
            return []
        slot = self._slot(clip)
        if slot is None or not hasattr(slot, "edit_rate"):
            self._report("error", "broken-reference", f"\"{mob.name}\" has no matching audio in the AAF.", start, ctx)
            return []
        rate = _frac(slot.edit_rate)
        offset += Fraction(_prop(slot, "Origin", 0) or 0) / rate
        if isinstance(mob, M.SourceMob):
            return self._file(mob, slot, start, length, offset, ctx)

        inner = copy(ctx)
        inner.rate = rate
        nested = isinstance(mob, M.CompositionMob)
        usage = str(getattr(mob, "usage", "") or "")
        if nested and ("SubClip" in usage or "AdjustedClip" in usage):
            inner.in_bin_clip = True
        elif nested:
            self._report("warning", "nested", f"Nested sequence \"{mob.name}\" was opened into its clips.", start, ctx)
        # Lay the referenced material out so that `offset` lands on `start`, then keep the window.
        found = self._walk(slot.segment, start - offset, inner)
        out = []
        for c in found:
            if c.end <= start or c.start >= start + length:
                # Some programs state a master clip a frame or so short; the file itself decides later.
                if not (len(found) == 1 and not nested):
                    continue
            out.append(self._window(c, start, length, extend=len(found) == 1 and not nested))
        for c in out:
            if mob.name and (not nested or not c.name or inner.in_bin_clip):
                c.name = mob.name
        return out

    @staticmethod
    def _window(c, start, length, extend):
        begin = start if extend else max(c.start, start)
        end = start + length if extend else min(c.end, start + length)
        shift = begin - c.start
        c.offset += shift * c.rate
        if c.envelope and shift:
            c.envelope = [(t - shift, v) for t, v in c.envelope]
        if begin > c.start:
            c.fade_in = max(ZERO, c.fade_in - shift)
        if end < c.end:
            c.fade_out = max(ZERO, c.fade_out - (c.end - end))
        c.start, c.length = begin, end - begin
        return c

    def _file(self, mob, slot, start, length, offset, ctx):
        media = self._media(mob)
        if media is None:
            self._report("error", "no-file", f"\"{mob.name}\" does not lead to an audio file.", start, ctx)
            return []
        channel = self._channel(mob, slot, media)
        return [Clip(start=start, length=length, offset=offset, sources=[Source(media.key, channel)],
                     name=mob.name or media.name)]

    def _channel(self, mob, slot, media):
        slots = [s for s in mob.slots if self._kind(s) == "sound"]
        if media.channels == 1:
            return 1
        number = _prop(slot, "PhysicalTrackNumber", 0) or 0
        if not number and slot in slots:
            number = slots.index(slot) + 1
        if len(slots) == 1 and media.channels > 1 and not _prop(slot, "PhysicalTrackNumber", 0):
            return 0
        if len(slots) == 1 and media.channels > 1 and number == 1 and not self._siblings(mob, media):
            return 0                     # a single slot that stands for the whole file (embedded stereo WAV)
        return min(number or 1, media.channels) if media.channels else max(1, number)

    def _siblings(self, mob, media):
        """Resolve describes one stereo file with one source mob per channel."""
        if not media.urls:
            return False
        for other in self.f.content.sourcemobs():
            if other is not mob and other.descriptor is not None and media.urls[0] in self._locators(other):
                return True
        return False

    @staticmethod
    def _locators(mob):
        out = []
        for loc in _prop(mob.descriptor, "Locator", []) or []:
            url = _prop(loc, "URLString")
            if url:
                out.append(str(url))
        return out

    def _media(self, mob):
        desc = mob.descriptor
        # Compressed audio (MP3, AC-3, sound inside an MP4) has a descriptor pyaaf2 knows only as a plain object.
        if desc is None or type(desc).__name__ in NOT_FILES:
            return None
        if mob.essence is None and not self._locators(mob):
            return None
        key = str(mob.mob_id)
        if key in self.t.media:
            return self.t.media[key]
        m = Media(key=key, name=mob.name or "", urls=self._locators(mob), embedded=mob.essence is not None)
        summary = bytes(_prop(desc, "Summary", b"") or b"")
        m.channels, m.sample_rate, m.bits = _summary_format(summary)
        if not m.sample_rate:
            m.sample_rate = int(_frac(_prop(desc, "AudioSamplingRate", _prop(desc, "SampleRate", 0)) or 0))
        m.channels = m.channels or int(_prop(desc, "Channels", 0) or 0)
        m.bits = m.bits or int(_prop(desc, "QuantizationBits", 0) or 0)
        # Where the file was imported from: a second place to look when it is missing.
        seen, current = set(), mob
        while current is not None and current.mob_id not in seen:
            seen.add(current.mob_id)
            nxt = None
            for s in current.slots:
                if isinstance(s.segment, C.SourceClip):
                    nxt = self.mobs.get(s.segment.mob_id)
                    if nxt is not None:
                        break
            if isinstance(nxt, M.SourceMob) and nxt.descriptor is not None:
                m.original_urls += [u for u in self._locators(nxt) if u not in m.urls]
            current = nxt if isinstance(nxt, M.SourceMob) else None
        if not m.name and (m.urls or m.original_urls):
            m.name = (m.urls or m.original_urls)[0].rsplit("/", 1)[-1]
        self.t.media[key] = m
        return m

    # --- markers -------------------------------------------------------------------------------

    def _markers(self, slot):
        seg = slot.segment
        rate = _frac(slot.edit_rate)
        for comp in (getattr(seg, "components", None) or [seg]):
            if type(comp).__name__ != "DescriptiveMarker":
                continue
            color = _prop(comp, "CommentMarkerColor")
            rgb = tuple(int(color[k]) >> 8 for k in ("red", "green", "blue")) if isinstance(color, dict) else None
            name = _prop(comp, "CommentMarkerUser") or _prop(comp, "CommentMarkerUSer") or ""
            comment = str(_prop(comp, "Comment", "") or "")
            self.t.markers.append(Marker(Fraction(_prop(comp, "Position", 0) or 0) / rate,
                                         Fraction(_prop(comp, "Length", 0) or 0) / rate,
                                         str(name) or comment[:40], comment, rgb))

    def _report(self, level, code, message, time, ctx):
        mark = (code, message, time, ctx.track.name)
        if mark not in self.reported:
            self.reported.add(mark)
            self.t.add_issue(level, code, message, time, ctx.track.name)


def _at(points, t):
    """Value of a linear envelope at t; flat outside its points."""
    if t <= points[0][0]:
        return points[0][1]
    for (t0, v0), (t1, v1) in zip(points, points[1:]):
        if t <= t1:
            return v1 if t1 == t0 else v0 + (v1 - v0) * float((t - t0) / (t1 - t0))
    return points[-1][1]


def _summary_format(data: bytes):
    """(channels, sample rate, bits) from the WAV or AIFF header kept in the descriptor."""
    if data[:4] in (b"RIFF", b"RF64"):
        i = data.find(b"fmt ")
        if i > 0 and len(data) >= i + 24:
            return (int.from_bytes(data[i + 10:i + 12], "little"), int.from_bytes(data[i + 12:i + 16], "little"),
                    int.from_bytes(data[i + 22:i + 24], "little"))
    elif data[:4] == b"FORM":
        i = data.find(b"COMM")
        if i > 0 and len(data) >= i + 26:
            exponent = int.from_bytes(data[i + 16:i + 18], "big") & 0x7FFF
            mantissa = int.from_bytes(data[i + 18:i + 26], "big")
            shift = 16383 + 63 - exponent
            rate = mantissa >> shift if 0 <= shift < 64 else 0
            return int.from_bytes(data[i + 8:i + 10], "big"), rate, int.from_bytes(data[i + 14:i + 16], "big")
    return 0, 0, 0
