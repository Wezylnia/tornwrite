"""Tests of scripts/footprint/footprint_record.py: the fixed field order of a footprint record, the derived ROM and
RAM totals, the caller buffers of the workload, the refusals of an unknown library and of a bad size, and the JSON
line that the command line prints."""

import contextlib
import importlib.util
import io
import json
import tempfile
import unittest
from pathlib import Path

MODULE = Path(__file__).resolve().parents[3] / "scripts" / "footprint" / "footprint_record.py"
SPEC = importlib.util.spec_from_file_location("footprint_record", MODULE)
footprint_record = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(footprint_record)

FIELD_ORDER = [
    "schema_version", "record_type", "library", "status", "reason", "caller_buffer_bytes",
    "rom_text_bytes", "rom_rodata_bytes", "rom_data_bytes", "rom_bytes",
    "ram_data_bytes", "ram_bss_bytes", "heap_peak_bytes", "heap_peak_allocations", "stack_bytes", "ram_bytes",
]
LIBRARIES = ["littlefs", "flashdb", "spiffs", "flashkv", "zephyr_nvs", "zms", "esp_idf_nvs"]
MEASURED = {
    "text_bytes": 1000, "rodata_bytes": 200, "data_bytes": 16, "bss_bytes": 100, "stack_bytes": 60,
    "heap_peak_bytes": 40, "heap_peak_allocations": 3,
}
ZERO_MEASURED = {name: 0 for name in MEASURED}


class CallerBufferTest(unittest.TestCase):
    def test_caller_buffer_is_the_key_and_two_value_buffers(self):
        self.assertEqual(36, footprint_record.caller_buffer_bytes(4, 16))

    def test_caller_buffer_of_empty_buffers_is_zero_and_one_value_adds_two(self):
        self.assertEqual(0, footprint_record.caller_buffer_bytes(0, 0))
        self.assertEqual(2, footprint_record.caller_buffer_bytes(0, 1))


class MeasuredRecordTest(unittest.TestCase):
    def test_field_order_is_fixed(self):
        record = footprint_record.build_measured_record("flashdb", 4, 16, MEASURED)

        self.assertEqual(FIELD_ORDER, list(record))

    def test_json_line_matches_the_measured_record_literally(self):
        record = footprint_record.build_measured_record("flashdb", 4, 16, MEASURED)

        self.assertEqual(
            '{"schema_version": 1, "record_type": "footprint_result", "library": "flashdb", "status": "measured", "reason": null, "caller_buffer_bytes": 36, '
            '"rom_text_bytes": 1000, "rom_rodata_bytes": 200, "rom_data_bytes": 16, "rom_bytes": 1216, '
            '"ram_data_bytes": 16, "ram_bss_bytes": 100, "heap_peak_bytes": 40, "heap_peak_allocations": 3, '
            '"stack_bytes": 60, "ram_bytes": 252}',
            footprint_record.to_json_line(record))

    def test_ram_total_is_null_until_the_heap_run_fills_it(self):
        static_only = {name: value for name, value in MEASURED.items() if not name.startswith("heap_")}

        record = footprint_record.build_measured_record("zms", 4, 16, static_only)

        self.assertIsNone(record["heap_peak_bytes"])
        self.assertIsNone(record["heap_peak_allocations"])
        self.assertIsNone(record["ram_bytes"])

    def test_zero_sizes_give_zero_rom_and_only_the_caller_buffers_in_ram(self):
        record = footprint_record.build_measured_record("zms", 4, 16, ZERO_MEASURED)

        self.assertEqual(0, record["rom_bytes"])
        self.assertEqual(36, record["ram_bytes"])

    def test_negative_size_is_refused(self):
        with self.assertRaises(ValueError):
            footprint_record.build_measured_record("zms", 4, 16, dict(MEASURED, text_bytes=-1))

    def test_every_known_library_is_accepted(self):
        for library in LIBRARIES:
            with self.subTest(library=library):
                self.assertEqual(library, footprint_record.build_measured_record(library, 4, 16, MEASURED)["library"])

    def test_unknown_library_name_is_refused(self):
        for library in ["flashdb2", "FlashDB", ""]:
            with self.subTest(library=library), self.assertRaises(ValueError):
                footprint_record.build_measured_record(library, 4, 16, MEASURED)


class NotMeasuredRecordTest(unittest.TestCase):
    def test_not_measured_record_keeps_the_caller_buffers_and_the_reason(self):
        reason = "nvs_api.cpp:12:5: error: 'x' was not declared in this scope"

        record = footprint_record.build_not_measured_record("esp_idf_nvs", 4, 16, reason)

        self.assertEqual("not_measured", record["status"])
        self.assertEqual(reason, record["reason"])
        self.assertEqual(36, record["caller_buffer_bytes"])
        for name in FIELD_ORDER[FIELD_ORDER.index("rom_text_bytes"):]:
            with self.subTest(field=name):
                self.assertIsNone(record[name])

    def test_empty_reason_is_refused(self):
        with self.assertRaises(ValueError):
            footprint_record.build_not_measured_record("esp_idf_nvs", 4, 16, "")


class CommandLineTest(unittest.TestCase):
    def run_command_line(self, data):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "input.json"
            path.write_text(json.dumps(data), encoding="utf-8")
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                status = footprint_record.main(["footprint_record.py", str(path)])
        return status, output.getvalue()

    def test_command_line_prints_the_measured_record_of_its_input(self):
        status, output = self.run_command_line({"library": "flashdb", "key_bytes": 4, "value_bytes": 16,
                                                "measured": MEASURED})

        self.assertEqual(0, status)
        self.assertIn('"ram_bytes": 252}\n', output)
        self.assertEqual(1, output.count("\n"))

    def test_command_line_prints_the_not_measured_record_of_its_input(self):
        status, output = self.run_command_line({"library": "spiffs", "key_bytes": 4, "value_bytes": 16,
                                                "reason": "spiffs.c:1: error: boom"})

        self.assertEqual(0, status)
        self.assertEqual(
            '{"schema_version": 1, "record_type": "footprint_result", "library": "spiffs", "status": "not_measured", "reason": "spiffs.c:1: error: boom", '
            '"caller_buffer_bytes": 36, "rom_text_bytes": null, "rom_rodata_bytes": null, '
            '"rom_data_bytes": null, "rom_bytes": null, "ram_data_bytes": null, "ram_bss_bytes": null, '
            '"heap_peak_bytes": null, "heap_peak_allocations": null, "stack_bytes": null, "ram_bytes": null}\n',
            output)

    def test_wrong_argument_count_exits_2(self):
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(2, footprint_record.main(["footprint_record.py"]))


if __name__ == "__main__":
    unittest.main()
