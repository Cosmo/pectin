"""Extract the macOS 15.5 headers and link stubs on NTFS without creating symlinks."""
import os
import posixpath
import shutil
import stat

from tools.installer.toolchain.metal_build import sdk_chunks


def sdk_entries(pkg):
    """The 082-41241 package uses unpadded, old portable ASCII cpio headers."""
    chunks = iter(sdk_chunks(pkg, "tar.exe"))
    buffer = bytearray()
    pos = 0

    def read(length):
        nonlocal pos
        if pos + length > len(buffer):
            del buffer[:pos]
            pos = 0
            while len(buffer) < length:
                chunk = next(chunks, None)
                if not chunk:
                    raise ValueError("Truncated SDK archive")
                buffer.extend(chunk)
        pos += length
        return buffer[pos-length:pos]

    while True:
        head = read(76)
        if head[:6] != b"070707":
            raise ValueError("Expected SDK odc archive")
        mode = int(head[18:24], 8)
        namesize, length = int(head[59:65], 8), int(head[65:76], 8)
        if not namesize or namesize > 4096 or length > 128 << 20:
            raise ValueError("Invalid SDK member length")
        name = read(namesize)
        if name[-1]:
            raise ValueError("Malformed SDK name")
        name = name[:-1].decode()
        if name == "TRAILER!!!":
            # Drain through EOF to check tar's exit status and the cpio padding.
            if length or any(buffer[pos:]) or any(any(chunk) for chunk in chunks):
                raise ValueError("Invalid SDK trailer")
            break
        yield name, mode, read(length)


def expand_sdk(pkg, sdk):
    # A normal Windows user may not create symlinks. Expand framework aliases
    # to hard links within this private SDK. No Developer Mode or elevation.
    prefix = "./Library/Developer/CommandLineTools/SDKs/MacOSX15.5.sdk/"
    aliases = {}
    sdk.mkdir()
    for name, mode, data in sdk_entries(pkg):
        if not name.startswith(prefix):
            continue
        key = name[len(prefix):]
        if not key.startswith(("usr/include/", "usr/lib/", "System/Library/Frameworks/")):
            continue
        path = sdk / key
        if ":" in key or "\\" in key or ".." in path.parts or not path.is_relative_to(sdk):
            raise ValueError("Unexpected SDK path")
        if stat.S_ISLNK(mode):
            aliases[key] = posixpath.normpath(posixpath.join(posixpath.dirname(key), data.decode()))
        elif stat.S_ISDIR(mode):
            path.mkdir(parents=True, exist_ok=True)
        elif stat.S_ISREG(mode):
            path.parent.mkdir(parents=True, exist_ok=True)
            with path.open("xb") as f:
                f.write(data)
        else:
            raise ValueError(f"Unsupported SDK member {key}")

    def resolve(key):
        for _ in range(32):
            if key == ".." or key.startswith(("../", "/")) or ":" in key or "\\" in key:
                raise ValueError("External SDK alias")
            parts = key.split("/")
            for i in range(1, len(parts) + 1):
                link = "/".join(parts[:i])
                if link in aliases:
                    key = "/".join([aliases[link], *parts[i:]])
                    break
            else:
                return sdk / key
        raise ValueError("Cyclic SDK alias")

    for key in sorted(aliases, key=lambda x: -x.count("/")):
        dest, src = sdk / key, resolve(key)
        if src.is_file():
            os.link(src, dest)
        elif src.is_dir():
            shutil.copytree(src, dest, copy_function=os.link)
