"""Compile and verify the same Pi runtime for disk images and updates."""
import shutil
import subprocess

from tools.imager_prepare import restore, sources
from kernel.signatures import signature_table
from tools.installer.core import components, payload
from tools.installer.core.components import require
from tools.installer.native.launchers import firmware_tools
from tools.installer.toolchain import cross_build, metal_cache


def firmware(cache, work, staged, prefix):
    """Use the checkout's Makefile, archive check and ordered TF-A patch recipe."""
    sources.tf_a(cache)
    shutil.copyfile(payload.PROJECT / "Makefile", work / "Makefile")
    shutil.copytree(payload.PROJECT / "third_party/tf-a", work / "third_party/tf-a")
    env = firmware_tools(work, cache, prefix)
    subprocess.run(["make", "timebase"], env=env, cwd=work, check=True)
    stub = (work / "build/tf-a/build/rpi5/release/bl31.bin").read_bytes()
    elf = work / "build/tf-a/build/rpi5/release/bl31/bl31.elf"
    symbols = subprocess.check_output([prefix + "nm", elf], text=True)
    require("0000000000001000 T bl31_entrypoint" in symbols and " rpi5_measured_ticks" in symbols,
            "Missing Pi 5 entry point or timebase patch")
    if (work / "third_party/tf-a/suspend.patch").exists():
        names = {line.split()[-1] for line in symbols.splitlines() if line.split()}
        require({"rpi5_pwr_domain_suspend", "rpi5_pwr_domain_suspend_finish"} <= names,
                "TF-A lacks the Raspberry Pi 5 suspend handlers")
    subprocess.run([prefix + "objcopy", "-O", "binary", elf, staged], check=True)
    require(staged.read_bytes() == stub and stub[240:244] == bytes.fromhex("0b57fe5a")
            and b"rpi5: counter %u Hz" in stub, "Invalid Pi 5 TF-A boot image")
    print(f"Verified TF-A entry point, stub header, counter patch and {len(stub):,} bytes")


def check_records(image, slices, caches):
    """Verify every byte of the sorted TrustCache v2 table against the packer inputs."""
    require(len(caches) == len(set(caches)) == len(restore.CACHES), "Expected all four Apple caches")
    entries = {}
    for path in caches:
        module = restore.payload(path.read_bytes(), None)
        count = int.from_bytes(module[20:24], "little")
        require(int.from_bytes(module[:4], "little") == 2 and count and len(module) == 24 + 24 * count,
                f"Invalid 26B131 record table in {path.name}")
        for i in range(24, len(module), 24):
            # kernel/pack.py preserves the first hash type and flags for duplicate
            # CDHashes. The two trailing bytes in the packed record are zero.
            entries.setdefault(module[i:i+20], module[i+20:i+22] + bytes(2))
    extra = [b"ADDON SPARE HASH" + i.to_bytes(4, "big") for i in range(32)]
    extra.extend(bytes.fromhex(value) for value in slices.values())
    for digest in extra:
        entries[digest] = bytes((2, 0, 0, 0))
    expected = b"".join(digest + entries[digest] for digest in sorted(entries))
    require(signature_table(image) == expected, "Unexpected kernel signature records")
    print(f"Verified {len(entries):,} signature records from Apple inputs, add-on slots and new Metal")


def assemble(cache, work, library, build_metal, *, compiled=None):
    archive = cache / components.BOOT_CACHE
    if not archive.exists():
        components.fetch(archive, None)
    inputs, runtime = work / "inputs", work / "runtime"
    components.unpack(archive, library, inputs)
    (inputs / "firmware").mkdir()
    for blob in sources.radio(cache / "firmware"):
        shutil.copyfile(blob, inputs / "firmware" / blob.name)
    slot = metal_cache.Slot(compiled) if compiled else None
    reused = slot is not None and slot.restore(runtime)
    if not reused:
        build_metal(cache, work, runtime)
    caches = cross_build.compile_kernel(inputs, runtime)
    files = {name: (runtime / name).read_bytes() for name in payload.FILES}
    files["SHA256SUMS"] = payload.checksums(files)
    slices = payload.check_pair(files)
    cross_build.check_image(files, runtime, inputs)
    check_records(files[payload.KERNEL], slices, caches)
    if slot and not reused:
        slot.publish(files)
    return files, slices
