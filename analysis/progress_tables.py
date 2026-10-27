"""Tables of the recovery progress, from the comparison_recovery_progress records. Each record compares a recovery
that power cuts interrupt, a number of times before a final recovery, with a reference recovery of the same cut
that nothing interrupts. The whole work is the work of the interrupted recoveries and of the final one. A ratio is
given in thousandths of the reference work and rounded down, and a mean rounds down, so the tables hold integers."""

import libraries
import records
import summary

PROGRESS_RECORD_TYPE = "comparison_recovery_progress"
THOUSANDTHS = 1000
LIBRARY_HEADERS = ["library", "records", "median reference work", "records with final work below reference",
                   "records with final work equal to reference", "records with final work above reference",
                   "records finished within the budget", "records with extra erases above zero",
                   "most extra erases"]
INTERRUPTION_HEADERS = ["library", "interruption count", "records", "mean final work per thousand of reference",
                        "largest final work per thousand of reference",
                        "mean whole work per thousand of reference", "most extra erases"]


def reference_operations(record):
    """Returns the flash operations of the reference recovery of the record."""
    return record["reference_work"]["operation_count"]


def final_operations(record):
    """Returns the flash operations of the final recovery of the record."""
    return record["final_work"]["operation_count"]


def whole_operations(record):
    """Returns the flash operations of the interrupted recoveries and of the final recovery of the record."""
    return record["interrupted_work"]["operation_count"] + record["final_work"]["operation_count"]


def extra_erases(record):
    """Returns the erases of the interrupted and the final recoveries beyond the erases of the reference
    recovery."""
    return (record["interrupted_work"]["erase_count"] + record["final_work"]["erase_count"]
            - record["reference_work"]["erase_count"])


def thousandths(part, whole):
    """Returns the part in thousandths of the whole, rounded down. A whole of zero raises a ValueError."""
    if whole == 0:
        raise ValueError("the reference recovery has no flash operations")
    return THOUSANDTHS * part // whole


def library_groups(all_records):
    """Returns the progress records of each library, as (library, records) pairs in the table order."""
    progress = records.select(all_records, PROGRESS_RECORD_TYPE)
    names = sorted({record["library"] for record in progress}, key=libraries.order)
    return [(name, [record for record in progress if record["library"] == name]) for name in names]


def library_row(name, group):
    """Returns the row of one library: its records, the median of the reference work, the counts of the records
    whose final work is below, equal to or above the reference work, the records finished within the budget, the
    records with extra erases and the most extra erases."""
    reference = [reference_operations(record) for record in group]
    final = [final_operations(record) for record in group]
    extras = [extra_erases(record) for record in group]
    return [name, len(group), summary.median_floor(reference),
            sum(1 for ref, fin in zip(reference, final) if fin < ref),
            sum(1 for ref, fin in zip(reference, final) if fin == ref),
            sum(1 for ref, fin in zip(reference, final) if fin > ref),
            sum(1 for record in group if record["finished_within_budget"]),
            sum(1 for extra in extras if extra > 0),
            max(extras)]


def interruption_rows(name, group):
    """Returns one row per interruption count of the library, in ascending order of the count: the records, the
    mean and the largest final work per thousand of the reference work, the mean whole work per thousand of the
    reference work and the most extra erases."""
    rows = []
    for count in sorted({record["interruption_count"] for record in group}):
        part = [record for record in group if record["interruption_count"] == count]
        finals = [thousandths(final_operations(record), reference_operations(record)) for record in part]
        wholes = [thousandths(whole_operations(record), reference_operations(record)) for record in part]
        rows.append([name, count, len(part), summary.mean_floor(finals), max(finals),
                     summary.mean_floor(wholes), max(extra_erases(record) for record in part)])
    return rows


def count_rows(all_records):
    """Returns the rows of the count table: one row per library and interruption count, in the table order."""
    return [row for name, group in library_groups(all_records) for row in interruption_rows(name, group)]


def table_sections(all_records):
    """Returns the recovery progress tables as (title, headers, rows) triples, computed from the progress records of
    the libraries in the table order. The library table has one row per library, and the count table one row per
    library and interruption count."""
    return [
        ("Recovery progress by library", LIBRARY_HEADERS,
         [library_row(name, group) for name, group in library_groups(all_records)]),
        ("Recovery progress by count of interrupted recoveries", INTERRUPTION_HEADERS, count_rows(all_records)),
    ]
