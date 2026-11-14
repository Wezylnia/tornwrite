"""Derives the explore model of each explore record and the verdict of each store, workload family and
model, and checks that the verdicts are monotone in the model.

The explore models are the graded models, from the most benign to the most hostile:
torn-stable, unstable-read and unsettled-program. A record is classified by its value-change bound and
its settling switch. A record that states a mixed-byte bound or an erase-deviation bound above zero
belongs to none of them, and it is counted apart.

Run as a script, the module reads the records of the given files or directories and prints the verdict
matrix. It exits with status 1, and lists the cells, when a violation under a less hostile model meets
a no-violation verdict under a more hostile one.
"""

import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from records import read_records  # noqa: E402

EXPLORE_MODELS = ("torn-stable", "unstable-read", "unsettled-program")
FAMILY_FIELDS = (
    "retry_interrupted_update",
    "preload_before_update",
    "choose_completed_units",
    "resident_keys",
    "preload_collection",
)
VERDICT_VIOLATION = "violation"
VERDICT_NO_VIOLATION = "no_violation"
VERDICT_INCOMPLETE = "incomplete"


def is_explore_record(record):
    """Returns true when the record is an exploration record, whatever its words."""
    return str(record.get("record_type", "")).startswith("explore_")


def explore_model(record):
    """Returns the explore model of the record, or None when the record belongs to none of them.

    The value-change bound is 0 for torn-stable, and 1 or 2 for the two others; the settling switch
    tells unstable-read from unsettled-program."""
    if record.get("max_mixed_bytes", 0) != 0 or record.get("max_erase_deviations", 0) != 0:
        return None
    changes = record.get("max_value_changes")
    settles = record.get("program_settles_unstable_bits", False)
    if changes == 0 and settles:
        return "torn-stable"
    if changes in (1, 2) and settles:
        return "unstable-read"
    if changes in (1, 2) and not settles:
        return "unsettled-program"
    return None


def workload_family(record):
    """Returns the workload family of the record: the values of the fields that name its workload."""
    return tuple(bool(record.get(field, False)) for field in FAMILY_FIELDS)


def case_verdict(records):
    """Returns the verdict of a group of records of one model: violation when a record names a rule,
    no_violation when every record is complete, and incomplete otherwise."""
    if any(record.get("violation_rule") is not None for record in records):
        return VERDICT_VIOLATION
    if all(record.get("complete") is True for record in records):
        return VERDICT_NO_VIOLATION
    return VERDICT_INCOMPLETE


def verdict_matrix(records):
    """Returns the verdicts of the explore records, and the count of those that belong to no model.

    The matrix maps (store, workload family, model) to a verdict. A record's store is its library."""
    groups = {}
    unclassified = 0
    for record in records:
        if not is_explore_record(record):
            continue
        model = explore_model(record)
        if model is None:
            unclassified += 1
            continue
        key = (record["library"], workload_family(record), model)
        groups.setdefault(key, []).append(record)
    matrix = {key: case_verdict(group) for key, group in groups.items()}
    return matrix, unclassified


def monotonicity_errors(matrix):
    """Returns the cells where a violation under a less hostile model meets no_violation under a more
    hostile one. Each cell is (store, workload family, less hostile model, more hostile model)."""
    errors = []
    cells = sorted({(store, family) for store, family, _ in matrix})
    for store, family in cells:
        for index, lower in enumerate(EXPLORE_MODELS):
            for upper in EXPLORE_MODELS[index + 1 :]:
                if (
                    matrix.get((store, family, lower)) == VERDICT_VIOLATION
                    and matrix.get((store, family, upper)) == VERDICT_NO_VIOLATION
                ):
                    errors.append((store, family, lower, upper))
    return errors


def format_family(family):
    """Returns the workload family as the names of its set fields, or plain for none."""
    names = [field for field, flag in zip(FAMILY_FIELDS, family) if flag]
    return "+".join(names) if names else "plain"


def main(argv):
    """Prints the verdict matrix of the records of the paths, and returns the exit status."""
    if len(argv) < 2:
        print("Usage: verdicts.py <records.jsonl or directory>...", file=sys.stderr)
        return 2
    matrix, unclassified = verdict_matrix(read_records(argv[1:]))
    for (store, family, model), verdict in sorted(matrix.items()):
        print(f"{store}\t{format_family(family)}\t{model}\t{verdict}")
    print(f"unclassified_records={unclassified}")
    counts = Counter(matrix.values())
    print("verdicts=" + ",".join(f"{name}:{counts[name]}" for name in sorted(counts)))
    errors = monotonicity_errors(matrix)
    for store, family, lower, upper in errors:
        print(
            f"monotonicity_error\t{store}\t{format_family(family)}\t{lower}\t{upper}",
            file=sys.stderr,
        )
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
