"""Keep the CLI usable with standard-library Python and Qt in a local venv."""
import importlib.util
import os
from pathlib import Path
import subprocess
import sys

from .source import ROOT


def launch():
    executable = "pythonw.exe" if Path(sys.executable).name.lower() == "pythonw.exe" else "python.exe"
    local = ROOT / ".venv" / ("Scripts/" + executable if os.name == "nt" else "bin/python")
    if local.is_file() and Path(sys.prefix).resolve() != local.parent.parent.resolve():
        raise SystemExit(subprocess.call([local, "-B", ROOT / "pectin-imager", "gui"]))
    if importlib.util.find_spec("PySide6") is None:
        raise ValueError("Qt is required for the desktop. See README.md or run "
                         "python -m pip install --require-hashes -r requirements-gui.txt in a virtual environment.")
    from .desktop import start
    start()
