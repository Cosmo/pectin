"""GPT geometry and Pi firmware options for a new image."""
import struct
from uuid import UUID, uuid4
from zlib import crc32

MIB = 1024 * 1024
SECTOR = 512
BOOT = 1024 * MIB
MIN_DRIVE = 31_000_000_000  # Some drives sold as 32 GB are slightly smaller. Matches minimumBytes in Drive.swift.
ISC_SIZE = 2048 * MIB
ISC = "69646961-6700-11AA-AA11-00306543ECAC"
STORE = "F89ABB7A-0FAE-4FDF-8BE8-25943763B01B"
EFI = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
APFS = "7C3457EF-0000-11AA-AA11-00306543ECAC"


def partition_map(size, root):
    return encode_map(size, root, uuid4(), uuid4(), uuid4(), uuid4())


def encode_map(size, root, disk, store, boot, isc, *, drive_size=None):
    """Encode a new layout or reproduce both GPTs for a prepared image."""
    if size < MIN_DRIVE or size % SECTOR:
        raise ValueError("At least 31 GB with 512-byte logical sectors is required")
    # Partition extents belong to the installation. GPT headers, usable LBAs
    # and the protective MBR always describe the physical destination.
    if drive_size is None:
        drive_size = size
    if drive_size < size or drive_size % SECTOR:
        raise ValueError("The drive must fit this image and use whole 512-byte sectors.")
    last = drive_size // SECTOR - 1
    # Exclude the backup GPT (32 table sectors and its header) before aligning.
    isc_end = (size - 33 * SECTOR) // MIB * MIB
    isc_start = isc_end - ISC_SIZE
    parts = [(STORE, "Pectin Store", MIB, 2 * MIB, store),
             (EFI, "BOOT", 2 * MIB, 2 * MIB + BOOT, boot),
             (APFS, "Pectin System", 2 * MIB + BOOT, isc_start, root),
             (ISC, "iBootSystemContainer", isc_start, isc_end, isc)]
    table = bytearray(128 * 128)
    for i, (kind, name, begin, stop, guid) in enumerate(parts):
        struct.pack_into("<16s16sQQQ72s", table, 128*i, UUID(kind).bytes_le, guid.bytes_le,
                         begin//SECTOR, stop//SECTOR-1, 0, name.encode("utf-16le"))

    def header(here, other, entries):
        data = bytearray(SECTOR)
        struct.pack_into("<8sIIIIQQQQ16sQIII", data, 0, b"EFI PART", 0x10000, 92, 0, 0,
                         here, other, 34, last-33, disk.bytes_le, entries, 128, 128, crc32(table))
        struct.pack_into("<I", data, 16, crc32(data[:92]))
        return data

    mbr = bytearray(SECTOR)
    struct.pack_into("<8sII", mbr, 446, bytes.fromhex("00000200eeffffff"), 1, min(last, 0xffffffff))
    mbr[510:] = b"\x55\xaa"
    return mbr + header(1, last, 2) + table, table + header(last, 1, last-32), parts


def map_for_drive(start, drive_size):
    """Preserve all partition entries and GUIDs when moving the secondary GPT."""
    size, _, parts = geometry(start)
    disk = UUID(bytes_le=start[568:584])
    store, boot, root, isc = [part[-1] for part in parts]
    primary, backup, _ = encode_map(size, root, disk, store, boot, isc, drive_size=drive_size)
    if primary[1024:] != start[1024:len(primary)]:
        raise ValueError("Unexpected change to the Pectin partition table")
    return primary, backup


def geometry(start):
    if len(start) != (2 * MIB) or start[512:520] != b"EFI PART":
        raise ValueError("Expected a Pectin whole-disk image with a 512-byte GPT")
    size = (struct.unpack_from("<Q", start, 512 + 32)[0] + 1) * SECTOR
    disk, store, boot, root, isc = [
        UUID(bytes_le=start[p:p+16]) for p in (512+56, 1040, 1168, 1296, 1424)]
    if len({disk, store, boot, root, isc, UUID(int=0)}) != 6:
        raise ValueError("Missing or duplicate GPT identifiers")
    primary, secondary, parts = encode_map(size, root, disk, store, boot, isc)
    if start != primary.ljust((2 * MIB), b"\0"):
        raise ValueError("Incorrect GPT or nonempty Pectin Store. Use fresh installer output.")
    return size, secondary, parts


HDMI_BOOTS = ("logo", "verbose")
UART_LOGS = ("brief", "verbose", "firmware", "off")
UART_CONSOLES = ("debug", "header")
FAN_CURVES = ("default", "quiet")
QUIET_FAN_CURVE = (
    "# Optional quieter fan curve",
    "dtparam=fan_temp0=55000",
    "dtparam=fan_temp0_hyst=5000",
    "dtparam=fan_temp0_speed=75",
    "dtparam=fan_temp1=65000",
    "dtparam=fan_temp1_hyst=5000",
    "dtparam=fan_temp1_speed=110",
    "dtparam=fan_temp2=72000",
    "dtparam=fan_temp2_hyst=5000",
    "dtparam=fan_temp2_speed=160",
    "dtparam=fan_temp3=78000",
    "dtparam=fan_temp3_hyst=5000",
    "dtparam=fan_temp3_speed=255",
)


def boot_command(template, root, *, hdmi_boot="logo", uart_log="brief"):
    """Bind the installer command line to the new system partition."""
    if hdmi_boot not in HDMI_BOOTS:
        raise ValueError(f"Unsupported HDMI boot mode: {hdmi_boot}")
    if uart_log not in UART_LOGS:
        raise ValueError(f"Unsupported UART log mode: {uart_log}")
    if hdmi_boot == "verbose" and uart_log == "verbose":
        raise ValueError("Verbose HDMI (-v) and verbose macOS UART logging cannot be enabled together")
    roots = [word for word in template.split() if word.startswith("root=")]
    if (len(template.splitlines()) != 1 or "\0" in template or
            roots != ["root=PARTUUID={root_uuid}"] or template.count("{root_uuid}") != 1):
        raise ValueError("Expected one line with a single root=PARTUUID={root_uuid} in config/cmdline.txt")
    bound = template.replace("{root_uuid}", str(root).upper())
    if hdmi_boot == "logo" and uart_log == "brief":
        return bound
    words = [word for word in bound.split() if word not in ("console=serial0,115200", "quiet", "-v")]
    root_idx = next(i for i, word in enumerate(words) if word.startswith("root="))
    prefix = []
    if uart_log != "off":
        prefix.append("console=serial0,115200")
    if uart_log in ("brief", "firmware"):
        prefix.append("quiet")
    if hdmi_boot == "verbose":
        prefix.append("-v")
    words[root_idx:root_idx] = prefix
    return " ".join(words) + ("\n" if template.endswith("\n") else "")


def boot_config(template, *, uart_log="brief", uart_console="debug", fan_curve="default"):
    """Apply optional per-drive firmware UART and fan settings to BOOT/config.txt."""
    if uart_log not in UART_LOGS:
        raise ValueError(f"Unsupported UART log mode: {uart_log}")
    if uart_console not in UART_CONSOLES:
        raise ValueError(f"Unsupported UART console connector: {uart_console}")
    if fan_curve not in FAN_CURVES:
        raise ValueError(f"Unsupported fan curve: {fan_curve}")
    if uart_log == "off" and uart_console == "header":
        raise ValueError("--uart-console header requires UART logging to be enabled")
    want_firmware_log = uart_log in ("verbose", "firmware")
    if not want_firmware_log and uart_console == "debug" and fan_curve == "default":
        return template

    lines = template.splitlines(keepends=True)
    section = None
    second_stage = 0
    uart0_disabled = 0
    rp1_enabled = 0
    console_enabled = 0
    out = []
    for raw in lines:
        nl = "\n" if raw.endswith("\n") else ""
        line = raw[:-1] if nl else raw
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            section = stripped
        elif want_firmware_log and stripped == "uart_2ndstage=0":
            line = "uart_2ndstage=1"
            second_stage += 1
        elif uart_console == "header":
            if section == "[board-type=0x17]" and stripped == "dtparam=uart0=on":
                line = "#dtparam=uart0=on"
                uart0_disabled += 1
            elif section in ("[board-type=0x17]", "[pi500]", "[cm5]"):
                if stripped == "#enable_rp1_uart=1":
                    line = "enable_rp1_uart=1"
                    rp1_enabled += 1
                elif stripped == "#dtparam=uart0_console=on":
                    line = "dtparam=uart0_console=on"
                    console_enabled += 1
        out.append(line + nl)

    if want_firmware_log and second_stage != 1:
        raise ValueError("Expected a single uart_2ndstage=0 line in config/config.txt")
    if uart_console == "header" and (uart0_disabled != 1 or rp1_enabled != 3 or console_enabled != 3):
        raise ValueError("Expected board UART console lines in config/config.txt")
    result = "".join(out)
    if fan_curve == "quiet":
        if section != "[all]":
            raise ValueError("Expected config/config.txt to end in an [all] section")
        sep = "\n" if result.endswith("\n") else "\n\n"
        result += sep + "\n".join(QUIET_FAN_CURVE) + "\n"
    return result
