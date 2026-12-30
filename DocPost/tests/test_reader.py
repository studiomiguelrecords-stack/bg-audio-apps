"""What the published exports don't contain: speed changes, nested sequences, unknown effects.  python -m pytest tests"""
import os
import sys
from fractions import Fraction as F

import aaf2

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from docpost.aaf_reader import OP_WARP, PARAM_SPEED, read_aaf  # noqa: E402
from docpost.media import url_to_path  # noqa: E402
from docpost.model import frames_to_tc  # noqa: E402

FPS = 25


def build(path):
    with aaf2.open(str(path), "w") as f:
        def op(auid, name):
            d = f.create.OperationDef(auid, name, "")
            d.media_kind = "sound"
            d["NumberInputs"].value = 1
            f.dictionary.register_def(d)
            return d

        warp, strange = op(OP_WARP, "Audio Warp"), op("11111111-2222-3333-4444-555555555555", "Magic Reverb")
        speed = f.create.ParameterDef(PARAM_SPEED, "SpeedRatio", "", f.dictionary.lookup_typedef("Rational"))
        f.dictionary.register_def(speed)
        src = f.create.SourceMob("a.wav")
        desc = f.create.PCMDescriptor()
        for k, v in (("SampleRate", 48000), ("AudioSamplingRate", 48000), ("Channels", 1), ("QuantizationBits", 24),
                     ("BlockAlign", 3), ("AverageBPS", 144000), ("Length", 4800000)):
            desc[k].value = v
        loc = f.create.NetworkLocator()
        loc["URLString"].value = "file:///C%3A/x/a.wav"
        desc["Locator"].append(loc)
        src.descriptor = desc
        slot = src.create_timeline_slot(FPS)
        slot.segment = f.create.SourceClip(media_kind="sound", length=2500)
        inner = f.create.CompositionMob("Scene 4")
        inner_slot = inner.create_timeline_slot(FPS)
        inner_seq = f.create.Sequence(media_kind="sound")
        inner_slot.segment = inner_seq

        def clip(mob, slot_id, start, length):
            c = mob.create_source_clip(slot_id, media_kind="sound", start=start, length=length)
            c.start = start
            return c

        inner_seq.components.extend([clip(src, slot.slot_id, 100, 50), clip(src, slot.slot_id, 300, 50)])
        inner_seq.length = 100
        comp = f.create.CompositionMob("Top")
        comp.usage = "Usage_TopLevel"
        tc = comp.create_timeline_slot(FPS)
        code = f.create.Timecode(FPS, drop=False)
        code.start, code.length = 0, 1000
        tc.segment = code
        seq = f.create.Sequence(media_kind="sound")
        comp.create_timeline_slot(FPS).segment = seq
        fast = f.create.OperationGroup(warp, media_kind="sound")
        fast.length = 100
        fast.parameters.append(f.create.ConstantValue(speed, "1/2"))
        fast.segments.append(clip(src, slot.slot_id, 0, 200))
        wet = f.create.OperationGroup(strange, media_kind="sound")
        wet.length = 100
        wet.segments.append(clip(src, slot.slot_id, 10, 100))
        seq.components.extend([fast, wet, clip(inner, inner_slot.slot_id, 25, 50)])
        seq.length = 250
        for mob in (src, inner, comp):
            f.content.mobs.append(mob)


def test_things_for_review(tmp_path):
    build(tmp_path / "t.aaf")
    t = read_aaf(str(tmp_path / "t.aaf"))
    fast, wet, first, second = t.tracks[0].clips
    assert (fast.start, fast.length, fast.rate) == (0, 4, 2)
    assert (wet.start, wet.offset) == (4, F(10, 25))
    # the nested sequence is entered one second in, so its first clip is cut in half
    assert (first.start, first.length, first.offset) == (8, 1, 5)
    assert (second.start, second.length, second.offset) == (9, 1, 12)
    found = {i.code: i for i in t.issues if i.level == "warning"}
    assert set(found) == {"speed", "effect", "nested"}
    assert found["effect"].time == 4 and "Magic Reverb" in found["effect"].message


def test_paths():
    assert url_to_path("file:///C%3A/a%20b/%D0%B7.wav") == "C:/a b/з.wav"
    assert url_to_path("file://server/share/a.wav") == "//server/share/a.wav"
    assert url_to_path("file://localhost/C|/a.wav") == "C:/a.wav"
    assert url_to_path("file:///Volumes/Disk/a.wav") == "/Volumes/Disk/a.wav"


def test_drop_frame():
    fps = F(30000, 1001)
    assert frames_to_tc(1799, fps, True) == "00:00:59;29"
    assert frames_to_tc(1800, fps, True) == "00:01:00;02"
    assert frames_to_tc(17982, fps, True) == "00:10:00;00"
    assert frames_to_tc(107892, fps, True) == "01:00:00;00"
