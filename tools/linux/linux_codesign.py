"""Answer the two codesign queries in Pectin's kernel build using check_metal.py.

This checks the embedded hashes, not Apple's trust policy. Anything else is refused.
"""

import sys
from pathlib import Path

from check_metal import check


def main(args):
    if args[:3] == ["--verify", "--strict", "--all-architectures"] and len(args) == 4:
        check(Path(args[3]))
        print("codesign adapter: local hash checks passed. Apple's codesign did not run.")
    elif len(args) == 5 and args[:2] == ["-d", "--arch"] and args[3] == "-vvv":
        print("CDHash=" + check(Path(args[4]))[args[2]])
    else:
        sys.exit(f"codesign adapter: unsupported arguments {args}")


if __name__ == "__main__":
    main(sys.argv[1:])
