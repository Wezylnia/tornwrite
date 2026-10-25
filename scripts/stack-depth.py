"""Reports the deepest stack of the engine's public calls and whether any function recurses.

Usage: stack-depth.py <objdump listing of the linked engine> <directory of the .su files> <entries>

The listing is the output of arm-none-eabi-objdump -d. Its direct calls (bl and b.w to a named
function) are the edges of the call graph; a call through a function pointer has no edge, so the
port callbacks are not counted. Each function's frame size comes from its line of a .su file, which
gcc writes with -fstack-usage. Compiler suffixes such as .constprop.0 or .isra.0 are removed from
both sides before the names are matched. The entries are comma-separated function names.

Prints the number of recursion cycles, then the deepest stack of each entry, then the largest of
them as `deepest_entry` and `deepest_stack_bytes`, and the largest frame. Exits with 1 when a
cycle exists, and with 2 for a bad argument or an entry that the listing does not hold."""
import re
import sys
from pathlib import Path

SUFFIX = re.compile(r"\.(constprop|isra|part|lto_priv|cold)(\.\d+)*$")
WHITE, GREY, BLACK = 0, 1, 2


def base_name(name):
    """Returns name without the suffixes that the compiler adds to a function it transforms."""
    previous = None
    while previous != name:
        previous = name
        name = SUFFIX.sub("", name)
    return name


def read_frames(su_directory):
    """Returns the frame size of each function of the .su files, keyed by its base name."""
    frames = {}
    for su_file in su_directory.glob("*.su"):
        for line in su_file.read_text(encoding="utf-8").splitlines():
            location, size, _kind = line.split("\t")
            frames[base_name(location.split(":")[-1])] = int(size)
    return frames


def read_calls(listing):
    """Returns the direct calls of each function in the listing, keyed by base name."""
    calls = {}
    current = None
    for line in listing.splitlines():
        header = re.match(r"^[0-9a-f]+ <(.+)>:$", line)
        if header:
            current = base_name(header.group(1))
            calls.setdefault(current, set())
            continue
        call = re.search(r"\b(?:bl|b\.w|bl\.w)\s+[0-9a-f]+ <([^>]+)>", line)
        if current is not None and call:
            calls[current].add(base_name(call.group(1)))
    return calls


class DepthSearch:
    """Computes the deepest stack below each function and records the cycles of the call graph."""

    def __init__(self, calls, frames):
        self.calls = calls
        self.frames = frames
        self.state = {}
        self.depth = {}
        self.cycles = []

    def visit(self, name, path):
        """Returns the deepest stack of name, counting its frame and the deepest callee's."""
        if self.state.get(name) == BLACK:
            return self.depth[name]
        if self.state.get(name) == GREY:
            self.cycles.append(path[path.index(name):] + [name])
            return 0
        self.state[name] = GREY
        deepest_callee = 0
        for callee in sorted(self.calls.get(name, ())):
            if callee in self.calls:
                deepest_callee = max(deepest_callee, self.visit(callee, path + [name]))
        self.state[name] = BLACK
        self.depth[name] = self.frames.get(name, 0) + deepest_callee
        return self.depth[name]


def main():
    if len(sys.argv) != 4:
        print(__doc__.split("\n\n")[0], file=sys.stderr)
        return 2
    listing = Path(sys.argv[1]).read_text(encoding="utf-8")
    frames = read_frames(Path(sys.argv[2]))
    search = DepthSearch(read_calls(listing), frames)
    for name in sorted(search.calls):
        search.visit(name, [])

    print(f"recursion_cycles {len(search.cycles)}")
    for cycle in search.cycles[:5]:
        print("  " + " -> ".join(cycle))
    deepest_entry = None
    for entry in sys.argv[3].split(","):
        if entry not in search.depth:
            print(f"entry {entry} is not in the listing", file=sys.stderr)
            return 2
        print(f"entry {entry} deepest_stack_bytes {search.depth[entry]}")
        if deepest_entry is None or search.depth[entry] > search.depth[deepest_entry]:
            deepest_entry = entry
    largest_frame = max(frames, key=frames.get)
    print(f"deepest_entry {deepest_entry}")
    print(f"deepest_stack_bytes {search.depth[deepest_entry]}")
    print(f"largest_frame {largest_frame} {frames[largest_frame]}")
    return 1 if search.cycles else 0


if __name__ == "__main__":
    sys.exit(main())
