"""Tests of tools/check_double_reads with analysis/call_sites.py: the tool's summary line and the call
sites of its records for the littlefs run of tests/harness/double_read_scan/test_double_read_scan.c.
The path of the tool is the first argument."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "analysis"))

import call_sites  # noqa: E402

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""
CHOICES = ",".join(["2"] + ["0"] * 22)


class CheckDoubleReadsTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.output = Path(self.directory.name) / "events.jsonl"
        command = [TOOL, "littlefs", "8x256-prog16", "539365400", "33", "1", CHOICES, str(self.output)]
        self.summary = subprocess.run(command, capture_output=True, text=True, check=True).stdout

    def tearDown(self):
        self.directory.cleanup()

    def test_the_summary_counts_the_events_by_kind(self):
        self.assertEqual(
            self.summary,
            "read_again_by_one_instance=5 read_again_by_a_later_instance=1 "
            "programmed_while_unsettled=0 programmed_without_a_read=0 "
            "violation_rule=none choices_exhausted=0\n",
        )

    def test_each_event_is_read_by_lfs_dir_fetchmatch_from_its_caller(self):
        callers = []
        for line in self.output.read_text(encoding="utf-8").splitlines():
            names = call_sites.resolve_functions(TOOL, json.loads(line)["call_stack"])
            site = names.index("lfs_bd_read") + 1
            callers.append(names[site:site + 2])
        self.assertEqual(
            callers,
            [
                ["lfs_dir_fetchmatch", "lfs_dir_find"],
                ["lfs_dir_fetchmatch", "lfs_dir_find"],
                ["lfs_dir_fetchmatch", "lfs_mount_"],
                ["lfs_dir_fetchmatch", "lfs_dir_find"],
                ["lfs_dir_fetchmatch", "lfs_dir_find"],
                ["lfs_dir_fetchmatch", "lfs_dir_find"],
            ],
        )


if __name__ == "__main__":
    unittest.main()
