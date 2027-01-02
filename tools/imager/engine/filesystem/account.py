"""Apply Prepare's optional local administrator to a new APFS Data tree only."""
import base64
import plistlib
import re

from tools.installer.core.components import require
from .profile import SETUP_DONE

DB = "private/var/db/dslocal/nodes/Default"


def identity(private):
    content = base64.b64decode(private["account.plist"], validate=True)
    record = plistlib.loads(content)
    name, = record["name"]
    guid, = record["generateduid"]
    require(re.fullmatch("[a-z][a-z0-9_]{0,30}", name) and name not in {"root", "daemon", "nobody", "guest"}
            and record["uid"] == ["501"] and record["gid"] == ["20"] and record["home"] == ["/Users/" + name]
            and record["ShadowHashData"] and record["passwd"] == ["********"], "Invalid Prepare account")
    return content, name, guid


def install(data, private):
    content, name, guid = identity(private)
    db = data / DB
    user = db / "users" / (name + ".plist")
    home = data / "Users" / name
    require(not user.exists() and not home.exists(), "Choose a new short name")
    user.write_bytes(content)
    user.chown(0, 0)
    user.chmod(0o600)
    for group in ("admin", "staff"):
        path = db / "groups" / (group + ".plist")
        fields = plistlib.loads(path.read_bytes())
        for field, value in (("users", name), ("groupmembers", guid)):
            members = fields.setdefault(field, [])
            require(isinstance(members, list) and value not in members, "Unexpected group membership")
            members.append(value)
        path.write_bytes(plistlib.dumps(fields, fmt=plistlib.FMT_BINARY))
    home.add((data / "Library/User Template/Non_localized").file().copy())
    home.chmod(0o750)
    if "authorized_keys" in private:
        require(private.get("ssh"), "Remote Login is disabled")
        folder = home / ".ssh"
        folder.mkdir(mode=0o700)
        key = folder / "authorized_keys"
        key.write_bytes(base64.b64decode(private["authorized_keys"], validate=True))
        key.chmod(0o600)
    for path in (home, *home.rglob("*")):
        path.chown(501, 20)
    (data / SETUP_DONE).write_bytes(b"")


def verify(fs, data, private):
    content, name, guid = identity(private)

    def node(path, mode, uid=0, gid=0):
        f = fs.load(data, data.lookup(path))
        require((f.mode, f.uid, f.gid) == (mode, uid, gid), "Incorrect permissions for " + path)
        return f

    record = node(f"{DB}/users/{name}.plist", fs.IFREG | 0o600)
    require(record.contents() == content, "Account read-back failed")
    for group in ("admin", "staff"):
        fields = plistlib.loads(node(f"{DB}/groups/{group}.plist", fs.IFREG | 0o600).contents())
        require(name in fields["users"] and guid in fields["groupmembers"], "Missing group membership")
    node(f"Users/{name}", fs.IFDIR | 0o750, 501, 20)
    if "authorized_keys" in private:
        node(f"Users/{name}/.ssh", fs.IFDIR | 0o700, 501, 20)
        keys = node(f"Users/{name}/.ssh/authorized_keys", fs.IFREG | 0o600, 501, 20)
        require(keys.contents() == base64.b64decode(private["authorized_keys"]), "SSH key read-back failed")
