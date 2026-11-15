"""Tests of scripts/recall-run.sh with stub tools. Each stub writes literal records and logs its call, so the
test checks which tools run for each defect, that an exploration and its samples are shared by the defects of
one cell, the words that the native eager campaign takes for a family, and the recall table that the run writes."""

import os
import subprocess
import tempfile
import unittest
from pathlib import Path

REPOSITORY = Path(__file__).resolve().parents[3]
DRIVER = REPOSITORY / "scripts" / "recall-run.sh"

EXPLORATION_STUB = """#!/usr/bin/env bash
echo run_exploration >> "$STUB_CALLS"
for cut in 9 10; do
    printf '{"schema_version":2,"record_type":"explore_result","library":"flashkv","cut_operation_index":%s,"cut_kind":"program","run_count":1,"violating_run_count":0,"complete":true}\\n' "$cut" >> "$3"
done
echo "records=2 runs=2 pruned_runs=0 violating_runs=0"
"""

SAMPLE_STUB = """#!/usr/bin/env bash
echo "sample_cuts $4" >> "$STUB_CALLS"
for cut in 9 10; do
    printf '{"schema_version":1,"record_type":"sample_result","library":"flashkv","cut_operation_index":%s,"sample_count":1,"violating_sample_count":0}\\n' "$cut" >> "$3"
done
"""

SCAN_STUB = """#!/usr/bin/env bash
echo "run_scan $*" >> "$STUB_CALLS"
cut_word="${@: -1}"
cut="${cut_word#cuts=}"
cut="${cut%%-*}"
printf '{"schema_version":1,"record_type":"scan_result","library":"flashkv","cut_operation_index":%s,"fault_model":"clean_cut","violation_rule":null}\\n' "$cut" >> "$3"
"""

MANIFEST = (
    "defect\ttree\tlibrary\tfamily\tcut_kind\tcut_operation_index\tcell\n"
    "D-A\tdefault\tflashkv\tbase\tprogram\t9\ttorn-stable-vc0\n"
    "D-B\tdefault\tflashkv\tbase\tprogram\t10\ttorn-stable-vc0\n"
    "D-C\tdefault\tflashkv\tpreload-retry\tprogram\t9\ttorn-stable-vc0\n"
)

EXPECTED_TABLE = [
    "defect\ttree\tlibrary\tfamily\tcut_kind\tcut_operation_index\tcell\texploration\t"
    "exploration_runs\texploration_reason\tsampling\tsampling_samples\tsampling_reason\t"
    "eager_per_bit\teager_per_bit_samples\teager_per_bit_reason\tnative_settle\tnative\tnative_cases\tnative_reason",
    "D-A\tdefault\tflashkv\tbase\tprogram\t9\ttorn-stable-vc0\tmissed\t1\t"
    "no violation in 1 runs, complete\tmissed\t1\tno violating sample in 1 samples\tmissed\t1\t"
    "no violating sample in 1 samples\tsettle off\tmissed\t1\tno violation in 1 cases",
    "D-B\tdefault\tflashkv\tbase\tprogram\t10\ttorn-stable-vc0\tmissed\t1\t"
    "no violation in 1 runs, complete\tmissed\t1\tno violating sample in 1 samples\tmissed\t1\t"
    "no violating sample in 1 samples\tsettle off\tmissed\t1\tno violation in 1 cases",
    "D-C\tdefault\tflashkv\tpreload-retry\tprogram\t9\ttorn-stable-vc0\tmissed\t1\t"
    "no violation in 1 runs, complete\tmissed\t1\tno violating sample in 1 samples\tmissed\t1\t"
    "no violating sample in 1 samples\tsettle off\tmissed\t1\tno violation in 1 cases",
]


def write_executable(path, text):
    """Writes a stub tool and makes it executable."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    path.chmod(0o755)


class RecallRunTest(unittest.TestCase):
    def test_each_defect_runs_three_rows_and_shares_its_cell_outputs(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            tools = root / "build" / "default" / "tools"
            write_executable(tools / "run_exploration", EXPLORATION_STUB)
            write_executable(tools / "sample_cuts", SAMPLE_STUB)
            write_executable(tools / "run_scan", SCAN_STUB)
            manifest = root / "manifest.tsv"
            manifest.write_text(MANIFEST, encoding="utf-8", newline="\n")
            calls = root / "calls.log"
            output = root / "out"
            result = subprocess.run(
                ["bash", str(DRIVER), str(manifest), str(root / "build"), str(output), "16"],
                env={**os.environ, "STUB_CALLS": str(calls)},
                capture_output=True,
                text=True,
                check=False,
            )
            call_lines = calls.read_text(encoding="utf-8").splitlines()
            table = (output / "recall-table.tsv").read_text(encoding="utf-8").splitlines()

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("RECALL_RUN_DONE table_status=0", result.stdout)
        self.assertEqual(
            sorted(line.split()[0] for line in call_lines),
            ["run_exploration", "run_exploration", "run_scan", "run_scan", "run_scan",
             "sample_cuts", "sample_cuts", "sample_cuts", "sample_cuts"],
        )
        self.assertEqual(call_lines.count("sample_cuts per-byte"), 2)
        self.assertEqual(call_lines.count("sample_cuts per-bit"), 2)
        self.assertIn("run_scan flashkv 16x4096-prog1", " ".join(call_lines))
        self.assertTrue(any(line.endswith(" retry preload cuts=9-9") for line in call_lines))
        self.assertEqual(table, EXPECTED_TABLE)


if __name__ == "__main__":
    unittest.main()
