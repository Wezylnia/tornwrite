"""Tests of analysis/summary.py: the mean, the nearest-rank percentile, the median and the spread over the
seeds, all as integers, and the None result of an empty list."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import summary  # noqa: E402


class MeanTest(unittest.TestCase):
    def test_mean_rounds_down(self):
        self.assertEqual(summary.mean_floor([1, 2]), 1)

    def test_mean_of_no_values_is_none(self):
        self.assertIsNone(summary.mean_floor([]))


class NearestRankTest(unittest.TestCase):
    def test_p99_of_one_hundred_values_is_the_ninety_ninth(self):
        self.assertEqual(summary.nearest_rank(list(range(1, 101))), 99)

    def test_p99_rank_rounds_up(self):
        # The rank is ceil(0.99 * 101) = 100, the largest of 101 values.
        self.assertEqual(summary.nearest_rank(list(range(1, 102))), 100)

    def test_p99_of_two_values_is_the_larger(self):
        # The rank is ceil(0.99 * 2) = 2.
        self.assertEqual(summary.nearest_rank([9, 5]), 9)

    def test_p99_of_no_values_is_none(self):
        self.assertIsNone(summary.nearest_rank([]))


class MedianTest(unittest.TestCase):
    def test_median_of_odd_count_is_the_middle_value(self):
        self.assertEqual(summary.median_floor([3, 1, 2]), 2)

    def test_median_of_even_count_is_the_rounded_down_mean_of_the_middle_pair(self):
        self.assertEqual(summary.median_floor([4, 1, 3, 2]), 2)
        self.assertEqual(summary.median_floor([1, 2]), 1)

    def test_median_of_no_values_is_none(self):
        self.assertIsNone(summary.median_floor([]))


class SpreadTest(unittest.TestCase):
    def test_spread_is_minimum_median_and_maximum(self):
        self.assertEqual(summary.spread([5, 2, 9]), (2, 5, 9))

    def test_spread_of_no_values_is_none(self):
        self.assertIsNone(summary.spread([]))


if __name__ == "__main__":
    unittest.main()
