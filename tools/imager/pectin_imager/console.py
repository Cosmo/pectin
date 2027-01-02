"""Small terminal list picker with a line-oriented interface for scripts."""
from contextlib import contextmanager
import os
import shutil
import sys
import textwrap


def width():
    return max(20, min(88, shutil.get_terminal_size().columns - 1))


def interactive():
    return sys.stdin.isatty() and sys.stdout.isatty() and os.getenv("TERM") != "dumb"


def style(text, code):
    if (not sys.stdout.isatty() or "NO_COLOR" in os.environ or os.getenv("TERM") == "dumb"
            or (os.name == "nt" and not (os.getenv("WT_SESSION") or os.getenv("TERM")))):
        return text
    return f"\033[{code}m{text}\033[0m"


def heading(text):
    return style(text, "1;36")


def line(text):
    print(textwrap.fill(text, width(), break_on_hyphens=False))


def rule():
    print(style("─" * width(), "2"))


def banner(release, host, profile):
    columns = width()
    print()
    if columns < 55:
        print(heading("  Pectin Imager"))
        line(f"  {release}  /  {profile}")
    else:
        left = "  Pectin Imager   /   Raspberry Pi 5"
        print(heading(left) + style(release.rjust(columns - len(left)), "1"))
        print(style("  " + host + profile.rjust(columns - len(host) - 2), "2"))
    rule()


def section(title):
    print("\n" + heading(title))


def text_row(key, label, active, columns):
    prefix = " › " if active else "   "
    if len(label) > columns - 8:
        label = label[:columns - 9] + "…"
    if active:
        return style(f"{prefix}{key}   {label} ", "1;30;46")
    return f"{prefix}{heading(key)}   {label}"


@contextmanager
def keyboard():
    """Return a key reader while the list is active. Restore the terminal before subprocesses."""
    if os.name == "nt":
        import msvcrt
        import ctypes
        api = ctypes.windll.kernel32
        handle = ctypes.c_void_p(msvcrt.get_osfhandle(sys.stdout.fileno()))
        mode = ctypes.c_ulong()
        if not api.GetConsoleMode(handle, ctypes.byref(mode)) or not api.SetConsoleMode(handle, mode.value | 4):
            yield None
            return

        def read():
            key = msvcrt.getwch()
            if key in ("\x00", "\xe0"):
                return {"H": "up", "P": "down", "G": "home", "O": "end"}.get(msvcrt.getwch(), "")
            return key
        try:
            yield read
        finally:
            api.SetConsoleMode(handle, mode.value)
    else:
        import select
        import termios
        import tty
        fd = sys.stdin.fileno()
        saved = termios.tcgetattr(fd)

        def read():
            key = os.read(fd, 1)
            if key == b"\x1b" and select.select([fd], [], [], 0.08)[0]:
                if os.read(fd, 1) in (b"[", b"O") and select.select([fd], [], [], 0.08)[0]:
                    return {b"A": "up", b"B": "down", b"H": "home", b"F": "end"}.get(os.read(fd, 1), "")
            return key.decode("ascii", "ignore")
        try:
            tty.setcbreak(fd)
            yield read
        finally:
            termios.tcsetattr(fd, termios.TCSADRAIN, saved)


def picker(items, *, groups=None, default=0):
    """Items are (shortcut, title) pairs. Return None for ordinary line input."""
    groups = groups or {}
    keys = [key for key, _ in items]
    columns = width()
    lines = len(items) + len(groups) + 1
    live = (interactive() and columns >= 45 and shutil.get_terminal_size().lines > lines + 5
            and all(len(key) == 1 for key in keys))

    def render(index):
        rows = []
        for i, (key, label) in enumerate(items):
            if key in groups:
                rows.append(style("  " + groups[key].upper(), "2"))
            if index is None and len(label) > columns - 8:
                rows.extend(textwrap.wrap(f"   {key.upper()}   {label}", columns, subsequent_indent="       "))
            else:
                rows.append(text_row(key.upper(), label, i == index, columns))
        return rows

    if live:
        with keyboard() as read:
            if read:
                index = default
                hint = "  ↑ ↓  Select    Enter  Confirm    B  Back    Q  Quit    H  Help"
                if columns < len(hint):
                    hint = "  ↑ ↓  Enter    B Back    Q Quit    H Help"
                try:
                    print("\033[?25l", end="")
                    while True:
                        # Clear each whole line, including the tail of the previous highlight.
                        rows = [*render(index), style(hint, "2")]
                        print("\n".join("\r\033[2K" + row for row in rows), end="", flush=True)
                        key = read().lower()
                        if key in ("\x03", "\x04", "q"):
                            raise EOFError
                        if key in ("b", "\x1b"):
                            return "b"
                        if key in ("h", "?"):
                            return "h"
                        if key in ("\r", "\n"):
                            return keys[index]
                        if key in keys:
                            return key
                        if key in ("up", "down", "\t"):
                            index = (index + (-1 if key == "up" else 1)) % len(keys)
                        elif key in ("home", "end"):
                            index = 0 if key == "home" else len(keys) - 1
                        print(f"\r\033[{lines - 1}A", end="")
                finally:
                    print(f"\r\033[{lines - 1}A\033[J\033[?25h", end="", flush=True)
    print("\n".join(render(None)))
    return None
