"""Tables of the cross-library comparison. A measure of a library has a pooled value, computed over all the
records of the library, and the minimum, median and maximum of its values in the seeds. The capacity and the
flashkv bound have one value per library, so they have no spread. Every number is an integer, and an
operation that a library does not run is written as null."""

from collections import defaultdict

import libraries
import records
import summary

BYTES_PER_MIB = 1048576
MILLI = 1000
OPERATION_KINDS = ("get", "put", "delete", "restart")
BOUND_OPERATIONS = ("write", "close", "open", "open_any_content")
BOUND_KEYS = ("erase_count", "program_count", "program_bytes", "read_count", "read_bytes")
BOUND_SCHEMA_VERSION = 2
KV_STATUS_NAMES = {0: "OK", -1: "NOT_FOUND", -2: "INVALID_ARGUMENT", -3: "BUFFER_TOO_SMALL",
                   -4: "NO_SPACE", -5: "IO_ERROR", -6: "NO_MEMORY"}
SPREAD_HEADERS = ["library", "measure", "pooled", "seed minimum", "seed median", "seed maximum"]
CAPACITY_HEADERS = ["library", "key cap", "keys stored", "refusal", "key limit", "usable bytes"]
BOUND_HEADERS = ["operation", "run", "erase bound", "erase observed", "program bound",
                 "program observed", "program bytes bound", "program bytes observed", "read bound",
                 "read observed", "read bytes bound", "read bytes observed", "within bound"]


def max_or_none(values):
    """Returns the largest of the values, or None when there are none."""
    return max(values) if values else None


def by_seed(seeded_records):
    """Returns the lists of records that share a workload seed, in seed order."""
    groups = defaultdict(list)
    for record in seeded_records:
        groups[record["workload_seed"]].append(record)
    return [groups[seed] for seed in sorted(groups)]


def measure_row(library, measure, pooled, seed_values):
    """Returns the row of one measure: its pooled value, and the minimum, median and maximum of the seed
    values that are not null."""
    values = [value for value in seed_values if value is not None]
    minimum, median, maximum = summary.spread(values) or (None, None, None)
    return [library, measure, pooled, minimum, median, maximum]


def latency_rows(library, steps):
    """Returns the mean, the 99th percentile and the worst simulated time of each operation kind."""
    pooled = defaultdict(list)
    for step in steps:
        pooled[step["kind"]].append(step["simulated_time_ns"])
    groups = by_seed(steps)
    rows = []
    for kind in OPERATION_KINDS:
        per_seed = [[step["simulated_time_ns"] for step in group if step["kind"] == kind]
                    for group in groups]
        rows.append(measure_row(library, f"{kind} mean (ns)", summary.mean_floor(pooled[kind]),
                                [summary.mean_floor(values) for values in per_seed]))
        rows.append(measure_row(library, f"{kind} p99 (ns)", summary.nearest_rank(pooled[kind]),
                                [summary.nearest_rank(values) for values in per_seed]))
        rows.append(measure_row(library, f"{kind} worst (ns)", max_or_none(pooled[kind]),
                                [max_or_none(values) for values in per_seed]))
    return rows


def recovery_rows(library, recoveries):
    """Returns the mean and the worst recovery time, the mean and the worst recovery operations, the worst
    recovery read bytes, and the mount failures, over the cut positions of the seeds."""
    groups = by_seed(recoveries)
    times = [record["recovery_simulated_time_ns"] for record in recoveries]
    operations = [record["recovery_operation_count"] for record in recoveries]
    read_bytes = [record["recovery_read_bytes"] for record in recoveries]
    failures = [1 if record["mount_status"] != 0 else 0 for record in recoveries]
    time_seeds = [[record["recovery_simulated_time_ns"] for record in group] for group in groups]
    operation_seeds = [[record["recovery_operation_count"] for record in group] for group in groups]
    read_seeds = [[record["recovery_read_bytes"] for record in group] for group in groups]
    failure_seeds = [[1 if record["mount_status"] != 0 else 0 for record in group] for group in groups]
    return [
        measure_row(library, "recovery time mean (ns)", summary.mean_floor(times),
                    [summary.mean_floor(values) for values in time_seeds]),
        measure_row(library, "recovery time worst (ns)", max_or_none(times),
                    [max_or_none(values) for values in time_seeds]),
        measure_row(library, "recovery operations mean", summary.mean_floor(operations),
                    [summary.mean_floor(values) for values in operation_seeds]),
        measure_row(library, "recovery operations worst", max_or_none(operations),
                    [max_or_none(values) for values in operation_seeds]),
        measure_row(library, "recovery read bytes worst", max_or_none(read_bytes),
                    [max_or_none(values) for values in read_seeds]),
        measure_row(library, "mount failures (count)", sum(failures),
                    [sum(values) for values in failure_seeds]),
    ]


def lifetime_rows(library, runs, wears):
    """Returns the lifetime in user bytes: the endurance times the payload, divided by the largest erase count
    of a sector. The pooled value leaves out the seeds without erases, and the spread takes the seeds with
    erases. Runs and wear records must cover the same seeds."""
    run_by_seed = {run["workload_seed"]: run for run in runs}
    wear_by_seed = {wear["workload_seed"]: wear for wear in wears}
    if sorted(run_by_seed) != sorted(wear_by_seed):
        raise ValueError(f"{library}: the run and wear records cover different seeds")
    endurances = {wear["endurance_erases"] for wear in wears}
    if len(endurances) != 1:
        raise ValueError(f"{library}: the wear records differ in their endurance")
    (endurance,) = endurances
    per_seed = []
    erased = []
    for seed in sorted(run_by_seed):
        payload = run_by_seed[seed]["payload_bytes"]
        largest = wear_by_seed[seed]["max_sector_erase_count"]
        if largest == 0:
            per_seed.append(None)
        else:
            per_seed.append(endurance * payload // largest)
            erased.append((payload, largest))
    pooled = None
    if erased:
        pooled = endurance * sum(payload for payload, _ in erased) // sum(
            largest for _, largest in erased)
    return [measure_row(library, "lifetime, user bytes", pooled, per_seed)]


def write_rows(library, runs):
    """Returns the write amplification, in thousandths of the payload, and the erases per mebibyte of
    payload, in thousandths, pooled over the seeds."""
    payload = sum(run["payload_bytes"] for run in runs)
    program_bytes = sum(run["program_bytes"] for run in runs)
    erase_count = sum(run["erase_count"] for run in runs)
    pooled_amplification = program_bytes * MILLI // payload if payload else None
    pooled_erases = erase_count * BYTES_PER_MIB * MILLI // payload if payload else None
    return [
        measure_row(library, "write amplification (milli)", pooled_amplification,
                    [run["write_amplification_milli"] for run in runs]),
        measure_row(library, "erases per MiB payload (milli)", pooled_erases,
                    [run["erases_per_mib_payload_milli"] for run in runs]),
    ]


def status_name(code):
    """Returns the name of a key-value status code, or the code itself when it has no name."""
    return KV_STATUS_NAMES.get(code, str(code))


def capacity_rows(capacities):
    """Returns one row per library: the key cap, the keys stored, the refusal status, the key limit and the
    usable bytes."""
    ordered = sorted(capacities, key=lambda record: libraries.order(record["library"]))
    return [[record["library"], record["key_cap"], record["keys_stored"],
             status_name(record["status_at_stop"]), record["key_limit"], record["usable_bytes"]]
            for record in ordered]


def agreed_value(group, key, operation):
    """Returns the value that every record of the group holds for the key. Records that disagree raise a
    ValueError."""
    values = {record[key] for record in group}
    if len(values) != 1:
        raise ValueError(f"bound {operation}: {key} differs between seeds")
    (value,) = values
    return value


def bound_records(all_records):
    """Returns the flashkv bound records. Each record must have schema version BOUND_SCHEMA_VERSION, which is the
    version that holds the bound times; a record of another version raises a ValueError."""
    bounds = records.select(all_records, "comparison_flashkv_bound")
    if any(record.get("schema_version") != BOUND_SCHEMA_VERSION for record in bounds):
        raise ValueError(f"flashkv bound records must have schema version {BOUND_SCHEMA_VERSION}")
    return bounds


def bound_times(all_records):
    """Returns the simulated time of each flashkv bound operation that the records hold. The seeds must agree on each
    time, or a ValueError is raised."""
    bounds = bound_records(all_records)
    times = {}
    for operation in BOUND_OPERATIONS:
        group = [record for record in bounds if record["operation"] == operation]
        if group:
            times[operation] = agreed_value(group, "bound_simulated_time_ns", operation)
    return times


def bound_rows(bounds):
    """Returns one row per operation of the flashkv bound. The bounds agree over the seeds, and the observed
    worst of the seeds is checked against each bound. An operation that the adapter does not run has null
    observed values and no check."""
    rows = []
    for operation in BOUND_OPERATIONS:
        group = [record for record in bounds if record["operation"] == operation]
        if not group:
            continue
        run_flags = {record["observed_run"] for record in group}
        if len(run_flags) != 1:
            raise ValueError(f"bound {operation}: observed_run differs between seeds")
        (observed_run,) = run_flags
        row = [operation, observed_run]
        within = True
        for key in BOUND_KEYS:
            bound_value = agreed_value(group, "bound_" + key, operation)
            if observed_run:
                observed = max(record["observed_" + key] for record in group)
                within = within and observed <= bound_value
            else:
                observed = None
            row.extend([bound_value, observed])
        row.append(within if observed_run else None)
        rows.append(row)
    return rows


def of_library(seeded_records, library):
    """Returns the records of one library."""
    return [record for record in seeded_records if record["library"] == library]


def comparison_rows(all_records):
    """Returns the rows of each comparison table, keyed by table: latency, recovery, lifetime (which holds the
    lifetime, the write amplification and the erases per payload), capacity and bound. The libraries are listed
    in the table order."""
    names = sorted({record["library"] for record in records.select(all_records, "comparison_run")},
                   key=libraries.order)
    steps = records.select(all_records, "comparison_step")
    recoveries = records.select(all_records, "comparison_recovery")
    runs = records.select(all_records, "comparison_run")
    wears = records.select(all_records, "comparison_wear")
    latency, recovery, lifetime = [], [], []
    for name in names:
        latency.extend(latency_rows(name, of_library(steps, name)))
        recovery.extend(recovery_rows(name, of_library(recoveries, name)))
        lifetime.extend(lifetime_rows(name, of_library(runs, name), of_library(wears, name)))
        lifetime.extend(write_rows(name, of_library(runs, name)))
    return {
        "latency": latency,
        "recovery": recovery,
        "lifetime": lifetime,
        "capacity": capacity_rows(records.select(all_records, "comparison_capacity")),
        "bound": bound_rows(bound_records(all_records)),
    }


def table_sections(all_records):
    """Returns the comparison tables as (title, headers, rows) triples, computed from the comparison records of
    every library."""
    rows = comparison_rows(all_records)
    return [
        ("Latency per operation kind", SPREAD_HEADERS, rows["latency"]),
        ("Recovery at the cut positions", SPREAD_HEADERS, rows["recovery"]),
        ("Lifetime and write amplification", SPREAD_HEADERS, rows["lifetime"]),
        ("Capacity", CAPACITY_HEADERS, rows["capacity"]),
        ("flashkv worst-case bound", BOUND_HEADERS, rows["bound"]),
    ]
