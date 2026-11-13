"""Tests of tools/run_degradation: its summary line, its records and its diagnostics, on the LittleFS
campaign of tests/harness/scan/test_degradation_campaign.c, whose comments derive the counts. The path of
the tool is the first argument."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""

# The runs of the campaign without a switch: cut, read value, completed units, settled bytes and
# operations after the checkpoint.
RUNS = [(33, 0, 1, 13, 31), (33, 1, 1, 13, 31), (193, 0, 4, 16, 34), (193, 1, 4, 16, 34),
        (216, 0, 0, 15, 326), (216, 1, 0, 15, 165)]

# The same runs with the retry: the retried put erases the sector of the interrupted unit in four of
# them, which settles no byte.
RETRY_RUNS = [(33, 0, 1, 13, 176), (33, 1, 1, 0, 177), (193, 0, 4, 0, 176), (193, 1, 4, 0, 176),
              (216, 0, 0, 15, 177), (216, 1, 0, 15, 177)]

FIRST_LINE = (
    '{"schema_version":1,"record_type":"degradation_result","library":"littlefs",'
    '"workload_seed":539365400,"cut_operation_index":33,"read_value":0,'
    '"retry_interrupted_update":false,"preload_before_update":false,"completed_unit_count":1,'
    '"settled_byte_count":13,"operations_after_checkpoint":31,"violation_rule":null,'
    '"details":"recovered state matches a complete update state"}'
)

OPTION_DIAGNOSTIC = "Invalid optional word: expected retry or preload, each at most once\n"


class RunDegradationTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.output = Path(self.directory.name) / "degradation.jsonl"

    def tearDown(self):
        self.directory.cleanup()

    def run_tool(self, *words):
        return subprocess.run([TOOL, "littlefs", "8x256-prog16", str(self.output), "0x20261018", *words],
                              capture_output=True, text=True, check=False)

    def records(self):
        return [json.loads(line) for line in self.output.read_text(encoding="utf-8").splitlines()]

    def outcomes(self):
        return [(record["cut_operation_index"], record["read_value"], record["completed_unit_count"],
                 record["settled_byte_count"], record["operations_after_checkpoint"])
                for record in self.records()]

    def test_the_summary_counts_the_records_and_the_violations(self):
        run = self.run_tool()
        self.assertEqual(run.returncode, 0)
        self.assertEqual(run.stdout, "records=6 violations=0\n")

    def test_the_first_record_is_the_line_of_the_first_run(self):
        self.run_tool()
        self.assertEqual(self.output.read_text(encoding="utf-8").splitlines()[0], FIRST_LINE)

    def test_each_record_has_the_outcome_of_its_run(self):
        self.run_tool()
        self.assertEqual(self.outcomes(), RUNS)

    def test_the_retry_word_sets_the_switch_of_every_record_and_retries_the_update(self):
        run = self.run_tool("retry")
        self.assertEqual(run.returncode, 0)
        self.assertEqual(self.outcomes(), RETRY_RUNS)
        self.assertEqual([(record["retry_interrupted_update"], record["preload_before_update"])
                          for record in self.records()], [(True, False)] * 6)

    def test_the_preload_word_sets_the_switch_of_every_record(self):
        run = self.run_tool("preload")
        self.assertEqual(run.returncode, 0)
        self.assertEqual(self.outcomes(), RUNS)
        self.assertEqual([(record["retry_interrupted_update"], record["preload_before_update"])
                          for record in self.records()], [(False, True)] * 6)

    def test_both_words_set_both_switches_in_either_order(self):
        self.run_tool("preload", "retry")
        self.assertEqual([(record["retry_interrupted_update"], record["preload_before_update"])
                          for record in self.records()], [(True, True)] * 6)

    def test_a_word_that_is_not_an_option_writes_a_diagnostic_and_fails(self):
        run = self.run_tool("units")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(run.stderr, OPTION_DIAGNOSTIC)
        self.assertFalse(self.output.exists())

    def test_a_repeated_word_writes_a_diagnostic_and_fails(self):
        run = self.run_tool("retry", "retry")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stderr, OPTION_DIAGNOSTIC)

    def test_an_unknown_library_writes_a_diagnostic_and_fails(self):
        run = subprocess.run([TOOL, "nothing", "8x256-prog16", str(self.output), "0x20261018"],
                             capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stderr, "Unknown library or geometry: nothing 8x256-prog16\n")

    def test_an_invalid_seed_writes_a_diagnostic_and_fails(self):
        run = subprocess.run([TOOL, "littlefs", "8x256-prog16", str(self.output), "seed"],
                             capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stderr, "Invalid seed: seed\n")

    def test_missing_arguments_print_the_usage(self):
        run = subprocess.run([TOOL], capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stderr, f"Usage: {TOOL} <library> <geometry> <output.jsonl> <seed> "
                                     "[retry] [preload]\n")

    def test_a_geometry_that_the_library_does_not_support_writes_a_diagnostic_and_fails(self):
        # Zephyr NVS runs on four flash layouts, none of which has 7 sectors of 131072 bytes, so the
        # campaign refuses the flash with its invalid-argument status (-1), and the output file holds
        # no record.
        run = subprocess.run([TOOL, "zephyr_nvs", "7x131072-prog1", str(self.output), "0x20261018"],
                             capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(run.stderr, "Degradation campaign failed (status=-1, flush=0, close=0)\n")
        self.assertEqual(self.output.read_text(encoding="utf-8"), "")

    def test_an_output_that_cannot_be_written_writes_a_diagnostic_and_fails(self):
        # The records reach the buffer of the stream, so the campaign succeeds (status 0); the flush
        # to /dev/full fails (-1) and the close then has nothing left to write (0).
        run = subprocess.run([TOOL, "littlefs", "8x256-prog16", "/dev/full", "0x20261018"],
                             capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(run.stderr, "Degradation campaign failed (status=0, flush=-1, close=0)\n")

    def test_an_output_file_that_cannot_be_opened_writes_a_diagnostic_and_fails(self):
        run = subprocess.run([TOOL, "littlefs", "8x256-prog16", "/nonexistent-directory/out.jsonl",
                              "0x20261018"], capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stderr, "Could not open the output file: No such file or directory\n")


if __name__ == "__main__":
    unittest.main()
