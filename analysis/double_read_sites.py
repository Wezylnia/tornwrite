"""Counts the events of the double-read records by library, event kind and call site, and prints the counts as a
Markdown table. The site of an event is the first function of the library's logic above its flash layer in the
resolved call stack: the stack is read from the innermost name outward, past the run of flash layer functions that
starts at the innermost one, and the next name is the site. The command line takes the executable that wrote the
records and the records, as files or as directories of JSON Lines."""

import argparse
import sys

import call_sites
import libraries
import markdown
import records

EVENT_RECORD_TYPE = "double_read_event"
SITE_RECORD_TYPE = "double_read_site"
EVENT_KINDS = ("read_again_by_one_instance", "read_again_by_a_later_instance", "programmed_while_unsettled",
               "programmed_without_a_read")
HEADERS = ["Library", "Event", "Site", "Events", "Runs", "Cases"]

# The flash layer of each library: the functions whose job is to move bytes between flash and RAM or to compare
# them with flash, and that make no decision of the library's logic (no record validation, state choice or
# recovery step), under the names that addr2line -f -C gives them. A function that only erases is left out, as no
# read or program runs beneath it. Each layer is the part of the library's source that groups these functions:
# - littlefs: third_party/littlefs/lfs.c, the section "Caching block device operations", lines 29 to 282, without
#   lfs_bd_erase and the two cache helpers, which run no read or program.
# - flashdb: third_party/flashdb/src/fdb_utils.c, lines 147 to 349: the status accessors, the scan for the erased
#   tail and the flash accessors, without fdb_blob_make, fdb_blob_read and _fdb_flash_erase.
# - spiffs: third_party/spiffs/src/spiffs_nucleus.c, lines 64 to 104: the physical read, write and copy. The read
#   and the write are defined here when SPIFFS_CACHE is 0, as in adapters/spiffs/config/spiffs_config.h.
# - flashkv: engine/src, the functions that only wrap the port's read and program: read_flash in recovery.c,
#   read_header in sector_table.c, read_anchor_slot and read_back_slot in anchor_log.c, and port_program in
#   store_log.c; and flashkv_port_program in adapters/flashkv/src/flashkv_port.c, the program callback of the port,
#   which append_slot in anchor_log.c calls without a wrapper.
# - zephyr_nvs: third_party/zephyr/subsys/kvss/nvs/nvs.c, lines 102 to 587, between the comments "flash routines"
#   and "end of flash routines": the aligned writes, the reads, the comparisons, the block move, the sector erase
#   that verifies with a comparison and the entry write, without the functions of that range that run no flash
#   call (address arithmetic, entry checksums and entry validation).
# - zms: third_party/zephyr/subsys/kvss/zms/zms.c, lines 194 to 622, up to the comment "end of flash routines": the
#   same routines, without the functions of that range that run no flash call, zms_validate_closed_sector, which
#   validates, and zms_wipe_partition, which formats.
# - esp_idf_nvs: third_party/esp-idf/components/nvs_flash/src/nvs_partition.cpp, lines 26 to 52: the methods of
#   nvs::NVSPartition that forward reads and writes to the partition, without erase_range.
FLASH_LAYERS = {
    "littlefs": frozenset((
        "lfs_bd_read",
        "lfs_bd_cmp",
        "lfs_bd_crc",
        "lfs_bd_flush",
        "lfs_bd_sync",
        "lfs_bd_prog",
    )),
    "flashdb": frozenset((
        "_fdb_write_status",
        "_fdb_read_status",
        "_fdb_continue_ff_addr",
        "_fdb_flash_read",
        "_fdb_flash_write",
        "_fdb_flash_write_align",
    )),
    "spiffs": frozenset((
        "spiffs_phys_rd",
        "spiffs_phys_wr",
        "spiffs_phys_cpy",
    )),
    "flashkv": frozenset((
        "flashkv_port_program",
        "read_flash",
        "read_header",
        "read_anchor_slot",
        "read_back_slot",
        "port_program",
    )),
    "zephyr_nvs": frozenset((
        "nvs_flash_al_wrt_streams",
        "nvs_flash_al_wrt",
        "nvs_flash_rd",
        "nvs_flash_ate_wrt",
        "nvs_flash_data_al_wrt",
        "nvs_flash_data_wrt",
        "nvs_flash_ate_rd",
        "nvs_flash_block_cmp",
        "nvs_flash_cmp_const",
        "nvs_flash_block_move",
        "nvs_flash_erase_sector",
        "nvs_flash_wrt_entry",
    )),
    "zms": frozenset((
        "zms_flash_al_wrt",
        "zms_flash_rd",
        "zms_flash_ate_wrt",
        "zms_flash_data_wrt",
        "zms_flash_ate_rd",
        "zms_flash_block_cmp",
        "zms_flash_cmp_const",
        "zms_flash_block_move",
        "zms_flash_erase_sector",
        "zms_flash_write_entry",
    )),
    "esp_idf_nvs": frozenset((
        "nvs::NVSPartition::read_raw(unsigned long, void*, unsigned long)",
        "nvs::NVSPartition::read(unsigned long, void*, unsigned long)",
        "nvs::NVSPartition::write_raw(unsigned long, void const*, unsigned long)",
        "nvs::NVSPartition::write(unsigned long, void const*, unsigned long)",
    )),
}


def site_of(library, names):
    """Returns the site of one resolved call stack of the library, innermost first: the name after the run of
    flash layer functions that starts at the innermost name in the layer of the library. A ValueError names the
    library when the stack holds no function of its layer, and when the run reaches the outermost name of the
    stack."""
    if library not in FLASH_LAYERS:
        raise ValueError(f"no flash layer is known for {library!r}")
    layer = FLASH_LAYERS[library]
    inner = next((index for index, name in enumerate(names) if name in layer), None)
    if inner is None:
        raise ValueError(f"{library}: the stack holds no flash layer function")
    outer = inner
    while outer + 1 < len(names) and names[outer + 1] in layer:
        outer += 1
    if outer + 1 == len(names):
        raise ValueError(f"{library}: no function above {names[outer]}, the last flash layer function of the stack")
    return names[outer + 1]


def case_key(record):
    """Returns the values that identify the case of an event record or a site record: one cut of an exploration,
    named by its workload seed, its cut, its value-change bound and its three switches."""
    return (record["workload_seed"], record["cut_operation_index"], record["max_value_changes"],
            record["retry_interrupted_update"], record["preload_before_update"],
            record["choose_completed_units"])


def run_key(record):
    """Returns the values that identify the run of an event record: its case and its choices."""
    return (case_key(record), tuple(record["choice_sequence"]))


def empty_group():
    """Returns the counts of one group before its records are added: the events, the runs of the site records,
    the run keys of the event records, and the case keys."""
    return {"events": 0, "site_runs": 0, "run_keys": set(), "cases": set()}


def rows(executable, all_records, resolve=call_sites.resolve_functions):
    """Returns the rows of the table, [library, event, site, events, runs, cases], one per library, event kind and
    site, in the table order. The call stacks of the event and site records are resolved by one call of
    resolve(executable, offsets) over their distinct offsets. A site record adds its event count and run count; an
    event record adds one event, and one run for each run key that its group has not seen. Every record adds its
    case key to its group, and the cases of a group are its distinct case keys. Other record types are left out."""
    found = records.select(all_records, EVENT_RECORD_TYPE) + records.select(all_records, SITE_RECORD_TYPE)
    offsets = sorted({offset for record in found for offset in record["call_stack"]})
    names = dict(zip(offsets, resolve(executable, offsets)))
    groups = {}
    for record in found:
        site = site_of(record["library"], [names[offset] for offset in record["call_stack"]])
        group = groups.setdefault((record["library"], record["event"], site), empty_group())
        group["cases"].add(case_key(record))
        if record["record_type"] == SITE_RECORD_TYPE:
            group["events"] += record["event_count"]
            group["site_runs"] += record["run_count"]
        else:
            group["events"] += 1
            group["run_keys"].add(run_key(record))
    result = []
    for key in sorted(groups, key=lambda key: (libraries.order(key[0]), EVENT_KINDS.index(key[1]), key[2])):
        group = groups[key]
        result.append([*key, group["events"], group["site_runs"] + len(group["run_keys"]), len(group["cases"])])
    return result


def table(executable, all_records, resolve=call_sites.resolve_functions):
    """Returns the Markdown table of the rows of rows(), under the headers of the table."""
    return markdown.table(HEADERS, rows(executable, all_records, resolve))


def parse_arguments(argv):
    """Returns the arguments of the command line: the executable and the records."""
    parser = argparse.ArgumentParser(
        description="Prints the double-read events by library, event kind and call site as a Markdown table.")
    parser.add_argument("executable", help="the executable that wrote the records, to resolve their call stacks")
    parser.add_argument("records", nargs="+", metavar="PATH",
                        help="double-read records: files or directories of JSON Lines")
    return parser.parse_args(argv)


def main(argv=None):
    """Prints the table of the records and returns 0."""
    arguments = parse_arguments(argv)
    sys.stdout.write(table(arguments.executable, records.read_records(arguments.records)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
