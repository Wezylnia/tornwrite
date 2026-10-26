"""Tests of analysis/results_board.py: the whole HTML document of a board with two parts, the escaping of the
markup characters, the words for null and booleans, and the refusal of a row whose width differs from the
headers."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import results_board  # noqa: E402

GOLDEN_BOARD = (
    "<!DOCTYPE html>\n"
    '<html lang="en">\n'
    "<head>\n"
    '<meta charset="utf-8">\n'
    '<meta name="viewport" content="width=device-width, initial-scale=1">\n'
    "<title>Flash durability results</title>\n"
    "<style>\n"
    "body { font-family: system-ui, sans-serif; margin: 16px; line-height: 1.4; color: #1c1c1e; background: #fff; }\n"
    "h1 { font-size: 1.5em; }\n"
    "h2 { font-size: 1.25em; margin-top: 2em; }\n"
    "h3 { font-size: 1em; margin-top: 1.5em; }\n"
    ".scroll { overflow-x: auto; }\n"
    "table { border-collapse: collapse; font-size: 0.9em; }\n"
    "th, td { border: 1px solid #c7c7cc; padding: 4px 8px; text-align: left; vertical-align: top; }\n"
    "td { white-space: nowrap; }\n"
    "th { background: #f2f2f7; }\n"
    "</style>\n"
    "</head>\n"
    "<body>\n"
    "<h1>Flash durability results</h1>\n"
    "<h2>Comparison</h2>\n"
    "<h3>Capacity</h3>\n"
    '<div class="scroll">\n'
    "<table>\n"
    "<thead>\n"
    "<tr><th>library</th><th>keys stored</th></tr>\n"
    "</thead>\n"
    "<tbody>\n"
    "<tr><td>flashkv</td><td>32</td></tr>\n"
    "</tbody>\n"
    "</table>\n"
    "</div>\n"
    "<h2>Durability</h2>\n"
    "<h3>Scan campaigns</h3>\n"
    '<div class="scroll">\n'
    "<table>\n"
    "<thead>\n"
    "<tr><th>library</th><th>rule</th></tr>\n"
    "</thead>\n"
    "<tbody>\n"
    "<tr><td>a&lt;b</td><td>null</td></tr>\n"
    "<tr><td>x &amp; &quot;q&quot;</td><td>yes</td></tr>\n"
    "</tbody>\n"
    "</table>\n"
    "</div>\n"
    "</body>\n"
    "</html>\n"
)

TWO_PARTS = [
    ("Comparison", [("Capacity", ["library", "keys stored"], [["flashkv", 32]])]),
    ("Durability", [("Scan campaigns", ["library", "rule"], [["a<b", None], ['x & "q"', True]])]),
]


class RenderBoardTest(unittest.TestCase):
    def test_board_of_two_parts_is_the_whole_expected_document(self):
        self.assertEqual(results_board.render_board(TWO_PARTS), GOLDEN_BOARD)


class CellTest(unittest.TestCase):
    def test_markup_characters_are_escaped(self):
        self.assertEqual(results_board.html_cell("<&>\""), "&lt;&amp;&gt;&quot;")

    def test_null_and_booleans_are_written_as_words(self):
        self.assertEqual([results_board.html_cell(value) for value in (None, True, False)],
                         ["null", "yes", "no"])

    def test_pipe_is_not_escaped(self):
        self.assertEqual(results_board.html_cell("x|y"), "x|y")


class TableTest(unittest.TestCase):
    def test_row_of_the_wrong_width_is_refused(self):
        with self.assertRaises(ValueError):
            results_board.html_table(["a", "b"], [[1]])


if __name__ == "__main__":
    unittest.main()
