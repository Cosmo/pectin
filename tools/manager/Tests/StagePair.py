"""Use Imager to stage two disposable kernels and signed fixture bundles on Intel macOS."""
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

repo = Path(__file__).resolve().parents[3]
imager = repo / "tools/imager"
sys.path[:0] = [str(imager), str(imager / "recipes"), str(repo)]
from pectin_imager.boot import paired
from engine.core import boot_package as pkg, payload


def bundle(side):
    app = lab / side / "PectinMetal.bundle"
    exe = app / "Contents/MacOS/PectinMetal"
    exe.parent.mkdir(parents=True)
    (app / "Contents/Resources").mkdir()
    (app / "Contents/Resources/THIRD_PARTY_NOTICES.txt").write_text("Manager test fixture")
    info = dict(CFBundleExecutable="PectinMetal", CFBundleIdentifier="org.example.PectinManagerFixture",
                CFBundlePackageType="BNDL", CFBundleVersion="1")
    (app / "Contents/Info.plist").write_bytes(plistlib.dumps(info))
    subprocess.run(["xcrun", "clang", "-bundle", "-x", "c", "-", "-o", exe],
                   input=f'int fixture(void) {{ return {int(side == "new")}; }}', text=True, check=True)
    subprocess.run(["codesign", "--force", "--sign", "-", str(app)], check=True)
    return app


lab = Path(sys.argv[1])
boot = lab / "Test BOOT"
part = sys.argv[2].lower()
old, new = bundle("old"), bundle("new")
installed = lab / "installed"
shutil.copytree(old, installed)
exe = installed / "Contents/MacOS/PectinMetal"
exe.rename(lab / "driver")
exe.symlink_to(lab / "driver")
texts = {pkg.CONFIG: (repo / "config/config.txt").read_bytes(),
         pkg.CMDLINE: (repo / "config/cmdline.txt").read_text().replace("{root_uuid}", part).encode()}
# Model the pre-audio installation even when the checkout ships all four overlays.
firmware = {name: name.encode() for name in pkg.BASE}
firmware[pkg.STUB] = b"Built : 21:15:49, Jan  1 2027\0"
replacement = {name: ("target-" + name).encode() for name in pkg.MANAGED}
files = {**texts, pkg.KERNEL: b"old kernel", **firmware}
for name, content in files.items():
    (boot / name).parent.mkdir(parents=True, exist_ok=True)
    (boot / name).write_bytes(content)
metal = {k: (old / k.split("PectinMetal.bundle/")[1]).read_bytes() for k in payload.FILES if k != payload.KERNEL}
folder, items = paired.kit(part, pkg.KERNEL, texts, pkg.hashes(firmware),
                           files[pkg.KERNEL], b"new kernel", metal, (new / "Contents/MacOS/PectinMetal").read_bytes(),
                           firmware=(firmware, replacement))
launcher = paired.launcher(folder, pkg.sha(items[paired.ENTRY]))
paired.publish(boot, folder, items, lambda: None, None, launcher)

# Reuse the same drive and package guard the ARM64 app places before the installer.
source = (repo / "tools/manager/Sources/PectinCore/NativeBoot.swift").read_text()
guard = source.split('let guardDrive = """\n', 1)[1].split('"""', 1)[0]
guard = guard.replace(r"\(kit.folder)", folder).replace(r"\(kit.digest)", pkg.sha(items[paired.ENTRY]))
assert r"\(" not in guard and "identity" in guard and "shasum" in guard
(lab / "guard.sh").write_text(guard)
