"""The mix, the finished files and films without an AAF.  python -m pytest tests

Everything is measured on exported files. The last test needs REAPER and is left out without it.
"""
import glob
import json
import os
import re
import shutil
import subprocess
import sys
from fractions import Fraction as F

import numpy as np
import pytest
import soundfile as sf

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from docpost import deliver, dialogue, media, mix, rpp, sync  # noqa: E402
from docpost import __main__ as engine  # noqa: E402
from docpost.model import Clip, Media, Source, Timeline, Track  # noqa: E402
from docpost.render import mixdown  # noqa: E402
from test_dialogue import SR, room, voice  # noqa: E402,F401

LENGTH = 70


def chords(seconds, sr, level):
    t = np.arange(int(seconds * sr)) / sr
    x = sum(np.sin(2 * np.pi * f * t + i) for i, f in enumerate((110, 164.8, 220, 277.2, 330, 660))) * (0.7 + 0.3 * np.sin(t * 0.9))
    x = np.stack([x, np.roll(x, 200)], axis=1)
    return (x / np.sqrt(np.mean(x ** 2)) * 10 ** (level / 20)).astype(np.float32)


@pytest.fixture(scope="session")
def film(voice, tmp_path_factory):
    """Interview 5-20 s, narrator 30-42 s over music and a quiet interview, loud music all the way, shots at 50 s."""
    folder = str(tmp_path_factory.mktemp("mix"))
    n = len(voice)
    shots = room(20 * SR, -40, 9)
    for i in range(4):
        a = (3 + 4 * i) * SR
        shots[a:a + 4800] += (np.random.default_rng(i).normal(0, 0.3, 4800) * np.exp(-np.arange(4800) / 300)).astype(np.float32)
    shots[3 * SR] = 0.95
    files = {"interview": (voice * 0.4 + room(n, -55, 1), SR), "narrator": (voice[::1] * 0.8 + room(n, -65, 2), SR),
             "song": (chords(LENGTH, 44100, -14), 44100), "shots": (shots, SR), "wind": (np.stack([room(30 * SR, -45, 5)] * 2, 1), SR)}
    m = {}
    for name, (x, sr) in files.items():
        path = os.path.join(folder, name + ".wav")
        sf.write(path, x, sr, subtype="PCM_24")
        i = sf.info(path)
        m[name] = Media(name, name + ".wav", sample_rate=sr, channels=i.channels, bits=24, path=path, source_path=path,
                        duration=F(i.frames, sr))

    def clip(start, length, offset, source, role, **more):
        return Clip(F(start), F(length), F(offset), [Source(source, 0)], role=role, confidence=1.0, **more)
    t = Timeline("Mix film", fps=F(25), tc_start=36000 * 25, length=F(LENGTH), media=m)
    t.tracks = [Track("VO", 1, [clip(30, 12, 2, "narrator", "VO")]),
                Track("Int", 2, [clip(5, 15, 1, "interview", "DX"), clip(31, 9, 20, "interview", "DX", gain=0.3)]),
                Track("Music", 3, [clip(0, 28, 0, "song", "MX", fade_in=F(1)), clip(28, 40, 28, "song", "MX", fade_out=F(2))]),
                Track("FX", 4, [clip(48, 20, 0, "shots", "FX"),
                                clip(6, 10, 1, "wind", "FX", rate=F(24, 25), envelope=[(F(0), 0.2), (F(5), 1.0)])], pan=-0.3)]
    return t


@pytest.fixture(scope="session")
def made(film, tmp_path_factory):
    out = str(tmp_path_factory.mktemp("out"))
    edited, speech = dialogue.work(film, os.path.join(out, "Media", "Speech"))
    dialogue.soften_rest(edited)
    result = sync.SyncResult()
    d = deliver.work(film, edited, speech, None, result, out, "Mix film")
    return film, edited, speech, d, out


def test_buses_are_what_a_plain_mixdown_gives(film):
    """Pieces and streams must not leave a seam, also for 44.1 kHz and for changed speed."""
    want = mixdown(film, SR)
    got = sum(np.concatenate([bus.read(a, min(mix.WINDOW, LENGTH * SR - a)) for a in range(0, LENGTH * SR, mix.WINDOW)])
              for bus in (mix.Bus(film, roles) for roles in mix.BUSES.values()))
    error = 20 * np.log10((np.sqrt(np.mean((got - want) ** 2)) + 1e-12) / np.sqrt(np.mean(want ** 2)))
    assert error < -90, error
    assert np.abs(got - want).max() < 1e-3


def test_all_checks_pass(made):
    *_, d, _ = made
    assert {c.code: c.status for c in d.checks if c.status in ("fail", "warn")} == {}, [c for c in d.checks]


def test_loudness_and_peaks(made):
    *_, d, _ = made
    for key, target in (("TV", -23), ("WEB", d.mix.web.target)):
        loud, peak = deliver.second_meter(d.files[key])
        assert abs(loud - target) <= 0.3, (key, loud)
        assert peak <= -1.0, (key, peak)
    assert d.mix.tv.deepest > 1, "the shots must reach the limiter, or this test proves nothing"


def level(path, a, b):
    x, sr = sf.read(path, start=int(a * SR), stop=int(b * SR), dtype="float32", always_2d=True)
    return mix.clean.loudness(x, sr)


def test_music_makes_room_and_comes_back(made):
    *_, d, _ = made
    under, alone = level(d.files["MX"], 7, 18), level(d.files["MX"], 23, 28)
    voice_ = level(d.files["DX"], 7, 18)
    assert voice_ - under > 9, (voice_, under)
    assert alone - under > 8, (alone, under)


def test_the_version_abroad_has_no_holes(made):
    """Under the narrator the full mix goes down, the DME does not."""
    *_, d, _ = made
    during = level(d.files["DME"], 32, 40)
    x, _ = sf.read(d.files["TV"], dtype="float32", always_2d=True)
    y, _ = sf.read(d.files["VO"], dtype="float32", always_2d=True)
    rest = (x - y)[32 * SR:40 * SR]
    assert level(d.files["VO"], 32, 40) - mix.clean.loudness(rest, SR) > 9
    assert during - mix.clean.loudness(rest, SR) > 8


def test_gain_lines_are_smooth(made):
    *_, d, _ = made
    for name, line in d.mix.lines.items():
        for (a, v), (b, w) in zip(line, line[1:]):
            assert b > a
            assert abs(20 * np.log10(w / v)) / (b - a) < 45, (name, a, v, w)       # dB per second
    assert all(len(line) < 40 for line in d.mix.lines.values()), {k: len(v) for k, v in d.mix.lines.items()}


def test_timecode_is_in_the_file(made):
    *_, d, _ = made
    tags = json.loads(media.run_tool([media.find_tool("ffprobe"), "-v", "error", "-show_entries", "format_tags", "-of", "json",
                                      d.files["TV"]]))["format"]["tags"]
    assert int(tags["time_reference"]) == 36000 * SR
    assert sf.info(d.files["TV"]).frames == LENGTH * SR


def test_nothing_is_overwritten(made):
    film, edited, speech, d, out = made
    again = deliver.work(film, edited, speech, None, sync.SyncResult(), out, "Mix film")
    assert again.version == d.version + 1 and os.path.isfile(d.files["TV"])


def test_large_files_become_rf64(tmp_path, monkeypatch):
    out = mix.WavOut(str(tmp_path / "a.wav"))
    x = np.random.default_rng(0).uniform(-1, 1, (1000, 2)).astype(np.float32)
    out.write(x)
    real = out.f.tell
    monkeypatch.setattr(mix, "RF64_FROM", 100)
    out.close()
    y, _ = sf.read(tmp_path / "a.wav", dtype="float32")
    assert open(tmp_path / "a.wav", "rb").read(4) == b"RF64" and np.abs(x - y).max() < 1e-6 and real


def test_reaper_plays_the_files(made):
    from reaper_render import REAPER, difference, render
    if not os.path.isfile(REAPER):
        pytest.skip("REAPER is not installed")
    film, edited, _, d, out = made
    path = os.path.join(out, "mix.rpp")
    rpp.write(film, path, edited=edited, lines=mix.session_lines(d.mix))
    want, _ = sf.read(d.files["TV"], dtype="float32", always_2d=True)
    got = render(path, LENGTH)
    lag, residual = difference(got, want)
    assert lag == 0 and residual < -50, (lag, residual)
    # From 6 to 16 s a clip runs at another speed, which REAPER converts a little differently above 15 kHz.
    lag, residual = difference(got[20 * SR:], want[20 * SR:])
    assert lag == 0 and residual < -65, (lag, residual)


# ------------------------------------------------------------------------- other ways in

def video(path, x, extra=()):
    wav = str(path) + ".tmp.wav"
    sf.write(wav, x, SR, subtype="PCM_16")
    subprocess.run([media.find_tool("ffmpeg"), "-v", "error", "-y", "-f", "lavfi", "-i", f"testsrc2=s=160x90:r=25:d={len(x) / SR}", "-i", wav,
                    *extra, "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "192k", str(path)], check=True)
    os.remove(wav)


def status_of(path, *args):
    file = os.path.join(os.path.dirname(str(path)), "status.txt")
    code = engine.main(["run", str(path), "--status", file, *args])
    return code, dict(line.rstrip("\n").split("=", 1) for line in open(file, encoding="utf-8"))


def test_only_a_video(film, tmp_path):
    video(tmp_path / "Моят филм.mp4", mixdown(film, SR) * 0.3)
    code, s = status_of(tmp_path / "Моят филм.mp4")
    assert code == 0 and s["checks"] in ("pass", "warn"), s
    assert s["tv_loudness"] == "-23.0" and s["stems"] == "0"
    assert os.path.isfile(s["video"]) and os.path.isfile(s["project"])


def test_layers_without_an_aaf(film, voice, tmp_path):
    folder = tmp_path / "Layers"
    folder.mkdir()
    for role, name in (("VO", "Diktor"), ("DX", "Interview"), ("MX", "Music"), ("FX", "Effects")):
        only = Timeline(fps=F(25), length=film.length, media=film.media)
        only.tracks = [Track(t.name, t.number, [c for c in t.clips if c.role == role], pan=t.pan) for t in film.tracks]
        sf.write(folder / f"{name}.wav", np.clip(mixdown(only, SR), -1, 1), SR, subtype="PCM_24")
    sf.write(folder / "short take.wav", voice[:SR], SR)
    leader = np.zeros((3 * SR, 2), np.float32)
    video(folder / "picture.mp4", np.concatenate([leader, np.clip(mixdown(film, SR), -1, 1)]) * 0.5)
    code, s = status_of(folder)
    assert code == 0 and s["checks"] in ("pass", "warn"), s
    assert s["stems"] == "5" and s["sync"] == "shifted"
    assert sf.info(s["tv"]).frames == (LENGTH + 3) * SR             # as long as the picture, with its leader


def test_clear_words_when_it_cannot_work(tmp_path):
    (tmp_path / "empty").mkdir()
    code, s = status_of(tmp_path / "empty")
    assert code == 1 and "no AAF" in s["message"]
    (tmp_path / "text.txt").write_text("x")
    code, s = status_of(tmp_path / "text.txt")
    assert code == 1 and "Choose" in s["message"]


def test_silent_film_does_not_crash(tmp_path):
    folder = tmp_path / "Silent"
    folder.mkdir()
    sf.write(folder / "Music.wav", np.zeros((10 * SR, 2)), SR)
    code, s = status_of(folder)
    assert code == 0 and s["final"] == "" and s["errors"] == "1"


def test_stopping_leaves_no_halves(film, tmp_path):
    folder = tmp_path / "Stop"
    folder.mkdir()
    sf.write(folder / "Music.wav", np.clip(mixdown(film, SR), -1, 1), SR, subtype="PCM_24")
    file = str(folder / "s.txt")

    class Stop(engine.Status):
        def progress(self, low, high, stage):
            step = super().progress(low, high, stage)

            def check(fraction, message):
                step(fraction, message)
                if message == "Writing the files" and fraction > 0.3:
                    raise engine.Cancelled()
            return check
    with pytest.raises(engine.Cancelled):
        engine.run(str(folder), Stop(file))
    assert not glob.glob(str(folder / "Doc Post" / "**" / "*.part"), recursive=True)
    assert not glob.glob(str(folder / "Doc Post" / "**" / "*LUFS.wav"), recursive=True)


def test_the_source_folder_is_only_read(film, tmp_path):
    folder = tmp_path / "Read"
    folder.mkdir()
    sf.write(folder / "Music.wav", np.clip(mixdown(film, SR), -1, 1), SR, subtype="PCM_24")
    before = (folder / "Music.wav").read_bytes()
    status_of(folder)
    shutil.rmtree(folder / "Doc Post")
    assert (folder / "Music.wav").read_bytes() == before
    assert [p for p in os.listdir(folder) if re.search("wav", p)] == ["Music.wav"]
