"""Stage the current checkout or an explicitly selected GitHub snapshot."""
from contextlib import contextmanager
from hashlib import sha256
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import tarfile
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
PROFILE = ROOT / "profiles/26B131.json"
REPOSITORY = ROOT.parents[1]
SOURCE_PATHS = ("LICENSE", "Makefile", "config", "drivers", "graphics", "kernel", "media",
                "platform", "tests", "third_party", "tools")


def profile():
    item = json.loads(PROFILE.read_text(encoding="utf8"))
    pin = item["source"]

    def valid(value, size):
        return isinstance(value, str) and len(value) == size and all(c in "0123456789abcdef" for c in value)

    if (item["schema"] != 1 or item["apple_build"] != "26B131"
            or set(pin) != {"profile", "profile_sha256"}
            or pin["profile"] != "tools/prepare/26B131.json"
            or not valid(pin["profile_sha256"], 64)
            or not valid(item["build_manifest_sha256"], 64)):
        raise ValueError("Invalid Pectin source profile")
    return item


def check_profile(tree, pin):
    path = tree / pin["profile"]
    if not path.is_file() or sha256(path.read_bytes()).hexdigest() != pin["profile_sha256"]:
        raise ValueError("The macOS 26B131 profile changed or is missing. Check the Pectin source.")


def checkout(tree, pin):
    """Read the working files once. Never run Git or recurse into Imager's workspace."""
    def copy(path):
        if path == tree or path == REPOSITORY / "tools/imager":
            return
        if path.is_symlink() or getattr(path.lstat(), "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError(f"Linked build input is not supported: {path}")
        relative = path.relative_to(REPOSITORY)
        target = tree / relative
        if path.is_dir():
            for child in path.iterdir():
                if (child.name.startswith(".") or child.name in {"build", "inputs", "__pycache__"}
                        or child.suffix in {".pyc", ".pyo"}):
                    continue
                copy(child)
            return
        if not path.is_file() or path.stat().st_size > 64 << 20:
            raise ValueError(f"Unexpected build input: {path}")
        data = path.read_bytes()
        # Git for Windows can check out scripts and signed resources with
        # CRLF. The original Raspberry Pi notice itself uses CRLF.
        if relative.as_posix() != "third_party/licenses/raspberry-pi.txt" and b"\0" not in data:
            data = data.replace(b"\r\n", b"\n")
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        shutil.copymode(path, target)

    for name in SOURCE_PATHS:
        copy(REPOSITORY / name)
    check_profile(tree, pin)


def git(folder, *args, stream=False, binary=False):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("GIT_")}
    env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull, GIT_TERMINAL_PROMPT="0",
               GIT_NO_REPLACE_OBJECTS="1", GIT_ALLOW_PROTOCOL="https",
               GIT_CEILING_DIRECTORIES=str(Path(folder).resolve().parent))
    cmd = ["git", "-c", "core.hooksPath=" + os.devnull, "-C", str(folder), *args]
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    if stream:
        return subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, creationflags=flags)
    output = subprocess.check_output(cmd, env=env, timeout=300, text=not binary, creationflags=flags,
                                     stderr=subprocess.PIPE)
    return output if binary else output.strip()


def acquire(cache, url, commit, tree=None):
    """Only the custom source preview can discover a previously unknown tree."""
    def check(path):
        actual = tree if tree is not None else git(path, "rev-parse", "HEAD^{tree}")
        validate(path, {"commit": commit, "tree": actual})
        return actual

    cache.mkdir(parents=True, exist_ok=True)
    repo = cache / (commit + ".git")
    if not repo.exists():
        print("Fetching Pectin " + commit[:7] + " from " + url, flush=True)
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            fresh = Path(tmp) / "objects"
            fresh.mkdir()
            git(fresh, "init", "-q", "--bare", "--template=")
            git(fresh, "fetch", "-q", "--no-tags", "--no-recurse-submodules", "--depth=1",
                url, commit)
            if git(fresh, "rev-parse", "FETCH_HEAD") != commit:
                raise ValueError("Git returned an unexpected commit")
            git(fresh, "update-ref", "refs/heads/pinned", commit)
            git(fresh, "symbolic-ref", "HEAD", "refs/heads/pinned")
            actual = check(fresh)
            try:
                fresh.rename(repo)
            except FileExistsError:
                # A concurrent preview can have published the same snapshot.
                actual = check(repo)
    else:
        actual = check(repo)
    return repo, actual


def validate(repo, pin):
    if repo.is_symlink() or not repo.is_dir() or repo.resolve().parent != repo.parent.resolve():
        raise ValueError("Unexpected source cache path")
    if git(repo, "rev-parse", "HEAD", "HEAD^{tree}").splitlines() != [pin["commit"], pin["tree"]]:
        raise ValueError("Unexpected Pectin commit or tree in cache")
    git(repo, "fsck", "--strict", "--no-dangling", "--no-reflogs")


def safe_path(path):
    # A name allowed by Git can designate a device or an alternate stream on Windows.
    if not path.parts or path.is_absolute():
        return False
    for part in path.parts:
        if (not part.isprintable() or part.endswith((" ", ".")) or part.casefold() == ".git"
                or any(c in part for c in '\\:<>"|?*')
                or re.fullmatch(r"(aux|con|prn|nul|com[1-9]|lpt[1-9])", part.split(".")[0].rstrip(), re.I)):
            return False
    return True


def export(repo, pin, destination, *, only=None):
    """Materialize regular files from the pinned Git tree. No hooks, links or submodules."""
    digest = sha256()
    count = total = 0
    with git(repo, "archive", "--format=tar", pin["commit"], stream=True) as process:
        with process.stdout, tarfile.open(fileobj=process.stdout, mode="r|") as archive:
            for entry in archive:
                path = PurePosixPath(entry.name)
                count += 1
                total += entry.size
                if count > 50000 or total > 512 << 20:
                    raise ValueError("The source archive exceeds Pectin Imager's limits")
                if not safe_path(path):
                    raise ValueError("Unexpected path in source archive")
                if entry.isdir():
                    continue
                if not entry.isfile() or entry.size > 64 << 20:
                    raise ValueError(f"Unsupported source entry {path}")
                data = archive.extractfile(entry).read()
                digest.update(entry.name.encode("utf8") + b"\0" + sha256(data).digest())
                if only is not None and path.as_posix() not in only and path.as_posix() != pin["profile"]:
                    continue
                target = destination / path
                target.parent.mkdir(parents=True, exist_ok=True)
                with target.open("xb") as f:
                    f.write(data)
                if entry.mode & 0o111:
                    target.chmod(0o755)
            while process.stdout.read(65536):
                pass
        if process.wait():
            raise ValueError("Cannot export the pinned source")
    check_profile(destination, pin)
    return digest.hexdigest()


def assemble(tree, metadata):
    """Host tooling may add new paths only."""
    helpers = ROOT / "recipes"
    worker = tree / "tools/installer"
    if worker.exists():
        raise ValueError("Source already contains the private Imager worker directory.")
    for helper in helpers.rglob("*"):
        if helper.is_file() and (tree / helper.relative_to(helpers)).exists():
            raise ValueError(f"Imager helper would replace a Pectin file: {helper.name}")
    ignore = shutil.ignore_patterns("__pycache__", "*.pyc")
    shutil.copytree(helpers, tree, dirs_exist_ok=True, ignore=ignore)
    shutil.copytree(ROOT / "engine", worker, ignore=ignore)
    (worker / "profile.json").write_text(json.dumps(metadata), encoding="utf8")


def _cleanup_source(temp):
    """Briefly retry a Windows sharing violation on this job's private source copy."""
    for delay in (0.05, 0.15, 0.4, 1.0, None):
        try:
            temp.cleanup()
            return
        except OSError as exc:
            if delay is None or getattr(exc, "winerror", None) not in (32, 33, 145):
                raise
            time.sleep(delay)


@contextmanager
def sandbox(folder, sources, revision=None):
    metadata = profile()
    folder.mkdir(parents=True, exist_ok=True)
    temp = tempfile.TemporaryDirectory(prefix="pi-", dir=folder)
    try:
        tree = Path(temp.name).resolve()
        if revision is None:
            checkout(tree, metadata["source"])
            print(f"Pectin source  {REPOSITORY}", flush=True)
        else:
            pin = revision.pin(metadata["source"])
            metadata = dict(metadata, source=pin)
            repo, _ = acquire(revision.cache(sources), pin["url"], pin["commit"], pin["tree"])
            if export(repo, pin, tree) != pin["files_sha256"]:
                raise ValueError("Unexpected source contents. No build ran.")
            print("Verified Pectin " + pin["commit"] + " / macOS 26B131", flush=True)
        assemble(tree, metadata)
        yield tree
    finally:
        _cleanup_source(temp)
