"""Several microphones in one scene, against voices whose clean version is known.  python -m pytest tests"""
import os
from fractions import Fraction as F

import numpy as np
import pytest
import soundfile as sf

from docpost import dialogue
from docpost.model import Clip, Media, Source, Timeline, Track
from docpost.render import read_clip
from test_dialogue import SR, room, voice  # noqa: F401

# Who talks when, in seconds: A alone, B alone, both at once, nobody, then C, who has the quietest recording.
TURNS = {"A": [(1, 9), (19, 25)], "B": [(10, 18), (19, 25)], "C": [(28, 38)]}
LENGTH = 40
GAINS = {"A": 0.5, "B": 1.0, "C": 0.2}         # nobody sets three recorders alike


def later(x, metres):
    n = round(metres / 343 * SR)
    return np.concatenate([np.zeros(n, np.float32), x[:len(x) - n]])


def scene(voice, folder, others=0.3, names="ABC", echo=True):
    talk = np.concatenate([voice[a:b] for a, b in _speech_parts(voice)])
    said, at = {}, 0
    for name, turns in TURNS.items():
        said[name] = np.zeros(LENGTH * SR, np.float32)
        for a, b in turns:
            n = (b - a) * SR
            piece = np.roll(talk, -at)[:n]
            at += n + 7 * SR
            said[name][a * SR:b * SR] = piece * (1.0 if name == "A" else 0.9)
    media, tracks = {}, []
    for i, me in enumerate(names):
        x = said[me].copy()
        for k, other in enumerate("ABC"):
            if other != me:
                x += others * later(said[other], 1.2 + 0.5 * abs(i - k))
                if echo:
                    x += others * 0.4 * later(said[other], 4.1 + i + 0.7 * k) + others * 0.25 * later(said[other], 7.3 + 1.3 * i)
        x = (x + room(len(x), -52, i + 1)) * GAINS[me]
        path = os.path.join(folder, f"{me}.wav")
        sf.write(path, x, SR, subtype="PCM_24")
        media[me] = Media(me, f"{me}.wav", sample_rate=SR, channels=1, bits=24, path=path, source_path=path, duration=F(LENGTH))
        tracks.append(Track(f"Lav {me}", i + 1, [Clip(F(0), F(LENGTH), F(0), [Source(me, 0)], role="DX", confidence=1.0)]))
    return Timeline("Scene", fps=F(25), length=F(LENGTH), media=media, tracks=tracks)


def _speech_parts(voice):
    loud = np.sqrt(np.square(voice[:len(voice) // 2400 * 2400]).reshape(-1, 2400).mean(axis=1)) > 0.003
    edges = np.flatnonzero(np.diff(np.concatenate([[0], loud.astype(int), [0]])))
    return [(a * 2400, b * 2400) for a, b in zip(edges[::2], edges[1::2])]


def levels(edited):
    """dB of each microphone's gain line in tenths of a second."""
    t = np.arange(LENGTH * 10) / 10 + 0.05
    out = {}
    for track in edited.tracks:
        c = next(c for c in track.clips if track.name.startswith("Lav"))
        g = np.interp(t, [float(a) for a, _ in c.envelope], [v for _, v in c.envelope]) if c.envelope else np.ones(len(t))
        out[track.name[-1]] = 20 * np.log10(g)
        if track.name[-1:] == "C":
            break
    return t, out


@pytest.mark.parametrize("others, echo", [(0.3, False), (0.3, True), (0.15, True), (0.6, True)])
def test_the_right_microphone_is_open(voice, tmp_path, others, echo):  # noqa: F811
    edited, result = dialogue.work(scene(voice, str(tmp_path), others, echo=echo), str(tmp_path / "out" / "Media" / "Speech"))
    t, dB = levels(edited)
    assert result.closed == 3
    for me, turns in TURNS.items():
        mine = np.zeros(len(t), bool)
        for a, b in turns:
            mine |= (t > a + 0.1) & (t < b - 0.3)
        others_talk = np.zeros(len(t), bool)
        for other in TURNS:
            for a, b in TURNS[other]:
                if other != me:
                    others_talk |= (t > a + 1) & (t < b - 0.6)
        lost = (dB[me][mine] < -8).mean()
        shut = (dB[me][others_talk & ~mine] < -8).mean()
        print(me, f"own lost {lost:.3f}  others shut {shut:.3f}")
        assert lost < 0.02 and shut > 0.9, me


def test_levels_follow_the_own_voice(voice, tmp_path):  # noqa: F811
    """C's recording is 14 dB quieter, and hears the others first: neither may decide how loud C becomes."""
    edited, result = dialogue.work(scene(voice, str(tmp_path)), str(tmp_path / "out" / "Media" / "Speech"))
    assert max(result.after["DX"]) - min(result.after["DX"]) < 1.5
    # What is heard in all: one voice at a time, not three.
    x = sum(read_clip(edited, tr.clips[0], SR)[:, 0][:LENGTH * SR - SR] for tr in edited.tracks[:3])
    loud = [20 * np.log10(np.sqrt(np.mean(x[a * SR:b * SR] ** 2))) for a, b in ((2, 8), (11, 17), (29, 37))]
    print("levels", loud)
    assert max(loud) - min(loud) < 3


def test_two_places_are_left_alone(voice, tmp_path):  # noqa: F811
    """Two recordings that never hear each other are not one scene, also when both talk."""
    edited, result = dialogue.work(scene(voice, str(tmp_path), others=0.0), str(tmp_path / "out" / "Media" / "Speech"))
    assert result.closed == 0 and all(not c.mute for tr in edited.tracks for c in tr.clips)


def test_a_scene_of_different_clips(voice, tmp_path):  # noqa: F811
    """The editor cut each microphone somewhere else, off the grid."""
    t = scene(voice, str(tmp_path))
    c = t.tracks[1].clips[0]
    t.tracks[1].clips = [Clip(F(937, 100), F(1213, 100), F(937, 100), c.sources, role="DX", confidence=1.0)]
    edited, result = dialogue.work(t, str(tmp_path / "out" / "Media" / "Speech"))
    b, a = edited.tracks[1].clips[0], edited.tracks[0].clips[0]

    def gain(clip, at):
        if not clip.envelope:
            return 0.0
        g = np.interp(at - float(clip.start), [float(v) for v, _ in clip.envelope], [v for _, v in clip.envelope])
        return 20 * np.log10(g)
    assert gain(a, 14) < -8 < gain(b, 14) and gain(a, 5) > -8
