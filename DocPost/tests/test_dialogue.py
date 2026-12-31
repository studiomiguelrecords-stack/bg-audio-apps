"""Cleaning, levels and room tone, measured against speech whose clean version is known.  python -m pytest tests

The voices are made on the spot by Windows, or come from the folder in DOCPOST_SPEECH (WAV files).
"""
import glob
import hashlib
import os
import subprocess
import sys
from fractions import Fraction as F

import numpy as np
import pytest
import soundfile as sf
from scipy.signal import butter, resample_poly, sosfiltfilt

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from docpost import clean, dialogue  # noqa: E402
from docpost.__main__ import _speech_folder  # noqa: E402
from docpost.model import Clip, Media, Source, Timeline, Track  # noqa: E402
from docpost.render import mixdown, read_clip  # noqa: E402
from docpost.roles import SpeechDetector  # noqa: E402

SR = 48000
LINES = ["We drove north before sunrise, and nobody in the car said a word.",
         "The first letter arrived in March. My sister kept it in a kitchen drawer.",
         "Six thousand people used to work here. Today there are eleven.",
         "She asked me to stop the tape, so I stopped it, and then she told me everything.",
         "This is the last house on the street. Listen, you can still hear the river."]


@pytest.fixture(scope="session")
def voice(tmp_path_factory):
    """About 50 s of clean speech with real pauses, at 48 kHz."""
    folder = os.environ.get("DOCPOST_SPEECH", "")
    if not folder:
        folder = str(tmp_path_factory.mktemp("voices"))
        script = "Add-Type -AssemblyName System.Speech; $s = New-Object System.Speech.Synthesis.SpeechSynthesizer;" + "".join(
            f"$s.SetOutputToWaveFile('{folder}\\{i}.wav'); $s.Speak('{t}');" for i, t in enumerate(LINES)) + "$s.Dispose()"
        subprocess.run(["powershell", "-NoProfile", "-Command", script], check=True)
    parts = []
    for path in sorted(glob.glob(os.path.join(folder, "*.wav"))):
        x, sr = sf.read(path, dtype="float32", always_2d=True)
        parts += [resample_poly(x[:, 0], SR, sr) * 0.4, np.zeros(SR)]
    x = np.concatenate(parts * 3)[:50 * SR].astype(np.float32)
    assert len(x) > 20 * SR
    return x


def room(n, level_db, seed=1, tilt=0.8):
    x = np.random.default_rng(seed).normal(0, 1, n + 200)
    from scipy.signal import lfilter
    x = lfilter([1], [1, -tilt], x)[200:]
    return (x / np.sqrt(np.mean(x ** 2)) * 10 ** (level_db / 20)).astype(np.float32)


def hum(n, mains, level=0.004):
    t = np.arange(n) / SR
    return sum(level / k * np.sin(2 * np.pi * mains * k * t + k) for k in range(1, 8)).astype(np.float32)


def whole(x, treatment=clean.Treatment()):
    y, speech, found = clean.prepare(x[:, None], SR, treatment, SpeechDetector())
    noise, per, found.tone, curve = clean.analyse(y, SR, speech)
    return clean.treat(y, SR, noise, per, curve, treatment)[:, 0], speech, found


def lag(a, b):
    size = 1 << int(np.ceil(np.log2(2 * len(a))))
    c = np.fft.irfft(np.fft.rfft(a, size) * np.conj(np.fft.rfft(b, size)), size)
    k = int(np.argmax(c))
    return k - size if k > size // 2 else k


def error_db(want, got):
    a = want @ got / (want @ want)
    return 10 * np.log10(np.sum((a * want) ** 2) / np.sum((got - a * want) ** 2))


@pytest.mark.parametrize("sr", (44100, 48000, 96000))
def test_loudness_and_transform(sr):
    tone = np.sin(2 * np.pi * 997 * np.arange(4 * sr) / sr)[:, None].astype(np.float32)
    assert abs(clean.loudness(tone, sr) + 3.01) < 0.05
    x = np.random.default_rng(3).normal(0, 0.1, (3 * sr + 77, 2)).astype(np.float32)
    s = clean.Spectral(sr)
    y = s.run(x, lambda spec, first: np.ones((len(spec), spec.shape[2]), np.float32), block=50)
    assert np.abs(y - x).max() < 1e-6


def test_noise_is_lowered_and_speech_stays(voice):
    dirty = voice + room(len(voice), -45)
    out, speech, found = whole(dirty)
    quiet = clean.quiet_samples(speech, SR, len(dirty))
    dropped = clean.level_db(dirty[quiet]) - clean.level_db(out[quiet])
    assert 4.5 < dropped < 9.5, dropped
    assert found.hum == 0
    ref = sosfiltfilt(butter(2, 70, "highpass", fs=SR, output="sos"), voice)
    assert error_db(ref, out) > error_db(ref, dirty) + 2
    assert lag(out, dirty) == 0
    assert clean.is_safe(dirty[:, None], out[:, None], speech, SR)
    # The detector still hears every word it heard before.
    again = clean.speech_curve(out, SR, SpeechDetector())
    assert np.mean(again[speech > 0.9] > 0.5) > 0.99


def test_clean_speech_is_nearly_untouched(voice):
    ref = sosfiltfilt(butter(2, 70, "highpass", fs=SR, output="sos"), voice + room(len(voice), -70)).astype(np.float32)
    out, _, found = whole(ref, clean.Treatment(sibilance_db=0))
    assert found.hum == 0
    assert found.clicks <= 3, found.clicks
    assert error_db(ref, out) > 25


@pytest.mark.parametrize("mains", (50, 60))
def test_hum(voice, mains):
    dirty = voice + room(len(voice), -60) + hum(len(voice), mains)
    out, speech, found = whole(dirty)
    assert found.hum == mains
    quiet = clean.quiet_samples(speech, SR, len(dirty))
    assert clean.level_db(out[quiet]) < clean.level_db(dirty[quiet]) - 12


def test_clicks(voice):
    rng = np.random.default_rng(5)
    base = voice + room(len(voice), -60)
    dirty, at = base.copy(), np.sort(rng.integers(SR, len(voice) - SR, 40))
    for a in at:
        dirty[a:a + rng.integers(1, 12)] += rng.choice([-1, 1]) * 0.35
    out, count = clean.repair_clicks(dirty[:, None], SR)
    left = np.array([np.abs(out[a - 5:a + 20, 0] - base[a - 5:a + 20]).max() for a in at])
    assert np.mean(left < 0.1) > 0.8, np.sort(left)
    assert count >= 30


def film(folder, voice, second=None):
    """Two takes of different level cut into one track, with holes, plus a second microphone and a narrator."""
    os.makedirs(folder, exist_ok=True)
    n = len(voice)
    near = voice * 0.5 + room(n, -50, 1)
    far = (voice if second is None else second) * 0.15 + room(n, -48, 2, 0.5)
    media = {}
    for name, x in (("near", near), ("far", far), ("narrator", voice * 1.2 + room(n, -65, 3)), ("archive", voice * 0.3 + room(n, -35, 4))):
        path = os.path.join(folder, name + ".wav")
        sf.write(path, x, SR, subtype="PCM_24")
        media[name] = Media(name, name + ".wav", sample_rate=SR, channels=1, bits=24, path=path, duration=F(n, SR))

    def clip(start, length, offset, source, role, **more):
        return Clip(F(start), F(length), F(offset), [Source(source, 0)], role=role, confidence=1.0, **more)

    near_clips = [clip(1, 5, 1, "near", "DX"), clip(7, 6, 12, "near", "DX", gain=0.4), clip(13, 5, 20, "near", "DX"),
                  clip(20, 6, 27, "near", "DX", rate=F(1))]
    t = Timeline("t", fps=F(25), length=F(45), media=media)
    t.tracks = [Track("A1", 1, near_clips, gain=0.7),
                Track("A2", 2, [clip(c.start, c.length, c.offset, "far", "DX") for c in near_clips]),
                Track("A3", 3, [clip(28, 8, 3, "narrator", "VO"), clip(37, 7, 16, "archive", "AR")])]
    return t


def digest(folder):
    return {p: hashlib.sha1(open(p, "rb").read()).hexdigest() for p in glob.glob(os.path.join(folder, "*.wav"))}


@pytest.fixture(scope="session")
def worked(voice, tmp_path_factory):
    folder = str(tmp_path_factory.mktemp("film"))
    t = film(folder, voice)
    before = digest(folder)
    places = [(c.start, c.length, c.offset, c.gain) for _, c in t.clips()]
    edited, result = dialogue.work(t, os.path.join(folder, "Media", "Speech"))
    assert digest(folder) == before, "the source files may only be read"
    assert places == [(c.start, c.length, c.offset, c.gain) for _, c in t.clips()], "the original timeline changed"
    return t, edited, result


def test_levels(worked):
    t, edited, result = worked
    assert result.clips == 10
    for role in ("VO", "DX"):
        loud = [v for v in result.after[role]]
        assert max(loud) - min(loud) < 2, (role, result.before[role], loud)
        assert abs(np.median(loud) - dialogue.TARGET) < 1
    assert max(result.before["DX"]) - min(result.before["DX"]) > 6
    assert np.abs(mixdown(edited, SR)).max() < 1


def test_sync_is_untouched(worked):
    t, edited, _ = worked
    for track, new_track in zip(t.tracks, edited.tracks):
        for old in track.clips:
            new = next(c for c in new_track.clips if c.start <= old.start + F(1, 50) and c.end >= old.end - F(1, 50))
            a = read_clip(t, old, SR)[:, 0]
            b = read_clip(edited, new, SR, float(old.start - new.start), float(old.length))[:, 0]
            n = min(len(a), len(b))
            assert abs(lag(a[:n], b[:n])) <= 1


def test_second_microphone(worked, voice, tmp_path):
    _, edited, result = worked
    assert result.muted_doubles == 4
    muted = [c.mute for c in edited.tracks[1].clips]
    assert all(muted) and not any(c.mute for c in edited.tracks[0].clips)
    # Another person on the second microphone: both stay.
    other = np.roll(voice[::-1], SR // 2)
    _, result = dialogue.work(film(str(tmp_path / "two"), voice, other), str(tmp_path / "two" / "Media" / "Speech"))
    assert result.muted_doubles == 0


def test_no_holes(worked):
    """Between the first and the last line of the scene there is always some air."""
    t, edited, result = worked
    assert result.filled == 2 and result.unfilled == 0
    mix = mixdown(dialogue.speech_only(edited), SR, 1.5, 24)
    step = SR // 50
    level = [clean.level_db(mix[i:i + step]) for i in range(0, len(mix) - step, step)]
    assert min(level) > -80
    hole = clean.level_db(mix[int(16.9 * SR):int(18.2 * SR)])
    pauses = np.percentile(level, 10)
    assert abs(hole - pauses) < 6, (hole, pauses)
    for track in edited.tracks:
        if track.name.startswith(dialogue.TONE_TRACK):
            line = sorted(track.clips, key=lambda c: c.start)
            assert all(a.end <= b.start for a, b in zip(line, line[1:]))


def test_compare_files_are_equally_loud(worked):
    _, _, result = worked
    a, b = (dialogue._gated(sf.read(p, dtype="float32", always_2d=True)[0], SR) for p in result.listen)
    assert abs(a - b) < 0.2


def test_finished_sessions_keep_their_files(tmp_path):
    assert _speech_folder(str(tmp_path)).endswith("Speech")
    (tmp_path / "a.rpp").write_text('FILE "Media\\Speech\\x clean.wav"')
    assert _speech_folder(str(tmp_path)).endswith("Speech 2")


def test_worse_recordings_are_cleaned_further(voice, tmp_path):
    """A noisy one goes down more than a quiet one, and no word gets lost in either."""
    reduced = {}
    for name, noise in (("good", -60), ("bad", -37)):
        folder = str(tmp_path / name)
        os.makedirs(folder)
        x = voice * 0.5 + room(len(voice), noise)
        path = os.path.join(folder, "a.wav")
        sf.write(path, x, SR, subtype="PCM_24")
        t = Timeline("t", fps=F(25), length=F(20), media={"a": Media("a", "a.wav", sample_rate=SR, channels=1, bits=24, path=path,
                                                                    duration=F(len(x), SR))})
        t.tracks = [Track("A1", 1, [Clip(F(0), F(20), F(1), [Source("a", 0)], role="DX", confidence=1.0)])]
        _, result = dialogue.work(t, os.path.join(folder, "Media", "Speech"))
        found = result.regions[0][3]
        assert not found.kept_original
        reduced[name] = found.reduced
        assert result.talk and all(b > a for a, b, _ in result.talk)
    assert reduced["good"] == 6 and reduced["bad"] > 7, reduced


def test_only_strange_voices_are_corrected():
    usual = clean.USUAL_VOICE + np.random.default_rng(1).normal(0, 1.5, 20)
    assert np.abs(clean.unusual(usual)).max() < 0.5
    muffled = usual - np.clip((np.log2(clean.TONE_BANDS / 1000)) * 6, 0, 18)
    fix = clean.unusual(muffled)
    assert 1 < fix.max() <= 3 and fix[clean.TONE_BANDS > 8500].max() <= 0


def test_a_take_of_many_minutes(voice, tmp_path):
    """One clip through the whole film is worked on in parts, and nobody hears where they meet."""
    x = np.tile(voice * 0.5, 10)[:450 * SR] + room(450 * SR, -50)
    path = str(tmp_path / "long.wav")
    sf.write(path, x, SR, subtype="PCM_24")
    t = Timeline("t", fps=F(25), length=F(450), media={"a": Media("a", "long.wav", sample_rate=SR, channels=1, bits=24, path=path,
                                                                 duration=F(450))})
    t.tracks = [Track("A1", 1, [Clip(F(0), F(450), F(0), [Source("a", 0)], role="DX", confidence=1.0, fade_in=F(1),
                                     envelope=[(F(0), 1.0), (F(450), 0.5)])])]
    edited, result = dialogue.work(t, str(tmp_path / "Media" / "Speech"))
    parts = sorted((c for tr in edited.tracks for c in tr.clips if c.reason != "room tone"), key=lambda c: c.start)
    assert len(t.tracks[0].clips) == 1 and len(parts) == 2
    assert not any(f.kept_original for *_, f in result.regions)
    for a, b in zip(parts, parts[1:]):
        at = float(a.end)
        assert a.end > b.start
        mix = mixdown(edited, SR, at - 1, 2)[:, 0]
        was = mixdown(t, SR, at - 1, 2)[:, 0]
        assert abs(lag(mix, was)) <= 1
        assert clean.repair_clicks(mix[:, None], SR)[1] == 0
        # The room stays as loud across the seam as next to it.
        step = SR // 50
        near = [clean.level_db(mix[i:i + step]) for i in range(SR - 5 * step, SR + 5 * step, step)]
        assert max(near) - min(near) < 9, near
