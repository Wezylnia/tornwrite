"""Tests of analysis/recall_table.py on literal records: the result of each method for a defect at its cut,
the reason of a miss, the error of a failed tool or of a budget that differs, and the table of a runs file.
The per-bit row is the per-bit tear model, a model of its own; the native row counts the cases of the eager
campaign at the cut."""

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

REPOSITORY = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPOSITORY / "analysis"))

import recall_table  # noqa: E402


def explore(cut, run_count, violating_run_count=0, rule=None, complete=True):
    """Returns an exploration record of one cut."""
    return {
        "record_type": "explore_result",
        "cut_operation_index": cut,
        "run_count": run_count,
        "violating_run_count": violating_run_count,
        "violation_rule": rule,
        "complete": complete,
    }


def sample(cut, sample_count, violating_sample_count=0, rule=None):
    """Returns a sample record of one cut."""
    return {
        "record_type": "sample_result",
        "cut_operation_index": cut,
        "sample_count": sample_count,
        "violating_sample_count": violating_sample_count,
        "violation_rule": rule,
    }


def case(cut, rule=None):
    """Returns a scan case record of one cut."""
    return {"record_type": "scan_result", "cut_operation_index": cut, "violation_rule": rule}


class ExplorationTest(unittest.TestCase):
    def test_violating_run_at_the_cut_reaches_the_defect_with_its_rule(self):
        self.assertEqual(
            recall_table.classify_exploration("ok", [explore(9, 40, 2, "cut_partial_value")], 9),
            ("reached", 40, "cut_partial_value"),
        )

    def test_incomplete_cut_without_violation_misses_at_the_run_limit(self):
        self.assertEqual(
            recall_table.classify_exploration("ok", [explore(9, 4096, complete=False)], 9),
            ("missed", 4096, "incomplete at the run limit after 4096 runs"),
        )

    def test_complete_cut_without_violation_misses_with_its_run_count(self):
        self.assertEqual(
            recall_table.classify_exploration("ok", [explore(9, 17)], 9),
            ("missed", 17, "no violation in 17 runs, complete"),
        )

    def test_cut_without_record_misses_with_no_runs(self):
        self.assertEqual(
            recall_table.classify_exploration("ok", [explore(10, 3)], 9),
            ("missed", 0, "no record at the cut"),
        )

    def test_failed_exploration_is_an_error_not_a_miss(self):
        self.assertEqual(
            recall_table.classify_exploration("failed:2", [], 9),
            ("error", 0, "exploration failed:2"),
        )


class SamplingTest(unittest.TestCase):
    def test_violating_sample_reaches_when_its_count_matches_the_exploration(self):
        self.assertEqual(
            recall_table.classify_sampling(
                "ok", [sample(9, 40, 2, "lost acknowledged write")], 9, 40
            ),
            ("reached", 40, "lost acknowledged write"),
        )

    def test_sample_count_that_differs_from_the_exploration_runs_is_an_error(self):
        self.assertEqual(
            recall_table.classify_sampling("ok", [sample(9, 12)], 9, 40),
            ("error", 12, "sample count differs from the exploration runs (40)"),
        )


class NativeEagerTest(unittest.TestCase):
    def test_named_case_at_the_cut_reaches_with_its_rule(self):
        self.assertEqual(
            recall_table.classify_eager(
                "ok", [case(9), case(9, "lost acknowledged write"), case(10, "other")], 9
            ),
            ("reached", 2, "lost acknowledged write"),
        )

    def test_cut_without_cases_misses_with_no_cases(self):
        self.assertEqual(
            recall_table.classify_eager("ok", [case(10)], 9),
            ("missed", 0, "no case at the cut"),
        )


class RecallTableTest(unittest.TestCase):
    def test_table_has_one_line_per_defect_with_the_four_rows(self):
        with tempfile.TemporaryDirectory() as scratch:
            base = Path(scratch)
            (base / "explorations").mkdir()
            (base / "explorations" / "explore.jsonl").write_text(
                '{"record_type":"explore_result","cut_operation_index":9,"run_count":5,'
                '"violating_run_count":1,"violation_rule":"lost acknowledged write","complete":true}\n'
                '{"record_type":"explore_result","cut_operation_index":10,"run_count":3,'
                '"violating_run_count":0,"violation_rule":null,"complete":true}\n',
                encoding="utf-8",
            )
            (base / "explorations" / "samples.jsonl").write_text(
                '{"record_type":"sample_result","cut_operation_index":9,"sample_count":5,'
                '"violating_sample_count":0,"violation_rule":null}\n',
                encoding="utf-8",
            )
            (base / "explorations" / "bit-samples.jsonl").write_text(
                '{"record_type":"sample_result","cut_operation_index":9,"sample_count":5,'
                '"violating_sample_count":1,"violation_rule":"lost acknowledged write"}\n'
                '{"record_type":"sample_result","cut_operation_index":10,"sample_count":2,'
                '"violating_sample_count":0,"violation_rule":null}\n',
                encoding="utf-8",
            )
            (base / "native.jsonl").write_text(
                '{"record_type":"scan_result","cut_operation_index":9,'
                '"violation_rule":"lost acknowledged write"}\n',
                encoding="utf-8",
            )
            runs = base / "runs.tsv"
            runs.write_text(
                "defect\ttree\tlibrary\tfamily\tcut_kind\tcut_operation_index\tcell\texploration_file\t"
                "exploration_state\tsampling_file\tsampling_state\teager_file\teager_state\t"
                "native_file\tnative_state\n"
                "D-A\tdefault\tflashkv\tbase\tprogram\t9\ttorn-stable-vc0\texplorations/explore.jsonl\t"
                "ok\texplorations/samples.jsonl\tok\texplorations/bit-samples.jsonl\tok\tnative.jsonl\tok\n"
                "D-B\tdefault\tflashkv\tbase\tprogram\t10\ttorn-stable-vc0\texplorations/explore.jsonl\t"
                "ok\texplorations/samples.jsonl\tfailed:1\texplorations/bit-samples.jsonl\tok\tnative.jsonl\tok\n",
                encoding="utf-8",
            )
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                status = recall_table.main(["recall_table.py", str(runs)])
        self.assertEqual(status, 0)
        self.assertEqual(
            output.getvalue().splitlines(),
            [
                "defect\ttree\tlibrary\tfamily\tcut_kind\tcut_operation_index\tcell\texploration\t"
                "exploration_runs\texploration_reason\tsampling\tsampling_samples\tsampling_reason\t"
                "eager_per_bit\teager_per_bit_samples\teager_per_bit_reason\tnative_settle\tnative\t"
                "native_cases\tnative_reason",
                "D-A\tdefault\tflashkv\tbase\tprogram\t9\ttorn-stable-vc0\treached\t5\t"
                "lost acknowledged write\tmissed\t5\tno violating sample in 5 samples\treached\t5\t"
                "lost acknowledged write\tsettle off\treached\t1\tlost acknowledged write",
                "D-B\tdefault\tflashkv\tbase\tprogram\t10\ttorn-stable-vc0\tmissed\t3\t"
                "no violation in 3 runs, complete\terror\t0\tsampling failed:1\terror\t2\t"
                "sample count differs from the exploration runs (3)\tsettle off\tmissed\t0\tno case at the cut",
            ],
        )


if __name__ == "__main__":
    unittest.main()
