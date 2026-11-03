"""Tests of analysis/run_analysis.py: each given input writes its table file and its charts, and only those, the
names are printed in the order of the inputs, a call without an input is refused, and two runs over the same
records write the same bytes."""

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "analysis"))

import comparison_tables  # noqa: E402
import durability_tables  # noqa: E402
import footprint_tables  # noqa: E402
import markdown  # noqa: E402
import progress_tables  # noqa: E402
import run_analysis  # noqa: E402

COMPARISON_CHARTS = ["charts/latency-p99-by-operation.tex", "charts/recovery-time-by-library.tex",
                     "charts/lifetime-by-library.tex", "charts/write-amplification-by-library.tex",
                     "charts/erases-per-payload-by-library.tex", "charts/capacity-by-library.tex"]

COMPARISON_RECORDS = [
    {"record_type": "comparison_run", "library": "flashkv", "workload_seed": 1, "payload_bytes": 1000,
     "program_bytes": 4000, "erase_count": 6, "write_amplification_milli": 4000,
     "erases_per_mib_payload_milli": 6291456},
    {"record_type": "comparison_step", "library": "flashkv", "workload_seed": 1, "kind": "put",
     "simulated_time_ns": 10},
    {"record_type": "comparison_wear", "library": "flashkv", "workload_seed": 1,
     "endurance_erases": 100000, "max_sector_erase_count": 4},
    {"record_type": "comparison_recovery", "library": "flashkv", "workload_seed": 1,
     "recovery_simulated_time_ns": 100, "recovery_operation_count": 4, "recovery_read_bytes": 40,
     "mount_status": 0},
    {"record_type": "comparison_capacity", "library": "flashkv", "key_cap": 4096, "keys_stored": 32,
     "status_at_stop": -4, "key_limit": 32, "usable_bytes": 640},
]
BOUND_TIMES = {"write": 840784040, "close": 832721368, "open": 1248450648, "open_any_content": 1257625688}


def bound_record(operation):
    """Returns a flashkv bound record of seed 1 with the bound time of the operation and null observed values."""
    record = {"record_type": "comparison_flashkv_bound", "library": "flashkv", "workload_seed": 1,
              "schema_version": 2, "operation": operation, "observed_run": False,
              "bound_simulated_time_ns": BOUND_TIMES[operation]}
    for key in ("erase_count", "program_count", "program_bytes", "read_count", "read_bytes"):
        record["bound_" + key] = 1
        record["observed_" + key] = None
    return record


COMPARISON_RECORDS += [bound_record(operation) for operation in BOUND_TIMES]

FOOTPRINT_RECORDS = [
    {"record_type": "footprint_result", "library": "flashkv", "status": "measured", "reason": None,
     "caller_buffer_bytes": 36, "rom_text_bytes": 1000, "rom_rodata_bytes": 200,
     "rom_data_bytes": 16, "rom_bytes": 1216, "ram_data_bytes": 16, "ram_bss_bytes": 100,
     "heap_peak_bytes": None, "heap_peak_allocations": None, "stack_bytes": None, "ram_bytes": None},
]
DURABILITY_RECORDS = [
    {"record_type": "scan_result", "library": "flashkv", "workload_seed": 1,
     "fault_model": "clean_cut", "violation_rule": None},
]
PROGRESS_RECORDS = [
    {"record_type": "comparison_recovery_progress", "library": "littlefs", "workload_seed": 1,
     "interruption_count": 1, "finished_within_budget": False,
     "reference_work": {"operation_count": 100, "erase_count": 0},
     "interrupted_work": {"operation_count": 40, "erase_count": 0},
     "final_work": {"operation_count": 80, "erase_count": 0}},
]


class RunAnalysisTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)
        self.comparison = self.root / "comparison.jsonl"
        self.footprint = self.root / "footprint.jsonl"
        self.durability = self.root / "durability"
        self.write_lines(self.comparison, COMPARISON_RECORDS)
        self.write_lines(self.footprint, FOOTPRINT_RECORDS)
        self.write_lines(self.durability / "scan" / "flashkv" / "1-plain.jsonl", DURABILITY_RECORDS)

    def tearDown(self):
        self.directory.cleanup()

    def write_lines(self, path, records):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("\n".join(json.dumps(record) for record in records) + "\n", encoding="utf-8")

    def run_main(self, argv):
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            status = run_analysis.main(argv)
        return status, printed.getvalue().splitlines()

    def test_each_given_input_writes_its_tables_and_charts(self):
        out = self.root / "tables"
        status, printed = self.run_main(["--comparison", str(self.comparison),
                                         "--footprint", str(self.footprint),
                                         "--durability", str(self.durability), "--out", str(out)])
        self.assertEqual(status, 0)
        self.assertEqual(printed, ["comparison.md", "footprint.md", "durability.md", "board.html",
                                   *COMPARISON_CHARTS, "charts/footprint-sizes-by-library.tex",
                                   "charts/durability-scan-violations-by-library.tex"])
        # Each table file holds its own records' sections, rendered as the command line renders them; the
        # sections are tested in their own modules.
        self.assertEqual((out / "comparison.md").read_text(encoding="utf-8"),
                         markdown.titled_tables(comparison_tables.table_sections(COMPARISON_RECORDS)))
        self.assertEqual((out / "footprint.md").read_text(encoding="utf-8"),
                         footprint_tables.render_sections(footprint_tables.table_sections(FOOTPRINT_RECORDS)))
        self.assertEqual((out / "durability.md").read_text(encoding="utf-8"),
                         markdown.titled_tables(durability_tables.table_sections(DURABILITY_RECORDS)))
        self.assertEqual(sorted(path.name for path in (out / "charts").iterdir()),
                         sorted(name.split("/")[1] for name in printed if name.startswith("charts/")))

    def test_board_lists_the_given_inputs_in_the_order_of_the_inputs(self):
        out = self.root / "tables"
        self.run_main(["--comparison", str(self.comparison), "--footprint", str(self.footprint),
                       "--durability", str(self.durability), "--out", str(out)])
        board = (out / "board.html").read_text(encoding="utf-8")
        self.assertEqual([line for line in board.splitlines() if line.startswith("<h2>")],
                         ["<h2>Comparison</h2>", "<h2>Footprint</h2>", "<h2>Durability</h2>"])

    def test_board_of_a_comparison_run_holds_the_comparison_part_only(self):
        out = self.root / "tables"
        status, printed = self.run_main(["--comparison", str(self.comparison), "--out", str(out)])
        self.assertEqual(status, 0)
        self.assertEqual(printed[:2], ["comparison.md", "board.html"])
        board = (out / "board.html").read_text(encoding="utf-8")
        self.assertEqual(board.count("<h2>"), 1)
        self.assertIn("<h2>Comparison</h2>", board)
        self.assertEqual(board.count("<table>"), 5)

    def test_only_the_given_inputs_write_tables(self):
        out = self.root / "tables"
        status, printed = self.run_main(["--comparison", str(self.comparison), "--out", str(out)])
        self.assertEqual(status, 0)
        self.assertEqual(printed, ["comparison.md", "board.html", *COMPARISON_CHARTS])
        self.assertFalse((out / "footprint.md").exists())
        self.assertFalse((out / "durability.md").exists())
        self.assertFalse((out / "charts" / "footprint-sizes-by-library.tex").exists())

    def test_repeated_runs_write_the_same_bytes(self):
        first = self.root / "first"
        second = self.root / "second"
        for out in (first, second):
            self.run_main(["--comparison", str(self.comparison), "--footprint", str(self.footprint),
                           "--durability", str(self.durability), "--out", str(out)])
        names = ["comparison.md", "footprint.md", "durability.md", "board.html", "charts/capacity-by-library.tex",
                 "charts/footprint-sizes-by-library.tex"]
        for name in names:
            self.assertEqual((first / name).read_bytes(), (second / name).read_bytes())

    def test_put_latency_chart_is_listed_after_the_comparison_charts_when_the_seed_has_steps(self):
        records = [dict(record, workload_seed=0x4D2A7C91) if "workload_seed" in record else record
                   for record in COMPARISON_RECORDS if record["record_type"] != "comparison_step"]
        records.append({"record_type": "comparison_step", "library": "flashkv", "workload_seed": 0x4D2A7C91,
                        "kind": "put", "step_index": 0, "operation_index": 0, "simulated_time_ns": 10})
        self.write_lines(self.comparison, records)
        out = self.root / "tables"
        status, printed = self.run_main(["--comparison", str(self.comparison), "--out", str(out)])
        self.assertEqual(status, 0)
        self.assertEqual(printed, ["comparison.md", "board.html", *COMPARISON_CHARTS,
                                   "charts/put-latency-by-library.tex"])
        self.assertTrue((out / "charts" / "put-latency-by-library.tex").exists())

    def test_progress_input_writes_its_table_board_part_and_chart(self):
        progress_file = self.root / "progress.jsonl"
        self.write_lines(progress_file, PROGRESS_RECORDS)
        out = self.root / "tables"
        status, printed = self.run_main(["--progress", str(progress_file), "--out", str(out)])
        self.assertEqual(status, 0)
        self.assertEqual(printed, ["progress.md", "board.html", "charts/recovery-progress-by-interruptions.tex"])
        self.assertEqual((out / "progress.md").read_text(encoding="utf-8"),
                         markdown.titled_tables(progress_tables.table_sections(PROGRESS_RECORDS)))
        board = (out / "board.html").read_text(encoding="utf-8")
        self.assertEqual([line for line in board.splitlines() if line.startswith("<h2>")],
                         ["<h2>Recovery progress</h2>"])

    def test_progress_table_follows_the_durability_table_and_its_part_follows_the_other_parts(self):
        progress_file = self.root / "progress.jsonl"
        self.write_lines(progress_file, PROGRESS_RECORDS)
        out = self.root / "tables"
        status, printed = self.run_main(["--comparison", str(self.comparison),
                                         "--footprint", str(self.footprint),
                                         "--durability", str(self.durability),
                                         "--progress", str(progress_file), "--out", str(out)])
        self.assertEqual(status, 0)
        self.assertEqual(printed[:5], ["comparison.md", "footprint.md", "durability.md", "progress.md",
                                       "board.html"])
        board = (out / "board.html").read_text(encoding="utf-8")
        self.assertEqual([line for line in board.splitlines() if line.startswith("<h2>")],
                         ["<h2>Comparison</h2>", "<h2>Footprint</h2>", "<h2>Durability</h2>",
                          "<h2>Recovery progress</h2>"])

    def test_call_without_an_input_is_refused(self):
        with contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit) as refusal:
                run_analysis.main(["--out", str(self.root / "tables")])
        self.assertEqual(refusal.exception.code, 2)
        self.assertFalse((self.root / "tables").exists())


if __name__ == "__main__":
    unittest.main()
