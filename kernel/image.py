"""Layout and atomic output for the Pi runtime image."""
from contextlib import contextmanager
from dataclasses import dataclass
from struct import Struct
from pathlib import Path
import sys
from tempfile import NamedTemporaryFile


# Paths on BOOT. The firmware applies bcm2712d0 to the other trees on boards with a D0 chip, and dwc2 when
# config.txt turns on the USB-C port. The rest is for displays and sound cards that config.txt names.
DEVICE_TREES = (
    "bcm2712-rpi-5-b.dtb",
    "bcm2712d0-rpi-5-b.dtb",
    "bcm2712-rpi-500.dtb",
    "bcm2712-rpi-cm5-cm5io.dtb",
    "bcm2712-rpi-cm5l-cm5io.dtb",
    "overlays/bcm2712d0.dtbo",
    "overlays/dwc2.dtbo",
    "overlays/vc4-kms-dsi-generic.dtbo",
    "overlays/hifiberry-dac.dtbo",
    "overlays/i2s-dac.dtbo",
    "overlays/max98357a.dtbo",
    "overlays/googlevoicehat-soundcard.dtbo",
)


def check_device_trees(firmware):
    missing = [name for name in DEVICE_TREES if not (firmware / name).is_file() or not (firmware / name).stat().st_size]
    if missing:
        raise SystemExit(f"Missing in {firmware}: {', '.join(missing)}\nRun \"make device-trees\" to download them.")


def verify_boot_files(boot):
    """Check the shared firmware payload before selecting any drive."""
    if (boot / "cmdline.txt").exists():
        raise ValueError("A universal runtime must not select a particular disk")
    if (boot / "nvram.bin").exists():
        raise ValueError("A universal runtime must not replace a drive's NVRAM")
    if (boot / "config.txt").read_bytes() != (Path(__file__).resolve().parents[1] / "config/config.txt").read_bytes():
        raise ValueError("Unexpected boot configuration. Rebuild the runtime")
    for name in ("armstub8-2712.bin", *DEVICE_TREES):
        path = boot / name
        if not path.is_file() or not path.stat().st_size:
            raise ValueError(f"Missing boot component {name}")


@contextmanager
def output_file(destination):
    """Keep the previous output intact until writing and verification succeed."""
    with NamedTemporaryFile(dir=destination.parent, prefix=".pectin-", delete=False) as stream:
        temporary = Path(stream.name)
        try:
            yield stream
            stream.close()
            temporary.replace(destination)
        finally:
            temporary.unlink(missing_ok=True)


def align64(length):
    return (length + 63) & ~63


@dataclass(frozen=True)
class BootArguments:
    """26B131 ARM boot_args. The firmware may update RAM and video in place."""

    virtual: int
    physical: int
    managed: int
    actual: int  # includes the panic region, must equal /chosen dram-size
    reserved_end: int
    framebuffer: int
    stride: int
    width: int
    height: int
    tree: int
    tree_length: int
    command: bytes

    _wire = Struct("<HH4x4Q6Q8xQI1024s4xQQ")

    @staticmethod
    def check_integrity_options(command):
        for option in command.split():
            name = option.partition(b"=")[0].lstrip(b"-").lower()
            if name == b"amfi" or name.startswith(b"amfi_"):
                raise ValueError("Remove AMFI overrides from the installation profile to preserve signature enforcement")

    def serial_slot(self):
        """Offset of the command terminator that Stage 1 can extend at boot."""
        if any(arg.partition(b"=")[0] == b"serial" for arg in self.command.split()):
            raise ValueError("Select the serial console in BOOT/cmdline.txt")
        if len(self.command) + len(self.serial_suffix) >= 1024:
            raise ValueError("No room for the serial console in the kernel command line")
        return 0x6c + len(self.command)

    serial_suffix = b" serial=3"

    def encode(self):
        self.check_integrity_options(self.command)
        if len(self.command) >= 1024 or b"\0" in self.command:
            raise ValueError("Expected at most 1023 command bytes without embedded NUL")
        if self.managed > self.actual or self.tree < self.physical:
            raise ValueError("Inconsistent memory description")
        return self._wire.pack(
            2, 2, self.virtual, self.physical, self.managed, self.reserved_end,
            self.framebuffer, 1, self.stride, self.width, self.height, 32,
            self.virtual + (self.tree - self.physical), self.tree_length,
            self.command, 0, self.actual,
        ).ljust(4096, b"\0")


WATCHDOG_MARKER = b"PectinWatchdogOn"     # kMarker in platform/bcm2712/watchdog.hpp


def keep_panic_log(pram_reg, record, copy, size, reset):
    """Stage 1: move a panic log out of /pram, which macOS clears when it starts. record is the
    /chosen property that says where the copy lies. Its 16 bytes stay zero without a log.
    A freeze leaves no log, only the watchdog's marker at the end of /pram. reset is the /chosen
    property that becomes 1 then."""
    if pram_reg % 4 or record % 4 or copy % 64 or size % 64 or reset % 4:
        raise ValueError("Unaligned panic log")
    marker = [int.from_bytes(WATCHDOG_MARKER[i:i + 8], "little") for i in (0, 8)]
    return f"""
    ldr     x9, ={pram_reg:#x}
    ldp     w13, w10, [x9]
    orr     x13, x13, x10, lsl #32
    ldr     x14, ={size - len(WATCHDOG_MARKER):#x}
    add     x14, x13, x14
    ldr     w11, [x13]
    ldr     w12, =0x46554e4b          /* embedded_panic_header magic */
    cmp     w11, w12
    b.ne    no_panic_log
    mov     x0, x13
    ldr     x1, ={copy:#x}
    ldr     x2, ={size:#x}
    bl      copy64
    str     wzr, [x13]
    stp     xzr, xzr, [x14]
    ldr     x9, ={record:#x}
    ldr     w10, ={copy:#x}
    str     w10, [x9]
    ldr     w10, ={size:#x}
    str     w10, [x9, #8]
    adr     x0, msg_panic_log
    bl      puts
    b       panic_log_done
no_panic_log:
    ldp     x10, x11, [x14]
    ldr     x12, ={marker[0]:#x}
    ldr     x9, ={marker[1]:#x}
    cmp     x10, x12
    ccmp    x11, x9, #0, eq
    b.ne    panic_log_done
    stp     xzr, xzr, [x14]
    ldr     x9, ={reset:#x}
    mov     w10, #1
    str     w10, [x9]
    adr     x0, msg_watchdog_reset
    bl      puts
panic_log_done:
"""


class ImageLayout:
    """Plan payload offsets before assembling the prefix that refers to them."""

    def __init__(self, reserved, limit, **payloads):
        if reserved <= 0 or reserved % 64:
            raise ValueError("Invalid image prefix reservation")
        self.reserved = reserved
        self.payloads = {name: bytes(data) for name, data in payloads.items()}
        self.offset = {}
        self.size = reserved
        for name, data in self.payloads.items():
            self.offset[name] = self.size
            self.size += align64(len(data))
        if self.size >= limit:
            raise ValueError("Runtime image reaches the mailbox reservation")

    def transfer(self, name, start, limit, *, clean=False):
        """Generate one position-independent transfer. copy64 advances x1 to the end."""
        size = align64(len(self.payloads[name]))
        if start % 64 or start < 0 or start + size > limit:
            raise ValueError(f"{name} cannot fit its aligned transfer in [{start:#x}, {limit:#x})")
        if not size:
            return ""
        code = f"""
    adr     x10, _start
    ldr     x11, ={self.offset[name]:#x}
    add     x0, x10, x11
    ldr     x1, ={start:#x}
    ldr     x2, ={size:#x}
    bl      copy64
"""
        if clean:
            code += f"""
    ldr     x0, ={start:#x}
1:  dc      cvac, x0
    add     x0, x0, #64
    cmp     x0, x1
    b.lo    1b
"""
        return code

    def write(self, destination, prefix):
        if not 0 < len(prefix) <= self.reserved:
            raise ValueError("Image prefix does not fit its reservation")
        with output_file(destination) as stream:
            stream.write(prefix)
            for name, data in self.payloads.items():
                stream.seek(self.offset[name])
                stream.write(data)
            if stream.tell() > self.size:
                raise ValueError("Image grew after layout")
            stream.truncate(self.size)


if __name__ == "__main__":
    check_device_trees(Path(sys.argv[1]))
