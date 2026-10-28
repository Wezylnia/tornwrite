"""Resolves the call stacks of double-read records to function names with addr2line."""

import subprocess


def resolve_functions(executable, offsets):
    """Returns the name of the function of each offset, in order, as `addr2line -f -C` names it with the
    executable that wrote the offsets: a C++ name is demangled, with its parameter list; `??` where it names
    none. An empty list resolves to an empty list without running addr2line."""
    if not offsets:
        return []
    command = ["addr2line", "-f", "-C", "-e", str(executable)] + ["0x%x" % offset for offset in offsets]
    output = subprocess.run(command, capture_output=True, text=True, check=True).stdout.splitlines()
    return output[0::2]
