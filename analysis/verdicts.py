"""Derives the explore model of each explore record, the verdict of each store, workload family and model,
the verdict of each rung of each store, the monotonicity of the verdicts and the grade of each store.

The explore models are the graded models, from the most benign to the most hostile:
torn-stable, unstable-read and unsettled-program. The model of a record comes from its value-change
bound and its settling switch only. The mixed-byte and erase-deviation bounds are bounds of the walk, not
models.

A violation counts under its model whatever the bounds of its record. A record counts toward a
no-violation verdict only when its bounds reach the study's: a mixed-byte bound of at least 1, an erase
deviation bound of at least 1 for an erase case, and, for the two unstable models, value-change bounds 1
and 2 both present. Records below the bounds are counted apart and reported as outside them.

The fault-free verdict comes from the uncut run records. The clean-cut verdict comes from the case records of
a clean cut, read from a campaign file, except its nested recovery case, which the nested verdicts report apart
(nested_record_indices). The file's uncut record names the workload family of every case record in it, and the
file's closing record, which the tool writes last, gives the counts that its case records must match before a
clean-cut no-violation verdict is accepted. Neither model has value-change or mixed-byte bounds:
a group violates when a record names a rule, and otherwise has no_violation.

The monotonicity check pairs the verdicts of one store and one workload family along the ladder: a violation under a less
hostile model must not meet no_violation under a more hostile one. Every pair of explore models is checked. The clean cut
is checked against torn-stable only in the families with choose_completed_units, where the walk contains the run with no
completed unit and the byte unchanged, which is the single clean cut. In the other families the completed units of a torn
program come from a seeded driver (harness/scan/src/deferred_case.c, when choose_completed_units is false), so torn-stable
there is not a superset of the clean cut, and the pair is not checked.

A record that names oracle_execution_failed names a store error during a check, a result of the library, and
counts as a violation, like store_error_during_check. The harnesses write store_error_during_check for a store
status during a check and oracle_check_not_run for the oracle's own failures.

A record that names oracle_check_not_run has no verdict: the oracle could not run its check, which says
nothing about the store, so the record is not a violation. A group with no violation and such a record has
the verdict not_measured. A store status during a check is the rule store_error_during_check, a violation.

A rung is one model of the ladder. Its verdict covers the ten study families of STUDY_FAMILIES: a rung for
which one of them has no verdict, or the verdict not_measured, has the verdict not_measured, and no grade is
given above it.

Run as a script, the module reads the records of the given files or directories, prints the verdict
matrix, the verdict of each rung of each store and the grade of each store. It exits with status 1, and
lists the cells, when a violation under a less hostile model meets a no-violation verdict under a more
hostile one, and when a cell is not_measured because a record names oracle_check_not_run.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from records import expand_paths, read_records  # noqa: E402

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
# The ten workload families of the graded study, in the order of scripts/study-cells.sh. Each is the
# tuple of the flags of FAMILY_FIELDS that its workload sets.
STUDY_FAMILIES = (
    (False, False, False, False, False),
    (True, False, False, False, False),
    (False, False, True, False, False),
    (True, False, True, False, False),
    (False, True, False, False, False),
    (True, True, False, False, False),
    (False, True, True, False, False),
    (True, True, True, False, False),
    (False, True, False, True, False),
    (False, True, False, False, True),
)
VERDICT_VIOLATION = "violation"
VERDICT_NO_VIOLATION = "no_violation"
VERDICT_INCOMPLETE = "incomplete"
VERDICT_NOT_MEASURED = "not_measured"
ORACLE_FAILURE_RULE = "oracle_check_not_run"
UNCUT_RECORD_TYPE = "scan_uncut_result"
CASE_RECORD_TYPES = (
    "scan_result",
    "scan_retry_result",
    "scan_preload_result",
    "scan_preload_retry_result",
    "scan_resident_preload_result",
    "scan_resident_preload_retry_result",
    "scan_units_result",
    "scan_units_retry_result",
    "scan_units_preload_result",
    "scan_units_preload_retry_result",
    "scan_collection_preload_result",
    "scan_collection_preload_retry_result",
)
FAULT_FREE_MODEL = "fault-free"
CLEAN_CUT_MODEL = "clean-cut"
UNBOUNDED_MODELS = (FAULT_FREE_MODEL, CLEAN_CUT_MODEL)
CAMPAIGN_END_RECORD_TYPE = "scan_campaign_end"
WEAK_SECTOR_FAULT_MODEL = "weak_sector"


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


def has_completed_units(family):
    """Returns true when the family sets choose_completed_units, so that its torn programs draw their completed
    units from the walk."""
    return family[FAMILY_FIELDS.index("choose_completed_units")]


def oracle_failed(record):
    """Returns true when the record names oracle_check_not_run: the oracle could not run its check, so the
    record has no verdict."""
    return record.get("violation_rule") == ORACLE_FAILURE_RULE


def violates(record):
    """Returns true when the record names a rule of the library or counts a violating run. A record that names
    oracle_check_not_run does not violate."""
    if oracle_failed(record):
        return False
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


def is_case_record(record):
    """Returns true when the record is a case record of a campaign, whatever its fault model."""
    return record.get("record_type") in CASE_RECORD_TYPES


def is_campaign_end_record(record):
    """Returns true when the record is the closing record of a campaign."""
    return record.get("record_type") == CAMPAIGN_END_RECORD_TYPE


def campaign_family(campaign):
    """Returns the workload family of the campaign's uncut record, which names the family of every case record
    in its file. Returns None when the file holds no uncut record, or more than one."""
    uncuts = [record for record in campaign if is_uncut_record(record)]
    if len(uncuts) != 1:
        return None
    return workload_family(uncuts[0])


def campaign_is_closed(campaign):
    """Returns true when the campaign ends with one closing record whose counts match its case records: the
    number of case records, and the number of them that name a rule."""
    ends = [record for record in campaign if is_campaign_end_record(record)]
    if len(ends) != 1:
        return False
    cases = [record for record in campaign if is_case_record(record)]
    violations = sum(1 for record in cases if record.get("violation_rule") is not None)
    return ends[0].get("record_count") == len(cases) and ends[0].get("violation_count") == violations


def nested_record_indices(campaign):
    """Returns the indices of the nested recovery case records of a campaign.

    The scan writes the nested case right after the weak-sector case, and runs that case only in a campaign without
    a cut range and without a retry. So the nested record is the clean-cut case record that follows a weak-sector
    case record. A campaign without such a pair has no nested record, and each of its clean cuts is a single cut."""
    return {
        index + 1
        for index, record in enumerate(campaign[:-1])
        if is_case_record(record)
        and record.get("fault_model") == WEAK_SECTOR_FAULT_MODEL
        and is_clean_cut_record(campaign[index + 1])
    }


def case_record_family(record):
    """Returns the workload family that the record type of a case record names, in the order of
    FAMILY_FIELDS. The type names the retry, the units, the preload, the resident keys and the
    collection; a type that names none of them is the base family."""
    record_type = record.get("record_type", "")
    return (
        "retry" in record_type,
        "preload" in record_type,
        "units" in record_type,
        "resident" in record_type,
        "collection" in record_type,
    )


def unbounded_verdict(records, closed=True):
    """Returns the verdict of a group of records of a model without study bounds: violation when a record of
    the group names a rule of the library. Otherwise not_measured when a record names oracle_check_not_run,
    then no_violation when the group is closed, and incomplete when one of its files has no closing record
    that matches its counts."""
    if any(violates(record) for record in records):
        return VERDICT_VIOLATION
    if any(oracle_failed(record) for record in records):
        return VERDICT_NOT_MEASURED
    if not closed:
        return VERDICT_INCOMPLETE
    return VERDICT_NO_VIOLATION


def group_verdict(records, model, closed=True):
    """Returns the verdict of a group of records of one model: unbounded_verdict for the fault-free and
    clean-cut models, and case_verdict for the explore models."""
    if model in UNBOUNDED_MODELS:
        return unbounded_verdict(records, closed)
    return case_verdict(records, model)


def case_verdict(records, model):
    """Returns the verdict of a group of records of one model.

    violation when a record of the group violates a rule, whatever its bounds. not_measured when no record
    violates and a record names oracle_check_not_run. Otherwise the records that reach the study's bounds
    decide: no_violation when they exist, all are complete, and, for an unstable model, they include the
    value-change bounds 1 and 2. incomplete in every other case."""
    if any(violates(record) for record in records):
        return VERDICT_VIOLATION
    if any(oracle_failed(record) for record in records):
        return VERDICT_NOT_MEASURED
    counted = [record for record in records if reaches_study_bounds(record)]
    if not counted or any(record.get("complete") is not True for record in counted):
        return VERDICT_INCOMPLETE
    if model in UNSTABLE_MODELS:
        if {record.get("max_value_changes") for record in counted} < {1, 2}:
            return VERDICT_INCOMPLETE
    return VERDICT_NO_VIOLATION


def verdict_matrix(campaigns):
    """Returns the verdicts of the campaigns, the count per cell of explore records below the study's bounds,
    and the count of records that belong to no model.

    A campaign is the list of records of one file. The matrix maps (store, workload family, model) to a verdict,
    and a record's store is its library. An uncut record gives the fault-free model. A clean-cut case record gives
    the clean-cut model with the family of its campaign's uncut record; a clean-cut case record of a campaign
    without exactly one uncut record belongs to no model. A clean-cut group has no no-violation verdict while one
    of its campaigns has no closing record that matches its counts."""
    groups = {}
    open_keys = set()
    unclassified = 0
    for campaign in campaigns:
        family = campaign_family(campaign)
        closed = campaign_is_closed(campaign)
        nested = nested_record_indices(campaign)
        for index, record in enumerate(campaign):
            if is_uncut_record(record):
                key = (record["library"], workload_family(record), FAULT_FREE_MODEL)
            elif is_clean_cut_record(record):
                if index in nested:
                    if family is None:
                        unclassified += 1
                    continue
                if family is None:
                    unclassified += 1
                    continue
                key = (record["library"], family, CLEAN_CUT_MODEL)
                if not closed:
                    open_keys.add(key)
            elif is_explore_record(record):
                model = explore_model(record)
                if model is None:
                    unclassified += 1
                    continue
                key = (record["library"], workload_family(record), model)
            else:
                continue
            groups.setdefault(key, []).append(record)
    matrix = {key: group_verdict(group, key[2], key not in open_keys) for key, group in groups.items()}
    outside = {
        key: sum(1 for record in group if is_explore_record(record) and not reaches_study_bounds(record))
        for key, group in groups.items()
    }
    return matrix, outside, unclassified


def nested_verdicts(campaigns):
    """Returns the verdict and the count of the nested recovery case records per store and workload family, as a map
    from (store, family) to (verdict, count). A group is violation when a record names a rule, no_violation when all
    its campaigns are closed, and incomplete otherwise. A nested record of a campaign without a workload family is
    not attributed."""
    groups = {}
    open_keys = set()
    for campaign in campaigns:
        family = campaign_family(campaign)
        if family is None:
            continue
        closed = campaign_is_closed(campaign)
        for index in nested_record_indices(campaign):
            key = (campaign[index]["library"], family)
            groups.setdefault(key, []).append(campaign[index])
            if not closed:
                open_keys.add(key)
    return {
        key: (unbounded_verdict(group, key not in open_keys), len(group))
        for key, group in groups.items()
    }


def nested_lines(nested):
    """Returns one line per store and workload family of the nested verdicts, in name and family order, with the
    verdict and the count of the nested cases."""
    return [
        f"nested\t{store}\t{format_family(family)}\t{verdict}\tcases={count}"
        for (store, family), (verdict, count) in sorted(nested.items())
    ]


def monotonicity_pairs(family):
    """Returns the pairs of models (less hostile, more hostile) whose verdicts must not cross in the family: every
    pair of explore models, and the clean cut with torn-stable when the family sets choose_completed_units."""
    pairs = [(lower, upper) for index, lower in enumerate(EXPLORE_MODELS) for upper in EXPLORE_MODELS[index + 1 :]]
    if has_completed_units(family):
        pairs.insert(0, (CLEAN_CUT_MODEL, EXPLORE_MODELS[0]))
    return pairs


def monotonicity_errors(matrix):
    """Returns the cells where a violation under a less hostile model meets no-violation under a more hostile one,
    for each pair of monotonicity_pairs. Each cell is (store, workload family, less hostile model, more hostile model)."""
    errors = []
    cells = sorted({(store, family) for store, family, _ in matrix})
    for store, family in cells:
        for lower, upper in monotonicity_pairs(family):
            if (
                matrix.get((store, family, lower)) == VERDICT_VIOLATION
                and matrix.get((store, family, upper)) == VERDICT_NO_VIOLATION
            ):
                errors.append((store, family, lower, upper))
    return errors


def rung_verdict(matrix, store, model):
    """Returns the verdict of the rung of the model for the store over the ten study families: not_measured
    while one of them has no verdict for the model or has the verdict not_measured, violation when one
    violates, incomplete when one is incomplete, and no_violation when every family has no_violation."""
    verdicts_of_rung = [matrix.get((store, family, model)) for family in STUDY_FAMILIES]
    if any(verdict in (None, VERDICT_NOT_MEASURED) for verdict in verdicts_of_rung):
        return VERDICT_NOT_MEASURED
    if VERDICT_VIOLATION in verdicts_of_rung:
        return VERDICT_VIOLATION
    if VERDICT_INCOMPLETE in verdicts_of_rung:
        return VERDICT_INCOMPLETE
    return VERDICT_NO_VIOLATION


def grade_of_store(matrix, store):
    """Returns the grade of the store: the most hostile model of the ladder up to which every rung has
    no_violation. A rung whose verdict is not_measured, or that has a violation or an incomplete verdict, stops the
    ladder, so no grade is given above it."""
    grade = None
    for model in LADDER:
        if rung_verdict(matrix, store, model) != VERDICT_NO_VIOLATION:
            break
        grade = model
    return grade


def not_measured_cells(matrix):
    """Returns the cells (store, workload family, model) of the matrix whose verdict is not_measured, in
    order."""
    return sorted(key for key, verdict in matrix.items() if verdict == VERDICT_NOT_MEASURED)


def rung_lines(matrix):
    """Returns one line per store and rung of the matrix, in name order and ladder order, with the verdict of
    the rung or not_measured."""
    return [
        f"rung\t{store}\t{model}\t{rung_verdict(matrix, store, model)}"
        for store in sorted({store for store, _, _ in matrix})
        for model in LADDER
    ]


def grade_lines(matrix):
    """Returns one line per store of the matrix, in name order, with the grade of the store or none."""
    return [
        f"grade\t{store}\t{grade_of_store(matrix, store) or 'none'}"
        for store in sorted({store for store, _, _ in matrix})
    ]


def format_family(family):
    """Returns the workload family as the names of its set fields, or plain for none."""
    names = [field for field, flag in zip(FAMILY_FIELDS, family) if flag]
    return "+".join(names) if names else "plain"


def main(argv):
    """Prints the verdict matrix of the records of the paths, and returns the exit status."""
    if len(argv) < 2:
        print("Usage: verdicts.py <records.jsonl or directory>...", file=sys.stderr)
        return 2
    campaigns = [read_records([str(path)]) for path in expand_paths(argv[1:])]
    matrix, outside, unclassified = verdict_matrix(campaigns)
    for (store, family, model), verdict in sorted(matrix.items()):
        print(
            f"{store}\t{format_family(family)}\t{model}\t{verdict}\toutside_bounds={outside[(store, family, model)]}"
        )
    for line in nested_lines(nested_verdicts(campaigns)):
        print(line)
    for line in rung_lines(matrix):
        print(line)
    for line in grade_lines(matrix):
        print(line)
    print(f"unclassified_records={unclassified}")
    errors = monotonicity_errors(matrix)
    for store, family, lower, upper in errors:
        print(
            f"monotonicity_error\t{store}\t{format_family(family)}\t{lower}\t{upper}",
            file=sys.stderr,
        )
    failed = not_measured_cells(matrix)
    for store, family, model in failed:
        print(f"{ORACLE_FAILURE_RULE}\t{store}\t{format_family(family)}\t{model}", file=sys.stderr)
    return 1 if errors or failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
