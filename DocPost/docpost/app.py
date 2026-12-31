"""The Doc Post window: choose the film, get the finished sound. Works without REAPER.

The engine runs as its own process, and the window reads its status file, exactly like the one inside REAPER.
"""
from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import time
import tkinter as tk
from tkinter import filedialog, messagebox

from . import places, styles

WALL, RAIL, PALE, DIM, KEY, KEY_OVER = "#2f3841", "#3b4650", "#eef1f3", "#a9b4bd", "#e8b04a", "#f4c56d"
GOOD, BAD = "#8fcf9b", "#ff8d7a"
LANES = (("VO", "Narrator", "#e2709f"), ("DX", "Speech", "#e0685d"), ("MX", "Music", "#6cbd7a"), ("FX", "Effects", "#6299de"))
HEAD, BODY = "Bahnschrift", "Segoe UI"
STAGES = ((0.0, "Reading the film"), (0.12, "Sorting the clips"), (0.2, "Checking sync"), (0.25, "Cleaning the speech"),
          (0.6, "Mixing"), (0.75, "Writing and checking the files"))
FAILED = {"tv-loudness": "TV loudness", "tv-peak": "TV peak level", "web-loudness": "YouTube loudness", "web-peak": "YouTube peak level",
          "stems": "stems against the mix", "no-narrator": "narrator left in the version abroad", "length": "file length",
          "out-sync": "sync with the picture", "clipping": "clipping"}


class App:
    def __init__(self, path=""):
        self.engine, self.status, self.file, self.path, self.began = None, {}, "", "", 0.0
        try:
            import ctypes
            ctypes.windll.shcore.SetProcessDpiAwareness(1)
        except Exception:
            pass
        self.root = root = tk.Tk()
        self.k = root.winfo_fpixels("1i") / 96
        root.tk.call("tk", "scaling", self.k * 96 / 72)
        root.title("Doc Post")
        root.configure(bg=WALL)
        icon = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "Doc Post.ico")
        if os.path.isfile(icon):
            root.iconbitmap(icon)
        w, h = self.px(900), self.px(560)
        root.geometry(f"{w}x{h}+{(root.winfo_screenwidth() - w) // 2}+{(root.winfo_screenheight() - h) // 3}")
        root.minsize(w, h)
        root.protocol("WM_DELETE_WINDOW", self.close)
        self.choice, self.style = tk.StringVar(root, ""), tk.StringVar(root, "documentary")
        self.film = tk.Canvas(root, bg=WALL, highlightthickness=0, height=self.px(200))
        self.film.pack(fill="x", padx=self.px(32), pady=(self.px(28), 0))
        self.film.bind("<Configure>", lambda e: self.draw())
        self.page = tk.Frame(root, bg=WALL)
        self.page.pack(fill="both", expand=True, padx=self.px(32), pady=(self.px(16), self.px(24)))
        self.start_page()
        if path:
            root.after(100, lambda: self.run(path))

    def px(self, n):
        return round(n * self.k)

    # ------------------------------------------------------------------ pieces

    def clear(self):
        for child in self.page.winfo_children():
            child.destroy()

    def text(self, words, size=11, color=PALE, font=BODY, pady=(0, 6), parent=None):
        label = tk.Label(parent or self.page, text=words, bg=WALL, fg=color, font=(font, size), justify="left", anchor="w",
                         wraplength=self.px(780))
        label.pack(anchor="w", pady=tuple(map(self.px, pady)))
        return label

    def buttons(self, *items):
        """(words, action, True for the main one)"""
        row = tk.Frame(self.page, bg=WALL)
        row.pack(side="bottom", anchor="w")
        for i, (words, action, main) in enumerate(items):
            back, over, ink = (KEY, KEY_OVER, "#2a2413") if main else (RAIL, "#4a5763", PALE)
            b = tk.Button(row, text=words, command=action, bg=back, fg=ink, activebackground=over, activeforeground=ink, relief="flat",
                          bd=0, font=(HEAD if main else BODY, 13 if main else 11), padx=self.px(20 if main else 14), pady=self.px(9),
                          cursor="hand2", highlightthickness=self.px(2), highlightbackground=WALL, highlightcolor=PALE)
            b.bind("<Enter>", lambda e, b=b, c=over: b.configure(bg=c))
            b.bind("<Leave>", lambda e, b=b, c=back: b.configure(bg=c))
            b.bind("<Return>", lambda e, b=b: b.invoke())
            b.pack(side="left", padx=(0, self.px(8)))
            if main:
                b.focus_set()

    def draw(self):
        """The film itself: who sounds when, and how far the work is."""
        c = self.film
        c.delete("all")
        w, name = c.winfo_width(), self.px(84)
        if w < 50:
            return
        high, gap = self.px(38), self.px(10)
        spans = {}
        for part in filter(None, self.status.get("map", "").split(",")):
            role, _, place = part.partition(":")
            a, _, b = place.partition("-")
            spans.setdefault(role, []).append((float(a), float(b)))
        done = 1.0 if self.status.get("state") == "done" else float(self.status.get("progress", 0) or 0)
        for i, (role, words, color) in enumerate(LANES):
            y = i * (high + gap)
            c.create_text(0, y + high / 2, text=words, fill=DIM, anchor="w", font=(HEAD, 11))
            c.create_rectangle(name, y, w, y + high, fill=RAIL, outline="")
            wide = w - name
            for a, b in spans.get(role, []):
                x, z = name + a * wide, max(name + a * wide + 1, name + b * wide)
                c.create_rectangle(x, y, z, y + high, fill=_mix(color, RAIL, 0.35), outline="")
                if done > a:
                    c.create_rectangle(x, y, min(z, name + done * wide), y + high, fill=color, outline="")
        if self.engine:
            x = name + done * (w - name)
            c.create_line(x, 0, x, 4 * high + 3 * gap, fill=PALE, width=self.px(2))

    # ------------------------------------------------------------------- pages

    def start_page(self):
        self.status = {}
        self.draw()
        self.clear()
        self.text("Choose the film. The rest is done for you.", 20, font=HEAD, pady=(4, 8))
        self.text("The AAF from the editor, with its sound and reference video in the same folder. "
                  "Without an AAF: the video alone, or a folder with separate sound files.", color=DIM)
        self.text("You can also drop a film or its folder on the Doc Post icon. Your files are only read.", color=DIM)
        self.buttons(("Choose the film", self.choose_file, True), ("Choose a folder", self.choose_folder, False))
        try:
            known = places.load()
        except places.PlaceError as e:
            self.text(str(e), color=BAD)
            return
        self.choices("Kind", self.style, [(s.code, s.name) for s in styles.STYLES.values()])
        self.choices("Make it for", self.choice, [("", "YouTube, TV sound to match")] + [(p.code, f"YouTube and {p.name}") for p in known.values()])

    def choices(self, title, variable, options):
        row = tk.Frame(self.page, bg=WALL)
        row.pack(anchor="w", pady=(self.px(10), 0))
        tk.Label(row, text=title, bg=WALL, fg=DIM, font=(BODY, 11), width=10, anchor="w").pack(side="left")
        for code, words in options:
            tk.Radiobutton(row, text=words, value=code, variable=variable, bg=WALL, fg=PALE, selectcolor=RAIL, activebackground=WALL,
                           activeforeground=PALE, font=(BODY, 11), bd=0, highlightthickness=0).pack(side="left", padx=(0, self.px(14)))

    def choose_file(self):
        path = filedialog.askopenfilename(title="Choose the film", filetypes=[
            ("AAF or video", "*.aaf *.mp4 *.mov *.mxf *.mkv *.avi *.m4v *.mpg *.mpeg *.webm *.mts *.m2ts *.wmv"), ("All files", "*.*")])
        if path:
            self.run(path)

    def choose_folder(self):
        path = filedialog.askdirectory(title="Choose the film's folder")
        if path:
            self.run(path)

    def run(self, path, *more):
        self.path, self.status, self.began = os.path.normpath(path), {}, time.time()
        handle, self.file = tempfile.mkstemp(".status", "doc post ")
        os.close(handle)
        start = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "start.py")
        self.engine = subprocess.Popen([sys.executable, start, "run", self.path, "--status", self.file, "--style", self.style.get(), *(["--for", self.choice.get()] if self.choice.get() else []), *more],
                                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0) | getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0))
        self.clear()
        self.root.title(f"{os.path.splitext(os.path.basename(self.path))[0]} - Doc Post")
        self.stage = self.text("Reading the film", 20, font=HEAD, pady=(4, 8))
        self.detail = self.text("", color=DIM)
        self.buttons(("Stop", self.stop, False))
        self.poll()

    def read(self):
        try:
            with open(self.file, encoding="utf-8") as f:
                found = dict(line.rstrip("\n").split("=", 1) for line in f if "=" in line)
            if found:
                self.status = found
        except OSError:
            pass                        # it is being replaced at this moment

    def poll(self):
        ended = self.engine.poll() is not None
        self.read()
        state = self.status.get("state", "")
        if ended:
            self.engine = None
            for name in (self.file, self.file + ".cancel", self.file + ".part"):
                if os.path.exists(name):
                    os.remove(name)
            self.draw()
            {"done": self.done_page, "missing": self.missing_page, "cancelled": self.start_page}.get(state, self.error_page)()
            return
        p = float(self.status.get("progress", 0) or 0)
        self.stage.configure(text=[words for at, words in STAGES if p >= at][-1])
        s = int(time.time() - self.began)
        self.detail.configure(text=f"{s // 60}:{s % 60:02d}   {self.status.get('message', '')[:90]}")
        self.draw()
        self.root.after(200, self.poll)

    def stop(self):
        open(self.file + ".cancel", "w").close()
        self.stage.configure(text="Stopping")

    def done_page(self):
        s = self.status
        self.clear()
        self.root.bell()
        spots = int(s.get("review", 0) or 0)
        if not s.get("final"):
            self.text("The session is ready, but there was no sound to export", 20, BAD, HEAD, (4, 8))
        elif s.get("checks") == "fail":
            self.text("Finished, but not ready to deliver", 20, BAD, HEAD, (4, 8))
            self.text("Did not pass: " + ", ".join(FAILED.get(c, c) for c in s.get("failed", "").split(",")) + ". The report says why.")
        else:
            self.text("The film's sound is finished", 20, GOOD, HEAD, (4, 8))
            self.text(f"{s.get('place', 'TV')} {s['tv_loudness']} LUFS and YouTube {s['web_loudness']} LUFS"
                      + (f", with {s['stems']} separate stems." if s.get("stems", "0") != "0" else ".")
                      + f" {s['passed']} checks passed.")
        if spots:
            self.text(f"{spots} {'spot' if spots == 1 else 'spots'} to look at, listed in the report with timecode.")
        self.text("The levels were set by measuring. Listen before you deliver.", color=DIM)
        main = ("Watch the film", lambda: self.open(s["video"]), True) if s.get("video") else \
            ("Open the files", lambda: self.open(s["final"]), True) if s.get("final") else ("Read the report", lambda: self.open(s["report"]), True)
        rest = [("Open the files", lambda: self.open(s["final"]), False)] if s.get("video") else []
        rest += [("Report", lambda: self.open(s["report"]), False)] if s.get("final") else []
        rest += [("Before and after", lambda: self.open(s["listen"]), False)] if s.get("listen") else []
        rest += [("Open in REAPER", lambda: self.open(s["project"]), False), ("Another film", self.start_page, False)]
        self.buttons(main, *rest)

    def missing_page(self):
        names = [n for n in self.status.get("names", "").split("|") if n]
        self.clear()
        count = self.status.get("missing", len(names))
        self.text(f"{count} sound {'file is' if str(count) == '1' else 'files are'} missing", 20, BAD, HEAD, (4, 8))
        self.text(", ".join(names[:8]) + (" and more" if len(names) > 8 else ""))
        self.text("Put them anywhere in the film's folder and try again.", color=DIM)

        def copy():
            self.root.clipboard_clear()
            self.root.clipboard_append("\n".join(names))
        self.buttons(("Try again", lambda: self.run(self.path), True), ("Copy the list", copy, False),
                     ("Go on, leave them silent", lambda: self.run(self.path, "--allow-missing"), False), ("Another film", self.start_page, False))

    def error_page(self):
        self.clear()
        self.text("The film could not be finished", 20, BAD, HEAD, (4, 8))
        self.text(self.status.get("message") or "The engine stopped without a word. Run the installer again.")
        self.buttons(("Another film", self.start_page, True), ("Try again", lambda: self.run(self.path), False))

    def open(self, path):
        try:
            os.startfile(path)
        except OSError as e:
            messagebox.showwarning("Doc Post", f"{os.path.basename(path)} could not be opened.\n{e.strerror}")

    def close(self):
        if self.engine:
            if not messagebox.askyesno("Doc Post", "The film is not finished. Stop and close?"):
                return
            self.stop()
            try:
                self.engine.wait(20)
            except subprocess.TimeoutExpired:
                self.engine.terminate()
        self.root.destroy()


def _mix(a, b, part):
    a, b = ([int(c[i:i + 2], 16) for i in (1, 3, 5)] for c in (a, b))
    return "#" + "".join(f"{round(x * part + y * (1 - part)):02x}" for x, y in zip(a, b))


def main(path=""):
    app = App(path)
    app.root.mainloop()
    return 0
