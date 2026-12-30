"""Real exports, checked in REAPER: their missing audio is replaced by noise, then REAPER's render is compared
with a mix made by the engine's own renderer.

    python tests/substitute.py <LibAAF checkout>/test <work folder> <name> [name ...]
"""
import os
import shutil
import sys
from fractions import Fraction
from math import floor

import numpy as np
import soundfile as sf
from scipy.signal import butter, sosfilt

sys.path[:0] = [os.path.dirname(os.path.dirname(os.path.abspath(__file__))), os.path.dirname(os.path.abspath(__file__))]
from docpost import media, roles, rpp  # noqa: E402
from docpost.aaf_reader import read_aaf  # noqa: E402
from docpost.render import mixdown  # noqa: E402
from reaper_render import difference, render  # noqa: E402


def main(corpus, work, names):
    bad = 0
    for name in names:
        folder = os.path.join(work, name)
        shutil.rmtree(folder, ignore_errors=True)
        os.makedirs(folder)
        aaf = shutil.copy(os.path.join(corpus, "aaf", name + ".aaf"), folder)
        t = read_aaf(aaf)
        # Some sequences start hours in; keep the fraction of a second but not the hours of silence.
        first = Fraction(floor(min(c.start for _, c in t.clips())))
        for track, c in t.clips():
            c.start -= first
        for track in t.tracks:
            track.pan_envelope = [(a - first, v) for a, v in track.pan_envelope]
            track.envelope = [(a - first, v) for a, v in track.envelope]
        t.length = max(c.end for _, c in t.clips())
        need = {}
        for _, c in t.clips():
            for s in c.sources:
                need[s.media] = max(need.get(s.media, 0), float(c.offset + c.length * c.rate) + 0.5)
        for i, (key, seconds) in enumerate(need.items()):
            m = t.media[key]
            if m.embedded:
                continue
            sr = m.sample_rate if m.sample_rate >= 8000 else 48000
            data = np.random.default_rng(i).normal(0, 0.05, (int(seconds * sr), max(1, m.channels)))
            m.urls, m.original_urls, m.name = [], [], f"substitute {i}.wav"
            # Below 6 kHz, so that only edits and levels are compared, not two sample rate converters.
            data = sosfilt(butter(8, 6000 if sr > 16000 else sr / 4, fs=sr, output="sos"), data, axis=0)
            sf.write(os.path.join(folder, m.name), data, sr, subtype="PCM_24")
        media.prepare(t, aaf, os.path.join(folder, "Doc Post", "Media"))
        project = os.path.join(folder, "Doc Post", name + ".rpp")
        rpp.write(t, project)
        # Measured: REAPER starts a file on a whole source sample and an item on a whole output sample
        # (under 0.05 ms). Do the same here, so that anything larger shows up.
        for _, c in t.clips():
            sr = t.media[c.sources[0].media].sample_rate
            c.offset = Fraction(round(c.offset * sr), sr)
        want = mixdown(t, 48000)
        got = render(project, len(want) / 48000)
        lag, residual = difference(got, want)
        worst_lag = worst_level = 0.0
        for _, c in t.clips():
            a, b = round(float(c.start) * 48000), round(float(c.end) * 48000)
            x, y = got[a:b].sum(axis=1), want[a:b].sum(axis=1)
            if b - a < 4800 or np.sqrt(np.mean(y ** 2)) < 1e-6:
                continue
            level = 10 * np.log10((np.mean(x ** 2) + 1e-18) / np.mean(y ** 2))
            worst_level = max(worst_level, abs(level))
            worst_lag = max(worst_lag, abs(difference(got[a:b], want[a:b])[0]) / 48)
        fine = residual < -40 or (worst_lag <= 0.1 and worst_level <= 0.1)
        bad += not fine
        print(f"{'ok  ' if fine else 'FAIL'} {name}: clips within {worst_lag:.3f} ms and {worst_level:.2f} dB, "
              f"difference of the whole {residual:.0f} dB")
    return bad


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2], sys.argv[3:]))
