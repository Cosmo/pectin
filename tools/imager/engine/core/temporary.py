"""Remove only a job's private directory, including briefly locked Windows SDK files."""
from contextlib import contextmanager
import tempfile
import time


def cleanup(temp):
    """Briefly retry a Windows sharing violation on a private build directory."""
    for delay in (0.05, 0.15, 0.4, 1.0, 2.0, None):
        try:
            temp.cleanup()
            return
        except OSError as exc:
            if delay is None or getattr(exc, "winerror", None) not in (32, 33, 145):
                raise
            time.sleep(delay)


@contextmanager
def build_directory(*, prefix, dir):
    temp = tempfile.TemporaryDirectory(prefix=prefix, dir=dir)
    try:
        yield temp.name
    except BaseException as error:
        try:
            cleanup(temp)
        except OSError as failure:
            error.add_note(f"Could not remove temporary directory {temp.name}: {failure}")
        raise
    else:
        cleanup(temp)
