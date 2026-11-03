"""The command line of the analysis. It reads the raw records of the comparison and writes the tables, the results
board and the charts. Each input is optional, and each input that is given writes its table: comparison.md for the
comparison records, footprint.md for the footprint records, durability.md for the durability records and progress.md
for the recovery progress records. The board, board.html, is one static HTML page with the tables of the inputs that
were given, each input as a part. Each input also writes its charts, as pgfplots figures in the charts directory. The
output holds no timestamps, so two runs over the same records write the same bytes."""

import argparse
import sys
from pathlib import Path

import charts
import comparison_tables
import durability_tables
import footprint_tables
import markdown
import progress_tables
import records
import results_board


def write_file(out, name, text):
    """Writes the text as the file name in the output directory, and returns the name."""
    (out / name).write_text(text, encoding="utf-8", newline="\n")
    return name


def build(comparison, footprint, durability, progress, out):
    """Writes the tables, the board and the charts of the given inputs into the output directory. Returns the names
    of the files written: the tables in the order comparison, footprint, durability and progress, the board, then
    the charts."""
    out.mkdir(parents=True, exist_ok=True)
    written = []
    figures = []
    parts = []
    if comparison:
        comparison_records = records.read_records(comparison)
        sections = comparison_tables.table_sections(comparison_records)
        written.append(write_file(out, "comparison.md", markdown.titled_tables(sections)))
        parts.append(("Comparison", sections))
        figures.extend(charts.comparison_figures(
            comparison_tables.comparison_rows(comparison_records)))
        figures.extend(charts.latency_figures(records.select(comparison_records, "comparison_step"),
                                              comparison_tables.bound_times(comparison_records)))
    if footprint:
        footprint_records = records.read_records(footprint)
        sections = footprint_tables.table_sections(footprint_records)
        written.append(write_file(out, "footprint.md", footprint_tables.render_sections(sections)))
        parts.append(("Footprint", sections))
        figures.append(charts.footprint_figure(
            footprint_tables.table_rows(records.select(footprint_records, "footprint_result"))))
    if durability:
        durability_records = records.read_records(durability)
        sections = durability_tables.table_sections(durability_records)
        written.append(write_file(out, "durability.md", markdown.titled_tables(sections)))
        parts.append(("Durability", sections))
        figures.append(charts.scan_figure(durability_tables.scan_rows(
            durability_tables.records_of_family(durability_records, "scan"))))
    if progress:
        progress_records = records.read_records(progress)
        sections = progress_tables.table_sections(progress_records)
        written.append(write_file(out, "progress.md", markdown.titled_tables(sections)))
        parts.append(("Recovery progress", sections))
        figure = charts.progress_figure(progress_tables.count_rows(progress_records))
        if figure is not None:
            figures.append(figure)
    written.append(write_file(out, "board.html", results_board.render_board(parts)))
    names = charts.write_figures(out / "charts", figures)
    return written + [f"charts/{name}" for name in names]


def parse_arguments(argv):
    """Returns the arguments of the command line. A call without any input is refused."""
    parser = argparse.ArgumentParser(description="Writes the analysis tables and charts from the raw records.")
    parser.add_argument("--comparison", nargs="+", metavar="PATH",
                        help="comparison records: files or directories of JSON Lines")
    parser.add_argument("--footprint", nargs="+", metavar="PATH",
                        help="footprint records: files or directories of JSON Lines")
    parser.add_argument("--durability", nargs="+", metavar="PATH",
                        help="durability records: files or directories of JSON Lines")
    parser.add_argument("--progress", nargs="+", metavar="PATH",
                        help="recovery progress records: files or directories of JSON Lines")
    parser.add_argument("--out", required=True, metavar="DIR", help="directory that receives the output")
    arguments = parser.parse_args(argv)
    if not (arguments.comparison or arguments.footprint or arguments.durability or arguments.progress):
        parser.error("give at least one of --comparison, --footprint, --durability and --progress")
    return arguments


def main(argv=None):
    """Writes the tables and the charts of the given inputs, prints the names of the files, and returns 0."""
    arguments = parse_arguments(argv)
    for name in build(arguments.comparison, arguments.footprint, arguments.durability,
                      arguments.progress, Path(arguments.out)):
        print(name)
    return 0


if __name__ == "__main__":
    sys.exit(main())
