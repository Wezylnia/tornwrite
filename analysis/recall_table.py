"""Classifies each defect of the recall run by its rows and prints the recall table.

A row reaches a defect when its records at the defect's cut name a violation: the exploration when a run of
the cut violated a rule, the per-byte sampling when a sample of the cut violated a rule, the per-bit eager row
when a per-bit sample of the cut violated a rule, and the native eager campaign when a case at the cut names a
rule. A row that does not reach the defect misses it, and the table gives the reason. A failed tool, and a
sample count that differs from the exploration's run count, are errors and are not counted as misses.

The per-bit eager row is the per-bit tear model, a model of its own: it draws each bit of the interrupted
program at the cut, and it differs in its model from the cell whose exploration runs beside it. The native
columns count the cases of the eager campaign at the cut, as a count of their own. run_scan takes no settle
word, so the native cases run with the settle switch off, which the native_settle column states.

Usage: recall_table.py <runs.tsv>

The runs file has one line per defect, written by scripts/recall-run.sh. Its file columns are paths relative
to the directory of the runs file. The table is printed with a header line.
"""

import csv
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from records import read_records  # noqa: E402
from verdicts import is_case_record, is_explore_record  # noqa: E402

COLUMNS = (
    "defect",
    "tree",
    "library",
    "family",
    "cut_kind",
    "cut_operation_index",
    "cell",
    "exploration",
    "exploration_runs",
    "exploration_reason",
    "sampling",
    "sampling_samples",
    "sampling_reason",
    "eager_per_bit",
    "eager_per_bit_samples",
    "eager_per_bit_reason",
    "native_settle",
    "native",
    "native_cases",
    "native_reason",
)
TOOL_OK = "ok"
SAMPLE_RECORD_TYPE = "sample_result"
# The settle switch of the native eager campaign. run_scan takes no settle word, and its cases never set the switch.
NATIVE_SETTLE_SWITCH = "settle off"


def classify_exploration(state, records, cut):
    """Returns (result, runs, reason) of the exploration at a cut. The result is reached, missed or error."""
    if state != TOOL_OK:
        return ("error", 0, f"exploration {state}")
    at_cut = [record for record in records if is_explore_record(record) and record.get("cut_operation_index") == cut]
    if not at_cut:
        return ("missed", 0, "no record at the cut")
    record = at_cut[0]
    runs = record["run_count"]
    if record.get("violating_run_count", 0) > 0:
        return ("reached", runs, record.get("violation_rule") or "unnamed rule")
    if record.get("complete") is not True:
        return ("missed", runs, f"incomplete at the run limit after {runs} runs")
    return ("missed", runs, f"no violation in {runs} runs, complete")


def classify_sampling(state, records, cut, exploration_runs):
    """Returns (result, samples, reason) of the sampling at a cut, whose sample count must equal the run count
    of the exploration at the same cut."""
    if state != TOOL_OK:
        return ("error", 0, f"sampling {state}")
    at_cut = [
        record
        for record in records
        if record.get("record_type") == SAMPLE_RECORD_TYPE and record.get("cut_operation_index") == cut
    ]
    if not at_cut:
        return ("missed", 0, "no sample record at the cut")
    record = at_cut[0]
    samples = record["sample_count"]
    if samples != exploration_runs:
        return ("error", samples, f"sample count differs from the exploration runs ({exploration_runs})")
    if record.get("violating_sample_count", 0) > 0:
        return ("reached", samples, record.get("violation_rule") or "unnamed rule")
    return ("missed", samples, f"no violating sample in {samples} samples")


def classify_eager(state, records, cut):
    """Returns (result, cases, reason) of the native eager campaign at a cut: the number of case records at the cut."""
    if state != TOOL_OK:
        return ("error", 0, f"eager campaign {state}")
    at_cut = [record for record in records if is_case_record(record) and record.get("cut_operation_index") == cut]
    if not at_cut:
        return ("missed", 0, "no case at the cut")
    named = [record for record in at_cut if record.get("violation_rule") is not None]
    if named:
        return ("reached", len(at_cut), named[0]["violation_rule"])
    return ("missed", len(at_cut), f"no violation in {len(at_cut)} cases")


def main(argv):
    """Prints the recall table of the runs file named in argv, and returns the exit status."""
    if len(argv) != 2:
        print("Usage: recall_table.py <runs.tsv>", file=sys.stderr)
        return 2
    runs_path = Path(argv[1])
    base = runs_path.parent
    with runs_path.open(encoding="utf-8", newline="") as stream:
        rows = list(csv.DictReader(stream, delimiter="\t"))
    loaded = {}

    def records_of(relative):
        """Returns the records of a file of the runs, read once; a missing file has none."""
        if relative not in loaded:
            path = base / relative
            loaded[relative] = read_records([str(path)]) if path.is_file() else []
        return loaded[relative]

    print("\t".join(COLUMNS))
    for row in rows:
        cut = int(row["cut_operation_index"])
        exploration = classify_exploration(row["exploration_state"], records_of(row["exploration_file"]), cut)
        sampling = classify_sampling(
            row["sampling_state"], records_of(row["sampling_file"]), cut, exploration[1]
        )
        eager_per_bit = classify_sampling(
            row["eager_state"], records_of(row["eager_file"]), cut, exploration[1]
        )
        native = classify_eager(row["native_state"], records_of(row["native_file"]), cut)
        fields = [
            row["defect"],
            row["tree"],
            row["library"],
            row["family"],
            row["cut_kind"],
            row["cut_operation_index"],
            row["cell"],
            *exploration,
            *sampling,
            *eager_per_bit,
            NATIVE_SETTLE_SWITCH,
            *native,
        ]
        print("\t".join(str(field) for field in fields))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
