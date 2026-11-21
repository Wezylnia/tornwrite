#!/usr/bin/env python3
"""Checks that every compile command of a third_party source passes -ftrivial-auto-var-init=zero.

Reads a compile_commands.json file. Fails when a source under third_party/ is compiled without the flag,
and when the file lists no third_party source at all.
"""

import json
import sys
from pathlib import Path

FLAG = "-ftrivial-auto-var-init=zero"
THIRD_PARTY_DIRECTORY = "third_party"


def is_third_party(entry):
    """Returns true when the compile command is for a source under third_party/."""
    return THIRD_PARTY_DIRECTORY in Path(entry["file"]).parts


def has_flag(entry):
    """Returns true when the compile command passes the flag, as a separate argument."""
    if "arguments" in entry:
        return FLAG in entry["arguments"]
    return FLAG in entry["command"].split()


def main(argv):
    """Prints the third_party compile commands without the flag and returns the exit status."""
    if len(argv) != 2:
        print("usage: test_third_party_compile_flags.py <compile_commands.json>", file=sys.stderr)
        return 2
    entries = json.loads(Path(argv[1]).read_text(encoding="utf-8"))
    sources = [entry for entry in entries if is_third_party(entry)]
    if not sources:
        print(f"no third_party source in {argv[1]}", file=sys.stderr)
        return 1
    lacking = [entry for entry in sources if not has_flag(entry)]
    for name in sorted({entry["file"] for entry in lacking}):
        print(f"without {FLAG}: {name}", file=sys.stderr)
    print(f"third_party compile commands: {len(sources)}, without the flag: {len(lacking)}")
    return 1 if lacking else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
