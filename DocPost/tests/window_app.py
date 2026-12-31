"""Opens the real window, makes a film with it and saves a picture of every page.

    python tests/window_app.py <film> <folder for pictures> [python that has the engine's libraries]
"""
import ctypes
import os
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from docpost import app  # noqa: E402

film, out = sys.argv[1:3]
if len(sys.argv) > 3:
    sys.executable = sys.argv[3]
os.makedirs(out, exist_ok=True)
opened, errors = [], []
app.os.startfile = opened.append
a = app.App()
a.root.report_callback_exception = lambda *e: (errors.append(e), a.root.destroy())


def picture(name):
    a.root.update()
    u, g = ctypes.windll.user32, ctypes.windll.gdi32
    h = u.GetParent(a.root.winfo_id())
    w, t = a.root.winfo_width(), a.root.winfo_height()
    dc = u.GetWindowDC(h)
    mem, bits = g.CreateCompatibleDC(dc), g.CreateCompatibleBitmap(dc, w, t)
    g.SelectObject(mem, bits)
    u.PrintWindow(h, mem, 3)
    head = (ctypes.c_int32 * 10)(40, w, -t, 1 | 32 << 16)
    data = ctypes.create_string_buffer(w * t * 4)
    g.GetDIBits(mem, bits, 0, t, data, head, 0)
    Image.frombuffer("RGB", (w, t), data, "raw", "BGRX").save(os.path.join(out, name + ".png"))


def press(words):
    for row in a.page.winfo_children():
        for b in row.winfo_children():
            if b.cget("text") == words:
                return b.invoke()
    raise AssertionError(f"no button {words}")


def wait(half=[False]):
    if a.engine is None:
        picture("3 done")
        print(a.status.get("state"), a.status.get("checks"))
        for words in ("Open the files", "Report", "Open in REAPER"):
            press(words)
        assert all(os.path.exists(p) for p in opened) and len(opened) == 3, opened
        for name, state in (("4 missing", dict(state="missing", missing="2", names="C0012.wav|narrator.wav")),
                            ("5 error", dict(state="error", message="There is no AAF, video or sound file in this folder."))):
            a.status = state
            (a.missing_page if state["state"] == "missing" else a.error_page)()
            picture(name)
        press("Another film")
        a.root.destroy()
        return
    if not half[0] and float(a.status.get("progress", 0) or 0) > 0.4:
        half[0] = True
        picture("2 working")
    a.root.after(100, wait)


a.root.after(500, lambda: (picture("1 start"), a.run(film), wait()))
a.root.mainloop()
if errors:
    import traceback
    traceback.print_exception(*errors[0])
sys.exit(bool(errors))
