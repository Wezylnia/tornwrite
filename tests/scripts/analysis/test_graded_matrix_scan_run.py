"""Tests of scripts/graded-matrix-scan-run.sh with a stub run_scan. The stub logs each call and writes two literal
records, so the test checks the words of every campaign, the files that the copies leave behind, and the grade
file. GRADED_SCAN_ROOT names the repository whose driver runs; it defaults to this repository, so a mutated copy
of the scripts can be named instead to show that the test fails on it."""

import os
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path

REPOSITORY = Path(__file__).resolve().parents[3]
ROOT = Path(os.environ.get("GRADED_SCAN_ROOT", REPOSITORY))
DRIVER = ROOT / "scripts" / "graded-matrix-scan-run.sh"

FAMILY_NAMES = [
    "base",
    "retry",
    "units",
    "retry-units",
    "preload",
    "preload-retry",
    "preload-units",
    "preload-retry-units",
    "preload-resident-keys",
    "preload-collection",
]
FAMILY_WORDS = [
    [],
    ["retry"],
    ["units"],
    ["retry", "units"],
    ["preload"],
    ["preload", "retry"],
    ["preload", "units"],
    ["preload", "retry", "units"],
    ["preload", "resident-keys"],
    ["preload", "collection"],
]

SCAN_STUB = """#!/usr/bin/env bash
echo "run_scan $*" >> "$STUB_CALLS"
printf '%s\\n' '{"schema_version":1,"record_type":"scan_uncut_result","library":"flashkv"}' > "$3"
printf '%s\\n' '{"schema_version":1,"record_type":"scan_campaign_end","record_count":0,"violation_count":0}' >> "$3"
"""

BASE_UNCUT_LINE = '{"schema_version":1,"record_type":"scan_uncut_result","library":"flashkv"}'
BASE_END_LINE = '{"schema_version":1,"record_type":"scan_campaign_end","record_count":0,"violation_count":0}'


def write_executable(path, text):
    """Writes an executable script with the given text."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    path.chmod(0o755)


class GradedScanRunTest(unittest.TestCase):
    def run_driver(self, tmp):
        """Runs the driver on the stub build for the library flashkv and returns the process result."""
        tools = tmp / "build" / "tools"
        write_executable(tools / "run_scan", SCAN_STUB)
        explore = tmp / "explore"
        explore.mkdir()
        env = dict(os.environ, STUB_CALLS=str(tmp / "calls.txt"))
        return subprocess.run(
            ["bash", str(DRIVER), str(tmp / "build"), str(tmp / "out"), str(explore), "flashkv"],
            env=env,
            capture_output=True,
            text=True,
            check=False,
        )

    def test_each_copy_runs_every_family_with_its_words_and_leaves_the_records(self):
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            result = self.run_driver(tmp)
            self.assertEqual(result.returncode, 0, result.stderr)
            calls = (tmp / "calls.txt").read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(calls), 20)
            self.assertEqual([line.split()[5:] for line in calls], FAMILY_WORDS + FAMILY_WORDS)
            for line in calls:
                self.assertEqual(line.split()[:5][:3], ["run_scan", "flashkv", "16x4096-prog1"], line)
                self.assertEqual(line.split()[4], "0x20261018", line)
            out = tmp / "out"
            self.assertFalse((out / "copy-b").exists())
            with tarfile.open(out / "copy-a.tar.gz") as archive:
                members = sorted(member.name for member in archive.getmembers() if member.isfile())
                base = archive.extractfile("copy-a/flashkv/base/campaign.jsonl").read().decode("utf-8")
            self.assertEqual(
                members,
                sorted(f"copy-a/flashkv/{name}/campaign.jsonl" for name in FAMILY_NAMES),
            )
            self.assertEqual(base.splitlines(), [BASE_UNCUT_LINE, BASE_END_LINE])
            manifest = (out / "manifest-sha256.txt").read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(manifest), 10)
            self.assertTrue((out / "verdicts.txt").is_file())
            self.assertTrue((out / "verdict-status.txt").is_file())


if __name__ == "__main__":
    unittest.main()
