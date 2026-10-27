"""Tests of analysis/progress_tables.py: the classes of the final work against the reference work, the finished
and the erasing records, the rounding down of the ratios and the means, the library and count rows in their order,
the records of other types left out, and the refusal of an empty reference recovery."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import progress_tables  # noqa: E402

LIBRARY_HEADERS = ["library", "records", "median reference work", "records with final work below reference",
                   "records with final work equal to reference", "records with final work above reference",
                   "records finished within the budget", "records with extra erases above zero",
                   "most extra erases"]
INTERRUPTION_HEADERS = ["library", "interruption count", "records", "mean final work per thousand of reference",
                        "largest final work per thousand of reference",
                        "mean whole work per thousand of reference", "most extra erases"]


def progress(library, interruption_count, reference, interrupted, final, erases=(0, 0, 0), finished=False):
    """Returns a progress record with the operations of the reference, the interrupted and the final recovery,
    and the erases of the three in that order."""
    return {"record_type": "comparison_recovery_progress", "library": library,
            "interruption_count": interruption_count, "finished_within_budget": finished,
            "reference_work": {"operation_count": reference, "erase_count": erases[0]},
            "interrupted_work": {"operation_count": interrupted, "erase_count": erases[1]},
            "final_work": {"operation_count": final, "erase_count": erases[2]}}


def other_records():
    """Returns records that the progress tables leave out: a comparison run, and a comparison recovery record."""
    return [{"record_type": "comparison_run", "library": "flashdb", "workload_seed": 1, "payload_bytes": 1000},
            {"record_type": "comparison_recovery", "library": "littlefs", "workload_seed": 1,
             "recovery_simulated_time_ns": 100, "recovery_operation_count": 4, "recovery_read_bytes": 40,
             "mount_status": 0}]


# littlefs: three records. Final work below, equal to and above the reference work; the second record of
# interruption count 2 is finished within the budget; the first record has one extra erase.
# flashkv: four records. Their reference work is 30, 31, 40 and 41, so the median is (31 + 40) // 2 = 35.
# Ratios are floored: 20 * 1000 // 31 = 645 and 25000 // 30 = 833.
PROGRESS_RECORDS = [
    progress("littlefs", 1, 100, 40, 80, erases=(2, 1, 2)),
    progress("littlefs", 1, 100, 30, 100, erases=(2, 0, 2)),
    progress("littlefs", 2, 50, 60, 120, erases=(1, 0, 1), finished=True),
    progress("flashkv", 1, 30, 10, 15),
    progress("flashkv", 4, 41, 10, 20, erases=(3, 2, 2)),
    progress("flashkv", 1, 31, 11, 20),
    progress("flashkv", 2, 40, 10, 40),
]


class ByLibraryTest(unittest.TestCase):
    def test_by_library_rows_count_the_classes_and_hold_the_median_reference_work(self):
        sections = progress_tables.table_sections(PROGRESS_RECORDS + other_records())
        self.assertEqual(sections[0][1], LIBRARY_HEADERS)
        self.assertEqual(sections[0][2], [
            ["littlefs", 3, 100, 1, 1, 1, 1, 1, 1],
            ["flashkv", 4, 35, 3, 1, 0, 0, 1, 1],
        ])


class ByInterruptionCountTest(unittest.TestCase):
    def test_by_count_rows_hold_the_means_and_the_largest_thousandths_rounded_down(self):
        sections = progress_tables.table_sections(PROGRESS_RECORDS + other_records())
        self.assertEqual(sections[1][1], INTERRUPTION_HEADERS)
        self.assertEqual(sections[1][2], [
            ["littlefs", 1, 2, 900, 1000, 1250, 1],
            ["littlefs", 2, 1, 2400, 2400, 3600, 0],
            ["flashkv", 1, 2, 572, 645, 916, 0],
            ["flashkv", 2, 1, 1000, 1000, 1250, 0],
            ["flashkv", 4, 1, 487, 487, 731, 1],
        ])


class SectionTitlesTest(unittest.TestCase):
    def test_sections_have_their_titles_in_order(self):
        titles = [title for title, _, _ in progress_tables.table_sections(PROGRESS_RECORDS)]
        self.assertEqual(titles, ["Recovery progress by library",
                                  "Recovery progress by count of interrupted recoveries"])


class EmptyInputTest(unittest.TestCase):
    def test_empty_input_has_both_titles_and_no_rows(self):
        self.assertEqual(progress_tables.table_sections([]), [
            ("Recovery progress by library", LIBRARY_HEADERS, []),
            ("Recovery progress by count of interrupted recoveries", INTERRUPTION_HEADERS, []),
        ])


class ReferenceWorkTest(unittest.TestCase):
    def test_empty_reference_recovery_is_refused(self):
        with self.assertRaises(ValueError):
            progress_tables.table_sections([progress("littlefs", 1, 0, 0, 5)])


if __name__ == "__main__":
    unittest.main()
