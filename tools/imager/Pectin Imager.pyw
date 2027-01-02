"""Double-click on Windows after preparing the GUI environment."""
import ctypes
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
try:
    from pectin_imager.gui import launch
    launch()
except Exception as exc:
    if sys.platform != "win32":
        raise
    ctypes.windll.user32.MessageBoxW(None, str(exc), "Pectin Imager", 0x10)
    sys.exit(1)
