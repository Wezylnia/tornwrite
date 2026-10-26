"""Tests of analysis/markdown.py: the header and separator rows, the words for null and booleans, the
escaped pipe inside a cell, the refusal of a row whose width differs from the headers, and the tables
under their titles, with no text for no tables."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import markdown  # noqa: E402


class TableTest(unittest.TestCase):
    def test_table_has_header_separator_and_rows(self):
        self.assertEqual(markdown.table(["a", "b"], [[1, "x"]]),
                         "| a | b |\n|---|---|\n| 1 | x |\n")

    def test_null_and_booleans_are_written_as_words(self):
        self.assertEqual(markdown.table(["a", "b", "c"], [[None, True, False]]),
                         "| a | b | c |\n|---|---|---|\n| null | yes | no |\n")

    def test_pipe_inside_a_cell_is_escaped(self):
        self.assertEqual(markdown.table(["a"], [["x|y"]]), "| a |\n|---|\n| x\\|y |\n")

    def test_row_of_the_wrong_width_is_refused(self):
        with self.assertRaises(ValueError):
            markdown.table(["a", "b"], [[1]])



class TitledTablesTest(unittest.TestCase):
    def test_each_table_follows_its_title_and_the_tables_are_joined_by_a_blank_line(self):
        self.assertEqual(markdown.titled_tables([("First", ["a"], [[1]]), ("Second", ["b"], [])]),
                         "## First\n\n| a |\n|---|\n| 1 |\n\n## Second\n\n| b |\n|---|\n")

    def test_no_sections_give_no_text(self):
        self.assertEqual(markdown.titled_tables([]), "")

if __name__ == "__main__":
    unittest.main()
