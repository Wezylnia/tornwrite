"""Tests of analysis/footprint_tables.py: one row per library in the table order, the record that holds the
RAM total when a library has two footprint records, and the refusal of records that do not decide the row."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import footprint_tables  # noqa: E402


def static_record(library, status="measured", reason=None):
    return {"record_type": "footprint_result", "library": library, "status": status,
            "reason": reason, "caller_buffer_bytes": 36, "rom_text_bytes": 1000,
            "rom_rodata_bytes": 200, "rom_data_bytes": 16, "rom_bytes": 1216,
            "ram_data_bytes": 16, "ram_bss_bytes": 100, "heap_peak_bytes": None,
            "heap_peak_allocations": None, "stack_bytes": None, "ram_bytes": None}


def heap_record(library):
    record = static_record(library)
    record.update({"heap_peak_bytes": 512, "heap_peak_allocations": 3, "stack_bytes": 60,
                   "ram_bytes": 724})
    return record


class TableSectionTest(unittest.TestCase):
    def test_section_is_titled_footprint_and_holds_the_row_of_the_library(self):
        headers = ["library", "status", "reason", "caller buffer bytes", "rom text bytes", "rom rodata bytes",
                   "rom data bytes", "rom bytes", "ram data bytes", "ram bss bytes", "heap peak bytes",
                   "heap peak allocations", "stack bytes", "ram bytes"]
        self.assertEqual(footprint_tables.table_sections([static_record("flashkv")]),
                         [("Footprint", headers, [["flashkv", "measured", None, 36, 1000, 200, 16, 1216,
                                                   16, 100, None, None, None, None]])])


class FootprintRowsTest(unittest.TestCase):
    def test_row_holds_the_sizes_of_the_static_record(self):
        rows = footprint_tables.table_rows([static_record("flashkv")])
        self.assertEqual(rows, [["flashkv", "measured", None, 36, 1000, 200, 16, 1216,
                                 16, 100, None, None, None, None]])

    def test_record_with_the_ram_total_is_the_row_of_its_library(self):
        rows = footprint_tables.table_rows([static_record("flashkv"), heap_record("flashkv")])
        self.assertEqual(rows, [["flashkv", "measured", None, 36, 1000, 200, 16, 1216,
                                 16, 100, 512, 3, 60, 724]])

    def test_rows_follow_the_table_order_of_the_libraries(self):
        # The table order puts littlefs first; the order of the records and the alphabet put esp_idf_nvs first.
        rows = footprint_tables.table_rows([static_record("esp_idf_nvs"), static_record("littlefs")])
        self.assertEqual([row[0] for row in rows], ["littlefs", "esp_idf_nvs"])

    def test_library_with_two_records_without_a_ram_total_is_refused(self):
        with self.assertRaises(ValueError):
            footprint_tables.table_rows([static_record("flashkv"), static_record("flashkv")])

    def test_library_with_two_ram_totals_is_refused(self):
        with self.assertRaises(ValueError):
            footprint_tables.table_rows([heap_record("flashkv"), heap_record("flashkv")])

    def test_not_measured_row_keeps_its_reason(self):
        record = static_record("esp_idf_nvs", status="not_measured", reason="mbedtls/aes.h: no such file")
        self.assertEqual(footprint_tables.table_rows([record]),
                         [["esp_idf_nvs", "not_measured", "mbedtls/aes.h: no such file", 36, 1000, 200, 16,
                           1216, 16, 100, None, None, None, None]])


if __name__ == "__main__":
    unittest.main()
