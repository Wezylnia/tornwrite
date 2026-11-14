"""Tests the grade of each boundary store of the fixtures against the grade that the fixtures' expected
file gives, through the verdict matrix of analysis/verdicts.py."""

import json
import sys
import unittest
from pathlib import Path

REPOSITORY = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPOSITORY / "analysis"))

import verdicts  # noqa: E402
from records import read_records  # noqa: E402

FIXTURES = REPOSITORY / "tests" / "scripts" / "analysis" / "fixtures" / "boundary-stores"


class BoundaryStoreGradeTest(unittest.TestCase):
    def test_every_boundary_store_has_its_expected_grade(self):
        expected = json.loads((FIXTURES / "expected-grades.json").read_text(encoding="utf-8"))
        campaigns = [read_records([str(path)]) for path in sorted(FIXTURES.glob("*.jsonl"))]
        matrix, _, unclassified = verdicts.verdict_matrix(campaigns)
        self.assertEqual(0, unclassified)
        self.assertEqual([], verdicts.monotonicity_errors(matrix))
        for store, grade in sorted(expected.items()):
            with self.subTest(store=store):
                self.assertEqual(grade, verdicts.grade_of_store(matrix, store))


if __name__ == "__main__":
    unittest.main()
