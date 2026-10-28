"""Tests of tools/replay_scan with the word pre-programming-nor, on the torn erase at cut 105 of the
LittleFS campaign of 8x256-prog16 with seed 0x20261018. The path of the tool is the first argument."""

import subprocess
import sys
import unittest

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""

# The choice sequence of that torn erase is the phase draw 2 alone, the recovery phase, which draws no bit.
# Replayed with the word, the cut triggers at flash operation 105, and the recovery phase needs no further
# choice, so the sequence is not exhausted. The oracle finds no violation, and the details text is the one
# of a recovered state that matches a complete update state. The seed 539365400 of the records is the
# decimal form of 0x20261018, which the command takes in hexadecimal.
RECOVERED_LINE = ("cut_triggered=1 violation_rule=none details=recovered state matches a complete update "
                  "state choices_exhausted=0\n")


class ReplayScanPreProgrammingTest(unittest.TestCase):
    def test_the_word_replays_the_recovery_phase_of_the_torn_erase_at_cut_105(self):
        run = subprocess.run([TOOL, "littlefs", "8x256-prog16", "0x20261018", "torn_erase", "105", "2",
                              "pre-programming-nor"], capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 0)
        self.assertEqual(run.stdout, RECOVERED_LINE)
        self.assertEqual(run.stderr, "")


if __name__ == "__main__":
    unittest.main()
