"""Tests of analysis/call_sites.py with the call stack probe: the offsets that call_stack_capture
writes in the probe resolve, with the probe, to the functions of its calls, innermost first. The path
of the probe is the first argument."""

import subprocess
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import call_sites  # noqa: E402

PROBE = sys.argv.pop(1) if len(sys.argv) > 1 else ""


class ResolveFunctionsTest(unittest.TestCase):
    def test_the_probe_stack_resolves_to_its_calls_and_the_entry_point(self):
        output = subprocess.run([PROBE], capture_output=True, text=True, check=True).stdout.split()
        offsets = [int(word, 16) for word in output]
        self.assertEqual(
            call_sites.resolve_functions(PROBE, offsets),
            ["probe_inner", "probe_outer", "main", "_start"],
        )

    def test_no_offsets_resolve_to_no_names(self):
        self.assertEqual(call_sites.resolve_functions(PROBE, []), [])


if __name__ == "__main__":
    unittest.main()
