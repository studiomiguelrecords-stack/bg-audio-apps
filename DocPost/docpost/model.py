"""Timeline model shared by every stage. Times are exact fractions of a second."""
from __future__ import annotations

import re
from dataclasses import dataclass, field
from fractions import Fraction

ZERO = Fraction(0)
ONE = Fraction(1)


@dataclass
class Media:
    """One audio file the timeline refers to."""
    key: str
    name: str = ""
    urls: list[str] = field(default_factory=list)      # locations stored in the AAF
    original_urls: list[str] = field(default_factory=list)  # files it was imported from
    embedded: bool = False
    sample_rate: int = 0
    channels: int = 0
    bits: int = 0
    path: str = ""          # playable file, filled in by the media stage
    source_path: str = ""   # the editor's file it came from
    duration: Fraction = ZERO


@dataclass
class Source:
    media: str              # Media.key
    channel: int            # 1-based channel in that file, 0 = all


@dataclass
class Clip:
    start: Fraction         # from the start of the sequence
    length: Fraction
    offset: Fraction        # into the source file
    sources: list[Source] = field(default_factory=list)   # one per output channel
    name: str = ""
    gain: float = 1.0
    envelope: list[tuple[Fraction, float]] = field(default_factory=list)  # seconds from clip start
    fade_in: Fraction = ZERO
    fade_out: Fraction = ZERO
    fade_in_shape: str = "linear"
    fade_out_shape: str = "linear"
    rate: Fraction = ONE
    mute: bool = False
    role: str = "?"
    confidence: float = 0.0
    reason: str = ""
    finished: bool = False  # sound that is mixed already: only touched lightly, as a whole

    @property
    def end(self) -> Fraction:
        return self.start + self.length


@dataclass
class Track:
    name: str
    number: int
    clips: list[Clip] = field(default_factory=list)
    gain: float = 1.0
    envelope: list[tuple[Fraction, float]] = field(default_factory=list)
    pan: float = 0.0        # -1 left .. 1 right
    pan_envelope: list[tuple[Fraction, float]] = field(default_factory=list)
    mute: bool = False
    solo: bool = False


@dataclass
class Marker:
    start: Fraction
    length: Fraction
    name: str
    comment: str = ""
    color: tuple[int, int, int] | None = None


@dataclass
class Issue:
    """Something a person should look at. level: error, warning or info."""
    level: str
    code: str
    message: str
    time: Fraction | None = None
    track: str = ""
    detail: str = ""        # the name or number to show next to the translated text


@dataclass
class Timeline:
    name: str = ""
    application: str = ""
    fps: Fraction = Fraction(25)
    drop: bool = False
    tc_start: int = 0       # frames
    length: Fraction = ZERO
    tracks: list[Track] = field(default_factory=list)
    markers: list[Marker] = field(default_factory=list)
    media: dict[str, Media] = field(default_factory=dict)
    issues: list[Issue] = field(default_factory=list)

    @property
    def start_seconds(self) -> Fraction:
        return Fraction(self.tc_start) / self.fps

    def clips(self):
        for track in self.tracks:
            for clip in track.clips:
                yield track, clip

    def add_issue(self, level, code, message, time=None, track="", detail=None):
        if detail is None:
            quoted = re.search(r'"([^"]+)"', message)
            detail = quoted[1] if quoted else ""
        self.issues.append(Issue(level, code, message, time, track, str(detail)))

    def timecode(self, seconds: Fraction) -> str:
        return frames_to_tc(self.tc_start + round(seconds * self.fps), self.fps, self.drop)


def frames_to_tc(frames: int, fps: Fraction, drop: bool = False) -> str:
    """Timecode label of a frame count; handles 29.97 and 59.94 drop-frame."""
    nominal = max(1, round(fps))
    frames = max(0, int(frames))
    if drop and nominal % 30 == 0:
        skip = nominal // 15
        per_minute = nominal * 60 - skip
        per_ten = per_minute * 10 + skip
        tens, rest = divmod(frames, per_ten)
        frames += skip * 9 * tens
        if rest >= nominal * 60:
            frames += skip * ((rest - nominal * 60) // per_minute + 1)
    seconds, ff = divmod(frames, nominal)
    sep = ";" if drop else ":"
    return f"{seconds // 3600:02d}:{seconds // 60 % 60:02d}:{seconds % 60:02d}{sep}{ff:02d}"
