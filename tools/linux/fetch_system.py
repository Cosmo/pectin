"""Stage the three verified macOS volumes in build/linux."""

import os
import shutil
import stat

from projects import WORK

# isort: split
import linux_build as lb
import restore

stream = lb.ipsw_stream
media = lb.media


def check_release(manifest):
    if (
        media.BUILD != "26B131"
        or media.IMAGES["OS"][1] != "sha256:" + restore.SYSTEM
        or media.IMAGES["Cryptex1,SystemOS"][1] != "sha256:" + restore.CRYPTEX
    ):
        raise ValueError("Incompatible installer versions")
    return restore.identity(manifest, media.BUILD)


def fetch():
    WORK.mkdir(mode=0o700, exist_ok=True)
    if os.geteuid() == 0 or WORK.is_symlink() or WORK.stat().st_uid != os.getuid():
        raise ValueError("Run unprivileged with a private work directory")
    with stream.Ipsw() as ipsw:
        manifest = ipsw.archive.read("BuildManifest.plist")
        identity = check_release(manifest)
        del identity["MacKernelCache"]  # from another device, only the kernel build needs it
        if identity != ipsw.manifest:
            raise ValueError("Apple build identities differ")
        (WORK / "BuildManifest.plist").write_bytes(manifest)
        resume = stream.Resume(WORK / "resume.json", media.BUILD)
        for key in lb.ORDER:
            path = WORK / media.IMAGES[key][0]
            size = stream.image_size(ipsw, key)
            print(key, size, flush=True)
            if os.path.lexists(path) and not stat.S_ISREG(path.lstat().st_mode):
                raise ValueError("Refusing non-regular file")
            with os.fdopen(
                os.open(path, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW | os.O_NONBLOCK, 0o600), "r+b"
            ) as f:
                st = os.fstat(f.fileno())
                if not stat.S_ISREG(st.st_mode) or st.st_nlink != 1:
                    raise ValueError("Expected regular file")
                if shutil.disk_usage(WORK).free < size - st.st_blocks * 512 + (5 << 30):
                    raise OSError("Need more room for system images")
                f.truncate(size)
                stream.write_image(ipsw, key, f.fileno(), 0, resume)
        print("System images verified.")


if __name__ == "__main__":
    os.umask(0o077)
    fetch()
