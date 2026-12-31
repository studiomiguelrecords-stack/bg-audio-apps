"""Starts the engine from anywhere. REAPER uses pythonw, which has no console, so messages go to a log."""
import os
import sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
if sys.stdout is None or sys.stderr is None:
    sys.stdout = sys.stderr = open(os.path.join(here, "window.log" if len(sys.argv) < 2 or sys.argv[1] != "run" else "last run.log"), "w", encoding="utf-8")

# The button in the browser starts this one, and talks over standard input and output.
if len(sys.argv) > 1 and sys.argv[1] == "browser":
    from docpost.grab import serve  # noqa: E402
    sys.exit(serve())

# Nothing, or only a film: that is somebody clicking the icon or dropping a film on it.
if len(sys.argv) < 2 or sys.argv[1] not in ("run", "scan", "-h", "--help"):
    from docpost.app import main as window  # noqa: E402
    dropped = sorted(sys.argv[1:], key=lambda p: not p.lower().endswith(".aaf"))     # with several files the AAF leads
    sys.exit(window(dropped[0] if dropped else ""))

from docpost.__main__ import main  # noqa: E402

sys.exit(main())
