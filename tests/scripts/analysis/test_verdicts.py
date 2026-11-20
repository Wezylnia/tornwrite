"""Tests of analysis/verdicts.py on small literal records: the model of each record, the verdict of each
group under the study's bounds, the workload family that keeps groups apart, the monotonicity check and
the rungs and the grade of a store."""

import contextlib
import io
import json
import re
import sys
import tempfile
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
    mixed_bytes=1,
    erase_deviations=0,
    cut_kind="program",
    preload=False,
):
    """Returns an explore record of the given switches, bounds and outcome. The study's mixed-byte bound
    is the default."""
    return {
        "record_type": "explore_preload_result" if preload else "explore_result",
        "library": library,
        "cut_kind": cut_kind,
        "max_value_changes": changes,
        "program_settles_unstable_bits": settles,
        "max_mixed_bytes": mixed_bytes,
        "max_erase_deviations": erase_deviations,
        "violation_rule": violation_rule,
        "violating_run_count": 0 if violation_rule is None else 1,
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

    def test_explore_model_ignores_a_mixed_byte_bound(self):
        self.assertEqual(
            "unstable-read", verdicts.explore_model(explore_record(1, True, mixed_bytes=0))
        )

    def test_explore_model_ignores_an_erase_deviation_bound(self):
        self.assertEqual(
            "unsettled-program",
            verdicts.explore_model(explore_record(1, False, erase_deviations=2)),
        )


class CaseVerdictTest(unittest.TestCase):
    def test_case_verdict_is_violation_when_a_record_names_a_rule_under_any_bounds(self):
        group = [explore_record(0, True, violation_rule="cut_partial_value", mixed_bytes=0)]
        self.assertEqual("violation", verdicts.case_verdict(group, "torn-stable"))

    def test_case_verdict_is_violation_when_one_record_of_a_mixed_group_violates(self):
        group = [
            explore_record(0, True),
            explore_record(0, True, violation_rule="cut_partial_value"),
        ]
        self.assertEqual("violation", verdicts.case_verdict(group, "torn-stable"))

    def test_case_verdict_is_no_violation_when_the_records_reach_the_study_bounds(self):
        group = [explore_record(0, True)]
        self.assertEqual("no_violation", verdicts.case_verdict(group, "torn-stable"))

    def test_case_verdict_is_incomplete_when_no_record_reaches_the_study_bounds(self):
        group = [explore_record(0, True, mixed_bytes=0)]
        self.assertEqual("incomplete", verdicts.case_verdict(group, "torn-stable"))

    def test_case_verdict_is_incomplete_when_a_record_reached_its_run_limit(self):
        group = [explore_record(0, True, complete=False)]
        self.assertEqual("incomplete", verdicts.case_verdict(group, "torn-stable"))

    def test_case_verdict_needs_an_erase_deviation_bound_for_an_erase_case(self):
        group = [explore_record(0, True, cut_kind="erase", erase_deviations=0)]
        self.assertEqual("incomplete", verdicts.case_verdict(group, "torn-stable"))

    def test_case_verdict_accepts_an_erase_case_with_an_erase_deviation_bound(self):
        group = [explore_record(0, True, cut_kind="erase", erase_deviations=1)]
        self.assertEqual("no_violation", verdicts.case_verdict(group, "torn-stable"))

    def test_case_verdict_of_an_unstable_model_needs_one_and_two_value_changes(self):
        only_one = [explore_record(1, True)]
        self.assertEqual("incomplete", verdicts.case_verdict(only_one, "unstable-read"))
        both = [explore_record(1, True), explore_record(2, True)]
        self.assertEqual("no_violation", verdicts.case_verdict(both, "unstable-read"))


class VerdictMatrixTest(unittest.TestCase):
    def test_verdict_matrix_keys_groups_by_store_family_and_model(self):
        records = [
            explore_record(0, True, library="zephyr_nvs"),
            explore_record(0, True, library="flashkv"),
        ]
        matrix, _, unclassified = verdicts.verdict_matrix([records])
        family = verdicts.workload_family(records[0])
        self.assertEqual("no_violation", matrix[("zephyr_nvs", family, "torn-stable")])
        self.assertEqual("no_violation", matrix[("flashkv", family, "torn-stable")])
        self.assertEqual(0, unclassified)

    def test_verdict_matrix_keeps_a_preloaded_family_apart_from_a_plain_one(self):
        records = [
            explore_record(0, True, violation_rule="cut_partial_value"),
            explore_record(0, True, preload=True),
        ]
        matrix, _, _ = verdicts.verdict_matrix([records])
        plain = verdicts.workload_family(explore_record(0, True))
        preloaded = verdicts.workload_family(explore_record(0, True, preload=True))
        self.assertEqual("violation", matrix[("zephyr_nvs", plain, "torn-stable")])
        self.assertEqual("no_violation", matrix[("zephyr_nvs", preloaded, "torn-stable")])

    def test_verdict_matrix_counts_records_below_the_study_bounds_outside_them(self):
        records = [explore_record(0, True), explore_record(0, True, mixed_bytes=0)]
        matrix, outside, _ = verdicts.verdict_matrix([records])
        family = verdicts.workload_family(records[0])
        self.assertEqual("no_violation", matrix[("zephyr_nvs", family, "torn-stable")])
        self.assertEqual(1, outside[("zephyr_nvs", family, "torn-stable")])

    def test_verdict_matrix_counts_records_that_belong_to_no_model(self):
        records = [explore_record(0, False), explore_record(1, True)]
        matrix, _, unclassified = verdicts.verdict_matrix([records])
        self.assertEqual(1, unclassified)
        self.assertEqual(1, len(matrix))

    def test_verdict_matrix_skips_records_that_are_not_explorations(self):
        records = [{"record_type": "scan_result", "library": "zephyr_nvs"}]
        matrix, _, unclassified = verdicts.verdict_matrix([records])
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

    def test_monotonicity_error_lists_clean_cut_violation_with_torn_stable_pass_for_completed_units(self):
        family = (False, False, True, False, False)
        matrix = {
            ("zephyr_nvs", family, "clean-cut"): "violation",
            ("zephyr_nvs", family, "torn-stable"): "no_violation",
        }
        self.assertEqual(
            [("zephyr_nvs", family, "clean-cut", "torn-stable")],
            verdicts.monotonicity_errors(matrix),
        )

    def test_monotonicity_does_not_pair_clean_cut_with_torn_stable_without_completed_units(self):
        family = (False, False, False, False, False)
        matrix = {
            ("zephyr_nvs", family, "clean-cut"): "violation",
            ("zephyr_nvs", family, "torn-stable"): "no_violation",
        }
        self.assertEqual([], verdicts.monotonicity_errors(matrix))


class GradeTest(unittest.TestCase):
    FAMILY_A = (False, False, False, False, False)
    FAMILY_B = (False, True, False, False, False)

    def matrix(self, verdicts_by_model, families=verdicts.STUDY_FAMILIES, store="zephyr_nvs"):
        """Returns a matrix in which every family has the given verdict for each listed model."""
        result = {}
        for family in families:
            for model, verdict in verdicts_by_model.items():
                result[(store, family, model)] = verdict
        return result

    def test_grade_is_the_most_hostile_model_with_no_violation_up_to_it(self):
        matrix = self.matrix(
            {
                "fault-free": "no_violation",
                "clean-cut": "no_violation",
                "torn-stable": "no_violation",
                "unstable-read": "violation",
            }
        )
        self.assertEqual("torn-stable", verdicts.grade_of_store(matrix, "zephyr_nvs"))

    def test_grade_is_none_for_a_violation_in_an_uncut_run(self):
        matrix = self.matrix({"fault-free": "violation", "clean-cut": "no_violation"})
        self.assertIsNone(verdicts.grade_of_store(matrix, "zephyr_nvs"))

    def test_grade_stops_at_a_family_that_has_a_violation(self):
        matrix = self.matrix({"fault-free": "no_violation", "clean-cut": "no_violation"})
        matrix[("zephyr_nvs", self.FAMILY_B, "clean-cut")] = "violation"
        self.assertEqual("fault-free", verdicts.grade_of_store(matrix, "zephyr_nvs"))

    def test_grade_stops_at_a_missing_verdict(self):
        matrix = self.matrix({"fault-free": "no_violation"})
        self.assertEqual("fault-free", verdicts.grade_of_store(matrix, "zephyr_nvs"))

    def test_grade_is_none_for_a_store_without_verdicts(self):
        self.assertIsNone(verdicts.grade_of_store({}, "zephyr_nvs"))

    def test_grade_is_taken_per_store(self):
        matrix = self.matrix({"fault-free": "no_violation"}, store="zephyr_nvs")
        matrix.update(self.matrix({"fault-free": "violation"}, store="flashkv"))
        self.assertEqual("fault-free", verdicts.grade_of_store(matrix, "zephyr_nvs"))
        self.assertIsNone(verdicts.grade_of_store(matrix, "flashkv"))

    def test_grade_lines_give_the_grade_of_each_store_in_name_order_or_none(self):
        matrix = self.matrix({"fault-free": "no_violation"}, store="zephyr_nvs")
        matrix.update(self.matrix({"fault-free": "violation"}, store="flashkv"))
        self.assertEqual(
            ["grade\tflashkv\tnone", "grade\tzephyr_nvs\tfault-free"],
            verdicts.grade_lines(matrix),
        )


class StudyFamiliesTest(unittest.TestCase):
    FAMILY_WORD_FIELDS = {"retry": 0, "preload": 1, "units": 2, "resident-keys": 3, "collection": 4}

    def test_study_families_are_the_ten_families_of_the_graded_study(self):
        self.assertEqual(
            [
                "plain",
                "retry_interrupted_update",
                "choose_completed_units",
                "retry_interrupted_update+choose_completed_units",
                "preload_before_update",
                "retry_interrupted_update+preload_before_update",
                "preload_before_update+choose_completed_units",
                "retry_interrupted_update+preload_before_update+choose_completed_units",
                "preload_before_update+resident_keys",
                "preload_before_update+preload_collection",
            ],
            [verdicts.format_family(family) for family in verdicts.STUDY_FAMILIES],
        )

    def test_study_families_match_the_family_words_of_the_study_cells(self):
        text = (REPOSITORY / "scripts" / "study-cells.sh").read_text(encoding="utf-8")
        block = re.search(r"STUDY_FAMILY_WORDS=\((.*?)\n\)", text, re.DOTALL).group(1)
        families = []
        for words in re.findall(r'"([^"]*)"', block):
            flags = [False] * len(verdicts.FAMILY_FIELDS)
            for word in words.split():
                flags[self.FAMILY_WORD_FIELDS[word]] = True
            families.append(tuple(flags))
        self.assertEqual(list(verdicts.STUDY_FAMILIES), families)


class RungVerdictTest(unittest.TestCase):
    STORE = "zephyr_nvs"

    def rung(self, model, families, verdict="no_violation"):
        """Returns a matrix in which each of the families has the verdict for the model."""
        return {(self.STORE, family, model): verdict for family in families}

    def full_ladder(self):
        """Returns a matrix in which each of the ten study families has no_violation on every rung."""
        matrix = {}
        for model in verdicts.LADDER:
            matrix.update(self.rung(model, verdicts.STUDY_FAMILIES))
        return matrix

    def test_rung_is_not_measured_while_one_study_family_has_no_verdict(self):
        matrix = self.rung("clean-cut", verdicts.STUDY_FAMILIES[:9])
        self.assertEqual("not_measured", verdicts.rung_verdict(matrix, self.STORE, "clean-cut"))

    def test_rung_is_not_measured_for_a_store_without_verdicts(self):
        self.assertEqual("not_measured", verdicts.rung_verdict({}, self.STORE, "fault-free"))

    def test_rung_is_no_violation_when_every_study_family_has_no_violation(self):
        matrix = self.rung("fault-free", verdicts.STUDY_FAMILIES)
        self.assertEqual("no_violation", verdicts.rung_verdict(matrix, self.STORE, "fault-free"))

    def test_rung_is_violation_when_one_study_family_violates(self):
        matrix = self.rung("fault-free", verdicts.STUDY_FAMILIES)
        matrix[(self.STORE, verdicts.STUDY_FAMILIES[7], "fault-free")] = "violation"
        self.assertEqual("violation", verdicts.rung_verdict(matrix, self.STORE, "fault-free"))

    def test_rung_is_incomplete_when_one_study_family_is_incomplete_and_none_violates(self):
        matrix = self.rung("fault-free", verdicts.STUDY_FAMILIES)
        matrix[(self.STORE, verdicts.STUDY_FAMILIES[7], "fault-free")] = "incomplete"
        self.assertEqual("incomplete", verdicts.rung_verdict(matrix, self.STORE, "fault-free"))

    def test_grade_is_the_last_rung_when_every_study_family_has_no_violation(self):
        self.assertEqual("unsettled-program", verdicts.grade_of_store(self.full_ladder(), self.STORE))

    def test_grade_is_none_for_a_store_whose_study_family_is_absent_from_every_rung(self):
        matrix = {}
        for model in verdicts.LADDER:
            matrix.update(self.rung(model, verdicts.STUDY_FAMILIES[:9]))
        self.assertIsNone(verdicts.grade_of_store(matrix, self.STORE))

    def test_grade_is_none_while_fault_free_and_clean_cut_cover_five_of_ten_families(self):
        matrix = self.full_ladder()
        for family in verdicts.STUDY_FAMILIES[5:]:
            del matrix[(self.STORE, family, "fault-free")]
            del matrix[(self.STORE, family, "clean-cut")]
        self.assertIsNone(verdicts.grade_of_store(matrix, self.STORE))

    def test_grade_stops_at_the_rung_before_one_that_is_not_measured(self):
        matrix = self.full_ladder()
        del matrix[(self.STORE, verdicts.STUDY_FAMILIES[9], "clean-cut")]
        self.assertEqual("fault-free", verdicts.grade_of_store(matrix, self.STORE))

    def test_rung_lines_print_not_measured_for_a_rung_with_a_missing_study_family(self):
        matrix = self.full_ladder()
        for family in verdicts.STUDY_FAMILIES[5:]:
            del matrix[(self.STORE, family, "fault-free")]
        self.assertEqual(
            [
                "rung\tzephyr_nvs\tfault-free\tnot_measured",
                "rung\tzephyr_nvs\tclean-cut\tno_violation",
                "rung\tzephyr_nvs\ttorn-stable\tno_violation",
                "rung\tzephyr_nvs\tunstable-read\tno_violation",
                "rung\tzephyr_nvs\tunsettled-program\tno_violation",
            ],
            verdicts.rung_lines(matrix),
        )


class CaseRecordFamilyTest(unittest.TestCase):
    NEW_TYPES = {
        "scan_units_result": (False, False, True, False, False),
        "scan_units_retry_result": (True, False, True, False, False),
        "scan_units_preload_result": (False, True, True, False, False),
        "scan_units_preload_retry_result": (True, True, True, False, False),
        "scan_collection_preload_result": (False, True, False, False, True),
        "scan_collection_preload_retry_result": (True, True, False, False, True),
    }
    EXISTING_TYPES = {
        "scan_result": (False, False, False, False, False),
        "scan_retry_result": (True, False, False, False, False),
        "scan_preload_result": (False, True, False, False, False),
        "scan_preload_retry_result": (True, True, False, False, False),
        "scan_resident_preload_result": (False, True, False, True, False),
        "scan_resident_preload_retry_result": (True, True, False, True, False),
    }

    def test_each_units_and_collection_type_names_its_family(self):
        for record_type, family in self.NEW_TYPES.items():
            with self.subTest(record_type=record_type):
                self.assertEqual(family, verdicts.case_record_family({"record_type": record_type}))

    def test_each_existing_scan_type_keeps_its_family(self):
        for record_type, family in self.EXISTING_TYPES.items():
            with self.subTest(record_type=record_type):
                self.assertEqual(family, verdicts.case_record_family({"record_type": record_type}))

    def test_each_units_and_collection_type_is_a_case_record(self):
        for record_type in self.NEW_TYPES:
            with self.subTest(record_type=record_type):
                self.assertTrue(verdicts.is_case_record({"record_type": record_type}))


def uncut_record(library="zephyr_nvs", violation_rule=None, preload=False, resident_keys=False, retry=False):
    """Returns an uncut run record of the given family flags and outcome."""
    return {
        "record_type": "scan_uncut_result",
        "schema_version": 2,
        "library": library,
        "cut_operation_index": None,
        "fault_model": "none",
        "violation_rule": violation_rule,
        "retry_interrupted_update": retry,
        "preload_before_update": preload,
        "choose_completed_units": False,
        "resident_keys": resident_keys,
        "preload_collection": False,
    }


def case_record(
    record_type="scan_result",
    fault_model="clean_cut",
    violation_rule=None,
    library="zephyr_nvs",
):
    """Returns a case record of the given type, fault model and outcome."""
    return {
        "record_type": record_type,
        "schema_version": 1,
        "library": library,
        "fault_model": fault_model,
        "violation_rule": violation_rule,
    }


def campaign_end_record(record_count, violation_count, library="zephyr_nvs"):
    """Returns a campaign closing record with the given counts."""
    return {
        "record_type": "scan_campaign_end",
        "schema_version": 2,
        "library": library,
        "workload_seed": 539365400,
        "record_count": record_count,
        "violation_count": violation_count,
    }


class UncutAndCleanCutVerdictTest(unittest.TestCase):
    PLAIN = (False, False, False, False, False)
    PRELOAD_RESIDENT = (False, True, False, True, False)

    def test_fault_free_verdict_is_no_violation_for_an_uncut_record_without_a_violation(self):
        matrix, _, _ = verdicts.verdict_matrix([[uncut_record()]])
        self.assertEqual("no_violation", matrix[("zephyr_nvs", self.PLAIN, "fault-free")])

    def test_fault_free_verdict_is_violation_when_an_uncut_record_names_a_rule(self):
        campaigns = [[uncut_record(violation_rule="recovery_not_writable")]]
        matrix, _, _ = verdicts.verdict_matrix(campaigns)
        self.assertEqual("violation", matrix[("zephyr_nvs", self.PLAIN, "fault-free")])

    def test_fault_free_verdict_keeps_a_preloaded_family_apart_from_a_plain_one(self):
        campaigns = [
            [uncut_record(violation_rule="recovery_not_writable")],
            [uncut_record(preload=True)],
        ]
        matrix, _, _ = verdicts.verdict_matrix(campaigns)
        preloaded = (False, True, False, False, False)
        self.assertEqual("violation", matrix[("zephyr_nvs", self.PLAIN, "fault-free")])
        self.assertEqual("no_violation", matrix[("zephyr_nvs", preloaded, "fault-free")])

    def test_clean_cut_verdict_is_no_violation_for_a_closed_campaign_without_a_violation(self):
        campaign = [uncut_record(), case_record(), case_record(), campaign_end_record(2, 0)]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        self.assertEqual("no_violation", matrix[("zephyr_nvs", self.PLAIN, "clean-cut")])

    def test_clean_cut_verdict_is_violation_when_a_clean_cut_case_record_names_a_rule(self):
        campaign = [
            uncut_record(),
            case_record(),
            case_record(violation_rule="cut_partial_value"),
            campaign_end_record(2, 1),
        ]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        self.assertEqual("violation", matrix[("zephyr_nvs", self.PLAIN, "clean-cut")])

    def test_clean_cut_verdict_is_violation_without_a_closing_record(self):
        campaign = [uncut_record(), case_record(violation_rule="cut_partial_value")]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        self.assertEqual("violation", matrix[("zephyr_nvs", self.PLAIN, "clean-cut")])

    def test_clean_cut_verdict_is_incomplete_without_a_closing_record(self):
        matrix, _, _ = verdicts.verdict_matrix([[uncut_record(), case_record()]])
        self.assertEqual("incomplete", matrix[("zephyr_nvs", self.PLAIN, "clean-cut")])

    def test_clean_cut_verdict_is_incomplete_when_the_closing_counts_differ_from_the_lines(self):
        campaign = [uncut_record(), case_record(), campaign_end_record(2, 0)]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        self.assertEqual("incomplete", matrix[("zephyr_nvs", self.PLAIN, "clean-cut")])

    def test_clean_cut_verdict_is_incomplete_when_one_of_its_files_has_no_closing_record(self):
        closed = [uncut_record(), case_record(), campaign_end_record(1, 0)]
        open_file = [uncut_record(), case_record()]
        matrix, _, _ = verdicts.verdict_matrix([closed, open_file])
        self.assertEqual("incomplete", matrix[("zephyr_nvs", self.PLAIN, "clean-cut")])

    def test_clean_cut_family_comes_from_the_uncut_record_of_its_file(self):
        campaign = [
            uncut_record(preload=True, resident_keys=True),
            case_record(record_type="scan_result"),
            campaign_end_record(1, 0),
        ]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        self.assertEqual("no_violation", matrix[("zephyr_nvs", self.PRELOAD_RESIDENT, "clean-cut")])

    def test_clean_cut_verdict_ignores_case_records_of_other_fault_models(self):
        campaign = [
            uncut_record(),
            case_record(fault_model="torn_program", violation_rule="cut_partial_value"),
            campaign_end_record(1, 1),
        ]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        self.assertNotIn(("zephyr_nvs", self.PLAIN, "clean-cut"), matrix)

    def test_clean_cut_case_records_of_a_file_without_an_uncut_record_are_not_attributed(self):
        matrix, _, unclassified = verdicts.verdict_matrix([[case_record(), campaign_end_record(1, 0)]])
        self.assertEqual({}, matrix)
        self.assertEqual(1, unclassified)

    def test_uncut_and_clean_cut_verdicts_count_no_record_outside_bounds(self):
        campaign = [uncut_record(), case_record(), campaign_end_record(1, 0)]
        _, outside, _ = verdicts.verdict_matrix([campaign])
        self.assertEqual(0, outside[("zephyr_nvs", self.PLAIN, "fault-free")])
        self.assertEqual(0, outside[("zephyr_nvs", self.PLAIN, "clean-cut")])

    def test_grade_reaches_clean_cut_from_an_uncut_record_and_a_closed_campaign(self):
        matrix = {}
        for family in verdicts.STUDY_FAMILIES:
            flags = dict(zip(verdicts.FAMILY_FIELDS, family))
            campaign = [{**uncut_record(), **flags}, case_record(), campaign_end_record(1, 0)]
            matrix.update(verdicts.verdict_matrix([campaign])[0])
        self.assertEqual("clean-cut", verdicts.grade_of_store(matrix, "zephyr_nvs"))


class NestedRecoveryCaseTest(unittest.TestCase):
    PLAIN = (False, False, False, False, False)

    def test_clean_cut_verdict_leaves_out_the_nested_case_after_the_weak_sector_record(self):
        campaign = [
            uncut_record(),
            case_record(),
            case_record(fault_model="weak_sector"),
            case_record(violation_rule="cut_partial_value"),
            campaign_end_record(3, 1),
        ]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        self.assertEqual("no_violation", matrix[("zephyr_nvs", self.PLAIN, "clean-cut")])

    def test_nested_verdict_is_violation_when_the_nested_case_names_a_rule(self):
        campaign = [
            uncut_record(),
            case_record(),
            case_record(fault_model="weak_sector"),
            case_record(violation_rule="cut_partial_value"),
            campaign_end_record(3, 1),
        ]
        nested = verdicts.nested_verdicts([campaign])
        self.assertEqual(("violation", 1), nested[("zephyr_nvs", self.PLAIN)])

    def test_nested_verdict_is_no_violation_for_a_closed_campaign_without_a_violation(self):
        campaign = [
            uncut_record(),
            case_record(),
            case_record(fault_model="weak_sector"),
            case_record(),
            campaign_end_record(3, 0),
        ]
        nested = verdicts.nested_verdicts([campaign])
        self.assertEqual(("no_violation", 1), nested[("zephyr_nvs", self.PLAIN)])

    def test_nested_verdict_is_incomplete_without_a_closing_record(self):
        campaign = [
            uncut_record(),
            case_record(),
            case_record(fault_model="weak_sector"),
            case_record(),
        ]
        nested = verdicts.nested_verdicts([campaign])
        self.assertEqual(("incomplete", 1), nested[("zephyr_nvs", self.PLAIN)])

    def test_campaign_without_a_weak_sector_record_keeps_its_last_clean_cut_as_a_single_cut(self):
        campaign = [
            uncut_record(),
            case_record(),
            case_record(violation_rule="cut_partial_value"),
            campaign_end_record(2, 1),
        ]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        self.assertEqual("violation", matrix[("zephyr_nvs", self.PLAIN, "clean-cut")])
        self.assertEqual({}, verdicts.nested_verdicts([campaign]))

    def test_retry_campaign_without_a_weak_sector_record_keeps_its_last_clean_cut_as_a_single_cut(self):
        campaign = [
            uncut_record(retry=True),
            case_record(record_type="scan_retry_result"),
            case_record(record_type="scan_retry_result", violation_rule="cut_partial_value"),
            campaign_end_record(2, 1),
        ]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        retry = (True, False, False, False, False)
        self.assertEqual("violation", matrix[("zephyr_nvs", retry, "clean-cut")])
        self.assertEqual({}, verdicts.nested_verdicts([campaign]))

    def test_nested_lines_give_the_verdict_and_the_count_per_store_and_family(self):
        nested = {("zephyr_nvs", self.PLAIN): ("violation", 1)}
        self.assertEqual(
            ["nested\tzephyr_nvs\tplain\tviolation\tcases=1"], verdicts.nested_lines(nested)
        )

    def test_nested_verdicts_leave_out_a_campaign_without_an_uncut_record(self):
        campaign = [
            case_record(fault_model="weak_sector"),
            case_record(),
            campaign_end_record(2, 0),
        ]
        _, _, unclassified = verdicts.verdict_matrix([campaign])
        self.assertEqual({}, verdicts.nested_verdicts([campaign]))
        self.assertEqual(1, unclassified)

    def test_nested_record_needs_a_clean_cut_record_after_the_weak_sector_record(self):
        campaign = [
            uncut_record(),
            case_record(),
            case_record(fault_model="weak_sector"),
            campaign_end_record(2, 0),
        ]
        self.assertEqual(set(), verdicts.nested_record_indices(campaign))
        self.assertEqual({}, verdicts.nested_verdicts([campaign]))

    def test_nested_record_needs_a_clean_cut_record_not_another_weak_sector_record(self):
        campaign = [
            uncut_record(),
            case_record(),
            case_record(fault_model="weak_sector"),
            case_record(fault_model="weak_sector"),
            campaign_end_record(3, 0),
        ]
        self.assertEqual(set(), verdicts.nested_record_indices(campaign))
        self.assertEqual({}, verdicts.nested_verdicts([campaign]))


class OracleFailureTest(unittest.TestCase):
    """A record that names oracle_check_not_run has no verdict on its cell: the oracle did not run,
    so the cell is not measured. A record that names store_error_during_check is a rule of the library and
    a violation, and so is a record that names oracle_execution_failed, which covers a store error and a
    failure of the oracle alike."""

    PLAIN = (False, False, False, False, False)
    STORE = "zephyr_nvs"
    FAILURE = "oracle_check_not_run"
    UNDIVIDED = "oracle_execution_failed"

    def test_a_record_that_names_the_failure_of_the_oracle_is_not_a_violation(self):
        self.assertFalse(verdicts.violates(explore_record(0, True, violation_rule=self.FAILURE)))
        self.assertFalse(verdicts.violates(uncut_record(violation_rule=self.FAILURE)))
        self.assertFalse(verdicts.violates(case_record(violation_rule=self.FAILURE)))

    def test_a_record_that_names_store_error_during_check_is_a_violation(self):
        self.assertTrue(verdicts.violates(explore_record(0, True, violation_rule="store_error_during_check")))
        self.assertTrue(verdicts.violates(uncut_record(violation_rule="store_error_during_check")))
        self.assertTrue(verdicts.violates(case_record(violation_rule="store_error_during_check")))

    def test_a_record_that_names_recovery_did_not_end_is_a_violation(self):
        self.assertTrue(verdicts.violates(explore_record(0, True, violation_rule="recovery_did_not_end")))
        self.assertTrue(verdicts.violates(uncut_record(violation_rule="recovery_did_not_end")))
        self.assertTrue(verdicts.violates(case_record(violation_rule="recovery_did_not_end")))

    def test_a_record_of_the_undivided_name_oracle_execution_failed_is_a_violation(self):
        self.assertTrue(verdicts.violates(explore_record(0, True, violation_rule=self.UNDIVIDED)))
        self.assertTrue(verdicts.violates(uncut_record(violation_rule=self.UNDIVIDED)))
        self.assertTrue(verdicts.violates(case_record(violation_rule=self.UNDIVIDED)))

    def test_case_verdict_of_a_record_of_the_undivided_name_is_violation(self):
        group = [explore_record(0, True, violation_rule=self.UNDIVIDED)]
        self.assertEqual("violation", verdicts.case_verdict(group, "torn-stable"))

    def test_one_old_one_new_and_one_not_run_record_give_violation_violation_and_not_measured(self):
        rules = [self.UNDIVIDED, "store_error_during_check", self.FAILURE] + [None] * 7
        matrix = {}
        for family, rule in zip(verdicts.STUDY_FAMILIES, rules):
            flags = dict(zip(verdicts.FAMILY_FIELDS, family))
            campaign = [
                {**uncut_record(), **flags},
                case_record(violation_rule=rule),
                campaign_end_record(1, 0 if rule is None else 1),
            ]
            matrix.update(verdicts.verdict_matrix([campaign])[0])
        clean_cut = [matrix[(self.STORE, family, "clean-cut")] for family in verdicts.STUDY_FAMILIES]
        self.assertEqual(["violation", "violation", "not_measured"] + ["no_violation"] * 7, clean_cut)
        self.assertEqual("not_measured", verdicts.rung_verdict(matrix, self.STORE, "clean-cut"))
        del matrix[(self.STORE, verdicts.STUDY_FAMILIES[2], "clean-cut")]
        self.assertEqual("not_measured", verdicts.rung_verdict(matrix, self.STORE, "clean-cut"))
        matrix[(self.STORE, verdicts.STUDY_FAMILIES[2], "clean-cut")] = "no_violation"
        self.assertEqual("violation", verdicts.rung_verdict(matrix, self.STORE, "clean-cut"))

    def test_case_verdict_is_not_measured_when_a_record_names_the_failure_of_the_oracle(self):
        group = [explore_record(0, True, violation_rule=self.FAILURE)]
        self.assertEqual("not_measured", verdicts.case_verdict(group, "torn-stable"))

    def test_case_verdict_is_not_measured_although_other_records_reach_the_study_bounds(self):
        group = [
            explore_record(1, True),
            explore_record(2, True),
            explore_record(1, True, violation_rule=self.FAILURE),
        ]
        self.assertEqual("not_measured", verdicts.case_verdict(group, "unstable-read"))

    def test_case_verdict_is_violation_when_a_rule_of_the_library_meets_a_failure_of_the_oracle(self):
        group = [
            explore_record(0, True, violation_rule=self.FAILURE),
            explore_record(0, True, violation_rule="store_error_during_check"),
        ]
        self.assertEqual("violation", verdicts.case_verdict(group, "torn-stable"))

    def test_fault_free_verdict_is_not_measured_when_the_uncut_record_names_the_failure(self):
        matrix, _, _ = verdicts.verdict_matrix([[uncut_record(violation_rule=self.FAILURE)]])
        self.assertEqual("not_measured", matrix[(self.STORE, self.PLAIN, "fault-free")])

    def test_clean_cut_verdict_is_not_measured_when_a_closed_campaign_names_the_failure(self):
        campaign = [
            uncut_record(),
            case_record(),
            case_record(violation_rule=self.FAILURE),
            campaign_end_record(2, 1),
        ]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        self.assertEqual("not_measured", matrix[(self.STORE, self.PLAIN, "clean-cut")])

    def test_clean_cut_verdict_is_violation_when_a_library_rule_meets_the_failure(self):
        campaign = [
            uncut_record(),
            case_record(violation_rule=self.FAILURE),
            case_record(violation_rule="store_error_during_check"),
            campaign_end_record(2, 2),
        ]
        matrix, _, _ = verdicts.verdict_matrix([campaign])
        self.assertEqual("violation", matrix[(self.STORE, self.PLAIN, "clean-cut")])

    def test_nested_verdict_is_not_measured_when_the_nested_case_names_the_failure(self):
        campaign = [
            uncut_record(),
            case_record(),
            case_record(fault_model="weak_sector"),
            case_record(violation_rule=self.FAILURE),
            campaign_end_record(3, 1),
        ]
        self.assertEqual({(self.STORE, self.PLAIN): ("not_measured", 1)}, verdicts.nested_verdicts([campaign]))

    def test_rung_is_not_measured_when_one_study_family_is_not_measured(self):
        matrix = {(self.STORE, family, "fault-free"): "no_violation" for family in verdicts.STUDY_FAMILIES}
        matrix[(self.STORE, verdicts.STUDY_FAMILIES[4], "fault-free")] = "not_measured"
        self.assertEqual("not_measured", verdicts.rung_verdict(matrix, self.STORE, "fault-free"))
        matrix[(self.STORE, verdicts.STUDY_FAMILIES[7], "fault-free")] = "violation"
        self.assertEqual("not_measured", verdicts.rung_verdict(matrix, self.STORE, "fault-free"))

    def test_grade_stops_at_the_rung_before_one_with_a_not_measured_family(self):
        matrix = {}
        for model in verdicts.LADDER:
            for family in verdicts.STUDY_FAMILIES:
                matrix[(self.STORE, family, model)] = "no_violation"
        matrix[(self.STORE, verdicts.STUDY_FAMILIES[3], "torn-stable")] = "not_measured"
        self.assertEqual("clean-cut", verdicts.grade_of_store(matrix, self.STORE))

    def test_not_measured_cells_lists_the_cells_with_that_verdict_in_order(self):
        matrix = {
            ("zephyr_nvs", verdicts.STUDY_FAMILIES[1], "torn-stable"): "not_measured",
            ("zephyr_nvs", verdicts.STUDY_FAMILIES[0], "clean-cut"): "no_violation",
            ("flashkv", verdicts.STUDY_FAMILIES[0], "fault-free"): "not_measured",
        }
        self.assertEqual(
            [
                ("flashkv", verdicts.STUDY_FAMILIES[0], "fault-free"),
                ("zephyr_nvs", verdicts.STUDY_FAMILIES[1], "torn-stable"),
            ],
            verdicts.not_measured_cells(matrix),
        )

    def run_main(self, records):
        """Runs main on a file of the records and returns its status, its standard output and its standard
        error."""
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "records.jsonl"
            path.write_text("".join(json.dumps(record) + "\n" for record in records), encoding="utf-8")
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                status = verdicts.main(["verdicts.py", str(path)])
        return status, out.getvalue(), err.getvalue()

    def test_main_reports_a_not_measured_cell_as_an_error_with_status_one(self):
        records = [uncut_record(), case_record(violation_rule=self.FAILURE), campaign_end_record(1, 1)]
        status, out, err = self.run_main(records)
        self.assertEqual(1, status)
        self.assertIn("zephyr_nvs\tplain\tclean-cut\tnot_measured\toutside_bounds=0\n", out)
        self.assertEqual("oracle_check_not_run\tzephyr_nvs\tplain\tclean-cut\n", err)

    def test_main_returns_zero_for_cells_with_a_verdict(self):
        status, out, err = self.run_main([uncut_record(), case_record(), campaign_end_record(1, 0)])
        self.assertEqual(0, status)
        self.assertEqual("", err)
        self.assertIn("zephyr_nvs\tplain\tclean-cut\tno_violation\toutside_bounds=0\n", out)


if __name__ == "__main__":
    unittest.main()
