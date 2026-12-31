"""What differs between kinds of films. Few numbers on purpose: everything else follows the material."""
from __future__ import annotations

from dataclasses import dataclass, replace


@dataclass(frozen=True)
class Style:
    code: str
    name: str
    under: dict             # LU that music, effects and the DME stay below speech
    phrases: float = 1.0    # how much of the usual evening out between lines
    noise: float = 0.0      # dB, more or less noise reduction

    def treatment(self, usual):
        return replace(usual, noise_db=max(0.0, usual.noise_db + self.noise)) if usual.noise_db > 3 else usual     # archive stays


DOCUMENTARY = Style("documentary", "Documentary", {"MX": 13.0, "FX": 10.0, "DME": 13.0})
STYLES = {s.code: s for s in (
    DOCUMENTARY,
    # Fast cuts and busy places: lines closer together, a little cleaner, music further forward.
    Style("reality", "Reality", {"MX": 10.0, "FX": 9.0, "DME": 11.0}, 1.25, 1.0),
    # A whisper should stay one, and a place should be heard.
    Style("film", "Film", {"MX": 12.0, "FX": 8.0, "DME": 13.0}, 0.4, -2.0))}
