"""Tests of tools/replay_maintenance: the record that it prints, and its diagnostics, on the flashkv
run of tests/harness/maintenance/test_maintenance_sample.c, whose comments derive the counts and
the choices of the records. The path of the tool is the first argument and the path of
run_maintenance the second; a replay of each record that run_maintenance writes prints that record
again."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""
SAMPLER = sys.argv.pop(1) if len(sys.argv) > 1 else ""

GEOMETRY = "16x4096-prog1"
USAGE = ("Usage: %s <library> <geometry> <seed> <keys> <operations> <weights> <choices, "
         "comma-separated, empty for none, or @file holding them> [trace <file>] "
         "[preload=<keys>]\n")
INVALID_ARGUMENTS = "Invalid seed, key count, operation count, weights or choices\n"
REPLAY_FAILED = "Maintenance replay failed (status=-1)\n"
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
SUFFIX = (',"violation_rule":null,"violation_operation":null,"details":"recovered store passes the '
          'state check, mount determinism and the probe"}')

# The choices 1, 0, 0 cut at flash operation 2 after the format, a clean cut that starts no operation.
# The choices 6, 1, 8, 0, 1, 2, 1 cut at operation 7, the COMMIT of the put of step 3, which a
# program tears after 8 units complete, with the states 0, 1 and 2 of its three eligible transitions
# and the fresh draw 1 of the one unstable bit. Operation k after the format is operation 32 + k of
# the device: the first put writes operations 1 to 7 after the format, its erase, header, COMMIT of
# the empty snapshot, anchor, read-back, 36-byte operations record and COMMIT.
CLEAN_CUT_LINE = (PREFIX + '"fault_model":"clean_cut","cut_operation_index":2,'
                  '"interrupted_operation":3,"choice_sequence":[1,0,0]' + SUFFIX)
TORN_PROGRAM_LINE = (PREFIX + '"fault_model":"torn_program","cut_operation_index":7,'
                     '"interrupted_operation":3,"choice_sequence":[6,1,8,0,1,2,1]' + SUFFIX)


# The campaign of four samples on the small stream, which the sampler writes for seed 39 with the
# choices of SAMPLE_CHOICES. Sample 0 cuts at operation 8, a clean cut that does not start the
# operation of step 9. Sample 1 cuts at operation 9, a torn program of the commit of step 9. Sample 2
# cuts at operation 7, a torn program of the COMMIT of the put of step 3. Sample 3 cuts at operation 6,
# a torn program of the operations record of that put, which is programmed at address 32.
SAMPLE_CLEAN_CUT_LINE = (PREFIX + '"fault_model":"clean_cut","cut_operation_index":8,'
                         '"interrupted_operation":9,"choice_sequence":[7,0,0]' + SUFFIX)
SAMPLE_TORN_COMMIT_STEP_9_LINE = (PREFIX + '"fault_model":"torn_program","cut_operation_index":9,'
                                  '"interrupted_operation":9,"choice_sequence":[8,1,8,0,1,2,1]'
                                  + SUFFIX)
SAMPLE_TORN_COMMIT_STEP_3_LINE = (PREFIX + '"fault_model":"torn_program","cut_operation_index":7,'
                                  '"interrupted_operation":3,'
                                  '"choice_sequence":[6,1,1,0,0,2,1,1,0,0,2,0,0]' + SUFFIX)
SAMPLE_TORN_RECORD_LINE = (PREFIX + '"fault_model":"torn_program","cut_operation_index":6,'
                           '"interrupted_operation":3,"choice_sequence":[5,1,2,2,2,2,0,0,1,1,0,1]'
                           + SUFFIX)
SAMPLE_CHOICES = ["7,0,0", "8,1,8,0,1,2,1", "6,1,1,0,0,2,1,1,0,0,2,0,0", "5,1,2,2,2,2,0,0,1,1,0,1"]


class ReplayMaintenanceTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.directory.cleanup()

    def replay(self, choices, library="flashkv", weights=WEIGHTS, seed="39", keys="3", *trace):
        return subprocess.run([TOOL, library, GEOMETRY, seed, keys, "14", weights, choices, *trace],
                              capture_output=True, text=True, check=False)

    def trace_of(self, choices):
        path = Path(self.directory.name) / "trace.jsonl"
        run = self.replay(choices, "flashkv", WEIGHTS, "39", "3", "trace", str(path))
        operations = [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines()]
        return run, operations

    def assert_refused(self, run, diagnostic):
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(run.stderr, diagnostic)

    def test_a_clean_cut_sample_is_replayed_whole(self):
        run = self.replay("1,0,0")
        self.assertEqual(run.returncode, 0)
        self.assertEqual(run.stdout, CLEAN_CUT_LINE + "\n")
        self.assertEqual(run.stderr, "")

    def test_a_torn_program_sample_is_replayed_whole(self):
        run = self.replay("6,1,8,0,1,2,1")
        self.assertEqual(run.returncode, 0)
        self.assertEqual(run.stdout, TORN_PROGRAM_LINE + "\n")
        self.assertEqual(run.stderr, "")

    def test_choices_in_a_file_replay_as_the_same_choices_on_the_command_line(self):
        path = Path(self.directory.name) / "choices.txt"
        path.write_text("6,1,8,0,1,2,1\n", encoding="utf-8")
        run = self.replay("@" + str(path))
        self.assertEqual(run.returncode, 0)
        self.assertEqual(run.stdout, TORN_PROGRAM_LINE + "\n")

    def test_every_record_of_a_sampled_run_is_replayed_from_its_choices(self):
        output = Path(self.directory.name) / "maintenance.jsonl"
        sampled = subprocess.run([SAMPLER, "flashkv", GEOMETRY, str(output), "39", "3", "14", WEIGHTS,
                                  "4"], capture_output=True, text=True, check=False)
        self.assertEqual(sampled.returncode, 0)
        lines = output.read_text(encoding="utf-8").splitlines()
        self.assertEqual(lines, [SAMPLE_CLEAN_CUT_LINE, SAMPLE_TORN_COMMIT_STEP_9_LINE,
                                 SAMPLE_TORN_COMMIT_STEP_3_LINE, SAMPLE_TORN_RECORD_LINE])
        for line, text in zip(lines, SAMPLE_CHOICES):
            self.assertEqual(self.replay(text).stdout, line + "\n")

    def test_the_record_is_the_same_with_and_without_a_trace(self):
        run, _ = self.trace_of("6,1,8,0,1,2,1")
        self.assertEqual(run.returncode, 0)
        self.assertEqual(run.stdout, self.replay("6,1,8,0,1,2,1").stdout)
        self.assertEqual(run.stderr, "")

    def test_a_trace_numbers_the_operations_of_the_sample_device_and_marks_the_torn_one(self):
        # The trace holds the flash operations of the sample's device: the 32 of the format and
        # mount, the workload's operations 1 to 7 (the torn program is the seventh), and then the
        # operations of the recovery that follows the cut. The torn program is the one operation
        # that the power cut interrupted, with the status -10, and is at index 32 + 7 = 39.
        run, operations = self.trace_of("6,1,8,0,1,2,1")
        self.assertEqual(run.returncode, 0)
        self.assertEqual([record["operation_index"] for record in operations],
                         list(range(1, len(operations) + 1)))
        self.assertEqual({record["record_type"] for record in operations}, {"flash_operation"})
        interrupted = [record for record in operations if record["result"] == -10]
        self.assertEqual(len(interrupted), 1)
        self.assertEqual(interrupted[0]["operation_index"], 39)
        self.assertEqual(interrupted[0]["operation"], "program")
        # The COMMIT of the put of step 3 follows the 16-byte sector header, the 16-byte COMMIT of the
        # empty snapshot and the 36-byte operations record of the put, which starts at address 32.
        self.assertEqual(interrupted[0]["address_bytes"], 68)
        self.assertEqual(interrupted[0]["length_bytes"], 16)

    def test_a_trace_of_a_clean_cut_that_starts_no_operation_has_no_interrupted_operation(self):
        run, operations = self.trace_of("1,0,0")
        self.assertEqual(run.returncode, 0)
        self.assertEqual([record["result"] for record in operations if record["result"] != 0], [])

    def test_a_trace_word_without_a_path_or_another_word_is_refused(self):
        for words in (["trace"], ["trace", ""]):
            self.assert_refused(self.replay("1,0,0", "flashkv", WEIGHTS, "39", "3", *words),
                                USAGE % TOOL)
        extra = ["tracing", str(Path(self.directory.name) / "trace.jsonl")]
        self.assert_refused(self.replay("1,0,0", "flashkv", WEIGHTS, "39", "3", *extra), USAGE % TOOL)

    def test_a_preload_token_that_is_not_a_number_is_refused(self):
        self.assert_refused(self.replay("1,0,0", "flashkv", WEIGHTS, "39", "3", "preload=abc"),
                            "Invalid preload key count: preload=abc\n")

    def test_a_trace_file_that_cannot_be_written_fails_the_tool(self):
        missing = Path(self.directory.name) / "missing" / "trace.jsonl"
        run = self.replay("1,0,0", "flashkv", WEIGHTS, "39", "3", "trace", str(missing))
        # The record is printed before the trace file is opened.
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, CLEAN_CUT_LINE + "\n")
        self.assertEqual(run.stderr, "Could not open the trace file: No such file or directory\n"
                                     "Maintenance replay failed (status=-4)\n")

    def test_a_wrong_number_of_arguments_is_refused(self):
        for words in ([], ["flashkv", GEOMETRY, "39", "3", "14", WEIGHTS],
                      ["flashkv", GEOMETRY, "39", "3", "14", WEIGHTS, "1,0,0", "extra"]):
            run = subprocess.run([TOOL, *words], capture_output=True, text=True, check=False)
            self.assert_refused(run, USAGE % TOOL)

    def test_an_unknown_library_or_geometry_is_refused(self):
        self.assert_refused(self.replay("1,0,0", library="no-such-library"),
                            "Unknown library or geometry: no-such-library 16x4096-prog1\n")
        run = subprocess.run([TOOL, "flashkv", "no-such-geometry", "39", "3", "14", WEIGHTS, "1,0,0"],
                             capture_output=True, text=True, check=False)
        self.assert_refused(run, "Unknown library or geometry: flashkv no-such-geometry\n")

    def test_a_malformed_seed_key_count_weights_or_choices_are_refused(self):
        self.assert_refused(self.replay("1,0,0", seed="thirty-nine"), INVALID_ARGUMENTS)
        self.assert_refused(self.replay("1,0,0", keys="three"), INVALID_ARGUMENTS)
        self.assert_refused(self.replay("1,0,0", weights="2,3,1"), INVALID_ARGUMENTS)
        self.assert_refused(self.replay("1,,0"), INVALID_ARGUMENTS)
        self.assert_refused(self.replay("@" + str(Path(self.directory.name) / "missing.txt")),
                            INVALID_ARGUMENTS)

    def test_choices_that_name_no_cut_are_refused(self):
        # The workload has the 11 flash operations 1 to 11, so the cut draw is from 0 to 10.
        self.assert_refused(self.replay("11"), REPLAY_FAILED)
        self.assert_refused(self.replay(""), REPLAY_FAILED)


if __name__ == "__main__":
    unittest.main()
