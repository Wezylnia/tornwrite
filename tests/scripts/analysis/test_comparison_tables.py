"""Tests of analysis/comparison_tables.py: the latency, recovery, lifetime, write amplification, capacity
and flashkv bound rows, on records whose values are worked out by hand, and the refusal of records that do
not agree with one another."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import comparison_tables  # noqa: E402

BOUND_KEYS = ("erase_count", "program_count", "program_bytes", "read_count", "read_bytes")


def step(seed, kind, time_ns):
    return {"record_type": "comparison_step", "library": "flashkv", "workload_seed": seed,
            "kind": kind, "simulated_time_ns": time_ns}


def recovery(seed, time_ns, operations, read_bytes, mount_status):
    return {"record_type": "comparison_recovery", "library": "flashkv", "workload_seed": seed,
            "recovery_simulated_time_ns": time_ns, "recovery_operation_count": operations,
            "recovery_read_bytes": read_bytes, "mount_status": mount_status}


def run(seed, payload, program_bytes, erase_count, write_amplification, erases_per_mib):
    return {"record_type": "comparison_run", "library": "flashkv", "workload_seed": seed,
            "payload_bytes": payload, "program_bytes": program_bytes, "erase_count": erase_count,
            "write_amplification_milli": write_amplification,
            "erases_per_mib_payload_milli": erases_per_mib}


def wear(seed, max_erase, endurance=100000):
    return {"record_type": "comparison_wear", "library": "flashkv", "workload_seed": seed,
            "endurance_erases": endurance, "max_sector_erase_count": max_erase}


def bound(seed, operation, observed_run, bounds, observed, time_ns=0):
    record = {"record_type": "comparison_flashkv_bound", "library": "flashkv",
              "workload_seed": seed, "schema_version": 2, "operation": operation, "observed_run": observed_run,
              "bound_simulated_time_ns": time_ns}
    for key, value in zip(BOUND_KEYS, bounds):
        record["bound_" + key] = value
    for key, value in zip(BOUND_KEYS, observed):
        record["observed_" + key] = value
    return record


class LatencyRowsTest(unittest.TestCase):
    def test_rows_hold_pooled_values_and_the_spread_over_the_seeds(self):
        steps = [step(1, "put", 10), step(1, "put", 30), step(1, "get", 5), step(1, "restart", 100),
                 step(2, "put", 20), step(2, "get", 7), step(2, "get", 9), step(2, "restart", 200)]
        self.assertEqual(comparison_tables.latency_rows("flashkv", steps), [
            ["flashkv", "get mean (ns)", 7, 5, 6, 8],
            ["flashkv", "get p99 (ns)", 9, 5, 7, 9],
            ["flashkv", "get worst (ns)", 9, 5, 7, 9],
            ["flashkv", "put mean (ns)", 20, 20, 20, 20],
            ["flashkv", "put p99 (ns)", 30, 20, 25, 30],
            ["flashkv", "put worst (ns)", 30, 20, 25, 30],
            ["flashkv", "delete mean (ns)", None, None, None, None],
            ["flashkv", "delete p99 (ns)", None, None, None, None],
            ["flashkv", "delete worst (ns)", None, None, None, None],
            ["flashkv", "restart mean (ns)", 150, 100, 150, 200],
            ["flashkv", "restart p99 (ns)", 200, 100, 150, 200],
            ["flashkv", "restart worst (ns)", 200, 100, 150, 200],
        ])


class RecoveryRowsTest(unittest.TestCase):
    def test_rows_hold_the_recovery_time_work_and_mount_failures(self):
        recoveries = [recovery(1, 100, 4, 40, 0), recovery(1, 300, 6, 60, -4),
                      recovery(2, 200, 5, 50, 0)]
        self.assertEqual(comparison_tables.recovery_rows("flashkv", recoveries), [
            ["flashkv", "recovery time mean (ns)", 200, 200, 200, 200],
            ["flashkv", "recovery time worst (ns)", 300, 200, 250, 300],
            ["flashkv", "recovery operations mean", 5, 5, 5, 5],
            ["flashkv", "recovery operations worst", 6, 5, 5, 6],
            ["flashkv", "recovery read bytes worst", 60, 50, 55, 60],
            ["flashkv", "mount failures (count)", 1, 0, 0, 1],
        ])


class LifetimeRowsTest(unittest.TestCase):
    def test_lifetime_is_endurance_times_payload_over_the_largest_sector_erase_count(self):
        runs = [run(1, 1000, 4000, 6, 4000, 6291456), run(2, 2000, 6000, 10, 3000, 5242880)]
        wears = [wear(1, 4), wear(2, 5)]
        self.assertEqual(comparison_tables.lifetime_rows("flashkv", runs, wears), [
            ["flashkv", "lifetime, user bytes", 33333333, 25000000, 32500000, 40000000],
        ])

    def test_seed_without_erases_is_left_out_of_the_pooled_lifetime(self):
        runs = [run(1, 1000, 4000, 0, None, None), run(2, 2000, 6000, 10, 3000, 5242880)]
        wears = [wear(1, 0), wear(2, 5)]
        self.assertEqual(comparison_tables.lifetime_rows("flashkv", runs, wears), [
            ["flashkv", "lifetime, user bytes", 40000000, 40000000, 40000000, 40000000],
        ])

    def test_run_and_wear_records_of_different_seeds_are_refused(self):
        with self.assertRaises(ValueError):
            comparison_tables.lifetime_rows("flashkv", [run(1, 1000, 4000, 6, 4000, 6291456)],
                                            [wear(3, 4)])


class WriteRowsTest(unittest.TestCase):
    def test_write_amplification_and_erases_per_mebibyte_are_pooled_over_the_seeds(self):
        runs = [run(1, 1000, 4000, 6, 4000, 6291456), run(2, 2000, 6000, 10, 3000, 5242880)]
        self.assertEqual(comparison_tables.write_rows("flashkv", runs), [
            ["flashkv", "write amplification (milli)", 3333, 3000, 3500, 4000],
            ["flashkv", "erases per MiB payload (milli)", 5592405, 5242880, 5767168, 6291456],
        ])


class CapacityRowsTest(unittest.TestCase):
    def test_row_names_the_refusal_status(self):
        capacities = [{"record_type": "comparison_capacity", "library": "flashkv", "key_cap": 4096,
                       "keys_stored": 32, "status_at_stop": -4, "key_limit": 32, "usable_bytes": 640}]
        self.assertEqual(comparison_tables.capacity_rows(capacities),
                         [["flashkv", 4096, 32, "NO_SPACE", 32, 640]])


class BoundRowsTest(unittest.TestCase):
    def test_observed_worst_is_checked_against_the_bound(self):
        bounds = [bound(1, "write", True, (5, 10, 100, 20, 200), (3, 8, 80, 15, 150)),
                  bound(2, "write", True, (5, 10, 100, 20, 200), (4, 7, 70, 12, 120)),
                  bound(1, "close", False, (2, 3, 30, 4, 40), (None,) * 5),
                  bound(2, "close", False, (2, 3, 30, 4, 40), (None,) * 5)]
        self.assertEqual(comparison_tables.bound_rows(bounds), [
            ["write", True, 5, 4, 10, 8, 100, 80, 20, 15, 200, 150, True],
            ["close", False, 2, None, 3, None, 30, None, 4, None, 40, None, None],
        ])

    def test_observed_value_above_its_bound_fails_the_check(self):
        bounds = [bound(1, "write", True, (5, 10, 100, 20, 200), (6, 8, 80, 15, 150))]
        row = comparison_tables.bound_rows(bounds)[0]
        self.assertEqual(row[-1], False)

    def test_bound_that_differs_between_seeds_is_refused(self):
        bounds = [bound(1, "write", True, (5, 10, 100, 20, 200), (3, 8, 80, 15, 150)),
                  bound(2, "write", True, (6, 10, 100, 20, 200), (4, 7, 70, 12, 120))]
        with self.assertRaises(ValueError):
            comparison_tables.bound_rows(bounds)


class BoundRecordsTest(unittest.TestCase):
    def test_bound_records_of_schema_version_one_are_refused(self):
        version_one = dict(bound(1, "write", True, (5, 10, 100, 20, 200), (3, 8, 80, 15, 150)), schema_version=1)
        with self.assertRaises(ValueError):
            comparison_tables.bound_records([version_one])

    def test_bound_times_are_the_simulated_time_of_each_operation(self):
        bounds = [bound(1, "write", True, (5, 10, 100, 20, 200), (3, 8, 80, 15, 150), time_ns=840),
                  bound(2, "write", True, (5, 10, 100, 20, 200), (4, 7, 70, 12, 120), time_ns=840),
                  bound(1, "open", False, (2, 3, 30, 4, 40), (None,) * 5, time_ns=1248)]
        self.assertEqual(comparison_tables.bound_times(bounds), {"write": 840, "open": 1248})

    def test_bound_time_that_differs_between_seeds_is_refused(self):
        bounds = [bound(1, "write", True, (5, 10, 100, 20, 200), (3, 8, 80, 15, 150), time_ns=840),
                  bound(2, "write", True, (5, 10, 100, 20, 200), (4, 7, 70, 12, 120), time_ns=841)]
        with self.assertRaises(ValueError):
            comparison_tables.bound_times(bounds)


class TableSectionsTest(unittest.TestCase):
    def test_sections_hold_the_title_headers_and_rows_of_each_table(self):
        # One seed holds one value of each measure, so each row repeats its value as the seed minimum,
        # median and maximum. The capacity and bound tables have no records, so they have no rows.
        all_records = [step(1, "get", 4), step(1, "put", 10), step(1, "delete", 6), step(1, "restart", 8),
                       run(1, 1000, 4000, 6, 4000, 6291456), wear(1, 4), recovery(1, 100, 4, 40, 0)]
        spread = ["library", "measure", "pooled", "seed minimum", "seed median", "seed maximum"]
        capacity = ["library", "key cap", "keys stored", "refusal", "key limit", "usable bytes"]
        bound = ["operation", "run", "erase bound", "erase observed", "program bound", "program observed",
                 "program bytes bound", "program bytes observed", "read bound", "read observed",
                 "read bytes bound", "read bytes observed", "within bound"]
        self.assertEqual(comparison_tables.table_sections(all_records), [
            ("Latency per operation kind", spread, [
                ["flashkv", "get mean (ns)", 4, 4, 4, 4],
                ["flashkv", "get p99 (ns)", 4, 4, 4, 4],
                ["flashkv", "get worst (ns)", 4, 4, 4, 4],
                ["flashkv", "put mean (ns)", 10, 10, 10, 10],
                ["flashkv", "put p99 (ns)", 10, 10, 10, 10],
                ["flashkv", "put worst (ns)", 10, 10, 10, 10],
                ["flashkv", "delete mean (ns)", 6, 6, 6, 6],
                ["flashkv", "delete p99 (ns)", 6, 6, 6, 6],
                ["flashkv", "delete worst (ns)", 6, 6, 6, 6],
                ["flashkv", "restart mean (ns)", 8, 8, 8, 8],
                ["flashkv", "restart p99 (ns)", 8, 8, 8, 8],
                ["flashkv", "restart worst (ns)", 8, 8, 8, 8]]),
            ("Recovery at the cut positions", spread, [
                ["flashkv", "recovery time mean (ns)", 100, 100, 100, 100],
                ["flashkv", "recovery time worst (ns)", 100, 100, 100, 100],
                ["flashkv", "recovery operations mean", 4, 4, 4, 4],
                ["flashkv", "recovery operations worst", 4, 4, 4, 4],
                ["flashkv", "recovery read bytes worst", 40, 40, 40, 40],
                ["flashkv", "mount failures (count)", 0, 0, 0, 0]]),
            ("Lifetime and write amplification", spread, [
                ["flashkv", "lifetime, user bytes", 25000000, 25000000, 25000000, 25000000],
                ["flashkv", "write amplification (milli)", 4000, 4000, 4000, 4000],
                ["flashkv", "erases per MiB payload (milli)", 6291456, 6291456, 6291456, 6291456]]),
            ("Capacity", capacity, []),
            ("flashkv worst-case bound", bound, []),
        ])


if __name__ == "__main__":
    unittest.main()
