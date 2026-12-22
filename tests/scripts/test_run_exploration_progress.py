"""Tests of the progress file and the status file of tools/run_exploration: the words progress=<file>
and status=<file>, the lines that the campaign writes to them, and their diagnostics. The path of the
tool is the first argument.

The progress file is appended to, and the status file is rewritten after every run with the line of
that run. Both are extra outputs. A run with them writes the same records and the same summary line
as a run without them, and writes nothing to standard error. The tool reports a long case every 1000
runs, so one run uses a FlashDB campaign of 8 cases whose fifth case reaches the cap of 1500 runs; the
other cases stay below 1000 runs. The counts of the lines are those of the measure at the seeds named
here, and every ending line is checked against the record of its case. The seed 0x20261018 is
539365400."""

import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""

GEOMETRY = "16x4096-prog1"
SEED = "0x20261018"
LITTLEFS = ["littlefs", GEOMETRY]
FLASHDB = ["flashdb", GEOMETRY]

# The three program operations of the littlefs update (the cuts that its records name), one run each.
LITTLEFS_PROGRESS = (
    "case=1 cases=3 cut=33 runs=1 violating_runs=0 ended=1\n"
    "case=2 cases=3 cut=35 runs=1 violating_runs=0 ended=1\n"
    "case=3 cases=3 cut=117 runs=1 violating_runs=0 ended=1\n")
LITTLEFS_SUMMARY = "records=3 runs=3 pruned_runs=0 violating_runs=0\n"

# FlashDB with up to 3 value changes and 1500 runs per case: 8 cases. Case 5 stops at the cap, so it
# reports its 1000th run and then its end; the other cases end below 1000 runs and report only that.
FLASHDB_PROGRESS = (
    "case=1 cases=8 cut=156 runs=71 violating_runs=12 ended=1\n"
    "case=2 cases=8 cut=158 runs=42 violating_runs=0 ended=1\n"
    "case=3 cases=8 cut=159 runs=315 violating_runs=0 ended=1\n"
    "case=4 cases=8 cut=160 runs=1 violating_runs=0 ended=1\n"
    "case=5 cases=8 cut=161 runs=1000 violating_runs=0 ended=0\n"
    "case=5 cases=8 cut=161 runs=1500 violating_runs=0 ended=1\n"
    "case=6 cases=8 cut=162 runs=358 violating_runs=0 ended=1\n"
    "case=7 cases=8 cut=163 runs=487 violating_runs=57 ended=1\n"
    "case=8 cases=8 cut=164 runs=62 violating_runs=0 ended=1\n")
FLASHDB_SUMMARY = "records=8 runs=2836 pruned_runs=164 violating_runs=69\n"

# The status file of the same campaigns: the line of the last run, which holds the runs of the whole
# campaign (the total of the case counts for the littlefs campaign, the summary's runs for FlashDB).
LITTLEFS_STATUS = "case=3 cases=3 cut=117 runs=1 violating_runs=0 total_runs=3\n"
FLASHDB_STATUS = "case=8 cases=8 cut=164 runs=62 violating_runs=0 total_runs=2836\n"
ERASE_STATUS = "case=1 cases=1 cut=28711 runs=1 violating_runs=0 total_runs=1\n"
PLAN_STATUS = "case=3 cases=3 cut=615 runs=1 violating_runs=0 total_runs=3\n"

# The one erase operation of the littlefs update after its preload.
ERASE_PROGRESS = "case=1 cases=1 cut=28711 runs=1 violating_runs=0 ended=1\n"

# The three program operations of the littlefs update after the preload plan of 3 filler puts.
PLAN_PROGRESS = (
    "case=1 cases=3 cut=415 runs=1 violating_runs=0 ended=1\n"
    "case=2 cases=3 cut=417 runs=1 violating_runs=0 ended=1\n"
    "case=3 cases=3 cut=615 runs=1 violating_runs=0 ended=1\n")


def run_tool(directory, arguments):
    """Runs the tool in `directory` and returns the finished process."""
    return subprocess.run([TOOL] + arguments, cwd=directory, capture_output=True, text=True,
                          check=False)


def explore_arguments(store, output, value_changes, runs_per_case, words):
    return store + [output, SEED, str(value_changes), str(runs_per_case), "on"] + words


def record_fields(path, name):
    """Returns the integer values of the field `name` of every record of the file, in order."""
    text = Path(path).read_text(encoding="utf-8")
    return [int(value) for value in re.findall('"%s":(-?[0-9]+)' % name, text)]


class RunExplorationProgressTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)

    def explore_twice(self, store, value_changes, runs_per_case, words):
        """Runs the campaign without and with a progress file, and returns both processes."""
        plain = run_tool(self.root, explore_arguments(store, "plain.jsonl", value_changes,
                                                      runs_per_case, words))
        reporting = run_tool(self.root, explore_arguments(
            store, "reporting.jsonl", value_changes, runs_per_case,
            words + ["progress=reporting.progress", "status=reporting.status"]))
        return plain, reporting

    def read_status(self):
        """Returns the text of the status file of the reporting run, and checks that no temporary
        file is left beside it."""
        self.assertFalse((self.root / "reporting.status.tmp").exists())
        return (self.root / "reporting.status").read_text(encoding="utf-8")

    def assert_same_records_and_summary(self, plain, reporting, summary):
        self.assertEqual(summary, plain.stdout)
        self.assertEqual(summary, reporting.stdout)
        self.assertEqual("", plain.stderr)
        self.assertEqual("", reporting.stderr)
        self.assertEqual((self.root / "plain.jsonl").read_bytes(),
                         (self.root / "reporting.jsonl").read_bytes())

    def test_program_campaign_writes_one_line_per_case_and_the_same_records(self):
        plain, reporting = self.explore_twice(LITTLEFS, 0, 1, [])

        self.assertEqual(0, plain.returncode)
        self.assertEqual(0, reporting.returncode)
        self.assert_same_records_and_summary(plain, reporting, LITTLEFS_SUMMARY)
        self.assertEqual(LITTLEFS_PROGRESS,
                         (self.root / "reporting.progress").read_text(encoding="utf-8"))
        self.assertEqual(LITTLEFS_STATUS, self.read_status())
        self.assertEqual([33, 35, 117], record_fields(self.root / "reporting.jsonl",
                                                       "cut_operation_index"))

    def test_long_case_reports_every_thousand_runs_and_each_end_matches_its_record(self):
        plain, reporting = self.explore_twice(FLASHDB, 3, 1500, [])

        self.assertEqual(1, plain.returncode)
        self.assertEqual(1, reporting.returncode)
        self.assert_same_records_and_summary(plain, reporting, FLASHDB_SUMMARY)
        progress = (self.root / "reporting.progress").read_text(encoding="utf-8")
        self.assertEqual(FLASHDB_PROGRESS, progress)
        self.assertEqual(FLASHDB_STATUS, self.read_status())
        records = self.root / "reporting.jsonl"
        ends = [line for line in progress.splitlines() if line.endswith("ended=1")]
        self.assertEqual(
            ["case=%d cases=8 cut=%d runs=%d violating_runs=%d ended=1" % fields
             for fields in zip(range(1, 9), record_fields(records, "cut_operation_index"),
                               record_fields(records, "run_count"),
                               record_fields(records, "violating_run_count"))],
            ends)

    def test_erase_campaign_reports_the_erase_cut(self):
        plain, reporting = self.explore_twice(LITTLEFS, 0, 1, ["preload", "erase"])

        self.assertEqual(0, reporting.returncode)
        self.assert_same_records_and_summary(
            plain, reporting, "records=1 runs=1 pruned_runs=0 violating_runs=0\n")
        self.assertEqual(ERASE_PROGRESS,
                         (self.root / "reporting.progress").read_text(encoding="utf-8"))
        self.assertEqual(ERASE_STATUS, self.read_status())
        self.assertEqual([28711], record_fields(self.root / "reporting.jsonl",
                                                 "cut_operation_index"))

    def test_progress_word_before_the_plan_word_reports_the_cuts_after_that_plan(self):
        plain = run_tool(self.root, explore_arguments(LITTLEFS, "plain.jsonl", 0, 1,
                                                      ["preload", "plan=3"]))
        reporting = run_tool(self.root, explore_arguments(
            LITTLEFS, "reporting.jsonl", 0, 1, ["progress=reporting.progress",
                                                "status=reporting.status", "preload", "plan=3"]))

        self.assertEqual(0, reporting.returncode)
        self.assert_same_records_and_summary(plain, reporting, LITTLEFS_SUMMARY)
        self.assertEqual(PLAN_PROGRESS,
                         (self.root / "reporting.progress").read_text(encoding="utf-8"))
        self.assertEqual(PLAN_STATUS, self.read_status())

    def test_second_run_replaces_the_progress_file_of_the_first(self):
        arguments = explore_arguments(LITTLEFS, "again.jsonl", 0, 1, ["progress=again.progress"])

        first = run_tool(self.root, arguments)
        second = run_tool(self.root, arguments)

        self.assertEqual(0, first.returncode)
        self.assertEqual(0, second.returncode)
        self.assertEqual(LITTLEFS_PROGRESS,
                         (self.root / "again.progress").read_text(encoding="utf-8"))

    def test_status_file_holds_the_counts_of_the_last_case_and_of_the_campaign(self):
        # The levelx campaign of the units model: 6 cases, the last at the cut 79 with 13 runs and 2 violating
        # runs, and 259 runs over the campaign, so the three counts of the status line differ.
        words = ["units", "settle", "mixed-bytes", "1", "erase-deviations", "1"]
        plain, reporting = self.explore_twice(["levelx", GEOMETRY], 1, 100, words)

        self.assertEqual(1, plain.returncode)
        self.assertEqual(1, reporting.returncode)
        self.assert_same_records_and_summary(
            plain, reporting, "records=6 runs=259 pruned_runs=191 violating_runs=9\n")
        records = self.root / "reporting.jsonl"
        self.assertEqual([73, 74, 76, 77, 78, 79], record_fields(records, "cut_operation_index"))
        self.assertEqual([13, 100, 19, 100, 14, 13], record_fields(records, "run_count"))
        self.assertEqual([0, 0, 2, 0, 5, 2], record_fields(records, "violating_run_count"))
        self.assertEqual("case=6 cases=6 cut=79 runs=13 violating_runs=2 total_runs=259\n",
                         self.read_status())

    def test_status_file_alone_leaves_the_records_and_no_progress_file(self):
        plain = run_tool(self.root, explore_arguments(LITTLEFS, "plain.jsonl", 0, 1, []))
        status_only = run_tool(self.root, explore_arguments(LITTLEFS, "status-only.jsonl", 0, 1,
                                                            ["status=status-only.status"]))

        self.assertEqual(0, status_only.returncode)
        self.assertEqual(plain.stdout, status_only.stdout)
        self.assertEqual("", status_only.stderr)
        self.assertEqual((self.root / "plain.jsonl").read_bytes(),
                         (self.root / "status-only.jsonl").read_bytes())
        self.assertEqual(LITTLEFS_STATUS,
                         (self.root / "status-only.status").read_text(encoding="utf-8"))
        self.assertFalse((self.root / "status-only.progress").exists())

    def test_second_run_replaces_the_status_file_of_the_first(self):
        arguments = explore_arguments(LITTLEFS, "again.jsonl", 0, 1, ["status=again.status"])

        first = run_tool(self.root, arguments)
        second = run_tool(self.root, arguments)

        self.assertEqual(0, first.returncode)
        self.assertEqual(0, second.returncode)
        self.assertEqual(LITTLEFS_STATUS,
                         (self.root / "again.status").read_text(encoding="utf-8"))

    def test_campaign_without_cases_leaves_an_empty_progress_file_and_no_status_file(self):
        reporting = run_tool(self.root, explore_arguments(
            LITTLEFS, "reporting.jsonl", 0, 1, ["preload", "plan=none", "progress=reporting.progress",
                                                "status=reporting.status"]))

        self.assertEqual(0, reporting.returncode)
        self.assertEqual("records=0 runs=0 pruned_runs=0 violating_runs=0\npreload_not_reached=1\n",
                         reporting.stdout)
        self.assertEqual("", reporting.stderr)
        self.assertEqual("", (self.root / "reporting.progress").read_text(encoding="utf-8"))
        self.assertFalse((self.root / "reporting.status").exists())
        self.assertFalse((self.root / "reporting.status.tmp").exists())

    def test_empty_progress_path_is_refused_before_any_output(self):
        refused = run_tool(self.root, explore_arguments(LITTLEFS, "refused.jsonl", 0, 1,
                                                        ["progress="]))

        self.assertEqual(1, refused.returncode)
        self.assertEqual("", refused.stdout)
        self.assertEqual("Invalid progress word: expected progress=<file> with a file name, given "
                         "at most once\n", refused.stderr)
        self.assertFalse((self.root / "refused.jsonl").exists())

    def test_second_progress_word_is_refused_before_any_output(self):
        refused = run_tool(self.root, explore_arguments(LITTLEFS, "refused.jsonl", 0, 1,
                                                        ["progress=a.progress",
                                                         "progress=b.progress"]))

        self.assertEqual(1, refused.returncode)
        self.assertEqual("", refused.stdout)
        self.assertEqual("Invalid progress word: expected progress=<file> with a file name, given "
                         "at most once\n", refused.stderr)
        self.assertFalse((self.root / "refused.jsonl").exists())
        self.assertFalse((self.root / "a.progress").exists())
        self.assertFalse((self.root / "b.progress").exists())

    def test_empty_status_path_is_refused_before_any_output(self):
        refused = run_tool(self.root, explore_arguments(LITTLEFS, "refused.jsonl", 0, 1,
                                                        ["status="]))

        self.assertEqual(1, refused.returncode)
        self.assertEqual("", refused.stdout)
        self.assertEqual("Invalid status word: expected status=<file> with a file name, given at "
                         "most once\n", refused.stderr)
        self.assertFalse((self.root / "refused.jsonl").exists())

    def test_second_status_word_is_refused_before_any_output(self):
        refused = run_tool(self.root, explore_arguments(LITTLEFS, "refused.jsonl", 0, 1,
                                                        ["status=a.status", "status=b.status"]))

        self.assertEqual(1, refused.returncode)
        self.assertEqual("", refused.stdout)
        self.assertEqual("Invalid status word: expected status=<file> with a file name, given at "
                         "most once\n", refused.stderr)
        self.assertFalse((self.root / "refused.jsonl").exists())
        self.assertFalse((self.root / "a.status").exists())
        self.assertFalse((self.root / "b.status").exists())

    def test_status_file_that_cannot_be_written_stops_the_run_at_the_first_run(self):
        refused = run_tool(self.root, explore_arguments(
            LITTLEFS, "refused.jsonl", 0, 1, ["status=missing-directory/x.status"]))

        self.assertEqual(1, refused.returncode)
        self.assertEqual("", refused.stdout)
        self.assertEqual("Exploration failed (status=-4, output=0, progress=0)\n", refused.stderr)
        self.assertEqual("", (self.root / "refused.jsonl").read_text(encoding="utf-8"))

    def test_progress_file_that_cannot_be_opened_stops_the_run(self):
        refused = run_tool(self.root, explore_arguments(LITTLEFS, "refused.jsonl", 0, 1,
                                                        ["progress=missing-directory/x.progress"]))

        self.assertEqual(1, refused.returncode)
        self.assertEqual("", refused.stdout)
        self.assertEqual("Could not open exploration progress file: No such file or directory\n",
                         refused.stderr)


if __name__ == "__main__":
    unittest.main()
