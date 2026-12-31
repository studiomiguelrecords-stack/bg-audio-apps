"""Lets REAPER render a session and compares it with a mix made without REAPER.

    python tests/reaper_render.py <session.rpp> <expected mix audio file>

REAPER runs with its own empty settings file, so the user's settings are not touched.
"""
import os
import re
import subprocess
import sys
import tempfile

import numpy as np
import soundfile as sf

REAPER = os.environ.get("REAPER_EXE", r"C:\Program Files\REAPER (x64)\reaper.exe")


def render(rpp, seconds, settings="", timeout=180):
    settings = settings or os.path.join(tempfile.gettempdir(), "docpost-reaper-test")
    os.makedirs(settings, exist_ok=True)
    ini = os.path.join(settings, "reaper.ini")
    if not os.path.isfile(ini):
        with open(ini, "w") as f:
            f.write("[REAPER]\naudiocloseinactive=1\nmultinst=1\nverchk=0\n[audioconfig]\nmode=4\ndummy_srate=48000\n")
    text = open(rpp, encoding="utf-8").read()
    text = re.sub(r"\n  (RENDER_[A-Z0-9]+ [^\n]*|<RENDER_CFG\n[^>]*>)", "", text)       # the session has its own
    out = os.path.splitext(rpp)[0] + ".render"
    head = (f'  RENDER_FILE "{out}.wav"\n  RENDER_PATTERN ""\n  RENDER_FMT 0 2 48000\n  RENDER_1X 0\n'
            f'  RENDER_RANGE 0 0 {seconds} 0 1000\n  RENDER_RESAMPLE 10 0 1\n  RENDER_ADDTOPROJ 0\n'
            f'  RENDER_STEMS 0\n  RENDER_DITHER 0\n  <RENDER_CFG\n    ZXZhdyAAAA==\n  >\n')
    test = os.path.splitext(rpp)[0] + ".rendertest.rpp"
    with open(test, "w", encoding="utf-8", newline="\n") as f:
        f.write(re.sub(r"\n", "\n" + head.replace("\\", "\\\\"), text, count=1))
    if os.path.exists(out + ".wav"):
        os.remove(out + ".wav")
    subprocess.run([REAPER, "-cfgfile", ini, "-newinst", "-nosplash", "-ignoreerrors", "-renderproject", test], timeout=timeout)
    os.remove(test)
    return sf.read(out + ".wav", dtype="float32", always_2d=True)[0]


def difference(got, want):
    """(offset in samples, residual in dB below the signal)"""
    n = min(len(got), len(want))
    a, b = got[:n].astype(np.float64), want[:n].astype(np.float64)
    size = 1 << int(np.ceil(np.log2(2 * n)))
    corr = np.fft.irfft(np.fft.rfft(a.sum(axis=1), size) * np.conj(np.fft.rfft(b.sum(axis=1), size)), size)
    lag = int(np.argmax(np.abs(corr)))
    lag = lag - size if lag > size // 2 else lag
    residual = np.sqrt(np.mean((a - b) ** 2)) / (np.sqrt(np.mean(b ** 2)) + 1e-12)
    return lag, 20 * np.log10(residual + 1e-12)


if __name__ == "__main__":
    want, sr = sf.read(sys.argv[2], dtype="float32", always_2d=True)
    assert sr == 48000
    got = render(sys.argv[1], len(want) / sr)
    lag, residual = difference(got, want)
    print(f"offset {lag} samples, difference {residual:.1f} dB below the mix")
    sys.exit(0 if lag == 0 and residual < -50 else 1)
