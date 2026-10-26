"""Tables of the durability comparison, from the scan, explore, sample and workload records of the fault
campaigns. A violating record is counted by its oracle rule. The weak-sector case of the scan campaign is
counted apart from the other cases. The tables pool the seeds and the option sets of each library, and the
seed spread counts the violating records of each seed."""

from collections import defaultdict

import libraries
import markdown
import records
import summary

RULES = ("confirmed_write_missing", "ghost_value", "cut_partial_value", "deleted_key_resurrected",
         "recovery_not_writable", "mount_divergence", "recovery_mount_failed", "recovery_retry_mount_failed",
         "oracle_execution_failed")
WEAK_MODEL = "weak_sector"
SCAN_HEADERS = ["library", "cases", *RULES, "weak sector violating cases"]
EXPLORE_HEADERS = ["library", "cases", "violating runs", "violating cases", *RULES]
SAMPLE_HEADERS = ["library", "cases", "violating samples", "violating cases", *RULES]
WORKLOAD_HEADERS = ["library", "samples", "violating samples", *RULES]
SEED_HEADERS = ["library", "pooled violating records", "seed minimum", "seed median", "seed maximum"]


def family(record_type):
    """Returns the campaign family of a record type: scan, explore, sample or workload. A record type of no
    family returns None."""
    if record_type.startswith("scan_"):
        return "scan"
    if record_type.startswith("explore_"):
        return "explore"
    if record_type == "sample_result":
        return "sample"
    if record_type == "workload_sample_result":
        return "workload"
    return None


def rule_counts(rules):
    """Returns the number of each rule of RULES among the rules, in the order of RULES. A value that is not a
    rule of RULES raises a ValueError."""
    counts = dict.fromkeys(RULES, 0)
    for rule in rules:
        if rule not in counts:
            raise ValueError(f"unknown oracle rule {rule!r}")
        counts[rule] += 1
    return [counts[rule] for rule in RULES]


def records_of_family(all_records, name):
    """Returns the records of one campaign family: scan, explore, sample or workload."""
    return [record for record in all_records if family(record["record_type"]) == name]


def libraries_of(all_records):
    """Returns the libraries of the records, in the table order."""
    return sorted({record["library"] for record in all_records}, key=libraries.order)


def of_library(all_records, library):
    """Returns the records of one library."""
    return [record for record in all_records if record["library"] == library]


def scan_rows(scan_records):
    """Returns one row per library: the cases, the violations by rule of the other cases, and the violating
    weak-sector cases."""
    rows = []
    for library in libraries_of(scan_records):
        cases = of_library(scan_records, library)
        violating = [record for record in cases if record["violation_rule"] is not None]
        ordinary = [record["violation_rule"] for record in violating
                    if record["fault_model"] != WEAK_MODEL]
        weak = sum(1 for record in violating if record["fault_model"] == WEAK_MODEL)
        rows.append([library, len(cases), *rule_counts(ordinary), weak])
    return rows


def explore_rows(explore_records):
    """Returns one row per library: the cases, the violating runs, the cases with a violating run, and the
    cases by the rule of their first violating run."""
    rows = []
    for library in libraries_of(explore_records):
        cases = of_library(explore_records, library)
        violating = [record for record in cases if record["violating_run_count"] > 0]
        rows.append([library, len(cases), sum(record["violating_run_count"] for record in cases),
                     len(violating), *rule_counts([record["violation_rule"] for record in violating])])
    return rows


def sample_rows(sample_records):
    """Returns one row per library: the cuts, the violating samples, the cuts with a violating sample, and the
    cuts by the rule of their first violating sample."""
    rows = []
    for library in libraries_of(sample_records):
        cases = of_library(sample_records, library)
        violating = [record for record in cases if record["violating_sample_count"] > 0]
        rows.append([library, len(cases), sum(record["violating_sample_count"] for record in cases),
                     len(violating), *rule_counts([record["violation_rule"] for record in violating])])
    return rows


def workload_rows(workload_records):
    """Returns one row per library: the samples, the violating samples and the violations by rule."""
    rows = []
    for library in libraries_of(workload_records):
        samples = of_library(workload_records, library)
        violating = [record for record in samples if record["violation_rule"] is not None]
        rows.append([library, len(samples), len(violating),
                     *rule_counts([record["violation_rule"] for record in violating])])
    return rows


def violating_count(record):
    """Returns 1 when the record counts a violating case of its family, or 0 otherwise."""
    family_name = family(record["record_type"])
    if family_name == "explore":
        return 1 if record["violating_run_count"] > 0 else 0
    if family_name == "sample":
        return 1 if record["violating_sample_count"] > 0 else 0
    return 1 if record["violation_rule"] is not None else 0


def seed_spread_rows(all_records):
    """Returns one row per library: the violating records of all families, pooled over the seeds, and the
    minimum, median and maximum of the counts of the seeds."""
    rows = []
    for library in libraries_of(all_records):
        totals = defaultdict(int)
        for record in of_library(all_records, library):
            totals[record["workload_seed"]] += violating_count(record)
        per_seed = [totals[seed] for seed in sorted(totals)]
        minimum, median, maximum = summary.spread(per_seed)
        rows.append([library, sum(per_seed), minimum, median, maximum])
    return rows


def table_sections(all_records):
    """Returns the durability tables as (title, headers, rows) triples, computed from the records of the campaign
    families."""
    by_family = {name: records_of_family(all_records, name)
                 for name in ("scan", "explore", "sample", "workload")}
    counted = [record for record in all_records if family(record["record_type"]) is not None]
    return [
        ("Scan campaigns", SCAN_HEADERS, scan_rows(by_family["scan"])),
        ("Explorations", EXPLORE_HEADERS, explore_rows(by_family["explore"])),
        ("Sampled cuts", SAMPLE_HEADERS, sample_rows(by_family["sample"])),
        ("Workload samples", WORKLOAD_HEADERS, workload_rows(by_family["workload"])),
        ("Violating records per seed", SEED_HEADERS, seed_spread_rows(counted)),
    ]


def render(all_records):
    """Returns the Markdown of the durability tables, computed from the records of the campaign families."""
    return markdown.titled_tables(table_sections(all_records))
