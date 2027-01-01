"""Use the local Prepare recipe for account records. Never pass a password to a build."""
import base64
import json
from pathlib import Path
import subprocess
import sys


def prepare(name, password, repeat, ssh, key="", *, custom=False):
    if not any((name, password, repeat, ssh, key)):
        return None
    if custom:
        raise ValueError("Use the local checkout for a personalised image.")
    if key and not (name and ssh):
        raise ValueError("An SSH public key requires a user and Remote Login.")
    if name and (not password or password != repeat or "\0" in password):
        raise ValueError("Enter the same nonempty password twice.")
    if not name and (password or repeat):
        raise ValueError("Enter a username.")
    if not name:
        return {"ssh": True}
    request = json.dumps([name, password, str(key or "")]).encode()
    flags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    response = subprocess.run([sys.executable, "-IBS", str(Path(__file__).resolve())], input=request,
                              capture_output=True, timeout=30, creationflags=flags)
    if response.returncode:
        raise ValueError("Prepare could not create the account record.")
    result = json.loads(response.stdout)
    if "error" in result:
        raise ValueError(result["error"])
    return dict(result, ssh=ssh)


def from_cli(args, custom):
    password = repeat = ""
    if args.account:
        import getpass
        if not sys.stdin.isatty():
            raise ValueError("Use a terminal for the new administrator password.")
        password = getpass.getpass("New administrator password: ")
        repeat = getpass.getpass("Repeat password: ")
    return prepare(args.account or "", password, repeat, args.ssh, args.ssh_key, custom=custom)


def record():
    root = Path(__file__).resolve().parents[3]
    sys.path[:0] = [str(root), str(root / "tools/prepare")]
    from tools.prepare import layout

    name, password, key = json.load(sys.stdin.buffer)
    # The Prepare prompt runs in this isolated process. Use its unmodified record generator.
    layout.prompt_password = lambda *, auto_login: password
    files = layout.account(name)
    if key:
        path = Path(key)
        if not path.is_file() or path.stat().st_size > 65536:
            raise ValueError("Choose a public key file up to 64 KiB.")
        files["authorized_keys"] = layout.authorized_keys(path)
    return {n: base64.b64encode(data).decode("ascii") for n, data in files.items()}


if __name__ == "__main__":
    try:
        print(json.dumps(record()))
    except (ValueError, OSError) as error:
        print(json.dumps(dict(error=str(error))))
