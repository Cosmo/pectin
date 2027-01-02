"""Workspace preferences shared by CLI and desktop. All defaults stay under build/."""
from pathlib import Path
import json
import os
import tempfile

from .source import ROOT

HOME = Path(os.environ.get("PECTIN_HOME") or ROOT / "build").expanduser().resolve()
CONFIG = HOME / "settings.json"
FOLDERS = {"output-dir": "output", "cache": "cache", "download-dir": "downloads",
           "toolchain": "tools", "packages": "packages", "work-dir": "tmp"}
LABELS = {"output-dir": "Build output", "cache": "Verified inputs", "download-dir": "macOS downloads",
          "toolchain": "Build tools", "packages": "Tool downloads", "work-dir": "Temporary files"}


def preferences():
    if not CONFIG.exists():
        return {}
    values = json.loads(CONFIG.read_text(encoding="utf8"))
    if not isinstance(values, dict) or any(k not in FOLDERS or not isinstance(v, str)
                                          or not Path(v).is_absolute() for k, v in values.items()):
        raise ValueError(f"Invalid directory settings in {CONFIG}")
    return values


def paths():
    values = preferences()
    return {key: Path(values.get(key, HOME / name)) for key, name in FOLDERS.items()}


def save(values):
    clean = {}
    for key, item in values.items():
        if key not in FOLDERS or not str(item).strip():
            raise ValueError("Choose a directory for each setting.")
        path = Path(item).expanduser().resolve()
        if path.exists() and not path.is_dir():
            raise ValueError(f"Expected a directory at {path}")
        if path.is_relative_to(HOME / "sources"):
            raise ValueError("The source cache is reserved for Git.")
        if key in ("toolchain", "work-dir") and any(c.isspace() or c == "," for c in str(path)):
            raise ValueError(f"Choose a {LABELS[key]} path without spaces or commas.")
        if path != HOME / FOLDERS[key]:
            clean[key] = str(path)
    HOME.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile("w", dir=HOME, encoding="utf8", delete=False) as f:
        json.dump(clean, f, indent=2, sort_keys=True)
        f.write("\n")
    Path(f.name).replace(CONFIG)
