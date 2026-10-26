"""Tests of scripts/stack-depth.py: the call edges of an objdump listing, the deepest stack of each entry, the
recursion check and the exit status. Each test writes its own listing and .su files in a temporary folder."""

import contextlib
import importlib.util
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

SCRIPT = Path(__file__).resolve().parents[2] / "scripts" / "stack-depth.py"
SPEC = importlib.util.spec_from_file_location("stack_depth", SCRIPT)
stack_depth = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(stack_depth)


def write_su(directory, frames):
    """Writes one .su file with the frame size of each function, in the format that gcc writes."""
    lines = [f"file.c:1:1:{name}\t{size}\tstatic" for name, size in frames.items()]
    (directory / "file.su").write_text("\n".join(lines) + "\n", encoding="utf-8")


def listing_of(calls):
    """Returns an objdump-style listing in which each function has a bl to each function named in its list."""
    lines = []
    for address, (name, callees) in enumerate(calls.items(), start=0x100):
        lines.append(f"{address:08x} <{name}>:")
        for position, callee in enumerate(callees):
            lines.append(f"  {address + 2 * position:x}:\tf000 f800 \tbl\t{0x200 + position:x} <{callee}>")
    return "\n".join(lines) + "\n"


def run_main(argv):
    """Runs the command line with argv and returns its exit status, its standard output and its standard error."""
    output = io.StringIO()
    errors = io.StringIO()
    with mock.patch.object(sys, "argv", argv), contextlib.redirect_stdout(output), \
            contextlib.redirect_stderr(errors):
        status = stack_depth.main()
    return status, output.getvalue(), errors.getvalue()


def run_on(calls, frames, entries):
    """Writes the listing of calls and the frames to a temporary folder, runs the command line on them and returns its result."""
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        listing = root / "listing.txt"
        listing.write_text(listing_of(calls), encoding="utf-8")
        write_su(root, frames)
        return run_main(["stack-depth.py", str(listing), str(root), entries])


class ReadCallsTest(unittest.TestCase):
    def test_read_calls_keeps_the_bl_edges_by_base_name(self):
        calls = stack_depth.read_calls(listing_of({"entry": ["helper.constprop.0", "memcpy"],
                                                   "helper.constprop.0": []}))

        self.assertEqual({"helper", "memcpy"}, calls["entry"])
        self.assertEqual(set(), calls["helper"])

    def test_read_calls_keeps_tail_calls_made_by_b_w(self):
        listing = "00000100 <entry>:\n  100:\tf000 b800 \tb.w\t200 <tail>\n"

        self.assertEqual({"tail"}, stack_depth.read_calls(listing)["entry"])

    def test_read_calls_ignores_lines_that_are_not_calls(self):
        listing = "00000100 <entry>:\n  100:\t4770      \tbx\tlr\n  102:\t2000      \tmovs\tr0, #0\n"

        self.assertEqual({"entry": set()}, stack_depth.read_calls(listing))


class DeepestStackTest(unittest.TestCase):
    def test_deepest_stack_adds_the_frames_along_the_deepest_chain(self):
        # entry (16) calls middle (24), which calls leaf (8), and short (20), a leaf. The chain through
        # middle is 16 + 24 + 8 = 48 bytes; the chain through short is 16 + 20 = 36 bytes.
        calls = {"entry": ["middle", "short"], "middle": ["leaf"], "leaf": [], "short": []}
        frames = {"entry": 16, "middle": 24, "leaf": 8, "short": 20}

        status, output, _errors = run_on(calls, frames, "entry")

        self.assertEqual(0, status)
        self.assertIn("entry entry deepest_stack_bytes 48\n", output)
        self.assertIn("deepest_entry entry\n", output)
        self.assertIn("deepest_stack_bytes 48\n", output)
        self.assertIn("largest_frame middle 24\n", output)
        self.assertIn("recursion_cycles 0\n", output)

    def test_function_without_a_frame_size_counts_zero_bytes(self):
        # libc_copy has a listing of its own but no line in a .su file, so it adds no frame bytes.
        calls = {"entry": ["libc_copy"], "libc_copy": []}

        status, output, _errors = run_on(calls, {"entry": 12}, "entry")

        self.assertEqual(0, status)
        self.assertIn("entry entry deepest_stack_bytes 12\n", output)

    def test_the_deepest_of_the_entries_is_named(self):
        calls = {"small": [], "large": ["worker"], "worker": []}
        frames = {"small": 8, "large": 32, "worker": 64}

        status, output, _errors = run_on(calls, frames, "small,large")

        self.assertEqual(0, status)
        self.assertIn("entry small deepest_stack_bytes 8\n", output)
        self.assertIn("entry large deepest_stack_bytes 96\n", output)
        self.assertIn("deepest_entry large\n", output)
        self.assertIn("deepest_stack_bytes 96\n", output)


class RecursionAndArgumentsTest(unittest.TestCase):
    def test_a_cycle_is_reported_and_exits_1(self):
        calls = {"entry": ["ping"], "ping": ["pong"], "pong": ["ping"]}

        status, output, _errors = run_on(calls, {"entry": 8, "ping": 16, "pong": 16}, "entry")

        self.assertEqual(1, status)
        self.assertIn("recursion_cycles 1\n", output)
        self.assertIn("  ping -> pong -> ping\n", output)

    def test_an_entry_missing_from_the_listing_exits_2(self):
        status, _output, errors = run_on({"entry": []}, {"entry": 8}, "absent")

        self.assertEqual(2, status)
        self.assertIn("entry absent is not in the listing\n", errors)

    def test_a_wrong_argument_count_exits_2(self):
        status, _output, _errors = run_main(["stack-depth.py", "listing.txt"])

        self.assertEqual(2, status)


if __name__ == "__main__":
    unittest.main()
