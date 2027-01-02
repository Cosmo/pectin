"""Pectin Imager command line, shared with the desktop build wizard."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys

from . import __version__, console, drives, revisions, service, settings, source

ITEMS = [("1", "Build a disk image"), ("2", "Build a Pi update"), ("3", "Download macOS"),
         ("4", "Set up build tools"), ("5", "Storage settings"), ("6", "Manage the cache"),
         ("7", "Check this computer"), ("g", "Open the desktop app")]


def source_args(cmd, build=False):
    description = "Public GitHub fork, branch, commit, PR link or Pectin SHA"
    if build:
        cmd.add_argument("--source", metavar="LINK", help=description)
    else:
        cmd.add_argument("source", nargs="?", metavar="LINK", help=description)
    cmd.add_argument("--ref", help="Branch or commit to select with a repository URL")
    if build:
        cmd.add_argument("--trust-commit", metavar="SHA", help="Approve running the custom source at this full SHA")


def parser():
    p = argparse.ArgumentParser(prog="pectin-imager", allow_abbrev=False,
                                description="Build macOS 26B131 for Raspberry Pi 5 from this Pectin checkout.")
    p.add_argument("--version", action="version", version=f"Pectin Imager {__version__}")
    sub = p.add_subparsers(dest="action", required=True, metavar="command")
    for action, help_text in [("menu", "Guided terminal build"), ("gui", "Open the desktop wizard"),
                              ("doctor", "Check this computer"), ("drives", "List external drive capacities"),
                              ("source", "Inspect a GitHub source or verify the default profile")]:
        cmd = sub.add_parser(action, help=help_text, allow_abbrev=False)
        if action == "source":
            source_args(cmd)
    for action, title in service.TITLES.items():
        cmd = sub.add_parser(action, help=title, allow_abbrev=False)
        if action == "cache":
            cmd.add_argument("operation", choices=["list", "clean"], default="list", nargs="?")
            cmd.add_argument("group", choices=["sources", "firmware", "volumes", "packages", "all"],
                             nargs="?", default="all")
            cmd.add_argument("--apply", action="store_true", help="Delete only reviewed cache entries")
            cmd.add_argument("--verbose", action="store_true")
            continue
        cmd.add_argument("--profile", choices=["26B131"], default="26B131")
        if action in service.SUFFIX:
            source_args(cmd, build=True)
            cmd.add_argument("-o", "--output", type=Path,
                             help="Replace this .img.xz after verification" if action == "build-image"
                             else "Choose an unused " + service.SUFFIX[action] + " file")
            cmd.add_argument("--no-build-cache", action="store_true",
                             help="Compile Metal from scratch without reading or updating local build products")
            cmd.add_argument("--ipsw", type=Path, help="Complete local 26B131 IPSW")
        if action == "build-image":
            app = cmd.add_mutually_exclusive_group()
            app.add_argument("--manager", default="latest", metavar="latest|ZIP",
                             help="Include the latest Manager ARM64 release (default) or a verified local ZIP")
            app.add_argument("--no-manager", dest="manager", action="store_const", const=None,
                             help="Build without Pectin Manager")
            cmd.add_argument("--account", help="Create the first macOS administrator")
            cmd.add_argument("--ssh", action="store_true", help="Enable Remote Login")
            cmd.add_argument("--ssh-key", type=Path, help="Public key for the new account")
            cmd.add_argument("--threads", type=int, choices=range(1, 9))
        for key, label in settings.LABELS.items():
            if action == "download" and key != "download-dir":
                continue
            if action == "setup" and key not in ("packages", "toolchain", "work-dir"):
                continue
            cmd.add_argument("--" + key, type=Path, help=label)
    from .boot import client
    client.arguments(sub.add_parser("boot", allow_abbrev=False, help="Check, update or restore attached BOOT"))
    cfg = sub.add_parser("config", help="Inspect or change directory defaults")
    actions = cfg.add_subparsers(dest="op", required=True)
    actions.add_parser("show")
    setting = actions.add_parser("set")
    setting.add_argument("key", choices=list(settings.FOLDERS))
    setting.add_argument("path")
    actions.add_parser("reset").add_argument("key", choices=[*settings.FOLDERS, "all"])
    return p


def doctor():
    print(f"Pectin Imager {__version__}    {service.HOST}")
    print("Python    ", sys.version.split()[0], sys.executable)
    print("Git       ", shutil.which("git") or "missing")
    print("Profile    macOS 27.2.1 (26B131)")
    print("Source    ", source.REPOSITORY)
    print("Workspace ", settings.HOME)
    print("Free       %.1f GiB" % (shutil.disk_usage(next(p for p in [settings.HOME, *settings.HOME.parents]
                                                        if p.is_dir())).free / 2**30))
    for key, path in settings.paths().items():
        print(f"  {settings.LABELS[key]:18} {path}")


def preview(link, ref="", expected=None):
    revision = revisions.resolve(link, ref or "", expected=expected)
    print("Repository  ", revision.label)
    print("Commit      ", revision.commit)
    print("Review      ", revision.permalink)
    print("Git tree    ", revision.tree)
    print("Export SHA-256", revision.digest)
    print(revisions.TRUST)
    return revision


def selection(args):
    expected = getattr(args, "trust_commit", None)
    if args.source is None:
        if args.ref is not None or expected is not None:
            raise ValueError("Use --source when selecting a custom revision.")
        return None
    revision = preview(args.source, args.ref, expected)
    if args.action != "source" and expected is None:
        raise ValueError(f"Review this commit first. To approve it, add --trust-commit {revision.commit}")
    return revision


def options(args):
    if args.action == "cache":
        return service.plan("cache", operation=args.operation, group=args.group, apply=args.apply, verbose=args.verbose)
    folders = {key: getattr(args, key.replace("-", "_"), None) for key in settings.FOLDERS}
    revision = selection(args) if args.action in service.SUFFIX else None
    task = service.plan(args.action, revision=revision, output=getattr(args, "output", None), folders=folders,
                        **({"manager": args.manager} if getattr(args, "manager", None) else {}),
                        no_build_cache=getattr(args, "no_build_cache", False),
                        ipsw=getattr(args, "ipsw", None), threads=getattr(args, "threads", None))
    if args.action == "build-image":
        from . import account
        private = account.from_cli(args, revision is not None)
        if private:
            task["private"] = private
    return task


def config(args):
    if args.op != "show":
        values = settings.preferences()
        if args.op == "set":
            values[args.key] = args.path
        elif args.key == "all":
            values.clear()
        else:
            values.pop(args.key, None)
        settings.save(values)
    print(settings.CONFIG)
    for key, path in settings.paths().items():
        print(f"  {key:15} {path}")


class Back(Exception):
    pass


def ask(message):
    answer = input(message + "  › ").strip().strip('"')
    if answer.lower() == "q":
        raise EOFError
    if answer.lower() == "b":
        raise Back
    return answer


def menu(p):
    from .jobs import run
    while True:
        console.banner("macOS 26B131", service.HOST, "Local source")
        try:
            key = console.picker(ITEMS, groups={"1": "Build", "3": "Tools"}) or ask("Choose an action").lower()
            if key in ("q", "b"):
                return
            if key == "h":
                p.print_help()
            elif key == "7":
                doctor()
            elif key == "g":
                return dispatch(p, ["gui"])
            elif key == "5":
                entries = list(settings.paths().items())
                for n, (name, folder) in enumerate(entries, 1):
                    print(f"  {n}   {settings.LABELS[name]:17} {folder}")
                choice = ask("Directory number or Enter to return")
                if choice:
                    if not choice.isdigit() or not 1 <= int(choice) <= len(entries):
                        raise ValueError("Choose a directory number.")
                    new = ask("New directory")
                    if new:
                        dispatch(p, ["config", "set", entries[int(choice)-1][0], new])
            elif key == "6":
                dispatch(p, ["cache", "list"])
                if ask("Preview verified cleanup? [y/N]").lower() == "y":
                    dispatch(p, ["cache", "clean"])
                    if ask("Type DELETE to remove the listed files") == "DELETE":
                        dispatch(p, ["cache", "clean", "--apply"])
            elif key in ("1", "2", "3", "4"):
                kind = ("build-image", "build-update", "download", "setup")[int(key)-1]
                values = {}
                if kind in service.SUFFIX:
                    values["ipsw"] = ask("Local IPSW path or Enter for automatic") or None
                    default = service.suggest(kind)
                    values["output"] = ask(f"Output or Enter for {default}") or None
                if kind == "build-image":
                    values["manager"] = "latest"
                task = service.plan(kind, **values)
                console.section("Review  /  " + service.TITLES[kind])
                if sys.platform == "darwin" and service.HOST.endswith("arm64") and kind != "download":
                    print("  Setup may install missing formulas in /opt/homebrew.")
                if task.get("previous"):
                    print("  The previous image will be replaced after verification.")
                for name in ("output", "ipsw", "manager", "download_dir", "cache", "toolchain"):
                    if task.get(name):
                        print(f"  {name:15} {task[name]}")
                if ask("Continue? [y/N]").lower() == "y":
                    run(task)
            else:
                continue
            ask("Enter to return   Q to quit")
        except Back:
            continue
        except (OSError, ValueError, subprocess.SubprocessError) as exc:
            print(f"Pectin  {exc}")
            input("Press Enter to return ")


def dispatch(p, argv):
    args = p.parse_args(argv)
    if args.action == "menu":
        return menu(p)
    if args.action == "gui":
        from .gui import launch
        return launch()
    if args.action == "doctor":
        return doctor()
    if args.action == "config":
        return config(args)
    if args.action == "boot":
        from .boot.client import command
        return command(args)
    if args.action == "drives":
        print("\n".join(map(str, drives.scan())) or "No eligible external drives.")
        return
    if args.action == "source":
        if selection(args):
            return
        with source.sandbox(settings.paths()["work-dir"], settings.HOME / "sources"):
            return
    from .jobs import run
    run(options(args), detailed=not sys.stdout.isatty())


def main(argv=None):
    p = parser()
    argv = sys.argv[1:] if argv is None else argv
    try:
        dispatch(p, argv or ["menu" if console.interactive() else "--help"])
    except (EOFError, KeyboardInterrupt):
        print()
    except (ValueError, OSError, subprocess.SubprocessError, ImportError) as exc:
        p.exit(1, f"Pectin  {exc}\n")
