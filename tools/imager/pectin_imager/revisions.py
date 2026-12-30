"""Preview a public GitHub source without importing or running its code."""
from dataclasses import dataclass
import hashlib
from pathlib import Path
import re
import subprocess
import tempfile
import urllib.error
import urllib.request
from urllib.parse import urlsplit

from . import settings, source

OBJECT = re.compile(r"[a-fA-F0-9]{7,40}")
REPO = re.compile(r"([A-Za-z0-9][A-Za-z0-9-]{0,38})/([a-zA-Z0-9_.-]{1,100})")
TRUST = "Custom builds can run source code with your account's permissions. Only use code you trust."


def parse(link, ref=""):
    """Return a repository and one exact, unambiguous Git selector."""
    link, ref = link.strip(), ref.strip()
    if OBJECT.fullmatch(link):
        if ref:
            raise ValueError("Use a separate revision only with a repository URL.")
        return "Cosmo/pectin", link.lower()
    if not link.isascii() or any(not c.isprintable() for c in link):
        raise ValueError("Use a public GitHub HTTPS link.")
    url = urlsplit(link)
    if url.scheme != "https" or url.netloc.lower() != "github.com" or len(link) > 1024:
        raise ValueError("Use a public https://github.com/owner/repository link or a commit SHA.")
    parts = url.path.removeprefix("/").rstrip("/").split("/")
    repo = "/".join(parts[:2]).removesuffix(".git")
    if not REPO.fullmatch(repo) or repo.endswith((".", "/")):
        raise ValueError("Enter a GitHub owner and repository.")
    extra = parts[2:]
    if extra and ref:
        raise ValueError("Use a separate revision only with a repository URL.")
    if extra:
        if len(extra) == 2 and extra[0] == "commit" and OBJECT.fullmatch(extra[1]):
            return repo, extra[1].lower()
        if (len(extra) == 4 and extra[0] == "pull" and re.fullmatch(r"[1-9][0-9]{0,9}", extra[1])
                and extra[2] == "commits" and OBJECT.fullmatch(extra[3])):
            return repo, extra[3].lower()
        if (len(extra) in (2, 3) and extra[0] == "pull" and re.fullmatch(r"[1-9][0-9]{0,9}", extra[1])
                and (len(extra) == 2 or extra[2] in ("files", "commits", "changes"))):
            return repo, f"refs/pull/{extra[1]}/head"
        if extra[0] != "tree" or len(extra) < 2:
            raise ValueError("Use a repository, commit, branch or pull request link.")
        ref = "/".join(extra[1:])
    elif not ref:
        return repo, "HEAD"
    elif OBJECT.fullmatch(ref):
        return repo, ref.lower()
    if (not re.fullmatch(r"[a-zA-Z0-9_][a-zA-Z0-9_./-]{0,199}", ref) or ".." in ref
            or any(not part or part.startswith(".") or part.endswith((".", ".lock")) for part in ref.split("/"))):
        raise ValueError("Enter a branch name or a 7–40 character commit SHA.")
    return repo, "refs/heads/" + ref


def _cache(root, repository):
    key = hashlib.sha256(repository.lower().encode("ascii")).hexdigest()[:16]
    return root / "custom" / key


@dataclass(frozen=True)
class Revision:
    repository: str
    selector: str
    commit: str
    tree: str
    digest: str

    @property
    def label(self):
        if self.selector.startswith("refs/pull/"):
            return f"{self.repository}  PR #{self.selector.split('/')[2]}"
        if self.selector.startswith("refs/heads/"):
            return self.repository + "  /  " + self.selector.removeprefix("refs/heads/")
        return self.repository

    @property
    def permalink(self):
        return f"https://github.com/{self.repository}/commit/{self.commit}"

    def cache(self, root):
        return _cache(root, self.repository)

    def pin(self, default):
        # The frontend supplies only source coordinates. The local 26B131
        # profile and Apple manifest remain authoritative for every build.
        if (not REPO.fullmatch(self.repository) or not re.fullmatch("[0-9a-f]{40}", self.commit)
                or not re.fullmatch("[0-9a-f]{40}", self.tree)
                or not re.fullmatch("[0-9a-f]{64}", self.digest)):
            raise ValueError("Invalid custom revision.")
        return dict(default, url=f"https://github.com/{self.repository}.git", commit=self.commit,
                    tree=self.tree, files_sha256=self.digest)


def _resolve(repository, url, selector, work):
    if OBJECT.fullmatch(selector):
        if len(selector) == 40:
            return selector
        request = urllib.request.Request(f"https://api.github.com/repos/{repository}/commits/{selector}",
                                         headers={"Accept": "application/vnd.github.sha",
                                                  "User-Agent": "Pectin-Imager"})
        try:
            with urllib.request.urlopen(request, timeout=25) as response:
                commit = response.read(256).decode("ascii").strip()
        except (urllib.error.URLError, UnicodeError, TimeoutError) as exc:
            raise ValueError("Could not expand the short SHA on GitHub. Try the full commit SHA.") from exc
        if not re.fullmatch("[0-9a-f]{40}", commit) or not commit.startswith(selector):
            raise ValueError("GitHub did not return the requested commit. Use the full SHA.")
        return commit
    refs = source.git(work, "ls-remote", "--exit-code", url, selector).splitlines()
    matches = [line.split("\t")[0] for line in refs if line.endswith("\t" + selector)]
    if len(matches) != 1 or not re.fullmatch("[0-9a-f]{40}", matches[0]):
        raise ValueError("GitHub did not return a unique commit for this source.")
    return matches[0]


def resolve(link, ref="", *, expected=None):
    repository, selector = parse(link, ref)
    url = f"https://github.com/{repository}.git"
    cache = _cache(settings.HOME / "sources", repository)
    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=cache, prefix="inspect-") as tmp:
        try:
            commit = _resolve(repository, url, selector, Path(tmp))
            if expected is not None and expected.lower() != commit:
                raise ValueError(f"Source resolved to {commit}, which differs from the approved commit. Review again.")
            repo, tree = source.acquire(cache, url, commit)
            default = source.profile()["source"]
            pin = dict(default, url=url, commit=commit, tree=tree)
            # Hash every entry without executing any build instructions.
            digest = source.export(repo, pin, Path(tmp) / "export", only=())
        except subprocess.SubprocessError as exc:
            raise ValueError("Git could not verify this public repository and revision. Check the URL and network.") from exc
        return Revision(repository, selector, commit, tree, digest)
