"""Tests of analysis/durability_tables.py: the violations of each campaign family counted by oracle rule, the
weak-sector case counted apart, the per-seed spread of the violating records, and the refusal of an unknown
rule or of a violating run without a rule."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import durability_tables  # noqa: E402


def scan(seed, fault_model, rule, library="flashkv"):
    return {"record_type": "scan_result", "library": library, "workload_seed": seed,
            "fault_model": fault_model, "violation_rule": rule}


def explore(seed, violating_runs, rule):
    return {"record_type": "explore_result", "library": "flashkv", "workload_seed": seed,
            "run_count": 10, "violating_run_count": violating_runs, "violation_rule": rule}


def sample(seed, violating_samples, rule):
    return {"record_type": "sample_result", "library": "flashkv", "workload_seed": seed,
            "violating_sample_count": violating_samples, "violation_rule": rule}


def workload(seed, rule):
    return {"record_type": "workload_sample_result", "library": "flashkv", "workload_seed": seed,
            "violation_rule": rule}


class ScanRowsTest(unittest.TestCase):
    def test_weak_sector_violations_are_counted_apart(self):
        records = [scan(1, "clean_cut", "ghost_value"), scan(1, "torn_program", None),
                   scan(1, "weak_sector", "confirmed_write_missing"), scan(2, "clean_cut", None)]
        self.assertEqual(durability_tables.scan_rows(records),
                         [["flashkv", 4, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1]])

    def test_mount_read_and_execution_failures_are_counted_by_their_rules(self):
        records = [scan(1, "clean_cut", "recovery_mount_failed"),
                   scan(1, "nested_recovery", "recovery_retry_mount_failed"),
                   scan(2, "torn_program", "store_error_during_check"),
                   scan(2, "torn_program", "oracle_check_not_run"),
                   scan(2, "torn_program", "oracle_execution_failed")]
        self.assertEqual(durability_tables.scan_rows(records),
                         [["flashkv", 5, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 1, 1, 0]])

    def test_read_budget_stops_are_counted_as_recovery_did_not_end(self):
        records = [scan(1, "clean_cut", "recovery_did_not_end"), scan(2, "clean_cut", None)]
        self.assertEqual(durability_tables.scan_rows(records),
                         [["flashkv", 2, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0]])

    def test_each_library_has_its_own_row_in_the_table_order(self):
        records = [scan(1, "clean_cut", "ghost_value", "zms"), scan(1, "clean_cut", None, "littlefs"),
                   scan(2, "clean_cut", "cut_partial_value", "zms")]
        self.assertEqual(durability_tables.scan_rows(records),
                         [["littlefs", 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
                          ["zms", 2, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]])


class ExploreRowsTest(unittest.TestCase):
    def test_runs_and_cases_with_violations_are_counted(self):
        records = [explore(1, 3, "cut_partial_value"), explore(1, 0, None),
                   explore(2, 1, "mount_divergence")]
        self.assertEqual(durability_tables.explore_rows(records),
                         [["flashkv", 3, 4, 2, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0]])


class SampleRowsTest(unittest.TestCase):
    def test_samples_and_cuts_with_violations_are_counted(self):
        records = [sample(1, 2, "ghost_value"), sample(2, 0, None)]
        self.assertEqual(durability_tables.sample_rows(records),
                         [["flashkv", 2, 2, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]])


class WorkloadRowsTest(unittest.TestCase):
    def test_workload_samples_with_violations_are_counted_by_rule(self):
        records = [workload(1, "deleted_key_resurrected"), workload(2, None),
                   workload(2, "ghost_value")]
        self.assertEqual(durability_tables.workload_rows(records),
                         [["flashkv", 3, 2, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0]])


class SeedSpreadRowsTest(unittest.TestCase):
    def test_violating_records_are_pooled_and_spread_over_the_seeds(self):
        records = [scan(1, "clean_cut", "ghost_value"), scan(1, "weak_sector", "confirmed_write_missing"),
                   explore(1, 1, "cut_partial_value"), sample(1, 1, "ghost_value"),
                   workload(1, "deleted_key_resurrected"), explore(2, 1, "mount_divergence"),
                   workload(2, "ghost_value"), scan(2, "clean_cut", None), sample(2, 0, None)]
        self.assertEqual(durability_tables.seed_spread_rows(records),
                         [["flashkv", 7, 2, 3, 5]])


class TableSectionsTest(unittest.TestCase):
    def test_sections_hold_the_title_headers_and_rows_of_each_table(self):
        # Three scan cases of one seed: one ghost value, one weak-sector violation and one clean case. The
        # tables of the other families have no records, so they have no rows.
        records = [scan(1, "clean_cut", "ghost_value"), scan(1, "weak_sector", "confirmed_write_missing"),
                   scan(1, "clean_cut", None)]
        rules = ["confirmed_write_missing", "ghost_value", "cut_partial_value", "deleted_key_resurrected",
                 "recovery_not_writable", "mount_divergence", "recovery_mount_failed",
                 "recovery_retry_mount_failed", "recovery_did_not_end", "store_error_during_check",
                 "oracle_check_not_run",
                 "oracle_execution_failed"]
        self.assertEqual(durability_tables.table_sections(records), [
            ("Scan campaigns", ["library", "cases", *rules, "weak sector violating cases"],
             [["flashkv", 3, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1]]),
            ("Explorations", ["library", "cases", "violating runs", "violating cases", *rules], []),
            ("Sampled cuts", ["library", "cases", "violating samples", "violating cases", *rules], []),
            ("Workload samples", ["library", "samples", "violating samples", *rules], []),
            ("Violating records per seed", ["library", "pooled violating records", "seed minimum",
                                            "seed median", "seed maximum"],
             [["flashkv", 2, 2, 2, 2]]),
        ])


class RuleTest(unittest.TestCase):
    def test_unknown_rule_is_refused(self):
        with self.assertRaises(ValueError):
            durability_tables.scan_rows([scan(1, "clean_cut", "not_a_rule")])

    def test_violating_run_without_a_rule_is_refused(self):
        with self.assertRaises(ValueError):
            durability_tables.explore_rows([explore(1, 2, None)])


if __name__ == "__main__":
    unittest.main()
