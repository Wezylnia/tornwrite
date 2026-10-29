"""Tests of tools/run_endurance: its summary line, its record and its diagnostics, on flashkv runs of
40 operations of the first seed of the comparison, 0x4D2A7C91 = 1294630033. The path of the tool is
the first argument. The runs reach no end of life, so the expected values come from a reference of
the workload generator and from the flashkv log: the streams of this seed hold 13 puts over 24 keys
and 30 puts over 4 keys, each put writes a 4-byte key and a 16-byte value, and a flashkv log of
fewer than a sector's records erases each of the 16 sectors once when it is formatted and sector 0
once more at its first put. The module tests derive worn runs by wrapping the library to fail
operations at known points; the worn run here pins what the tool prints and records for a run
in which the three events happen at different operations."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""

SEED = "0x4D2A7C91"
SECTOR_ERASE_COUNTS = "[2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1]"

SUMMARY = ("operations_run=40 stop_reason=operation_cap failed_flash_operations=0 refused_puts=0 "
           "first_failed_flash_operation=none first_user_visible_error=none "
           "first_lost_acknowledgement=none\n")

PREFIX = ('{"schema_version":1,"record_type":"comparison_endurance","library":"flashkv",'
          '"workload_seed":1294630033,')
SUFFIX = ('"sector_count":16,"endurance_erases":1000,"operation_cap":40,"operations_run":40,'
          '"stop_reason":"operation_cap","failed_flash_operation_count":0,"refused_put_count":0,'
          '"first_failed_flash_operation":null,"first_user_visible_error":null,'
          '"first_lost_acknowledgement":null,"stop":{"operation_index":39,"payload_bytes":%d,'
          '"sector_erase_counts":' + SECTOR_ERASE_COUNTS + '}}')

# 13 puts of 20 bytes over 24 keys, with the weights 1, 1, 1.
COMPARISON_LINE = (PREFIX + '"key_count":24,"weights":{"get":1,"put":1,"delete":1},'
                   + SUFFIX % 260)
# 30 puts of 20 bytes over 4 keys, with the weights 1, 8, 1.
OVERWRITE_LINE = (PREFIX + '"key_count":4,"weights":{"get":1,"put":8,"delete":1},'
                  + SUFFIX % 600)

# FlashDB at an endurance of 2: every sector has reached it by the end of formatting, which the
# erase counts show (2 for each sector, and 3 for sector 0 after the first put). The first flash
# operation that the device fails is during operation 0, the first answer that is an error is at
# operation 7, and the first answer that the model of the keys cannot explain is at operation 37.
# The values are those of the measure at this seed and the run repeats them byte for byte.
WORN_SUMMARY = ("operations_run=40 stop_reason=operation_cap failed_flash_operations=20 "
                "refused_puts=0 first_failed_flash_operation=0 first_user_visible_error=7 "
                "first_lost_acknowledgement=37\n")
WORN_COUNTS = "[3,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2]"
WORN_LINE = (
    '{"schema_version":1,"record_type":"comparison_endurance","library":"flashdb",'
    '"workload_seed":1294630033,"key_count":24,"weights":{"get":1,"put":1,"delete":1},'
    '"sector_count":16,"endurance_erases":2,"operation_cap":40,"operations_run":40,'
    '"stop_reason":"operation_cap","failed_flash_operation_count":20,"refused_put_count":0,'
    '"first_failed_flash_operation":{"operation_index":0,"payload_bytes":0,'
    '"sector_erase_counts":' + WORN_COUNTS + '},'
    '"first_user_visible_error":{"operation_index":7,"payload_bytes":0,'
    '"sector_erase_counts":' + WORN_COUNTS + '},'
    '"first_lost_acknowledgement":{"operation_index":37,"payload_bytes":40,'
    '"sector_erase_counts":' + WORN_COUNTS + '},'
    '"stop":{"operation_index":39,"payload_bytes":40,"sector_erase_counts":' + WORN_COUNTS + '}}')


class RunEnduranceTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.output = Path(self.directory.name) / "endurance.jsonl"

    def tearDown(self):
        self.directory.cleanup()

    def run_tool(self, library="flashkv", seed=SEED, mix="comparison", endurance="1000",
                 cap="40", output=None):
        return subprocess.run([TOOL, library, seed, mix, endurance, cap,
                               str(output or self.output)],
                              capture_output=True, text=True, check=False)

    def lines(self):
        return self.output.read_text(encoding="utf-8").splitlines()

    def test_the_comparison_mix_writes_one_record_and_prints_its_summary(self):
        run = self.run_tool(mix="comparison")
        self.assertEqual(run.returncode, 0)
        self.assertEqual(run.stdout, SUMMARY)
        self.assertEqual(self.lines(), [COMPARISON_LINE])

    def test_the_overwrite_mix_runs_four_keys_with_the_weights_one_eight_one(self):
        run = self.run_tool(mix="overwrite")
        self.assertEqual(run.returncode, 0)
        self.assertEqual(run.stdout, SUMMARY)
        self.assertEqual(self.lines(), [OVERWRITE_LINE])

    def test_a_worn_run_records_its_three_events_and_repeats_byte_for_byte(self):
        second = Path(self.directory.name) / "second.jsonl"
        first_run = self.run_tool(library="flashdb", endurance="2")
        second_run = self.run_tool(library="flashdb", endurance="2", output=second)
        self.assertEqual(first_run.returncode, 0)
        self.assertEqual(first_run.stdout, WORN_SUMMARY)
        self.assertEqual(self.lines(), [WORN_LINE])
        self.assertEqual(second_run.returncode, 0)
        self.assertEqual(second_run.stdout, WORN_SUMMARY)
        self.assertEqual(second.read_text(encoding="utf-8").splitlines(), [WORN_LINE])

    def test_the_wrong_number_of_arguments_prints_the_usage(self):
        run = subprocess.run([TOOL, "flashkv"], capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertTrue(run.stderr.startswith("Usage: "))

    def test_an_unknown_library_is_refused_before_the_output_is_opened(self):
        run = self.run_tool(library="unknown")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stderr, "Unknown library or mix: unknown comparison\n")
        self.assertFalse(self.output.exists())

    def test_an_unknown_mix_is_refused_before_the_output_is_opened(self):
        for mix in ("reads", "comparisons", "overwrit"):
            with self.subTest(mix=mix):
                run = self.run_tool(mix=mix)
                self.assertEqual(run.returncode, 1)
                self.assertEqual(run.stderr, "Unknown library or mix: flashkv %s\n" % mix)
                self.assertFalse(self.output.exists())

    def test_a_number_that_does_not_parse_is_refused_before_the_output_is_opened(self):
        for field, words in (("seed", {"seed": "seed"}), ("endurance", {"endurance": "-1"}),
                             ("cap", {"cap": "4294967296"})):
            with self.subTest(field=field):
                run = self.run_tool(**words)
                self.assertEqual(run.returncode, 1)
                self.assertEqual(run.stderr,
                                 "Invalid seed, endurance or operation cap\n")
                self.assertFalse(self.output.exists())

    def test_a_cap_of_zero_fails_and_writes_no_record(self):
        run = self.run_tool(cap="0")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(run.stderr, "Endurance run failed (status=-1)\n")
        self.assertEqual(self.lines(), [])

    def test_an_output_that_rejects_the_bytes_fails_after_the_run(self):
        run = self.run_tool(output="/dev/full")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, SUMMARY)
        self.assertEqual(run.stderr, "Could not write the output (flush=-1, close=0)\n")

    def test_an_output_that_cannot_be_opened_fails(self):
        run = self.run_tool(output=Path(self.directory.name) / "missing" / "endurance.jsonl")
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertTrue(run.stderr.startswith("Could not open the endurance output: "))


if __name__ == "__main__":
    unittest.main()
