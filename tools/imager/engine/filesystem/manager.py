"""Accept only the reviewed ARM64 Manager bundle layout. Never extract a ZIP on the host."""
import hashlib
import http.client
import json
import re
import urllib.parse
import urllib.request
import io
from pathlib import Path
import plistlib
import stat
import struct
import zipfile

BASE = "PectinManager.app/Contents/"
EXECUTABLE = "Applications/" + BASE + "MacOS/PectinManager"
LIMIT = 16 << 20
MEMBERS = {BASE + name for name in (
    "Info.plist", "MacOS/PectinManager", "_CodeSignature/CodeResources",
    "Resources/Pectin-LICENSE.txt", "Resources/raspberry-pi.txt", "Resources/pectin-boot",
    "Resources/Pectin.icns", "Resources/pectin-white.png", "Resources/pectin-black.png",
    "Resources/install-pair.sh", "Resources/launch-pair.sh", "Resources/RaspberryPi5.icns",
    "Resources/RaspberryPi500.icns", "Resources/RaspberryPi500Plus.icns", "Resources/RaspberryPiCM5.icns",
)}
DIRECTORIES = {str(parent).replace("\\", "/") + "/" for name in MEMBERS
               for parent in Path(name).parents if str(parent) != "."}


def require(condition):
    if not condition:
        raise ValueError("Expected a complete, signed Pectin Manager ARM64 ZIP from a trusted local build.")


def read(path, approved=None):
    path = Path(path).expanduser().absolute()
    sidecar = path.with_name(path.name + ".sha256")
    require(path.is_file() and not path.is_symlink() and path.suffix == ".zip" and path.stat().st_size <= LIMIT)
    require(sidecar.is_file() and not sidecar.is_symlink() and sidecar.stat().st_size < 1024)
    with path.open("rb") as handle:
        raw = handle.read(LIMIT + 1)
    require(len(raw) <= LIMIT)
    digest = hashlib.sha256(raw).hexdigest()
    if (approved is not None and digest != approved) or sidecar.read_text(encoding="utf8").splitlines() != [
            f"{digest}  {path.name}"]:
        raise ValueError("Pectin Manager SHA-256 changed. Select the original ARM64 ZIP and its .sha256 file.")
    try:
        with zipfile.ZipFile(io.BytesIO(raw)) as archive:
            seen = set()
            require(sum(i.file_size for i in archive.infolist()) <= LIMIT)
            for item in archive.infolist():
                name = item.filename
                require(name == item.orig_filename and name not in seen and not item.flag_bits & 1)
                seen.add(name)
                if item.is_dir():
                    require(name in DIRECTORIES and stat.S_ISDIR(item.external_attr >> 16))
                else:
                    require(name in MEMBERS and stat.S_ISREG(item.external_attr >> 16) and item.file_size > 0)
            require(MEMBERS <= seen)
            files = {"Applications/" + n: archive.read(n) for n in sorted(MEMBERS)}
        info = plistlib.loads(files["Applications/" + BASE + "Info.plist"])
        require(isinstance(info, dict) and info.get("CFBundleIdentifier") == "io.github.vietnhatthai.pectin.manager"
                and info.get("CFBundleExecutable") == "PectinManager" and isinstance(info.get("CFBundleVersion"), str)
                and re.fullmatch(r"[1-9][0-9]{0,8}", info["CFBundleVersion"])
                and int(info["CFBundleVersion"]) >= 4
                and info.get("CFBundleIconFile") == "Pectin.icns")
        binary = files[EXECUTABLE]
        magic, cpu, _, kind, count, size = struct.unpack_from("<6I", binary)
        require((magic, cpu, kind) == (0xfeedfacf, 0x0100000c, 2) and 0 < count <= 512 and 32 + size <= len(binary))
        offset, signed = 32, False
        for _ in range(count):
            command, length = struct.unpack_from("<II", binary, offset)
            require(length >= 8 and offset + length <= 32 + size)
            if command == 0x1d:  # LC_CODE_SIGNATURE. codesign verifies the signature during packaging on macOS.
                start, length_cs = struct.unpack_from("<II", binary, offset + 8)
                require(length == 16 and not signed and start >= 32 + size and start + length_cs <= len(binary)
                        and length_cs > 12 and binary[start:start + 4] == b"\xfa\xde\x0c\xc0")
                signed = True
            offset += length
        require(signed and offset == 32 + size)
    except (zipfile.BadZipFile, struct.error, plistlib.InvalidFileException, NotImplementedError) as exc:
        raise ValueError("Invalid Pectin Manager ZIP.") from exc
    return {"path": str(path), "sha256": digest}, files


REPO = "vietnhatthai/pectin"
API = f"https://api.github.com/repos/{REPO}/releases?per_page=100"
DOWNLOAD = f"https://github.com/{REPO}/releases/download/"


def select_release(releases):
    versions = {}
    for release in releases:
        tag = release.get("tag_name", "")
        match = re.fullmatch(r"manager-v((?:0|[1-9][0-9]{0,7})(?:\.(?:0|[1-9][0-9]{0,7})){2})", tag)
        if not match or release.get("draft", True) or release.get("prerelease", True):
            continue
        version = match[1]
        name = f"PectinManager-{version}-arm64.zip"
        assets = {a["name"]: a for a in release["assets"] if a.get("state") == "uploaded"}
        if name in assets and name + ".sha256" in assets:
            versions[tuple(map(int, version.split(".")))] = (version, name, assets)
    if not versions:
        raise ValueError("No published Pectin Manager ARM64 release found.")
    version, name, assets = versions[max(versions)]
    for key in (name, name + ".sha256"):
        asset = assets[key]
        if (asset["browser_download_url"] != f"{DOWNLOAD}manager-v{version}/{key}"
                or not re.fullmatch("sha256:[0-9a-f]{64}", asset.get("digest") or "")
                or not 0 < asset["size"] <= (LIMIT if key == name else 1023)):
            raise ValueError("Invalid Manager release metadata.")
    return version, name, assets


class ReleaseRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        dest = urllib.parse.urlsplit(newurl)
        if dest.scheme != "https" or dest.netloc not in ("github.com", "release-assets.githubusercontent.com",
                                                         "objects.githubusercontent.com"):
            raise ValueError("Unexpected Manager release redirect.")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def fetch(url, limit):
    request = urllib.request.Request(url, headers={"User-Agent": "Pectin-Installer"})
    with urllib.request.build_opener(ReleaseRedirect).open(request, timeout=45) as response:
        raw = response.read(limit + 1)
        if response.status != 200 or not 0 < len(raw) <= limit:
            raise ValueError("Invalid response from the Manager release server.")
        return raw


def latest(work):
    """Resolve once per image, within its private scratch directory. Do not silently omit the app."""
    try:
        version, name, assets = select_release(json.loads(fetch(API, 8 << 20)))
        print(f"Downloading Pectin Manager {version} for ARM64 from {REPO}", flush=True)
        for key in (name + ".sha256", name):
            asset = assets[key]
            raw = fetch(asset["browser_download_url"], asset["size"])
            if len(raw) != asset["size"] or "sha256:" + hashlib.sha256(raw).hexdigest() != asset["digest"]:
                raise ValueError(f"GitHub digest mismatch for {key}")
            with (work / key).open("xb") as handle:
                handle.write(raw)
        approved, files = read(work / name, assets[name]["digest"][7:])
        info = plistlib.loads(files["Applications/" + BASE + "Info.plist"])
        if info.get("CFBundleShortVersionString") != version:
            raise ValueError("Manager version does not match its release tag.")
        return approved, files
    except (OSError, ValueError, KeyError, TypeError, AttributeError, http.client.HTTPException) as exc:
        raise ValueError(f"Could not verify the latest Pectin Manager. Retry, supply a verified local ZIP "
                         f"or choose --no-manager. {exc}") from exc
