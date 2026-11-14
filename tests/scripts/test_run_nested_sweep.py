#!/usr/bin/env python3
"""Checks the nested sweep tool: a range swept at once writes the same bytes as its parts swept in
order, one summary per first-level cut, and the tool refuses a missing argument and an offset of 0."""

import subprocess
import sys

LIBRARY = "flashdb"
GEOMETRY = "16x4096-prog1"
SEED = "539365400"
SUMMARY_TAG = '"record_type":"scan_nested_sweep_summary"'


def run_sweep(binary, *arguments):
    return subprocess.run([binary, LIBRARY, GEOMETRY, SEED, *arguments],
                          capture_output=True, text=True, check=False)


def main(binary):
    whole = run_sweep(binary, "1", "4")
    first_part = run_sweep(binary, "1", "2")
    second_part = run_sweep(binary, "3", "4")
    for result in (whole, first_part, second_part):
        if result.returncode != 0:
            print("the sweep exited with", result.returncode, result.stderr)
            return 1
    if whole.stdout != first_part.stdout + second_part.stdout:
        print("the records of the whole range differ from the records of its parts")
        return 1
    if whole.stdout.count(SUMMARY_TAG) != 4:
        print("expected one summary per first-level cut, got", whole.stdout.count(SUMMARY_TAG))
        return 1
    if subprocess.run([binary], capture_output=True, text=True, check=False).returncode == 0:
        print("the tool accepted no arguments")
        return 1
    if run_sweep(binary, "0", "2").returncode == 0:
        print("the tool accepted an offset of 0")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
