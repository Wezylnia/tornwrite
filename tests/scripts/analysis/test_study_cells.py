#!/usr/bin/env python3
"""Tests the shell helpers of scripts/study-cells.sh that decide the outcome of a cell of the graded study."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
CELLS = ROOT / "scripts" / "study-cells.sh"

# Indexes of the workload families in STUDY_FAMILY_NAMES.
FAMILY_BASE = 0
FAMILY_RETRY = 1
FAMILY_PRELOAD = 4
FAMILY_PRELOAD_COLLECTION = 9


def run_helper(function, *arguments):
    """Runs one helper of study-cells.sh with the arguments, and returns the completed process."""
    return subprocess.run(
        ["bash", "-c", '. "$1" && "$2" "${@:3}"', "study-cells", str(CELLS), function, *arguments],
        capture_output=True,
        text=True,
        check=False,
    )


CREATED_RECORD_FILES = []


def record_file(text):
    """Writes the text as a records file, removed when the module's tests end, and returns its path."""
    handle = tempfile.NamedTemporaryFile("w", suffix=".jsonl", delete=False, encoding="utf-8")
    with handle:
        handle.write(text)
    CREATED_RECORD_FILES.append(handle.name)
    return handle.name


def tearDownModule():
    """Removes the records files that the tests wrote."""
    for path in CREATED_RECORD_FILES:
        Path(path).unlink(missing_ok=True)


class ToolCompletedTest(unittest.TestCase):
    def test_zero_status_completes_with_or_without_a_summary(self):
        self.assertEqual(0, run_helper("study_tool_completed", "0", "").returncode)

    def test_status_one_with_a_summary_is_a_violating_result(self):
        summary = "records=2 runs=4 pruned_runs=2 violating_runs=1"
        self.assertEqual(0, run_helper("study_tool_completed", "1", summary).returncode)

    def test_status_one_without_a_summary_is_a_failure(self):
        self.assertNotEqual(0, run_helper("study_tool_completed", "1", "").returncode)

    def test_other_status_with_a_summary_is_a_failure(self):
        summary = "records=2 runs=4 pruned_runs=2 violating_runs=1"
        self.assertNotEqual(0, run_helper("study_tool_completed", "2", summary).returncode)


class ViolatingRunsTest(unittest.TestCase):
    def test_reads_the_count_of_a_summary_without_violations(self):
        result = run_helper("study_violating_runs", "records=2 runs=262 pruned_runs=0 violating_runs=0")
        self.assertEqual("0\n", result.stdout)

    def test_reads_the_count_of_a_summary_with_violations(self):
        result = run_helper("study_violating_runs", "records=1 runs=1000002 pruned_runs=2 violating_runs=1000000")
        self.assertEqual("1000000\n", result.stdout)

    def test_reads_the_count_from_a_summary_with_a_preload_line(self):
        summary = "records=2 runs=4 pruned_runs=2 violating_runs=1\npreload_not_reached=1"
        self.assertEqual("1\n", run_helper("study_violating_runs", summary).stdout)

    def test_prints_nothing_for_a_summary_without_the_field(self):
        self.assertEqual("", run_helper("study_violating_runs", "records=0").stdout)


class LargerLimitTest(unittest.TestCase):
    def test_first_attempt_without_violation_at_the_limit_reruns(self):
        path = record_file('{"complete":false,"violating_run_count":0}\n')
        summary = "records=1 runs=100000 pruned_runs=0 violating_runs=0"
        self.assertEqual(0, run_helper("study_needs_larger_limit", "1", summary, path).returncode)

    def test_first_attempt_with_violation_at_the_limit_keeps_its_records(self):
        path = record_file('{"complete":false,"violating_run_count":5}\n')
        summary = "records=1 runs=100001 pruned_runs=0 violating_runs=5"
        self.assertNotEqual(0, run_helper("study_needs_larger_limit", "1", summary, path).returncode)

    def test_complete_records_do_not_rerun(self):
        path = record_file('{"complete":true,"violating_run_count":0}\n')
        summary = "records=1 runs=4 pruned_runs=0 violating_runs=0"
        self.assertNotEqual(0, run_helper("study_needs_larger_limit", "1", summary, path).returncode)

    def test_second_attempt_never_reruns_again(self):
        path = record_file('{"complete":false,"violating_run_count":0}\n')
        summary = "records=1 runs=1000000 pruned_runs=0 violating_runs=0"
        self.assertNotEqual(0, run_helper("study_needs_larger_limit", "2", summary, path).returncode)

    def test_missing_records_file_does_not_rerun(self):
        summary = "records=0 runs=0 pruned_runs=0 violating_runs=0"
        missing = str(Path(tempfile.gettempdir()) / "study-cells-missing-records.jsonl")
        self.assertNotEqual(0, run_helper("study_needs_larger_limit", "1", summary, missing).returncode)


class CutAppliesTest(unittest.TestCase):
    def test_program_cut_applies_to_every_family(self):
        for family in (FAMILY_BASE, FAMILY_RETRY, FAMILY_PRELOAD):
            with self.subTest(family=family):
                self.assertEqual(0, run_helper("study_cut_applies", str(family), "program").returncode)

    def test_erase_cut_needs_the_preload(self):
        self.assertNotEqual(0, run_helper("study_cut_applies", str(FAMILY_BASE), "erase").returncode)
        self.assertNotEqual(0, run_helper("study_cut_applies", str(FAMILY_RETRY), "erase").returncode)

    def test_erase_cut_applies_to_a_preloaded_family(self):
        for family in (FAMILY_PRELOAD, FAMILY_PRELOAD_COLLECTION):
            with self.subTest(family=family):
                self.assertEqual(0, run_helper("study_cut_applies", str(family), "erase").returncode)


class RecordIncompleteTest(unittest.TestCase):
    def test_a_record_at_the_limit_is_incomplete(self):
        path = record_file('{"complete":true}\n{"complete":false}\n')
        self.assertEqual(0, run_helper("study_record_is_incomplete", path).returncode)

    def test_records_that_all_complete_are_not_incomplete(self):
        path = record_file('{"complete":true}\n')
        self.assertNotEqual(0, run_helper("study_record_is_incomplete", path).returncode)


if __name__ == "__main__":
    sys.exit(unittest.main())
