"""ERASE a drive, write an image to it and read the whole drive back. Run with sudo.

    sudo python3 -I tools/linux/write_drive.py build/linux/pectin.img /dev/disk/by-id/ata-OR-usb-NAME_SERIAL

The device must be a whole disk under /dev/disk/by-id, unmounted and exactly the size of the image.
"""

import array
import fcntl
import os
import struct
import subprocess
import sys
import time

CHUNK = 4 << 20
HEAD = 1 << 20  # The partition table goes last, so an interrupted write leaves no valid disk.
BLKDISCARD, BLKGETSIZE64, BLKFLSBUF = 0x1277, 0x80081272, 0x1261


def say(*text):
    print(time.strftime("%H:%M:%S"), *text, flush=True)


def write(image, device):
    """Return True if the device reads back identical to the image."""
    img = os.open(image, os.O_RDONLY)
    # O_EXCL fails while a partition is mounted. The lock keeps udev and the desktop away.
    dev = os.open(device, os.O_RDWR | os.O_EXCL)
    fcntl.flock(dev, fcntl.LOCK_EX | fcntl.LOCK_NB)
    size = array.array("Q", [0])
    fcntl.ioctl(dev, BLKGETSIZE64, size)
    size = size[0]
    if size != os.fstat(img).st_size:
        raise SystemExit(f"The drive has {size} bytes. Rebuild the image with --bytes {size}.")

    def copy(at, end):
        while at < end:
            data = memoryview(os.pread(img, min(CHUNK, end - at), at))
            if not data:
                raise OSError("Short read from the image")
            while data:
                n = os.pwrite(dev, data, at)
                data, at = data[n:], at + n

    def verify(repair):
        fcntl.ioctl(dev, BLKFLSBUF)
        bad = 0
        for at in range(0, size, CHUNK):
            n = min(CHUNK, size - at)
            want, got = os.pread(img, n, at), os.pread(dev, n, at)
            if len(want) != n or len(got) != n:
                raise OSError("Short read")
            if want != got:
                bad += 1
                if repair:
                    copy(at, at + n)
            if at % (20 << 30) == 0:
                say(f"compared {at / 1e9:.0f} GB, {bad} differing chunks")
        os.fsync(dev)
        return bad

    say("Discarding the old contents")
    try:
        for at in range(0, size, 1 << 30):
            fcntl.ioctl(dev, BLKDISCARD, struct.pack("QQ", at, min(1 << 30, size - at)))
    except OSError:
        say("No discard support. The read-back rewrites whatever is left")
    end = done = shown = 0
    while True:
        try:
            start = os.lseek(img, end, os.SEEK_DATA)
        except OSError:
            break
        end = os.lseek(img, start, os.SEEK_HOLE)
        if end > HEAD:
            copy(max(start, HEAD), end)
            done += end - max(start, HEAD)
        if done - shown > 2 << 30:
            shown = done
            os.fsync(dev)
            say(f"written {done / 1e9:.1f} GB")
    os.fsync(dev)
    copy(0, min(HEAD, size))
    os.fsync(dev)
    say("Written. Reading back the whole drive")
    bad = verify(True)
    if bad:
        say(f"{bad} chunks still held old data and were rewritten. Reading back again")
        bad = verify(False)
    say("The drive matches the image exactly" if not bad else f"FAILED: {bad} chunks differ")
    return not bad


def main():
    if len(sys.argv) != 3 or os.geteuid():
        raise SystemExit(__doc__)
    image, device = sys.argv[1:]
    name = os.path.basename(os.path.realpath(device))
    if not device.startswith("/dev/disk/by-id/") or not os.path.isdir("/sys/block/" + name):
        raise SystemExit("Name a whole disk under /dev/disk/by-id")
    if image.endswith(".incomplete"):
        raise SystemExit("This is a layout test, not a complete image")
    subprocess.run(["lsblk", "-o", "NAME,SIZE,MODEL,SERIAL,TRAN,FSTYPE,LABEL,MOUNTPOINTS", device], check=True)
    serial = subprocess.check_output(["lsblk", "-dno", "SERIAL", device], text=True).strip()
    if not serial:
        raise SystemExit("This drive reports no serial number")
    if input("EVERYTHING on this drive will be erased. Type its serial number to continue: ").strip() != serial:
        raise SystemExit("No match. Nothing was written.")
    sys.exit(not write(image, device))


if __name__ == "__main__":
    main()
