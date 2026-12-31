"""The sound downloader without the network: licences, names, refusals and the browser's messages.  python -m pytest tests"""
import io
import json
import struct

import pytest

from docpost import grab
from docpost.media import MediaError


@pytest.mark.parametrize("text, use", [
    ("creativecommons.org/publicdomain/zero/", "free"), ("creativecommons.org/licenses/by/", "credit"),
    ("Creative Commons Attribution license (reuse allowed)", "credit"), ("creativecommons.org/licenses/by-nc/", "limited"),
    ("creativecommons.org/licenses/by-sa/", "limited"), ("creativecommons.org/licenses/sampling+/", "limited"),
    ("", "no"), (None, "no"), ("Standard YouTube License", "no")])
def test_licence(text, use):
    assert grab.licence_of(text)[0] == use


@pytest.mark.parametrize("url, start, end", [
    ("file:///c:/a.wav", None, None), ("--exec=calc", None, None), (None, None, None), ("https://", None, None),
    ("https://a.bg/", 5, 5), ("https://a.bg/", -1, 2), ("https://a.bg/", "0; x", 2), ("https://a.bg/", float("nan"), 2), ("https://a.bg/", True, 2)])
def test_refused(url, start, end):
    with pytest.raises(MediaError):
        grab.check(url, start, end)


def test_names(tmp_path):
    assert grab._name("Врата: удар / силен?.wav") == "Врата удар силен"
    assert grab._name("..\\..\\x") == "x"
    assert grab._name("???") == "Sound"
    (tmp_path / "a.wav").write_bytes(b"")
    assert grab._free_path(str(tmp_path), "a").endswith("a 2.wav")


def test_lists(tmp_path):
    made = {"path": str(tmp_path / "a.wav"), "title": "=cmd()\tx", "seconds": 1.0, "peak": -3.0, "use": "no", "licence": "none", "author": "a\nb", "link": "https://a.bg"}
    grab._remember(str(tmp_path), made)
    grab._remember(str(tmp_path), made)
    lines = (tmp_path / "Sounds.txt").read_text(encoding="utf-8").splitlines()
    assert len(lines) == 2 and all(len(l.split("\t")) == 8 for l in lines)
    assert (tmp_path / "Sounds.csv").read_text(encoding="utf-8-sig").count("'=cmd() x") == 2


def test_browser_messages(monkeypatch):
    def answers(ask):
        data = json.dumps(ask).encode()
        out = io.BytesIO()
        grab.serve(io.BytesIO(struct.pack("<I", len(data)) + data), out)
        out.seek(0)
        return list(iter(lambda: grab.read_message(out), None))

    assert [a["state"] for a in answers({"url": "file:///x"})] == ["error"]

    def fake(url, start, end, progress):
        progress(0.5, "Downloading")
        return {"title": "т", "seconds": end - start, "use": "free", "licence": "CC0"}
    monkeypatch.setattr(grab, "grab", fake)
    assert answers({"url": "https://a.bg", "start": 1, "end": 3}) == [
        {"state": "working", "share": 0.5, "text": "Downloading"}, {"state": "done", "title": "т", "seconds": 2, "use": "free", "licence": "CC0"}]
