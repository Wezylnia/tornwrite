"""Tests of analysis/call_sites.py with the call stack probe: the offsets that call_stack_capture
writes in the probe resolve, with the probe, to the functions of its calls, innermost first. A C++
function of the second program, which is the double-read tool, resolves to its demangled name with its
parameter list. The paths of the probe and of the program are the first two arguments."""

import subprocess
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import call_sites  # noqa: E402

PROBE = sys.argv.pop(1) if len(sys.argv) > 1 else ""
CPP_PROGRAM = sys.argv.pop(1) if len(sys.argv) > 1 else ""
CPP_FUNCTION = "nvs::NVSPartition::read_raw(unsigned long, void*, unsigned long)"


def symbol_address(executable, demangled_name):
    """Returns the address of the defined symbol that nm prints under the demangled name."""
    for line in subprocess.run(["nm", "-C", "--defined-only", executable], capture_output=True, text=True,
                               check=True).stdout.splitlines():
        address, _kind, name = line.split(" ", 2)
        if name == demangled_name:
            return int(address, 16)
    raise AssertionError(f"nm prints no defined symbol {demangled_name!r}")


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

    def test_a_c_plus_plus_function_resolves_to_its_demangled_name_with_its_parameters(self):
        offset = symbol_address(CPP_PROGRAM, CPP_FUNCTION)
        self.assertEqual(call_sites.resolve_functions(CPP_PROGRAM, [offset]), [CPP_FUNCTION])


if __name__ == "__main__":
    unittest.main()
