"""Tests of tools/explore_double_reads: the summary line and the records of the LittleFS campaign of
tests/harness/double_read_scan/test_double_read_campaign.c, whose comment derives the counts. The path
of the tool is the first argument."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""


class ExploreDoubleReadsTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.output = Path(self.directory.name) / "sites.jsonl"

    def tearDown(self):
        self.directory.cleanup()

    def run_tool(self, *words):
        return subprocess.run([TOOL, "littlefs", "16x4096-prog1", str(self.output), "0x20261018", *words],
                              capture_output=True, text=True, check=False)

    def test_the_summary_counts_the_records_runs_sites_and_events(self):
        run = self.run_tool("0", "4096", "on")
        self.assertEqual(run.returncode, 0)
        self.assertEqual(
            run.stdout,
            "records=3 runs=12 pruned_runs=0 violating_runs=0 sites=13 read_again_by_one_instance=20 "
            "read_again_by_a_later_instance=6 programmed_while_unsettled=0 programmed_without_a_read=0\n",
        )

    def test_each_case_record_comes_before_its_site_records(self):
        self.run_tool("0", "4096", "on")
        lines = [json.loads(line) for line in self.output.read_text(encoding="utf-8").splitlines()]
        self.assertEqual(
            [(line["record_type"], line["cut_operation_index"]) for line in lines],
            [("explore_result", 33), ("double_read_site", 33)]
            + [("explore_result", 35)] + [("double_read_site", 35)] * 6
            + [("explore_result", 117)] + [("double_read_site", 117)] * 6,
        )

    def test_a_refused_word_writes_a_diagnostic_and_fails(self):
        run = self.run_tool("0", "0", "on")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(run.stderr, "Invalid max runs per case, expected a positive integer: 0\n")


    def test_the_runs_word_writes_one_run_result_per_run_of_each_case(self):
        run = self.run_tool("0", "4096", "on", "runs")
        self.assertEqual(run.returncode, 0)
        lines = [json.loads(line) for line in self.output.read_text(encoding="utf-8").splitlines()]
        run_results = [line for line in lines if line["record_type"] == "double_read_run_result"]
        self.assertEqual(
            [line["cut_operation_index"] for line in run_results],
            [33] * 4 + [35] * 4 + [117] * 4,
        )
        self.assertEqual([line["run_number"] for line in run_results], [1, 2, 3, 4] * 3)
        self.assertEqual([line["violation_rule"] for line in run_results], [None] * 12)

    def test_the_cuts_word_writes_the_records_of_the_listed_case_only(self):
        run = self.run_tool("0", "4096", "on", "cuts=35")
        self.assertEqual(run.returncode, 0)
        lines = [json.loads(line) for line in self.output.read_text(encoding="utf-8").splitlines()]
        self.assertEqual(
            [(line["record_type"], line["cut_operation_index"]) for line in lines],
            [("explore_result", 35)] + [("double_read_site", 35)] * 6,
        )

    def test_a_cut_that_is_not_a_program_target_is_refused_with_no_output(self):
        run = self.run_tool("0", "4096", "on", "cuts=34")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(self.output.read_text(encoding="utf-8"), "")


if __name__ == "__main__":
    unittest.main()
