"""Tests of analysis/records.py: reading the lines of a JSON Lines file and of the .jsonl files of a
directory in sorted order, skipping blank lines, naming the file and line of a bad record, and selecting
the records of one type."""

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import records  # noqa: E402


class ReadRecordsTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)

    def tearDown(self):
        self.directory.cleanup()

    def write(self, name, lines):
        (self.root / name).write_text("\n".join(lines) + "\n", encoding="utf-8")

    def test_reads_every_line_of_a_file_in_order(self):
        self.write("a.jsonl", ['{"n": 1}', '{"n": 2}'])
        self.assertEqual(records.read_records([self.root / "a.jsonl"]), [{"n": 1}, {"n": 2}])

    def test_reads_the_jsonl_files_of_a_directory_in_sorted_order(self):
        self.write("b.jsonl", ['{"n": 2}'])
        self.write("a.jsonl", ['{"n": 1}'])
        self.write("notes.txt", ['{"n": 9}'])
        self.assertEqual(records.read_records([self.root]), [{"n": 1}, {"n": 2}])

    def test_blank_lines_are_skipped(self):
        self.write("a.jsonl", ['{"n": 1}', "", "   "])
        self.assertEqual(records.read_records([self.root / "a.jsonl"]), [{"n": 1}])

    def test_bad_line_error_names_the_file_and_the_line(self):
        self.write("a.jsonl", ['{"n": 1}', "{bad"])
        with self.assertRaises(ValueError) as context:
            records.read_records([self.root / "a.jsonl"])
        self.assertIn("a.jsonl:2", str(context.exception))

    def test_select_keeps_the_records_of_one_type(self):
        selected = records.select(
            [{"record_type": "a"}, {"record_type": "b"}, {"record_type": "a"}], "a")
        self.assertEqual(selected, [{"record_type": "a"}, {"record_type": "a"}])


if __name__ == "__main__":
    unittest.main()
