"""Many open microphones in one scene: at each moment only those that a voice belongs to stay open.

A lavalier also hears everybody else, later and hollow. The voice belongs to the microphone it reaches first, which
is true at any recording level. When that can't be told for certain, both stay open: too much is better than a lost line.
Every decision is a gain line on the clip, so it can be changed by hand.
"""
from __future__ import annotations

import copy
from fractions import Fraction

import numpy as np

SR = 16000
HOP = SR // 10
SIZE = 4096                     # 0.26 s are compared at a time
FARTHEST = SR // 40             # 25 ms, about 8 m between microphones
ALIKE = 0.10                    # how clear the common sound must be, 1 is identical
DOWN = 15.0                     # dB that a closed microphone goes down: the room stays, the echo goes
BEFORE, AFTER = 3, 5            # tenths of a second that a microphone opens early and closes late
SHORTEST = 8                    # tenths: it does not close for less
LEAST = 2.0                     # s together before clips count as one scene


def find(edited, clips, read, curve):
    """Sets clip.away, the seconds in which a clip's speech is somebody else's, and returns {id(clip): closed times}."""
    use = [c for t, c in clips if c.role == "DX" and not c.mute and not t.mute and not c.finished]
    closed = {}
    for scene in _scenes(use):
        closed.update(_scene(edited, scene, read, curve))
    return closed


def _scenes(clips):
    """Clips that overlap for a while, directly or through others."""
    groups = []
    for c in sorted(clips, key=lambda c: c.start):
        near = [g for g in groups if any(min(c.end, o.end) - c.start > min(LEAST, float(c.length) / 2, float(o.length) / 2) for o in g)]
        groups = [g for g in groups if not any(g is n for n in near)] + [sum(near, []) + [c]]
    return [g for g in groups if len(g) > 1]


def _spectra(x, first, count):
    window = np.hanning(SIZE).astype(np.float32)
    pad = np.pad(x, (SIZE, SIZE))
    at = (np.arange(first, first + count) * HOP + HOP // 2 - SIZE // 2 + SIZE)[:, None] + np.arange(SIZE)
    f = np.fft.rfft(pad[np.clip(at, 0, len(pad) - 1)] * window, axis=1).astype(np.complex64)
    f[:, :26] = 0                                   # below 100 Hz a room is all one sound
    return f / (np.abs(f) + 1e-9)


def _earlier(a, b):
    """For each moment 1 when the common sound reaches `a` first, -1 for `b`, 0 when there is none or it can't be told."""
    c = np.fft.irfft(a * np.conj(b), axis=1)
    # A positive place means that a is later than b.
    late_a, late_b = c[:, 4:FARTHEST].max(axis=1), c[:, -FARTHEST:-4].max(axis=1)
    same = np.maximum(c[:, :4].max(axis=1), c[:, -4:].max(axis=1))
    top = np.maximum(np.maximum(late_a, late_b), same)
    out = np.where(late_b == top, 1, np.where(late_a == top, -1, 2))
    second = np.where(out == 1, late_a, late_b)
    # Two people at once are heard in both orders: then both microphones are needed.
    return np.where((top < ALIKE) | ((out != 2) & (second > 0.65 * top)), 0, out)


def _scene(edited, scene, read, curve):
    begin = float(min(c.start for c in scene))
    n = int(np.ceil((float(max(c.end for c in scene)) - begin) * SR / HOP)) + 1
    here, talk, level = np.zeros((len(scene), n), bool), np.zeros((len(scene), n), bool), np.full((len(scene), n), -120.0)
    sound, starts = [], []
    for i, c in enumerate(scene):
        plain = copy.copy(c)
        plain.gain, plain.envelope, plain.fade_in, plain.fade_out = 1.0, [], Fraction(0), Fraction(0)
        a = round((float(c.start) - begin) * SR)
        lead = a % HOP                              # every clip is cut on the same grid
        x = np.pad(read(edited, plain, SR).mean(axis=1), (lead, 0))
        k = len(x) // HOP
        starts.append(a // HOP)
        sound.append(x)
        s = slice(starts[i], starts[i] + k)
        here[i, s] = True
        level[i, s] = 10 * np.log10(np.square(x[:k * HOP]).reshape(k, HOP).mean(axis=1) + 1e-12)
        t, p = curve(edited, c)
        if len(t):
            talk[i, s] = np.interp((np.arange(k) + 0.5) * HOP / SR - lead / SR, t, p) > 0.5
    foreign, related = np.zeros_like(talk), np.zeros(len(scene), bool)
    for first in range(0, n, 600):                  # a minute at a time, or a long scene fills the memory
        rows = {}
        for i in range(len(scene)):
            for j in range(i + 1, len(scene)):
                both = here[i, first:first + 600] & here[j, first:first + 600] & (talk[i, first:first + 600] | talk[j, first:first + 600])
                if both.sum() < 3:
                    continue
                for k in (i, j):
                    if k not in rows:
                        rows[k] = _spectra(sound[k], first - starts[k], min(600, n - first))
                order = np.zeros(len(both), int)
                order[both] = _earlier(rows[i][both], rows[j][both])
                # One moment can be wrong: its neighbours vote.
                votes = [np.convolve(order == v, np.ones(7), "same") for v in (1, -1, 2)]
                enough = np.maximum(3, 0.35 * np.convolve(both, np.ones(7), "same"))
                won = [(v >= enough) & (v > 2 * sum(w for w in votes if w is not v)) for v in votes]
                foreign[j, first:first + 600] |= both & (won[0] | won[2])       # one sound on two channels: the first plays
                foreign[i, first:first + 600] |= both & won[1]
                if sum(w[both].sum() for w in won) >= 10:
                    related[i] = related[j] = True
    if not related.any():
        return {}
    own = talk & ~foreign
    for i in range(len(scene)):                     # laughs and shouts are not speech to the detector
        if own[i].sum() >= 5:
            own[i] |= here[i] & ~foreign[i] & (level[i] > np.median(level[i][own[i]]) - 3)
    # Somebody talks, but every microphone was told that it belongs to another: the loudest keeps it.
    lost = talk.any(axis=0) & ~own.any(axis=0)
    loudest = np.where(here & talk, level, -200).argmax(axis=0)
    own[loudest[lost], np.flatnonzero(lost)] = True
    wide = np.array([_spread(o) for o in own])
    closed = {}
    for i, c in enumerate(scene):
        if not related[i]:
            continue
        others = (wide & related[:, None])[np.arange(len(scene)) != i].any(axis=0)
        shut, state = np.zeros(n, bool), False
        for k in range(n):                          # in a pause everything stays as it was
            state = False if wide[i, k] else True if others[k] else state
            shut[k] = state
        shut &= here[i]
        runs = [(a, b) for a, b in _runs(shut) if b - a >= SHORTEST]
        at = float(c.start) - begin
        c.away = [(a * HOP / SR - at, b * HOP / SR - at) for a, b in _runs(foreign[i] & ~own[i])]
        if runs:
            closed[id(c)] = [(max(0.0, a * HOP / SR - at), min(float(c.length), b * HOP / SR - at)) for a, b in runs]
    return closed


def _spread(mask):
    out = mask.copy()
    for k in range(1, BEFORE + 1):
        out[:-k] |= mask[k:]
    for k in range(1, AFTER + 1):
        out[k:] |= mask[:-k]
    return out


def _runs(mask):
    edges = np.flatnonzero(np.diff(np.concatenate([[False], mask, [False]]).astype(int)))
    return list(zip(edges[::2].tolist(), edges[1::2].tolist()))


def line(times, length, ramp=0.08):
    """[(seconds, dB)] of a microphone that is closed during `times`."""
    out = [] if times and times[0][0] <= 0 else [(0.0, 0.0)]
    for a, b in times:
        out += [(0.0, -DOWN)] if a <= 0 else [(a, 0.0), (min(a + ramp, b), -DOWN)]
        out += [(length, -DOWN)] if b >= length - ramp else [(max(b - ramp, a + ramp), -DOWN), (b, 0.0)]
    return out
