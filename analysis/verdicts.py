"""Derives the explore model of each explore record, the verdict of each store, workload family and model,
the monotonicity of the verdicts and the grade of each store.

The explore models are the graded models, from the most benign to the most hostile:
torn-stable, unstable-read and unsettled-program. The model of a record comes from its value-change
bound and its settling switch only. The mixed-byte and erase-deviation bounds are bounds of the walk, not
models.

A violation counts under its model whatever the bounds of its record. A record counts toward a
no-violation verdict only when its bounds reach the study's: a mixed-byte bound of at least 1, an erase
deviation bound of at least 1 for an erase case, and, for the two unstable models, value-change bounds 1
and 2 both present. Records below the bounds are counted apart and reported as outside them.

The fault-free verdict comes from the uncut run records, and the clean-cut verdict from the case records of a
clean cut. Each is keyed by the family its record names: an uncut record names all five flags, while a case
record names only the retry, the preload and the resident keys through its record type, so a case record
never reaches a family with units or collection. Neither model has value-change or mixed-byte bounds: a group
violates when a record names a rule, and otherwise has no_violation.

Run as a script, the module reads the records of the given files or directories and prints the verdict
matrix. It exits with status 1, and lists the cells, when a violation under a less hostile model meets a
no-violation verdict under a more hostile one.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from records import read_records  # noqa: E402

LADDER = ("fault-free", "clean-cut", "torn-stable", "unstable-read", "unsettled-program")
EXPLORE_MODELS = ("torn-stable", "unstable-read", "unsettled-program")
UNSTABLE_MODELS = ("unstable-read", "unsettled-program")
STUDY_MIXED_BYTES = 1
STUDY_ERASE_DEVIATIONS = 1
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
UNCUT_RECORD_TYPE = "scan_uncut_result"
CASE_RECORD_TYPES = (
    "scan_result",
    "scan_retry_result",
    "scan_preload_result",
    "scan_preload_retry_result",
    "scan_resident_preload_result",
    "scan_resident_preload_retry_result",
)
FAULT_FREE_MODEL = "fault-free"
CLEAN_CUT_MODEL = "clean-cut"
UNBOUNDED_MODELS = (FAULT_FREE_MODEL, CLEAN_CUT_MODEL)


def is_explore_record(record):
    """Returns true when the record is an exploration record, whatever its words."""
    return str(record.get("record_type", "")).startswith("explore_")


def explore_model(record):
    """Returns the explore model of the record from its value-change bound and its settling switch, or
    None when the two do not place it in one of the models.

    The value-change bound is 0 for torn-stable, and 1 or 2 for the two others; the settling switch
    tells unstable-read from unsettled-program."""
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


def violates(record):
    """Returns true when the record names an oracle rule or counts a violating run."""
    return record.get("violation_rule") is not None or record.get("violating_run_count", 0) > 0


def reaches_study_bounds(record):
    """Returns true when the record's bounds reach the study's: the mixed-byte bound, and the erase
    deviation bound for an erase case."""
    if record.get("max_mixed_bytes", 0) < STUDY_MIXED_BYTES:
        return False
    if record.get("cut_kind") == "erase" and record.get("max_erase_deviations", 0) < STUDY_ERASE_DEVIATIONS:
        return False
    return True


def is_uncut_record(record):
    """Returns true when the record is the uncut run of a campaign."""
    return record.get("record_type") == UNCUT_RECORD_TYPE


def is_clean_cut_record(record):
    """Returns true when the record is a case record of a clean cut, whatever its family."""
    return record.get("record_type") in CASE_RECORD_TYPES and record.get("fault_model") == "clean_cut"


def case_record_family(record):
    """Returns the workload family that the record type of a case record names, in the order of
    FAMILY_FIELDS. The type names the retry, the preload and the resident keys; a case record names
    neither units nor collection, so both are false."""
    record_type = record.get("record_type", "")
    return ("retry" in record_type, "preload" in record_type, False, "resident" in record_type, False)


def unbounded_verdict(records):
    """Returns the verdict of a group of records of a model without study bounds: violation when a record
    of the group names a rule, and no_violation otherwise."""
    if any(violates(record) for record in records):
        return VERDICT_VIOLATION
    return VERDICT_NO_VIOLATION


def group_verdict(records, model):
    """Returns the verdict of a group of records of one model: unbounded_verdict for the fault-free and
    clean-cut models, and case_verdict for the explore models."""
    if model in UNBOUNDED_MODELS:
        return unbounded_verdict(records)
    return case_verdict(records, model)


def case_verdict(records, model):
    """Returns the verdict of a group of records of one model.

    violation when a record of the group violates a rule, whatever its bounds. Otherwise the records that
    reach the study's bounds decide: no_violation when they exist, all are complete, and, for an unstable
    model, they include the value-change bounds 1 and 2. incomplete in every other case."""
    if any(violates(record) for record in records):
        return VERDICT_VIOLATION
    counted = [record for record in records if reaches_study_bounds(record)]
    if not counted or any(record.get("complete") is not True for record in counted):
        return VERDICT_INCOMPLETE
    if model in UNSTABLE_MODELS:
        if {record.get("max_value_changes") for record in counted} < {1, 2}:
            return VERDICT_INCOMPLETE
    return VERDICT_NO_VIOLATION


def verdict_matrix(records):
    """Returns the verdicts of the records, the count per cell of explore records below the study's bounds,
    and the count of explore records that belong to no model.

    The matrix maps (store, workload family, model) to a verdict. A record's store is its library. An uncut
    record gives the fault-free model, and a clean-cut case record gives the clean-cut model; each takes its
    family from the record itself."""
    groups = {}
    unclassified = 0
    for record in records:
        if is_uncut_record(record):
            key = (record["library"], workload_family(record), FAULT_FREE_MODEL)
        elif is_clean_cut_record(record):
            key = (record["library"], case_record_family(record), CLEAN_CUT_MODEL)
        elif is_explore_record(record):
            model = explore_model(record)
            if model is None:
                unclassified += 1
                continue
            key = (record["library"], workload_family(record), model)
        else:
            continue
        groups.setdefault(key, []).append(record)
    matrix = {key: group_verdict(group, key[2]) for key, group in groups.items()}
    outside = {
        key: sum(1 for record in group if is_explore_record(record) and not reaches_study_bounds(record))
        for key, group in groups.items()
    }
    return matrix, outside, unclassified


def monotonicity_errors(matrix):
    """Returns the cells where a violation under a less hostile explore model meets no-violation under a
    more hostile one. Each cell is (store, workload family, less hostile model, more hostile model)."""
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


def grade_of_store(matrix, store):
    """Returns the grade of the store: the most hostile model of the ladder for which every workload
    family has no_violation, and every model below it has no_violation too. A missing verdict or a
    violation stops the ladder, so a violation in an uncut run leaves no grade."""
    families = {family for name, family, _ in matrix if name == store}
    grade = None
    for model in LADDER:
        if not families or not all(
            matrix.get((store, family, model)) == VERDICT_NO_VIOLATION for family in families
        ):
            break
        grade = model
    return grade


def format_family(family):
    """Returns the workload family as the names of its set fields, or plain for none."""
    names = [field for field, flag in zip(FAMILY_FIELDS, family) if flag]
    return "+".join(names) if names else "plain"


def main(argv):
    """Prints the verdict matrix of the records of the paths, and returns the exit status."""
    if len(argv) < 2:
        print("Usage: verdicts.py <records.jsonl or directory>...", file=sys.stderr)
        return 2
    matrix, outside, unclassified = verdict_matrix(read_records(argv[1:]))
    for (store, family, model), verdict in sorted(matrix.items()):
        print(
            f"{store}\t{format_family(family)}\t{model}\t{verdict}\toutside_bounds={outside[(store, family, model)]}"
        )
    print(f"unclassified_records={unclassified}")
    errors = monotonicity_errors(matrix)
    for store, family, lower, upper in errors:
        print(
            f"monotonicity_error\t{store}\t{format_family(family)}\t{lower}\t{upper}",
            file=sys.stderr,
        )
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
