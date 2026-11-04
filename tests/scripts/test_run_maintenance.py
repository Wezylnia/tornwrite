"""Tests of tools/run_maintenance: its summary line, its records and its diagnostics, on the flashkv run
of tests/harness/maintenance/test_maintenance_sample.c, whose comments derive the counts and the
choices of the first records. The path of the tool is the first argument. The exit status of a run
that violates a rule is not tested: flashkv violates none, and the module tests reach each rule
through a library with a defect."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""

WEIGHTS = "2,3,1,0,0,2,3,3,1"

# The configuration of every record: seed 39, 3 keys and 14 operations, with the counts of the
# uninterrupted run.
PREFIX = (
    '{"schema_version":1,"record_type":"maintenance_result","library":"flashkv",'
    '"sector_size_bytes":4096,"sector_count":16,"read_unit_bytes":1,"program_unit_bytes":1,'
    '"workload_seed":39,"key_count":3,"operation_count":14,'
    '"weights":{"get":2,"put":3,"delete":1,"restart":0,"collect":0,"snapshot_check":2,'
    '"transaction_begin":3,"transaction_commit":3,"transaction_abort":1},'
    '"executed_count":{"get":1,"put":5,"delete":2,"restart":0,"collect":0,"snapshot_check":2,'
    '"transaction_begin":2,"transaction_commit":1,"transaction_abort":1},'
    '"skipped_count":{"get":0,"put":0,"delete":0,"restart":0,"collect":0,"snapshot_check":0,'
    '"transaction_begin":0,"transaction_commit":0,"transaction_abort":0},'
    '"refused_put_count":0,"refused_commit_count":0,'
)
SUFFIX = ',"violation_rule":null,"violation_operation":null,"details":"%s"}'
UNCUT_DETAILS = "no oracle rule was violated"
SAMPLE_DETAILS = "recovered store passes the state check, mount determinism and the probe"

UNCUT_LINE = (PREFIX + '"fault_model":"none","cut_operation_index":null,'
              '"interrupted_operation":null,"choice_sequence":[]' + SUFFIX % UNCUT_DETAILS)

# Sample 0 draws the choices 7, 0, 0: cut 8, a clean cut before the operations record of the commit
# of step 9, which does not start. Sample 3 draws 5, 1 and a tear: cut 6, a torn program of the
# operations record of the put of step 3.
FIRST_SAMPLE_LINE = (PREFIX + '"fault_model":"clean_cut","cut_operation_index":8,'
                     '"interrupted_operation":9,"choice_sequence":[7,0,0]'
                     + SUFFIX % SAMPLE_DETAILS)
FOURTH_SAMPLE_LINE = (PREFIX + '"fault_model":"torn_program","cut_operation_index":6,'
                      '"interrupted_operation":3,'
                      '"choice_sequence":[5,1,2,2,2,2,0,0,1,1,0,1]' + SUFFIX % SAMPLE_DETAILS)

UNCUT_SUMMARY = ("records=1 violations=0 flash_operations=0 refused_puts=0 refused_commits=0 "
                 "uncut_rule=none\n")
SAMPLED_SUMMARY = ("records=4 violations=0 flash_operations=9 refused_puts=0 refused_commits=0 "
                   "uncut_rule=none\n")


class RunMaintenanceTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.output = Path(self.directory.name) / "maintenance.jsonl"

    def tearDown(self):
        self.directory.cleanup()

    def run_tool(self, *words, library="flashkv", weights=WEIGHTS, keys="3"):
        return subprocess.run([TOOL, library, "16x4096-prog1", str(self.output), "39", keys, "14",
                               weights, *words], capture_output=True, text=True, check=False)

    def lines(self):
        return self.output.read_text(encoding="utf-8").splitlines()

    def test_an_uncut_run_writes_one_record_and_prints_its_summary(self):
        run = self.run_tool()
        self.assertEqual(run.returncode, 0)
        self.assertEqual(run.stdout, UNCUT_SUMMARY)
        self.assertEqual(self.lines(), [UNCUT_LINE])

    def test_a_sampled_run_writes_one_record_for_each_sample(self):
        run = self.run_tool("4")
        self.assertEqual(run.returncode, 0)
        self.assertEqual(run.stdout, SAMPLED_SUMMARY)
        lines = self.lines()
        self.assertEqual(len(lines), 4)
        self.assertEqual(lines[0], FIRST_SAMPLE_LINE)
        self.assertEqual(lines[3], FOURTH_SAMPLE_LINE)

    def test_the_wrong_number_of_arguments_prints_the_usage(self):
        run = subprocess.run([TOOL, "flashkv"], capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertTrue(run.stderr.startswith("Usage: "))

    def test_an_unknown_library_is_refused_before_the_output_is_opened(self):
        run = self.run_tool(library="unknown")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stderr, "Unknown library or geometry: unknown 16x4096-prog1\n")
        self.assertFalse(self.output.exists())

    def test_weights_that_are_not_nine_numbers_are_refused_before_the_output_is_opened(self):
        for weights in ("2,3,1,0,0,2,3,3", "2,3,1,0,0,2,3,3,1,1", "a,3,1,0,0,2,3,3,1"):
            with self.subTest(weights=weights):
                run = self.run_tool(weights=weights)
                self.assertEqual(run.returncode, 1)
                self.assertEqual(run.stderr,
                                 "Invalid seed, key count, operation count, weights or sample "
                                 "count\n")
                self.assertFalse(self.output.exists())

    def test_a_sample_count_that_is_not_a_number_is_refused(self):
        run = self.run_tool("four")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stderr,
                         "Invalid seed, key count, operation count, weights or sample count\n")
        self.assertFalse(self.output.exists())

    def test_a_preload_token_that_is_not_a_number_is_refused(self):
        run = self.run_tool("preload=abc")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(run.stderr, "Invalid preload key count: preload=abc\n")
        self.assertFalse(self.output.exists())

    def test_a_run_with_no_keys_fails_and_writes_no_record(self):
        run = self.run_tool(keys="0")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(run.stderr, "Maintenance run failed (status=-1)\n")
        self.assertEqual(self.lines(), [])

    def test_a_sampled_run_with_zero_samples_fails_and_writes_no_record(self):
        run = self.run_tool("0")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(run.stderr, "Maintenance sampling failed (status=-1)\n")
        self.assertEqual(self.lines(), [])


if __name__ == "__main__":
    unittest.main()
