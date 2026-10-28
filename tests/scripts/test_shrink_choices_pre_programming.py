"""Tests of tools/shrink_choices with the word pre-programming-nor, on the torn erase at cut 105 of the
LittleFS campaign of 8x256-prog16 with seed 0x20261018. The path of the tool is the first argument."""

import subprocess
import sys
import unittest

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""

# The case holds the choice 2 alone, the recovery phase. Replayed with the word, it finds no violation, so
# there is nothing to shorten, and the tool stops before it shrinks anything. The same value read without
# the word would be the first bit draw of the generic torn erase, which needs one value per bit of a
# 256-byte sector (256 times 8 bits), so the choice sequence runs out.
NO_VIOLATION_DIAGNOSTIC = "The case has no violation to shorten\n"


class ShrinkChoicesPreProgrammingTest(unittest.TestCase):
    def test_the_word_refuses_to_shorten_the_recovery_phase_draw_of_the_torn_erase_at_cut_105(self):
        run = subprocess.run([TOOL, "littlefs", "8x256-prog16", "0x20261018", "torn_erase", "105", "2",
                              "pre-programming-nor"], capture_output=True, text=True, check=False)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(run.stdout, "")
        self.assertEqual(run.stderr, NO_VIOLATION_DIAGNOSTIC)


if __name__ == "__main__":
    unittest.main()
