"""Keep detailed logs on disk and forward useful milestones to both user interfaces."""
import time
from . import service


PHASES = (
    ("Preparing macOS", "Checking the source profile"),
    ("Verified Pectin ", "Source verified"),
    ("Verified TF-A", "Firmware complete"),
    ("Verified Apple boot", "Preparing Apple components"),
    ("Extracting the verified macOS SDK", "Preparing the macOS SDK"),
    ("Verified cached PectinMetal", "Reusing verified PectinMetal"),
    ("Preparing Mesa", "Compiling graphics libraries"),
    ("[METAL]", "Building PectinMetal"),
    ("26B131 compatibility", "Compiling the kernel and drivers"),
    ("Verified BOOT", "Creating the APFS volumes"),
    ("Writing sparse image", "Writing the disk image"),
    ("Verifying sparse image", "Verifying the disk image"),
    ("Writing indexed", "Compressing the disk image"),
    ("Reading back compressed", "Checking the compressed image"),
    ("Downloading ", "Downloading macOS"),
)


def phase(line):
    if "signature records from Apple inputs" in line:
        return "Checking kernel and Metal signatures"
    return next((name for prefix, name in PHASES if line.startswith(prefix)), None)


def run(options, *, emit=print, detailed=False):
    last = 0

    def notify(line):
        nonlocal last
        now = time.monotonic()
        if (detailed or phase(line) or options["action"] == "cache" or now - last >= 5 or
                line.startswith(("Log ", "Local source ", "Custom source ", "Pectin Imager ", "Preparing ", "Verified ", "Created ",
                                 "Downloading ", "Extracting ", "To write this image", "This update", "Toolchain:"))
                or line.endswith("completed.")):
            last = now
            emit(line if detailed or len(line) < 210 else line[:207] + "...")
    return service.execute(options, notify)
