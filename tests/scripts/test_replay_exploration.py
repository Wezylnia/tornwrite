"""Tests of tools/replay_exploration on two FlashDB explorations: the line that it prints for a record,
and its diagnostics. The path of the tool is the first argument and the path of run_exploration the
second.

The two explorations use the seed 0x20261018 (539365400) and write 8 records each, one per program
operation of the FlashDB update. A record holds the choices of its first violating run and none when
no run violated a rule, so only a record with a violating run, or one whose first run draws nothing,
replays as its run; a replay of any other record is refused at its first draw."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""
EXPLORER = sys.argv.pop(1) if len(sys.argv) > 1 else ""

GEOMETRY = "16x4096-prog1"
SEED = "0x20261018"
FLASHDB = "flashdb"

USAGE = ("Usage: %s <library> <geometry> <explore output.jsonl> "
         "<record number, counted from 1>\n" % TOOL)
REFUSED = ("The choices of record %d end before its run does, so the replay is not that run; only "
           "a record with a violating run holds the choices of its run\n")

# The line of a replay that reaches the end of its run: the cut is always taken, and the choices of
# the record are not exhausted.
LINE = "cut_triggered=1 violation_rule=%s details=%s choices_exhausted=0\n"

# The program operations of the FlashDB update after the format, in the order of the records.
CUTS = [156, 158, 159, 160, 161, 162, 163, 164]

# Case 4 (the cut 160) is the case whose first run draws no choice, so its empty sequence is the whole
# of its draws and its replay reaches the end of its run.
CASE_WITHOUT_DRAWS = 4
CASE_WITHOUT_DRAWS_LINE = LINE % ("none", "recovered state matches a complete update state")


def run(arguments, directory):
    return subprocess.run(arguments, cwd=directory, capture_output=True, text=True, check=False)


def read_record(path, number):
    return json.loads(Path(path).read_text(encoding="utf-8").splitlines()[number - 1])


class ReplayExplorationTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.root = Path(cls.directory.name)
        # Up to 3 value changes and 1500 runs per case: the cases 1 and 7 have violating runs, with
        # the first violating run at run 18 and run 67.
        explored = run([EXPLORER, FLASHDB, GEOMETRY, "changes.jsonl", SEED, "3", "1500", "on"],
                       cls.root)
        # No value change and one run per case: no record has a violating run.
        single = run([EXPLORER, FLASHDB, GEOMETRY, "single.jsonl", SEED, "0", "1", "on"], cls.root)
        assert explored.returncode == 1 and single.returncode == 0, (explored, single)

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def replay(self, library, name, number):
        return run([TOOL, library, GEOMETRY, name, str(number)], self.root)

    def test_replay_of_a_violating_record_prints_its_rule_and_details(self):
        first = read_record(self.root / "changes.jsonl", 1)
        seventh = read_record(self.root / "changes.jsonl", 7)

        self.assertEqual([CUTS[0], CUTS[6]],
                         [first["cut_operation_index"], seventh["cut_operation_index"]])
        self.assertEqual([2, 0, 0, 1, 0], first["choice_sequence"])
        self.assertEqual([2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0], seventh["choice_sequence"])
        for number, record in ((1, first), (7, seventh)):
            replayed = self.replay(FLASHDB, "changes.jsonl", number)
            self.assertEqual(0, replayed.returncode, number)
            self.assertEqual("", replayed.stderr, number)
            self.assertEqual(LINE % (record["violation_rule"], record["details"]), replayed.stdout)
        self.assertEqual(("cut_partial_value", "recovered state is neither complete update state"),
                         (first["violation_rule"], first["details"]))
        self.assertEqual(("mount_divergence", "second cold mount differs from the first"),
                         (seventh["violation_rule"], seventh["details"]))

    def test_replay_of_a_record_whose_first_run_draws_nothing_reaches_the_end_of_its_run(self):
        for name in ("changes.jsonl", "single.jsonl"):
            record = read_record(self.root / name, CASE_WITHOUT_DRAWS)
            replayed = self.replay(FLASHDB, name, CASE_WITHOUT_DRAWS)

            self.assertEqual(CUTS[CASE_WITHOUT_DRAWS - 1], record["cut_operation_index"], name)
            self.assertEqual([], record["choice_sequence"], name)
            self.assertEqual(0, replayed.returncode, name)
            self.assertEqual("", replayed.stderr, name)
            self.assertEqual(CASE_WITHOUT_DRAWS_LINE, replayed.stdout, name)

    def test_replay_of_a_record_without_a_violating_run_is_refused_at_its_first_draw(self):
        # Every record of single.jsonl except case 4, and the cases of changes.jsonl without a
        # violating run and with a first run that draws, hold no choice and need one.
        refused = [("single.jsonl", number) for number in (1, 2, 3, 5, 6, 7, 8)]
        refused += [("changes.jsonl", number) for number in (2, 3, 5, 6, 8)]
        for name, number in refused:
            record = read_record(self.root / name, number)
            replayed = self.replay(FLASHDB, name, number)

            self.assertEqual(0, record["violating_run_count"], (name, number))
            self.assertEqual([], record["choice_sequence"], (name, number))
            self.assertEqual(1, replayed.returncode, (name, number))
            self.assertEqual("", replayed.stdout, (name, number))
            self.assertEqual(REFUSED % number, replayed.stderr, (name, number))

    def test_record_number_zero_is_refused(self):
        replayed = self.replay(FLASHDB, "single.jsonl", 0)

        self.assertEqual(1, replayed.returncode)
        self.assertEqual("", replayed.stdout)
        self.assertEqual("Invalid record number, expected a number from 1: 0\n", replayed.stderr)

    def test_record_past_the_last_record_is_refused(self):
        replayed = self.replay(FLASHDB, "single.jsonl", 9)

        self.assertEqual(1, replayed.returncode)
        self.assertEqual("", replayed.stdout)
        self.assertEqual("The exploration output has no record 9\n", replayed.stderr)

    def test_unknown_library_is_refused(self):
        replayed = self.replay("no-such-library", "single.jsonl", 1)

        self.assertEqual(1, replayed.returncode)
        self.assertEqual("", replayed.stdout)
        self.assertEqual("Unknown library or geometry: no-such-library %s\n" % GEOMETRY,
                         replayed.stderr)

    def test_missing_exploration_output_is_refused(self):
        replayed = self.replay(FLASHDB, "missing.jsonl", 1)

        self.assertEqual(1, replayed.returncode)
        self.assertEqual("", replayed.stdout)
        self.assertEqual("Could not open exploration output: No such file or directory\n",
                         replayed.stderr)

    def test_record_of_another_library_is_refused(self):
        replayed = self.replay("littlefs", "single.jsonl", 1)

        self.assertEqual(1, replayed.returncode)
        self.assertEqual("", replayed.stdout)
        self.assertEqual("Record 1 is not an explore_result line of littlefs\n", replayed.stderr)

    def test_missing_arguments_print_the_usage(self):
        replayed = run([TOOL, FLASHDB, GEOMETRY, "single.jsonl"], self.root)

        self.assertEqual(1, replayed.returncode)
        self.assertEqual("", replayed.stdout)
        self.assertEqual(USAGE, replayed.stderr)


if __name__ == "__main__":
    unittest.main()
