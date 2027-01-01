"""Stage reviewed host tools in a private directory. Never execute files from the cache."""
import hashlib
from pathlib import Path
import sys
import tarfile
from types import SimpleNamespace
import zipfile

from . import file_io

REVISION = "189280d3e8c06b48c18d14a49ddf2927a3aa5a79"
UPSTREAM = "https://raw.githubusercontent.com/Cam396/ProjectMalum/" + REVISION + "/"
MODULES = {
    "apfs_tree.py": "5bdc5cda891b6e42787be26dd3c495a9242d51f0bc405b720de5828f01db9b76",
    "apfs_write.py": "e186f173b6b1fd2e89bf391b79ad1747894d5e0f7bb081bf0e1d53cf2bf1dfaf",
    "apfs_files.py": "9eeefb24a6dc9254ca255c7df1963995aaa549434be6d8af533c011c9ac95412",
    "apfs_read.py": "c9a23d320812396991264b2098ca6a1c36d5b5936ed193944b5baa1e8521afcc",
    "apfs_space.py": "d5c58db5318c2795a9f6a5111dd27276a665d803c86c80a996c9039c2f4f003c",
    "apfs_xart.py": "104c3bc75c2558b1585324d2a8f61ee29ecf3085e333bf9ba978052ac8f50d7b",
    "fat32.py": "5bab7b81be9509c4b71608d10ea707b63e34c3111b6d63cd9b0a179c5f0d2ff3",
    "LICENSE": "a0b55eb2ae5527d4b792b0beccc9016c3ad7e524269ee41d74119f574930863c",
}
WINDOWS_IPSW = "ipsw_3.1.764_windows_x86_64.zip"
WINDOWS_SHA = "2c8a1b65c8e87124d0e4f52cd9f313333f403b23511474963a60673e93ed3273"
MAC_IPSW = "ipsw_3.1.764_macOS_universal.tar.gz"
MAC_SHA = "db5d91076ad225b86937f20c4a8b3456080c6229757879d307a3a13a12e0fd49"
IPSW_ARCHIVE = "ipsw_3.1.764_linux_x86_64.tar.gz"
IPSW_SHA = "8b34108444db320ac4d715a0b7ece5bd92e9725309a09eb7f1bbd566567c5581"


def decoder(cache, work):
    from tools.imager_prepare import sources

    url = "https://github.com/blacktop/ipsw/releases/download/v3.1.764/"
    if sys.platform == "win32":
        binary = work / "ipsw.exe"
        archive = sources.fetch(cache / WINDOWS_IPSW, url + WINDOWS_IPSW, WINDOWS_SHA)
        with zipfile.ZipFile(archive) as package:
            binary.write_bytes(package.read("ipsw.exe"))
        return binary
    name, sha = (MAC_IPSW, MAC_SHA) if sys.platform == "darwin" else (IPSW_ARCHIVE, IPSW_SHA)
    archive = sources.fetch(cache / name, url + name, sha)
    binary = work / "ipsw"
    with tarfile.open(archive, "r:gz") as tf:
        member = tf.getmember("ipsw")
        if not member.isfile():
            raise ValueError("Expected the ipsw executable")
        binary.write_bytes(tf.extractfile(member).read())
    binary.chmod(0o700)
    return binary


def cached(cache):
    """Presence only. filesystem verifies each digest before importing any module."""
    return all((cache / "malum" / name).is_file() for name in MODULES)


def filesystem(cache, work, *, offline=False):
    """Cam396 Project Malum v0.3.6. See third_party/malum for provenance."""
    folder = work / "malum"
    folder.mkdir()
    for name, sha in MODULES.items():
        url = UPSTREAM + ("" if name == "LICENSE" else "core/installer/") + name
        path = cache / "malum" / name
        if not offline:
            from tools.imager_prepare import sources
            sources.fetch(path, url, sha)
        if path.is_symlink() or not path.is_file():
            raise ValueError(f"Expected a regular file: {path}")
        data = path.read_bytes()
        if hashlib.sha256(data).hexdigest() != sha:
            raise ValueError(f"Changed host module {name}")
        (folder / name).write_bytes(data)
    names = [Path(name).stem for name in MODULES if name.endswith(".py")]
    saved = {name: sys.modules.pop(name) for name in names if name in sys.modules}
    sys.path.insert(0, str(folder))
    try:
        import apfs_files, apfs_read, apfs_space, apfs_tree, apfs_write, apfs_xart, fat32
        for module in (apfs_files, apfs_read, apfs_space, apfs_tree, apfs_write, apfs_xart, fat32):
            if Path(module.__file__).parent != folder:
                raise ValueError("Unexpected filesystem module in this Python process")
        # Limit the Windows file adapter to private module instances.
        if sys.platform == "win32":
            apfs_read.os = apfs_write.os = file_io
        return SimpleNamespace(files=apfs_files, read=apfs_read, write=apfs_write,
                               allocated=apfs_space.allocated, checksum=apfs_xart.checksum, fat=fat32)
    finally:
        sys.path.pop(0)
        for name in names:
            sys.modules.pop(name, None)
        sys.modules.update(saved)
