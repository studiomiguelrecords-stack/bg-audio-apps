"""Pictures of every common frame rate, and the version for television.  python -m pytest tests

Each test film flashes white and beeps at known times, so a picture that slides against its sound is seen.
"""
import json
import subprocess
from fractions import Fraction as F

import numpy as np
import pytest

from docpost import deliver, places, sync
from docpost.media import find_tool, run_tool
from docpost.model import Timeline

FLASHES = (2.0, 5.0, 9.0)
NTSC = {n: F(n * 1000, 1001) for n in (24, 30, 60)}
RATES = [NTSC[24], F(24), F(25), NTSC[30], F(30), F(50), NTSC[60], F(60)]
EU, US = (places.BUILT_IN[i] for i in (0, 1))


def film(path, rate, extra="", codec=("-c:v", "libx264", "-preset", "ultrafast"), sound=("-c:a", "pcm_s16le")):
    on = "+".join(f"between(t,{t},{t + 0.12})" for t in FLASHES)
    run_tool([find_tool("ffmpeg"), "-v", "error", "-y", "-f", "lavfi", "-i", f"color=black:s=320x180:r={rate}:d=12",
              "-f", "lavfi", "-i", f"aevalsrc='0.5*sin(2*PI*1000*t)*({on})':s=48000:d=12",
              "-vf", f"drawbox=c=white:t=fill:enable='{on}'{extra},format=yuv420p", *codec, *sound, "-shortest", path])
    return sync.probe(path)


def seen(path):
    """Seconds at which the picture turns white and the sound begins, from the frames' own times."""
    raw = json.loads(run_tool([find_tool("ffprobe"), "-v", "error", "-f", "lavfi", "-i",
                               "movie='" + path.replace("\\", "/").replace(":", "\\:") + "',signalstats", "-show_entries",
                               "frame=pts_time:frame_tags=lavfi.signalstats.YAVG", "-of", "json"]))["frames"]
    white = [(float(f["pts_time"]), float(f["tags"]["lavfi.signalstats.YAVG"]) > 128) for f in raw]
    picture = [t for (t, w), (_, before) in zip(white[1:], white) if w and not before]
    x = np.abs(sync.reference_audio(path)) > 0.05
    sound = [i / sync.SR for i in np.flatnonzero(x) if not x[max(0, i - 400):i].any()]
    return picture, sound


def television(info, place, tmp_path):
    wav = str(tmp_path / "tv.wav")
    run_tool([find_tool("ffmpeg"), "-v", "error", "-y", "-i", info.path, "-vn", "-c:a", "pcm_s24le", wav])
    d, t = deliver.Delivery(folder=str(tmp_path), files={"TV": wav}, place=place), Timeline("t")
    deliver._television(d, info, t, "film", lambda f: None)
    return d, t


@pytest.mark.parametrize("rate", RATES, ids=lambda r: f"{float(r):.5g}")
def test_every_rate(rate, tmp_path):
    info = film(str(tmp_path / "in.mov"), rate)
    assert info.fps == rate and not info.variable and not info.interlaced
    for place in (EU, US):
        d, t = television(info, place, tmp_path)
        made = sync.probe(d.files["TVVIDEO"])
        assert made.fps == d.rate and d.rate in place.rates and not made.variable
        assert abs(made.picture - info.picture) < 1.5 / float(d.rate) + 0.02
        picture, sound = seen(d.files["TVVIDEO"])
        assert len(picture) == len(sound) == 3
        # A frame can't begin between two frames: one of the old and one of the new is the most that is allowed.
        assert max(abs(p - s) for p, s in zip(picture, sound)) <= 1 / float(rate) + 1 / float(d.rate) + 0.002
        assert max(abs(s - f) for s, f in zip(sound, FLASHES)) < 0.002
        assert bool(t.issues) == (rate not in place.rates)          # a picture that fits is copied without a word


def test_a_phone_film(tmp_path):
    info = film(str(tmp_path / "in.mp4"), F(30), ",select='lt(t,6)+not(mod(n,2))'",
                ("-c:v", "libx264", "-preset", "ultrafast", "-fps_mode", "vfr"), ("-c:a", "aac"))
    assert info.variable
    d, t = television(info, EU, tmp_path)
    assert sync.probe(d.files["TVVIDEO"]).fps == 25
    picture, sound = seen(d.files["TVVIDEO"])
    assert len(picture) == 3 and max(abs(p - s) for p, s in zip(picture, sound)) < 0.11


def test_interlaced(tmp_path):
    info = film(str(tmp_path / "in.mov"), F(50), ",interlace", ("-c:v", "mpeg2video", "-q:v", "4", "-flags", "+ilme+ildct"))
    assert info.fps == 25 and info.interlaced and not info.variable
    d, _ = television(info, US, tmp_path)
    assert sync.probe(d.files["TVVIDEO"]).fps == NTSC[30] and not sync.probe(d.files["TVVIDEO"]).interlaced


@pytest.mark.parametrize("stream, want", [
    (dict(avg_frame_rate="30000/1001", r_frame_rate="60000/1001"), (NTSC[30], False)),      # fields
    (dict(avg_frame_rate="359280/14987", r_frame_rate="24000/1001", duration="3600"), (NTSC[24], False)),
    (dict(avg_frame_rate="27311/1000", r_frame_rate="90000/1", duration="600"), (F(27311, 1000).limit_denominator(1001), True)),
    (dict(avg_frame_rate="0/0", r_frame_rate="25/1"), (F(25), False)),
    (dict(avg_frame_rate="0/0", r_frame_rate="0/0"), (F(0), False))])
def test_what_files_say(stream, want):
    assert sync.frame_rate(stream) == want


def test_the_place(tmp_path):
    assert [places.choose("", r)[0].code for r in RATES] == ["eu", "eu", "eu", "us", "eu", "eu", "us", "eu"]
    assert places.choose("us", F(25)) == (US, True)
    assert EU.rate_for(F(60)) == 50 and EU.rate_for(F(24)) == 25 and US.rate_for(F(25)) == NTSC[30] and US.rate_for(F(50)) == NTSC[60]
    path = tmp_path / "places.txt"
    path.write_text("# a channel\nmytv = Моята ТВ, -23, -3, 25\n", encoding="utf-8")
    assert places.choose("mytv", F(30), str(path))[0].peak == -3
    for bad in ("mytv = X, loud, -3, 25", "mytv = X, -23, -3", "auto = X, -23, -1, 25", "a = X, 23, -1, 25", "a = X, -23, -1, 1/0"):
        path.write_text(bad, encoding="utf-8")
        with pytest.raises(places.PlaceError):
            places.load(str(path))
    with pytest.raises(places.PlaceError):
        places.choose("bnt", F(25))


def test_stop_leaves_no_half_file(tmp_path):
    info = film(str(tmp_path / "in.mov"), F(30))

    def stop(f):
        raise KeyboardInterrupt
    wav = str(tmp_path / "tv.wav")
    run_tool([find_tool("ffmpeg"), "-v", "error", "-y", "-i", info.path, "-vn", wav])
    with pytest.raises(KeyboardInterrupt):
        deliver._television(deliver.Delivery(folder=str(tmp_path), files={"TV": wav}, place=EU), info, Timeline("t"), "film", stop)
    assert not list(tmp_path.glob("film*"))


def test_a_film_that_was_sped_up():
    from docpost import __main__ as engine
    from docpost.aaf_reader import AafError
    t = Timeline("t", fps=F(24), length=F(6000))
    with pytest.raises(AafError):
        engine.check_video(t, sync.VideoInfo("v.mp4", F(25), 5760.0, True, 1920, 1080, 5760.0, "h264"))
    engine.check_video(t, sync.VideoInfo("v.mp4", F(25), 6000.2, True, 1920, 1080, 6000.2, "h264"))
    assert [i.code for i in t.issues] == ["rates-differ"]
