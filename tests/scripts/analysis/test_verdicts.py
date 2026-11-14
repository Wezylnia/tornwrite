"""Tests of analysis/verdicts.py on small literal records: the model of each record, the verdict of each
group, the workload family that keeps groups apart, and the monotonicity check."""

import sys
import unittest
from pathlib import Path

REPOSITORY = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPOSITORY / "analysis"))

import verdicts  # noqa: E402


def explore_record(
    changes,
    settles,
    library="zephyr_nvs",
    violation_rule=None,
    complete=True,
    mixed_bytes=0,
    erase_deviations=0,
    preload=False,
):
    """Returns an explore record of the given switches, bounds and outcome."""
    return {
        "record_type": "explore_preload_result" if preload else "explore_result",
        "library": library,
        "max_value_changes": changes,
        "program_settles_unstable_bits": settles,
        "max_mixed_bytes": mixed_bytes,
        "max_erase_deviations": erase_deviations,
        "violation_rule": violation_rule,
        "complete": complete,
        "preload_before_update": preload,
    }


class ExploreModelTest(unittest.TestCase):
    def test_explore_model_is_torn_stable_for_no_value_change_and_settling_program(self):
        self.assertEqual("torn-stable", verdicts.explore_model(explore_record(0, True)))

    def test_explore_model_is_unstable_read_for_one_value_change_and_settling_program(self):
        self.assertEqual("unstable-read", verdicts.explore_model(explore_record(1, True)))

    def test_explore_model_is_unstable_read_for_two_value_changes_and_settling_program(self):
        self.assertEqual("unstable-read", verdicts.explore_model(explore_record(2, True)))

    def test_explore_model_is_unsettled_program_for_two_value_changes_without_settling(self):
        self.assertEqual("unsettled-program", verdicts.explore_model(explore_record(2, False)))

    def test_explore_model_is_none_for_no_value_change_without_settling(self):
        self.assertIsNone(verdicts.explore_model(explore_record(0, False)))

    def test_explore_model_is_none_for_a_mixed_byte_bound_above_zero(self):
        self.assertIsNone(verdicts.explore_model(explore_record(1, True, mixed_bytes=1)))

    def test_explore_model_is_none_for_an_erase_deviation_bound_above_zero(self):
        self.assertIsNone(verdicts.explore_model(explore_record(1, False, erase_deviations=2)))


class CaseVerdictTest(unittest.TestCase):
    def test_case_verdict_is_violation_when_a_record_names_a_rule(self):
        group = [explore_record(0, True), explore_record(0, True, violation_rule="cut_partial_value")]
        self.assertEqual("violation", verdicts.case_verdict(group))

    def test_case_verdict_is_no_violation_when_every_record_is_complete(self):
        group = [explore_record(0, True), explore_record(0, True)]
        self.assertEqual("no_violation", verdicts.case_verdict(group))

    def test_case_verdict_is_incomplete_when_a_record_reached_its_run_limit(self):
        group = [explore_record(0, True), explore_record(0, True, complete=False)]
        self.assertEqual("incomplete", verdicts.case_verdict(group))


class VerdictMatrixTest(unittest.TestCase):
    def test_verdict_matrix_keys_groups_by_store_family_and_model(self):
        records = [
            explore_record(0, True, library="zephyr_nvs"),
            explore_record(0, True, library="flashkv"),
        ]
        matrix, unclassified = verdicts.verdict_matrix(records)
        family = verdicts.workload_family(records[0])
        self.assertEqual("no_violation", matrix[("zephyr_nvs", family, "torn-stable")])
        self.assertEqual("no_violation", matrix[("flashkv", family, "torn-stable")])
        self.assertEqual(0, unclassified)

    def test_verdict_matrix_keeps_a_preloaded_family_apart_from_a_plain_one(self):
        records = [
            explore_record(0, True, violation_rule="cut_partial_value"),
            explore_record(0, True, preload=True),
        ]
        matrix, _ = verdicts.verdict_matrix(records)
        plain = verdicts.workload_family(explore_record(0, True))
        preloaded = verdicts.workload_family(explore_record(0, True, preload=True))
        self.assertEqual("violation", matrix[("zephyr_nvs", plain, "torn-stable")])
        self.assertEqual("no_violation", matrix[("zephyr_nvs", preloaded, "torn-stable")])

    def test_verdict_matrix_counts_records_that_belong_to_no_model(self):
        records = [explore_record(0, False), explore_record(1, True, mixed_bytes=1)]
        matrix, unclassified = verdicts.verdict_matrix(records)
        self.assertEqual({}, matrix)
        self.assertEqual(2, unclassified)

    def test_verdict_matrix_skips_records_that_are_not_explorations(self):
        records = [{"record_type": "scan_result", "library": "zephyr_nvs"}]
        matrix, unclassified = verdicts.verdict_matrix(records)
        self.assertEqual({}, matrix)
        self.assertEqual(0, unclassified)


class MonotonicityTest(unittest.TestCase):
    def test_monotonicity_error_lists_a_violation_under_a_less_hostile_model_with_none_above(self):
        family = verdicts.workload_family(explore_record(0, True))
        matrix = {
            ("zephyr_nvs", family, "torn-stable"): "violation",
            ("zephyr_nvs", family, "unstable-read"): "no_violation",
        }
        self.assertEqual(
            [("zephyr_nvs", family, "torn-stable", "unstable-read")],
            verdicts.monotonicity_errors(matrix),
        )

    def test_monotonicity_holds_when_a_more_hostile_model_adds_a_violation(self):
        family = verdicts.workload_family(explore_record(0, True))
        matrix = {
            ("zephyr_nvs", family, "torn-stable"): "no_violation",
            ("zephyr_nvs", family, "unstable-read"): "violation",
            ("zephyr_nvs", family, "unsettled-program"): "violation",
        }
        self.assertEqual([], verdicts.monotonicity_errors(matrix))

    def test_monotonicity_does_not_pair_verdicts_of_different_stores(self):
        family = verdicts.workload_family(explore_record(0, True))
        matrix = {
            ("zephyr_nvs", family, "torn-stable"): "violation",
            ("flashkv", family, "unstable-read"): "no_violation",
        }
        self.assertEqual([], verdicts.monotonicity_errors(matrix))


if __name__ == "__main__":
    unittest.main()
