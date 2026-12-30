"""Starts the engine from anywhere. REAPER uses pythonw, which has no console, so messages go to a log."""
import os
import sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
if sys.stdout is None or sys.stderr is None:
    sys.stdout = sys.stderr = open(os.path.join(here, "last run.log"), "w", encoding="utf-8")

from docpost.__main__ import main  # noqa: E402

sys.exit(main())
