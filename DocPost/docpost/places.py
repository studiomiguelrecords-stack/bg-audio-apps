"""Where the film goes: loudness, peak and picture rates of a kind of television. The list is places.txt, and people may add to it."""
from __future__ import annotations

import os
from dataclasses import dataclass
from fractions import Fraction

FILE = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "places.txt")


@dataclass(frozen=True)
class Place:
    code: str
    name: str
    loudness: float
    peak: float
    rates: tuple

    def rate_for(self, fps):
        """The picture rate a film of `fps` gets here: its own when that is taken, else the one that moves most alike."""
        if fps in self.rates:
            return fps
        return max(self.rates) if fps > 40 else min(self.rates)


BUILT_IN = (Place("eu", "TV Europe", -23.0, -1.0, (Fraction(25), Fraction(50))),
            Place("us", "TV USA", -24.0, -2.0, (Fraction(30000, 1001), Fraction(60000, 1001))))


class PlaceError(Exception):
    pass


def load(path=None):
    """code -> Place. A line that can't be read is an error: guessing a channel's rules would be worse."""
    found = {p.code: p for p in BUILT_IN}
    path = path or FILE
    if not os.path.isfile(path):
        return found
    with open(path, encoding="utf-8-sig") as f:
        for number, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            try:
                code, rest = line.split("=", 1)
                name, loud, peak, rates = (x.strip() for x in rest.split(","))
                place = Place(code.strip().lower(), name, float(loud), float(peak), tuple(Fraction(r) for r in rates.split()))
                if not (place.code.isalnum() and place.code != "auto" and place.name and place.rates and -40 <= place.loudness <= -10
                        and -10 <= place.peak <= 0 and all(10 <= r <= 120 for r in place.rates)):
                    raise ValueError
            except (ValueError, ZeroDivisionError):
                raise PlaceError(f"Line {number} of places.txt can't be read: {line[:80]}") from None
            found[place.code] = place
    return found


def choose(code, fps, path=None):
    """(place, whether somebody asked for it). By itself only true NTSC rates mean American television."""
    known = load(path)
    if code and code != "auto":
        if code not in known:
            raise PlaceError(f"There is no \"{code}\" in places.txt. It has: {', '.join(known)}.")
        return known[code], True
    return known["us" if fps in (Fraction(30000, 1001), Fraction(60000, 1001)) else "eu"], False
