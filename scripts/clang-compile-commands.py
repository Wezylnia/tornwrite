"""Writes a copy of the compilation database of a GCC build that clang-tidy can read: without the
options that clang does not accept, and with the include directories of other code read as system
headers, so that clang-tidy reports the findings of the repository's own files only.

Usage: python3 scripts/clang-compile-commands.py BUILD_DIRECTORY OUTPUT_DIRECTORY SYSTEM_PREFIX...

BUILD_DIRECTORY holds compile_commands.json; the copy is written to
OUTPUT_DIRECTORY/compile_commands.json with each command as an argument list. Every -I directory
that starts with one of the SYSTEM_PREFIX paths becomes an -isystem directory. The Zephyr build of
platforms/zephyr passes the GCC options of GCC_ONLY_OPTIONS, which clang refuses as unknown or
unsupported.
"""

import json
import pathlib
import shlex
import sys

GCC_ONLY_OPTIONS = ("-fno-freestanding", "-fno-reorder-functions", "-fno-defer-pop")
GCC_ONLY_PREFIXES = ("--param=",)


def clang_arguments(entry, system_prefixes):
    """Returns the arguments of a database entry for clang."""
    arguments = entry["arguments"] if "arguments" in entry else shlex.split(entry["command"])
    copied = []
    for argument in arguments:
        if argument in GCC_ONLY_OPTIONS or argument.startswith(GCC_ONLY_PREFIXES):
            continue
        if argument.startswith("-I") and argument[2:].startswith(system_prefixes):
            copied.append("-isystem" + argument[2:])
        else:
            copied.append(argument)
    return copied


def main():
    if len(sys.argv) < 4:
        sys.exit("usage: clang-compile-commands.py BUILD_DIRECTORY OUTPUT_DIRECTORY SYSTEM_PREFIX...")
    source = pathlib.Path(sys.argv[1]) / "compile_commands.json"
    output = pathlib.Path(sys.argv[2])
    system_prefixes = tuple(sys.argv[3:])
    entries = json.loads(source.read_text(encoding="utf-8"))
    copied = [
        {
            "directory": entry["directory"],
            "file": entry["file"],
            "arguments": clang_arguments(entry, system_prefixes),
        }
        for entry in entries
    ]
    output.mkdir(parents=True, exist_ok=True)
    (output / "compile_commands.json").write_text(json.dumps(copied, indent=1), encoding="utf-8")


if __name__ == "__main__":
    main()
