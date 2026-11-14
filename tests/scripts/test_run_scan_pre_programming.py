"""Tests of tools/run_scan with the word pre-programming-nor, on the LittleFS campaign of 8x256-prog16
with seed 0x20261018, run once with the word and once without it. The path of the tool is the first
argument."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""

# The output holds 384 lines: the uncut record, the 382 case records and the closing record.
# The update has 188 flash operations (the summary line of the run,
# operations_per_update=188), numbered 30 to 217 in this campaign (the cut indices of the record list).
# Each operation gives two clean-cut records, 376 in all. The update holds 3 program operations and 1
# erase operation, which the run's summary counts as torn_program=3 and torn_erase=1; each one gives one
# torn-program or torn-erase case. The weak-sector case and the nested recovery case add one record each:
# 376 + 3 + 1 + 1 + 1 = 382.
#
# The word changes exactly one record, the torn erase at cut 105, which is the 155th line of the output
# (index 154), behind the uncut record at index 0. The records follow the cut order: the two clean-cut
# records of a cut come first, and a torn case of that cut follows them. Before cut 105 come the two
# clean-cut records of each of the cuts 30 to 104 (75 cuts, 150 records) and the torn program of cut 33,
# the first program operation, which is record 9 of the list: 150 + 1 = 151 records. Cut 105 adds its
# two clean-cut records, so 153 case records precede the torn erase; with the uncut record in front of
# them, it has index 154. The cut numbers 30, 33 and 188 are read from the record list and the summary
# line of the run, not derived by hand.
#
# The choice sequence of the torn erase is the phase draw alone: the phase has the bound 3, and the value 2
# is the recovery phase, which draws no bit, so no further choice follows. The oracle finds no violation,
# and the details text is the one of a recovered state that matches a complete update state. The seed
# 539365400 is 0x20261018 in decimal.
CHANGED_LINE = 154
PHASE_RECORD = (
    '{"schema_version":1,"record_type":"scan_result","library":"littlefs",'
    '"workload_seed":539365400,"cut_operation_index":105,"fault_model":"torn_erase",'
    '"choice_sequence":[2],"violation_rule":null,'
    '"details":"recovered state matches a complete update state"}'
)
# The closing record follows the 382 case records and counts them; the campaign has no violation.
CLOSING_RECORD = (
    '{"schema_version":2,"record_type":"scan_campaign_end","library":"littlefs",'
    '"workload_seed":539365400,"record_count":382,"violation_count":0}'
)


def run_campaign(output, *words):
    return subprocess.run([TOOL, "littlefs", "8x256-prog16", str(output), "0x20261018", *words],
                          capture_output=True, text=True, check=False)


class RunScanPreProgrammingTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.word_output = Path(cls.directory.name) / "word.jsonl"
        cls.plain_output = Path(cls.directory.name) / "plain.jsonl"
        cls.word_run = run_campaign(cls.word_output, "pre-programming-nor")
        cls.plain_run = run_campaign(cls.plain_output)

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def lines(self, output):
        return output.read_text(encoding="utf-8").splitlines()

    def test_the_word_writes_the_phase_record_of_the_torn_erase_at_cut_105(self):
        self.assertEqual(self.word_run.returncode, 0)
        self.assertEqual(self.lines(self.word_output)[CHANGED_LINE], PHASE_RECORD)

    def test_the_word_changes_no_record_but_the_torn_erase_at_cut_105(self):
        self.assertEqual(self.word_run.returncode, 0)
        self.assertEqual(self.plain_run.returncode, 0)
        word = self.lines(self.word_output)
        plain = self.lines(self.plain_output)
        self.assertEqual(len(word), 384)
        self.assertEqual(len(plain), 384)
        self.assertEqual([index for index, (with_word, without) in enumerate(zip(word, plain))
                          if with_word != without], [CHANGED_LINE])

    def test_the_output_ends_with_the_closing_record_of_the_campaign(self):
        self.assertEqual(self.word_run.returncode, 0)
        self.assertEqual(self.plain_run.returncode, 0)
        self.assertEqual(self.lines(self.word_output)[-1], CLOSING_RECORD)
        self.assertEqual(self.lines(self.plain_output)[-1], CLOSING_RECORD)


if __name__ == "__main__":
    unittest.main()
