"""Tests of analysis/double_read_sites.py: the call site of an event against the flash layer of each library,
from literal name lists that follow the calls of the library; the rows and the Markdown table from literal
records with an injected resolver; the sites of runs of check_double_reads for five libraries; and the script
run on the littlefs run of tests/harness/double_read_scan/test_double_read_scan.c. The path of
check_double_reads is the first argument.

The two or three names at the inner end of each stack are the flash simulator and the callbacks that the
adapter gives the library, such as lfs_kv_read_block. The names above them are the functions of the library,
each the caller of the one before it in the library's source."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "analysis"))

import double_read_sites  # noqa: E402
import records  # noqa: E402

TOOL = sys.argv.pop(1) if len(sys.argv) > 1 else ""
SCRIPT = ROOT / "analysis" / "double_read_sites.py"
CHOICES = ",".join(["2"] + ["0"] * 22)

LFS_READ = ["fsim_read", "lfs_kv_read_block"]
LFS_PROGRAM = ["fsim_program", "lfs_kv_program_block"]
FLASHDB_READ = ["fsim_read", "flashdb_fal_read", "fal_partition_read"]
FLASHDB_WRITE = ["fsim_program", "flashdb_fal_write", "fal_partition_write"]
SPIFFS_READ = ["fsim_read", "spiffs_kv_hal_read"]
SPIFFS_WRITE = ["fsim_program", "spiffs_kv_hal_write"]
FLASHKV_READ = ["fsim_read"]
FLASHKV_PROGRAM = ["fsim_program"]
NVS_READ = ["fsim_read", "flash_read"]
NVS_WRITE = ["fsim_program", "flash_write"]
ZMS_READ = ["fsim_read", "zms_flash_device_read"]
ZMS_WRITE = ["fsim_program", "zms_flash_device_write"]
ESP_READ = ["fsim_read", "esp_partition_read"]
ESP_READ_RAW = ["fsim_read", "esp_partition_read", "esp_partition_read_raw"]
ESP_WRITE = ["fsim_program", "esp_partition_write"]
ESP_WRITE_RAW = ["fsim_program", "esp_partition_write", "esp_partition_write_raw"]

# The names of the C++ functions of ESP-IDF NVS as addr2line -f -C prints them.
PARTITION_READ = "nvs::NVSPartition::read(unsigned long, void*, unsigned long)"
PARTITION_READ_RAW = "nvs::NVSPartition::read_raw(unsigned long, void*, unsigned long)"
PARTITION_WRITE = "nvs::NVSPartition::write(unsigned long, void const*, unsigned long)"
PARTITION_WRITE_RAW = "nvs::NVSPartition::write_raw(unsigned long, void const*, unsigned long)"
PAGE_LOAD = "nvs::Page::load(nvs::Partition*, unsigned int)"
PAGE_LOAD_ENTRY_TABLE = "nvs::Page::mLoadEntryTable()"
PAGE_READ_ENTRY = "nvs::Page::readEntry(unsigned long, nvs::Item&) const"
PAGE_FIND_ITEM = ("nvs::Page::findItem(unsigned char, nvs::ItemType, char const*, unsigned long&, nvs::Item&, "
                  "unsigned char, nvs::VerOffset)")
PAGE_WRITE_ENTRY = "nvs::Page::writeEntry(nvs::Item const&)"
PAGE_WRITE_ITEM = ("nvs::Page::writeItem(unsigned char, nvs::ItemType, char const*, void const*, unsigned long, "
                   "unsigned char)")
PAGE_ALTER_ENTRY_STATE = "nvs::Page::alterEntryState(unsigned long, nvs::Page::EntryState)"
PAGE_ALTER_ENTRY_RANGE_STATE = ("nvs::Page::alterEntryRangeState(unsigned long, unsigned long, "
                                "nvs::Page::EntryState)")
STORAGE_INIT = "nvs::Storage::init(unsigned int, unsigned int)"
STORAGE_WRITE_ITEM = ("nvs::Storage::writeItem(unsigned char, nvs::ItemType, char const*, void const*, "
                      "unsigned long)")
HANDLE_SET_BLOB = "nvs::NVSHandleSimple::set_blob(char const*, void const*, unsigned long)"


def event_record(event, call_stack, *, library="littlefs", cut=33, choices=(2, 0), operation=39,
                 instance=2, previous=(36, 2), **fields):
    """Returns a double_read_event record with the given fields; the other fields of the schema hold fixed
    values, and `fields` replaces any of them by name."""
    record = {"schema_version": 1, "record_type": "double_read_event", "library": library,
              "workload_seed": 1, "cut_operation_index": cut, "max_value_changes": 1,
              "retry_interrupted_update": False, "preload_before_update": False,
              "choose_completed_units": False, "choice_sequence": list(choices), "event": event,
              "operation_index": operation, "instance": instance, "byte_address": 496,
              "previous_operation_index": previous[0], "previous_instance": previous[1],
              "call_stack": list(call_stack)}
    return dict(record, **fields)


def site_record(event, call_stack, *, library, cut, event_count, run_count, **fields):
    """Returns a double_read_site record with the given fields; the other fields of the schema hold fixed
    values, and `fields` replaces any of them by name."""
    record = {"schema_version": 1, "record_type": "double_read_site", "library": library,
              "workload_seed": 1, "cut_operation_index": cut, "max_value_changes": 1,
              "retry_interrupted_update": False, "preload_before_update": False,
              "choose_completed_units": False, "event": event, "call_stack": list(call_stack),
              "event_count": event_count, "run_count": run_count, "first_run": 1,
              "first_choice_sequence": [2, 0], "first_operation_index": 39, "first_instance": 2,
              "first_byte_address": 496}
    return dict(record, **fields)


# The function that each offset of the test call stacks names, as addr2line -f -C gives it. The stacks follow
# the calls of littlefs and FlashDB: lfs_dir_find and lfs_mount_ call lfs_dir_fetchmatch, which reads with
# lfs_bd_read and checksums with lfs_bd_crc; lfs_dir_get calls lfs_dir_getslice, which reads with lfs_bd_read;
# lfs_dir_commitprog programs with lfs_bd_prog, which flushes with lfs_bd_flush; read_kv reads with
# _fdb_flash_read.
NAMES = {
    0x100: "fsim_read",
    0x200: "lfs_kv_read_block",
    0x300: "lfs_bd_read",
    0x310: "lfs_bd_crc",
    0x400: "lfs_dir_fetchmatch",
    0x500: "lfs_dir_find",
    0x600: "lfs_mount_",
    0x700: "lfs_dir_getslice",
    0x710: "lfs_dir_get",
    0x800: "fsim_program",
    0x900: "lfs_kv_program_block",
    0xA00: "lfs_bd_flush",
    0xB00: "lfs_bd_prog",
    0xC00: "lfs_dir_commitprog",
    0xD00: "flashdb_fal_read",
    0xE00: "fal_partition_read",
    0xF00: "_fdb_flash_read",
    0x1000: "read_kv",
}
READ_FETCH = [0x100, 0x200, 0x300, 0x400, 0x500]
READ_FETCH_CRC = [0x100, 0x200, 0x300, 0x310, 0x400, 0x500]
READ_MOUNT = [0x100, 0x200, 0x300, 0x400, 0x600]
READ_SLICE = [0x100, 0x200, 0x300, 0x700, 0x710]
PROGRAM = [0x800, 0x900, 0xA00, 0xB00, 0xC00]
FLASHDB_KV_READ = [0x100, 0xD00, 0xE00, 0xF00, 0x1000]

RECORDS = [
    event_record("read_again_by_a_later_instance", READ_MOUNT, operation=44, instance=3, previous=(41, 2)),
    event_record("read_again_by_one_instance", READ_FETCH, operation=39),
    event_record("read_again_by_one_instance", READ_FETCH_CRC, operation=41),
    event_record("read_again_by_one_instance", READ_SLICE, operation=50),
    event_record("read_again_by_one_instance", READ_FETCH, operation=39, choices=(2, 1)),
    event_record("read_again_by_one_instance", READ_FETCH, operation=39, cut=40, choices=(0,)),
    event_record("programmed_while_unsettled", PROGRAM, operation=42, instance=1, cut=40, choices=(0,),
                 previous=(0, 0)),
    site_record("read_again_by_a_later_instance", FLASHDB_KV_READ, library="flashdb", cut=7, event_count=3,
                run_count=2),
]
RESOLVED_OFFSETS = [0x100, 0x200, 0x300, 0x310, 0x400, 0x500, 0x600, 0x700, 0x710, 0x800, 0x900, 0xA00, 0xB00,
                    0xC00, 0xD00, 0xE00, 0xF00, 0x1000]


class NameResolver:
    """Resolves offsets from NAMES, as addr2line does for a stack that it knows, and records each call as
    the executable and the offsets that it was given."""

    def __init__(self):
        self.calls = []

    def __call__(self, executable, offsets):
        self.calls.append((executable, list(offsets)))
        return [NAMES.get(offset, "??") for offset in offsets]


class SiteOfLittlefsTest(unittest.TestCase):
    """The block device functions of lfs.c: lfs_bd_read, lfs_bd_cmp and lfs_bd_crc read; lfs_bd_flush and
    lfs_bd_prog program, and lfs_bd_sync flushes; lfs_bd_flush with its validate argument set reads back with
    lfs_bd_cmp."""

    def test_read_site_is_the_function_above_the_block_read(self):
        # lfs_dir_find calls lfs_dir_fetchmatch, which calls lfs_bd_read.
        self.assertEqual(
            double_read_sites.site_of("littlefs", LFS_READ + ["lfs_bd_read", "lfs_dir_fetchmatch", "lfs_dir_find",
                                                              "lfs_file_opencfg_"]),
            "lfs_dir_fetchmatch")

    def test_compare_read_site_is_the_function_above_the_run_of_the_read_and_the_compare(self):
        # lfs_dir_fetchmatch calls lfs_dir_find_match through its callback; lfs_dir_find_match compares the name
        # with lfs_bd_cmp, which reads with lfs_bd_read.
        self.assertEqual(
            double_read_sites.site_of("littlefs", LFS_READ + ["lfs_bd_read", "lfs_bd_cmp", "lfs_dir_find_match",
                                                              "lfs_dir_fetchmatch", "lfs_dir_find"]),
            "lfs_dir_find_match")

    def test_checksum_read_site_is_the_function_above_the_run_of_the_read_and_the_checksum(self):
        # lfs_dir_commitcrc reads the commit back with lfs_bd_crc, which reads with lfs_bd_read.
        self.assertEqual(
            double_read_sites.site_of("littlefs", LFS_READ + ["lfs_bd_read", "lfs_bd_crc", "lfs_dir_commitcrc",
                                                              "lfs_dir_relocatingcommit"]),
            "lfs_dir_commitcrc")

    def test_read_back_of_a_flush_gives_the_function_above_a_run_of_three(self):
        # lfs_file_flush calls lfs_bd_flush with validate set; lfs_bd_flush reads back with lfs_bd_cmp, which
        # reads with lfs_bd_read.
        self.assertEqual(
            double_read_sites.site_of("littlefs", LFS_READ + ["lfs_bd_read", "lfs_bd_cmp", "lfs_bd_flush",
                                                              "lfs_file_flush", "lfs_file_sync_"]),
            "lfs_file_flush")

    def test_read_back_of_a_program_gives_the_function_above_a_run_of_four(self):
        # lfs_file_flushedwrite calls lfs_bd_prog with validate set; lfs_bd_prog flushes a full cache with
        # lfs_bd_flush, which reads back with lfs_bd_cmp and lfs_bd_read.
        self.assertEqual(
            double_read_sites.site_of("littlefs", LFS_READ + ["lfs_bd_read", "lfs_bd_cmp", "lfs_bd_flush",
                                                              "lfs_bd_prog", "lfs_file_flushedwrite",
                                                              "lfs_file_write_"]),
            "lfs_file_flushedwrite")

    def test_program_site_is_the_function_above_the_run_of_the_flush_and_the_program(self):
        # lfs_dir_commitprog calls lfs_bd_prog, which flushes a full cache with lfs_bd_flush. It adds the
        # program to the CRC of the commit, so it is a function of the commit logic and the site.
        self.assertEqual(
            double_read_sites.site_of("littlefs", LFS_PROGRAM + ["lfs_bd_flush", "lfs_bd_prog",
                                                                 "lfs_dir_commitprog", "lfs_dir_commitattr"]),
            "lfs_dir_commitprog")

    def test_program_site_is_the_function_above_the_run_of_the_flush_and_the_sync(self):
        # lfs_dir_commitcrc calls lfs_bd_sync, which calls lfs_bd_flush.
        self.assertEqual(
            double_read_sites.site_of("littlefs", LFS_PROGRAM + ["lfs_bd_flush", "lfs_bd_sync",
                                                                 "lfs_dir_commitcrc", "lfs_dir_relocatingcommit"]),
            "lfs_dir_commitcrc")

    def test_program_site_is_the_function_above_the_flush_alone(self):
        # lfs_file_flush calls lfs_bd_flush directly.
        self.assertEqual(
            double_read_sites.site_of("littlefs", LFS_PROGRAM + ["lfs_bd_flush", "lfs_file_flush",
                                                                 "lfs_file_sync_"]),
            "lfs_file_flush")

    def test_innermost_layer_function_at_the_first_position_gives_the_name_above_it(self):
        self.assertEqual(double_read_sites.site_of("littlefs", ["lfs_bd_read", "lfs_dir_fetchmatch"]),
                         "lfs_dir_fetchmatch")

    def test_run_ends_at_the_first_function_outside_the_layer(self):
        # No library stack has a layer function above a library function, because no layer function calls one;
        # this stack pins that the run is not extended to the outermost layer function.
        self.assertEqual(
            double_read_sites.site_of("littlefs", LFS_READ + ["lfs_bd_read", "lfs_dir_fetchmatch", "lfs_bd_flush",
                                                              "lfs_file_flush"]),
            "lfs_dir_fetchmatch")


class SiteOfFlashdbTest(unittest.TestCase):
    """The flash functions of fdb_utils.c: _fdb_flash_read, _fdb_flash_write and _fdb_flash_write_align, the
    status accessors _fdb_read_status and _fdb_write_status, and _fdb_continue_ff_addr."""

    def test_read_site_is_the_function_above_the_flash_read(self):
        # read_kv reads the header of a KV with _fdb_flash_read.
        self.assertEqual(
            double_read_sites.site_of("flashdb", FLASHDB_READ + ["_fdb_flash_read", "read_kv", "kv_iterator",
                                                                 "find_kv_no_cache", "find_kv"]),
            "read_kv")

    def test_status_read_site_is_the_function_above_the_run_of_the_flash_read_and_the_status_read(self):
        # del_kv reads the status of the KV with _fdb_read_status, which reads with _fdb_flash_read.
        self.assertEqual(
            double_read_sites.site_of("flashdb", FLASHDB_READ + ["_fdb_flash_read", "_fdb_read_status", "del_kv",
                                                                 "move_kv"]),
            "del_kv")

    def test_erased_tail_read_site_is_the_function_above_the_run_of_the_flash_read_and_the_scan(self):
        # read_sector_info finds the erased tail of a sector with _fdb_continue_ff_addr, which reads with
        # _fdb_flash_read.
        self.assertEqual(
            double_read_sites.site_of("flashdb", FLASHDB_READ + ["_fdb_flash_read", "_fdb_continue_ff_addr",
                                                                 "read_sector_info", "sector_iterator"]),
            "read_sector_info")

    def test_value_read_site_is_the_library_function_that_reads_a_value(self):
        # flashdb_get, the adapter, reads the value with fdb_blob_read, which clamps the read to the stored
        # length and the buffer and reads with _fdb_flash_read; fdb_blob_read is the library's value read, not a
        # helper of its flash layer.
        self.assertEqual(
            double_read_sites.site_of("flashdb", FLASHDB_READ + ["_fdb_flash_read", "fdb_blob_read", "flashdb_get"]),
            "fdb_blob_read")

    def test_program_site_is_the_function_above_the_flash_write(self):
        # write_kv_hdr writes the header of a KV with _fdb_flash_write.
        self.assertEqual(
            double_read_sites.site_of("flashdb", FLASHDB_WRITE + ["_fdb_flash_write", "write_kv_hdr",
                                                                  "create_kv_blob", "set_kv"]),
            "write_kv_hdr")

    def test_status_program_site_is_the_function_above_the_run_of_the_flash_write_and_the_status_write(self):
        # del_kv writes the status of the KV with _fdb_write_status, which writes with _fdb_flash_write.
        self.assertEqual(
            double_read_sites.site_of("flashdb", FLASHDB_WRITE + ["_fdb_flash_write", "_fdb_write_status",
                                                                  "del_kv", "move_kv"]),
            "del_kv")

    def test_aligned_program_site_is_the_function_above_the_run_of_the_flash_write_and_the_aligned_write(self):
        # create_kv_blob writes the name and the value of a KV with _fdb_flash_write_align, which writes with
        # _fdb_flash_write.
        self.assertEqual(
            double_read_sites.site_of("flashdb", FLASHDB_WRITE + ["_fdb_flash_write", "_fdb_flash_write_align",
                                                                  "create_kv_blob", "set_kv"]),
            "create_kv_blob")


class SiteOfSpiffsTest(unittest.TestCase):
    """The physical functions of spiffs_nucleus.c: spiffs_phys_rd, spiffs_phys_wr and spiffs_phys_cpy."""

    def test_read_site_is_the_function_above_the_physical_read(self):
        # spiffs_obj_lu_find_free_obj_id searches the object lookup pages through the visitor, which reads them
        # with spiffs_phys_rd.
        self.assertEqual(
            double_read_sites.site_of("spiffs", SPIFFS_READ + ["spiffs_phys_rd", "spiffs_obj_lu_find_entry_visitor",
                                                               "spiffs_obj_lu_find_free_obj_id", "SPIFFS_open"]),
            "spiffs_obj_lu_find_entry_visitor")

    def test_copy_read_site_is_the_function_above_the_run_of_the_read_and_the_copy(self):
        # spiffs_page_move copies a page with spiffs_phys_cpy, which reads with spiffs_phys_rd.
        self.assertEqual(
            double_read_sites.site_of("spiffs", SPIFFS_READ + ["spiffs_phys_rd", "spiffs_phys_cpy",
                                                               "spiffs_page_move", "spiffs_object_modify",
                                                               "spiffs_hydro_write"]),
            "spiffs_page_move")

    def test_program_site_is_the_function_above_the_physical_write(self):
        # spiffs_object_append calls spiffs_page_allocate_data, which writes the page header with
        # spiffs_phys_wr.
        self.assertEqual(
            double_read_sites.site_of("spiffs", SPIFFS_WRITE + ["spiffs_phys_wr", "spiffs_page_allocate_data",
                                                                "spiffs_object_append", "spiffs_hydro_write"]),
            "spiffs_page_allocate_data")

    def test_copy_program_site_is_the_function_above_the_run_of_the_write_and_the_copy(self):
        # spiffs_page_move copies a page with spiffs_phys_cpy, which writes with spiffs_phys_wr.
        self.assertEqual(
            double_read_sites.site_of("spiffs", SPIFFS_WRITE + ["spiffs_phys_wr", "spiffs_phys_cpy",
                                                                "spiffs_page_move", "spiffs_object_modify"]),
            "spiffs_page_move")

    def test_erase_site_is_the_function_that_registers_the_erase_not_a_layer_function(self):
        # spiffs_erase_block erases a block and writes its erase count and magic with spiffs_phys_wr; it counts
        # free blocks and erases, so it is a step of the library's logic and the site. spiffs_obj_lu_scan calls
        # it for a block whose erase was interrupted.
        self.assertEqual(
            double_read_sites.site_of("spiffs", SPIFFS_WRITE + ["spiffs_phys_wr", "spiffs_erase_block",
                                                                "spiffs_obj_lu_scan", "SPIFFS_mount"]),
            "spiffs_erase_block")


class SiteOfFlashkvTest(unittest.TestCase):
    """The engine functions that wrap the port: read_flash, read_header, read_anchor_slot, read_back_slot and
    port_program, and the program callback of the port that the adapter implements, which append_slot calls
    without a wrapper."""

    def test_record_read_site_is_the_function_above_the_run_of_the_port_read_and_the_wrapper(self):
        # read_slot reads a record with read_flash, which calls the port callback.
        self.assertEqual(
            double_read_sites.site_of("flashkv", FLASHKV_READ + ["flashkv_port_read", "read_flash", "read_slot",
                                                                 "scan_sector", "find_start"]),
            "read_slot")

    def test_header_read_site_is_the_function_above_the_header_read(self):
        # sector_table_read_walk reads the header of a sector with read_header.
        self.assertEqual(
            double_read_sites.site_of("flashkv", FLASHKV_READ + ["flashkv_port_read", "read_header",
                                                                 "sector_table_read_walk", "recover_from_walk"]),
            "sector_table_read_walk")

    def test_anchor_read_site_is_the_function_above_the_anchor_slot_read(self):
        # scan_anchor_sector reads a slot with read_anchor_slot.
        self.assertEqual(
            double_read_sites.site_of("flashkv", FLASHKV_READ + ["flashkv_port_read", "read_anchor_slot",
                                                                 "scan_anchor_sector", "anchor_log_scan"]),
            "scan_anchor_sector")

    def test_anchor_read_back_site_is_the_function_above_a_run_of_three(self):
        # append_slot reads the slot back with read_back_slot, which reads with read_anchor_slot.
        self.assertEqual(
            double_read_sites.site_of("flashkv", FLASHKV_READ + ["flashkv_port_read", "read_anchor_slot",
                                                                 "read_back_slot", "append_slot",
                                                                 "anchor_log_append_after_scan", "write_snapshot"]),
            "append_slot")

    def test_record_program_site_is_the_function_above_the_run_of_the_port_program_and_the_wrapper(self):
        # program_record programs a record with port_program, which calls the port callback.
        self.assertEqual(
            double_read_sites.site_of("flashkv", FLASHKV_PROGRAM + ["flashkv_port_program", "port_program",
                                                                    "program_record", "append_record",
                                                                    "write_transaction_records"]),
            "program_record")

    def test_sector_header_program_site_is_the_function_above_the_port_program_wrapper(self):
        # prepare_sector erases a sector and programs its header with port_program.
        self.assertEqual(
            double_read_sites.site_of("flashkv", FLASHKV_PROGRAM + ["flashkv_port_program", "port_program",
                                                                    "prepare_sector", "allocate_sector"]),
            "prepare_sector")

    def test_anchor_program_site_is_the_function_that_calls_the_port_without_a_wrapper(self):
        # append_slot rotates a full anchor sector, calls the port program itself and reads the slot back, so it
        # is a function of the anchor logic and the site.
        self.assertEqual(
            double_read_sites.site_of("flashkv", FLASHKV_PROGRAM + ["flashkv_port_program", "append_slot",
                                                                    "anchor_log_append", "fkv_format"]),
            "append_slot")


class SiteOfZephyrNvsTest(unittest.TestCase):
    """The flash routines of nvs.c, between its flash routines comment and its end of flash routines comment:
    the aligned writes, the reads, the comparisons, the block move, the sector erase and the entry write."""

    def test_entry_data_read_site_is_the_function_above_the_read(self):
        # nvs_read_hist reads the data of an entry with nvs_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zephyr_nvs", NVS_READ + ["nvs_flash_rd", "nvs_read_hist", "nvs_read",
                                                                "zephyr_nvs_kv_read"]),
            "nvs_read_hist")

    def test_entry_read_site_is_the_function_above_the_run_of_the_read_and_the_entry_read(self):
        # nvs_prev_ate reads an allocation entry with nvs_flash_ate_rd, which reads with nvs_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zephyr_nvs", NVS_READ + ["nvs_flash_rd", "nvs_flash_ate_rd", "nvs_prev_ate",
                                                                "nvs_read_hist", "nvs_read"]),
            "nvs_prev_ate")

    def test_constant_compare_site_is_the_function_above_the_run_of_the_read_and_the_compare(self):
        # nvs_startup compares a region with the erase value with nvs_flash_cmp_const, which reads with
        # nvs_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zephyr_nvs", NVS_READ + ["nvs_flash_rd", "nvs_flash_cmp_const", "nvs_startup",
                                                                "nvs_mount"]),
            "nvs_startup")

    def test_block_compare_site_is_the_function_above_the_run_of_the_read_and_the_compare(self):
        # nvs_write compares the data to write with the stored data with nvs_flash_block_cmp, which reads with
        # nvs_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zephyr_nvs", NVS_READ + ["nvs_flash_rd", "nvs_flash_block_cmp", "nvs_write",
                                                                "zephyr_nvs_kv_put"]),
            "nvs_write")

    def test_erase_verification_site_is_the_function_above_a_run_of_three(self):
        # nvs_gc erases a sector with nvs_flash_erase_sector, which verifies it with nvs_flash_cmp_const, which
        # reads with nvs_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zephyr_nvs", NVS_READ + ["nvs_flash_rd", "nvs_flash_cmp_const",
                                                                "nvs_flash_erase_sector", "nvs_gc", "nvs_write"]),
            "nvs_gc")

    def test_block_move_read_site_is_the_function_above_the_run_of_the_read_and_the_move(self):
        # nvs_gc moves data with nvs_flash_block_move, which reads with nvs_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zephyr_nvs", NVS_READ + ["nvs_flash_rd", "nvs_flash_block_move", "nvs_gc",
                                                                "nvs_write"]),
            "nvs_gc")

    def test_entry_write_site_is_the_function_above_a_run_of_four(self):
        # nvs_write stores an entry with nvs_flash_wrt_entry, which writes the data with nvs_flash_data_wrt, which
        # calls nvs_flash_data_al_wrt, which calls nvs_flash_al_wrt_streams.
        self.assertEqual(
            double_read_sites.site_of("zephyr_nvs", NVS_WRITE + ["nvs_flash_al_wrt_streams", "nvs_flash_data_al_wrt",
                                                                 "nvs_flash_data_wrt", "nvs_flash_wrt_entry",
                                                                 "nvs_write", "zephyr_nvs_kv_put"]),
            "nvs_write")

    def test_allocation_entry_write_site_is_the_function_above_a_run_of_three(self):
        # nvs_sector_close writes the close entry with nvs_flash_ate_wrt, which calls nvs_flash_al_wrt, which
        # calls nvs_flash_al_wrt_streams.
        self.assertEqual(
            double_read_sites.site_of("zephyr_nvs", NVS_WRITE + ["nvs_flash_al_wrt_streams", "nvs_flash_al_wrt",
                                                                 "nvs_flash_ate_wrt", "nvs_sector_close",
                                                                 "nvs_write"]),
            "nvs_sector_close")

    def test_block_move_program_site_is_the_function_above_a_run_of_four(self):
        # nvs_gc moves data with nvs_flash_block_move, which writes with nvs_flash_data_wrt, which calls
        # nvs_flash_data_al_wrt, which calls nvs_flash_al_wrt_streams.
        self.assertEqual(
            double_read_sites.site_of("zephyr_nvs", NVS_WRITE + ["nvs_flash_al_wrt_streams", "nvs_flash_data_al_wrt",
                                                                 "nvs_flash_data_wrt", "nvs_flash_block_move",
                                                                 "nvs_gc", "nvs_write"]),
            "nvs_gc")

    def test_function_that_chooses_whether_to_write_is_the_site_of_the_data_write_it_calls(self):
        # nvs_gc_flush_and_try_write writes only when the sector has room for the entry, so it is a decision of
        # the library's logic, not a function of the layer.
        self.assertEqual(
            double_read_sites.site_of("zephyr_nvs", NVS_WRITE + ["nvs_flash_al_wrt_streams", "nvs_flash_data_al_wrt",
                                                                 "nvs_gc_flush_and_try_write", "nvs_gc"]),
            "nvs_gc_flush_and_try_write")


class SiteOfZmsTest(unittest.TestCase):
    """The flash routines of zms.c, between its address helpers and its end of flash routines comment: the
    aligned write, the reads, the comparisons, the block move, the sector erase and the entry write."""

    def test_entry_read_site_is_the_function_above_the_run_of_the_read_and_the_entry_read(self):
        # zms_prev_ate reads an allocation entry with zms_flash_ate_rd, which reads with zms_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zms", ZMS_READ + ["zms_flash_rd", "zms_flash_ate_rd", "zms_prev_ate",
                                                         "zms_find_ate_with_id", "zms_read_hist"]),
            "zms_prev_ate")

    def test_data_read_site_is_the_function_above_the_read(self):
        # zms_read_hist reads the data of an entry with zms_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zms", ZMS_READ + ["zms_flash_rd", "zms_read_hist", "zms_read",
                                                         "zms_kv_read"]),
            "zms_read_hist")

    def test_block_compare_site_is_the_function_above_the_run_of_the_read_and_the_compare(self):
        # zms_write compares the data to write with the stored data with zms_flash_block_cmp, which reads with
        # zms_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zms", ZMS_READ + ["zms_flash_rd", "zms_flash_block_cmp", "zms_write",
                                                         "zms_kv_put"]),
            "zms_write")

    def test_erase_verification_site_is_the_function_above_a_run_of_four(self):
        # zms_init erases a sector with zms_flash_erase_sector, which verifies it with zms_flash_cmp_const, which
        # compares with zms_flash_block_cmp, which reads with zms_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zms", ZMS_READ + ["zms_flash_rd", "zms_flash_block_cmp",
                                                         "zms_flash_cmp_const", "zms_flash_erase_sector",
                                                         "zms_init", "zms_mount_internal"]),
            "zms_init")

    def test_block_move_read_site_is_the_function_above_the_run_of_the_read_and_the_move(self):
        # zms_gc moves data with zms_flash_block_move, which reads with zms_flash_rd.
        self.assertEqual(
            double_read_sites.site_of("zms", ZMS_READ + ["zms_flash_rd", "zms_flash_block_move", "zms_gc",
                                                         "zms_write"]),
            "zms_gc")

    def test_entry_write_site_is_the_function_above_a_run_of_three(self):
        # zms_write stores an entry with zms_flash_write_entry, which writes the data with zms_flash_data_wrt,
        # which calls zms_flash_al_wrt.
        self.assertEqual(
            double_read_sites.site_of("zms", ZMS_WRITE + ["zms_flash_al_wrt", "zms_flash_data_wrt",
                                                          "zms_flash_write_entry", "zms_write", "zms_kv_put"]),
            "zms_write")

    def test_allocation_entry_write_site_is_the_function_above_a_run_of_two(self):
        # zms_add_gc_done_ate writes an entry with zms_flash_ate_wrt, which calls zms_flash_al_wrt.
        self.assertEqual(
            double_read_sites.site_of("zms", ZMS_WRITE + ["zms_flash_al_wrt", "zms_flash_ate_wrt",
                                                          "zms_add_gc_done_ate", "zms_gc", "zms_write"]),
            "zms_add_gc_done_ate")

    def test_block_move_program_site_is_the_function_above_a_run_of_three(self):
        # zms_gc moves data with zms_flash_block_move, which writes with zms_flash_data_wrt, which calls
        # zms_flash_al_wrt.
        self.assertEqual(
            double_read_sites.site_of("zms", ZMS_WRITE + ["zms_flash_al_wrt", "zms_flash_data_wrt",
                                                          "zms_flash_block_move", "zms_gc", "zms_write"]),
            "zms_gc")

    def test_partition_wipe_site_is_the_function_that_erases_and_marks_every_sector(self):
        # zms_wipe_partition erases every sector and writes its empty entry, a step of the library's logic, not
        # a function of the layer.
        self.assertEqual(
            double_read_sites.site_of("zms", ZMS_READ + ["zms_flash_rd", "zms_flash_block_cmp",
                                                         "zms_flash_cmp_const", "zms_flash_erase_sector",
                                                         "zms_wipe_partition", "zms_mount_internal"]),
            "zms_wipe_partition")


class SiteOfEspIdfNvsTest(unittest.TestCase):
    """The methods of nvs::NVSPartition that forward to the partition: read_raw, read, write_raw and write."""

    def test_raw_read_site_is_the_function_above_the_partition_read(self):
        # Page::mLoadEntryTable reads the entry table of a page with read_raw; Page::load calls it.
        self.assertEqual(
            double_read_sites.site_of("esp_idf_nvs", ESP_READ_RAW + [PARTITION_READ_RAW, PAGE_LOAD_ENTRY_TABLE,
                                                                     PAGE_LOAD, STORAGE_INIT]),
            PAGE_LOAD_ENTRY_TABLE)

    def test_entry_read_site_is_the_function_above_the_partition_read(self):
        # Page::findItem reads an entry with Page::readEntry, which reads with the partition's read; the Page
        # methods keep the state of the page, so they are the library's logic, not its layer.
        self.assertEqual(
            double_read_sites.site_of("esp_idf_nvs", ESP_READ + [PARTITION_READ, PAGE_READ_ENTRY, PAGE_FIND_ITEM]),
            PAGE_READ_ENTRY)

    def test_raw_write_site_is_the_function_above_the_partition_write(self):
        # Page::writeEntry marks the entry written with Page::alterEntryState, which writes with write_raw.
        self.assertEqual(
            double_read_sites.site_of("esp_idf_nvs", ESP_WRITE_RAW + [PARTITION_WRITE_RAW, PAGE_ALTER_ENTRY_STATE,
                                                                      PAGE_WRITE_ENTRY, PAGE_WRITE_ITEM,
                                                                      STORAGE_WRITE_ITEM, HANDLE_SET_BLOB]),
            PAGE_ALTER_ENTRY_STATE)

    def test_entry_write_site_is_the_function_above_the_partition_write(self):
        # Page::writeItem calls Page::writeEntry, which writes the entry with the partition's write.
        self.assertEqual(
            double_read_sites.site_of("esp_idf_nvs", ESP_WRITE + [PARTITION_WRITE, PAGE_WRITE_ENTRY,
                                                                  PAGE_WRITE_ITEM, STORAGE_WRITE_ITEM]),
            PAGE_WRITE_ENTRY)


class SiteOfRefusalTest(unittest.TestCase):
    def test_stack_without_a_layer_function_is_refused_and_named(self):
        with self.assertRaises(ValueError) as context:
            double_read_sites.site_of("littlefs", LFS_READ + ["lfs_dir_find"])
        self.assertEqual(str(context.exception), "littlefs: the stack holds no flash layer function")

    def test_layer_run_of_one_that_ends_the_stack_is_refused_and_named(self):
        # The capture holds at most 64 frames, so a deep stack can end inside the layer.
        with self.assertRaises(ValueError) as context:
            double_read_sites.site_of("littlefs", LFS_READ + ["lfs_bd_read"])
        self.assertEqual(str(context.exception),
                         "littlefs: no function above lfs_bd_read, the last flash layer function of the stack")

    def test_layer_run_of_three_that_ends_the_stack_is_refused_and_named_by_its_last_function(self):
        with self.assertRaises(ValueError) as context:
            double_read_sites.site_of("littlefs", LFS_READ + ["lfs_bd_read", "lfs_bd_cmp", "lfs_bd_flush"])
        self.assertEqual(str(context.exception),
                         "littlefs: no function above lfs_bd_flush, the last flash layer function of the stack")

    def test_layer_function_of_another_library_does_not_count(self):
        with self.assertRaises(ValueError) as context:
            double_read_sites.site_of("flashdb", LFS_READ + ["lfs_bd_read", "lfs_dir_fetchmatch"])
        self.assertEqual(str(context.exception), "flashdb: the stack holds no flash layer function")

    def test_flashkv_stack_without_the_port_program_callback_is_refused_and_named(self):
        with self.assertRaises(ValueError) as context:
            double_read_sites.site_of("flashkv", ["fsim_program", "append_slot", "anchor_log_append"])
        self.assertEqual(str(context.exception), "flashkv: the stack holds no flash layer function")

    def test_unknown_library_is_refused_and_named(self):
        with self.assertRaises(ValueError) as context:
            double_read_sites.site_of("nosuchlib", LFS_READ + ["lfs_bd_read", "lfs_dir_find"])
        self.assertEqual(str(context.exception), "no flash layer is known for 'nosuchlib'")


class RowsTest(unittest.TestCase):
    def test_event_and_site_records_are_counted_per_group_in_sorted_order(self):
        # Literal counts from RECORDS. The lfs_dir_fetchmatch group of one-instance reads has four events: the
        # reads at cut 33 with choices (2, 0) at operations 39 and 41, the second of them through lfs_bd_crc, the
        # read at cut 33 with choices (2, 1), and the read at cut 40 with choices (0,); they make three runs
        # and two cases. The flashdb site record adds its 3 events and 2 runs to its group.
        self.assertEqual(
            double_read_sites.rows("check_double_reads", RECORDS, NameResolver()),
            [
                ["littlefs", "read_again_by_one_instance", "lfs_dir_fetchmatch", 4, 3, 2],
                ["littlefs", "read_again_by_one_instance", "lfs_dir_getslice", 1, 1, 1],
                ["littlefs", "read_again_by_a_later_instance", "lfs_dir_fetchmatch", 1, 1, 1],
                ["littlefs", "programmed_while_unsettled", "lfs_dir_commitprog", 1, 1, 1],
                ["flashdb", "read_again_by_a_later_instance", "read_kv", 3, 2, 1],
            ])

    def test_other_record_types_are_left_out(self):
        other = dict(event_record("read_again_by_one_instance", READ_FETCH), record_type="sample_result")
        self.assertEqual(double_read_sites.rows("check_double_reads", [other], NameResolver()), [])

    def test_each_distinct_offset_is_resolved_by_one_call(self):
        resolver = NameResolver()
        double_read_sites.rows("check_double_reads", RECORDS, resolver)
        self.assertEqual(resolver.calls, [("check_double_reads", RESOLVED_OFFSETS)])

    def test_record_whose_stack_holds_no_layer_function_refuses_the_rows(self):
        stack_without_layer = [0x100, 0x200, 0x500]
        with self.assertRaises(ValueError) as context:
            double_read_sites.rows("check_double_reads",
                                   [event_record("read_again_by_one_instance", stack_without_layer)],
                                   NameResolver())
        self.assertEqual(str(context.exception), "littlefs: the stack holds no flash layer function")


class CasesTest(unittest.TestCase):
    """A case is one cut of an exploration: the seed, the cut, the value-change bound and the three switches. A
    run is a case and the choices."""

    def test_cuts_with_one_index_and_different_seeds_are_two_cases_and_two_runs(self):
        found = [event_record("read_again_by_one_instance", READ_FETCH, workload_seed=1),
                 event_record("read_again_by_one_instance", READ_FETCH, workload_seed=2)]
        self.assertEqual(
            double_read_sites.rows("check_double_reads", found, NameResolver()),
            [["littlefs", "read_again_by_one_instance", "lfs_dir_fetchmatch", 2, 2, 2]])

    def test_cuts_that_differ_in_one_field_of_the_case_are_two_cases_and_two_runs(self):
        for field, value in [("max_value_changes", 2), ("retry_interrupted_update", True),
                             ("preload_before_update", True), ("choose_completed_units", True)]:
            with self.subTest(field=field):
                found = [event_record("read_again_by_one_instance", READ_FETCH),
                         event_record("read_again_by_one_instance", READ_FETCH, **{field: value})]
                self.assertEqual(
                    double_read_sites.rows("check_double_reads", found, NameResolver()),
                    [["littlefs", "read_again_by_one_instance", "lfs_dir_fetchmatch", 2, 2, 2]])

    def test_runs_of_one_case_with_different_choices_are_two_runs_and_one_case(self):
        found = [event_record("read_again_by_one_instance", READ_FETCH, choices=(2, 0)),
                 event_record("read_again_by_one_instance", READ_FETCH, choices=(2, 1))]
        self.assertEqual(
            double_read_sites.rows("check_double_reads", found, NameResolver()),
            [["littlefs", "read_again_by_one_instance", "lfs_dir_fetchmatch", 2, 2, 1]])

    def test_events_of_one_run_are_one_run_and_one_case(self):
        found = [event_record("read_again_by_one_instance", READ_FETCH, operation=39),
                 event_record("read_again_by_one_instance", READ_FETCH, operation=41)]
        self.assertEqual(
            double_read_sites.rows("check_double_reads", found, NameResolver()),
            [["littlefs", "read_again_by_one_instance", "lfs_dir_fetchmatch", 2, 1, 1]])

    def test_site_records_with_one_cut_index_and_different_seeds_are_two_cases(self):
        found = [site_record("read_again_by_one_instance", READ_FETCH, library="littlefs", cut=33, event_count=2,
                             run_count=1, workload_seed=1),
                 site_record("read_again_by_one_instance", READ_FETCH, library="littlefs", cut=33, event_count=3,
                             run_count=2, workload_seed=2)]
        self.assertEqual(
            double_read_sites.rows("check_double_reads", found, NameResolver()),
            [["littlefs", "read_again_by_one_instance", "lfs_dir_fetchmatch", 5, 3, 2]])

    def test_site_record_and_event_record_of_one_case_are_one_case(self):
        found = [site_record("read_again_by_one_instance", READ_FETCH, library="littlefs", cut=33, event_count=3,
                             run_count=2),
                 event_record("read_again_by_one_instance", READ_FETCH, cut=33)]
        self.assertEqual(
            double_read_sites.rows("check_double_reads", found, NameResolver()),
            [["littlefs", "read_again_by_one_instance", "lfs_dir_fetchmatch", 4, 3, 1]])


class TableTest(unittest.TestCase):
    def test_table_holds_the_rows_under_the_headers(self):
        self.assertEqual(
            double_read_sites.table("check_double_reads", RECORDS, NameResolver()),
            "| Library | Event | Site | Events | Runs | Cases |\n"
            "|---|---|---|---|---|---|\n"
            "| littlefs | read_again_by_one_instance | lfs_dir_fetchmatch | 4 | 3 | 2 |\n"
            "| littlefs | read_again_by_one_instance | lfs_dir_getslice | 1 | 1 | 1 |\n"
            "| littlefs | read_again_by_a_later_instance | lfs_dir_fetchmatch | 1 | 1 | 1 |\n"
            "| littlefs | programmed_while_unsettled | lfs_dir_commitprog | 1 | 1 | 1 |\n"
            "| flashdb | read_again_by_a_later_instance | read_kv | 3 | 2 | 1 |\n")

    def test_no_records_give_the_headers_alone(self):
        self.assertEqual(
            double_read_sites.table("check_double_reads", [], NameResolver()),
            "| Library | Event | Site | Events | Runs | Cases |\n|---|---|---|---|---|---|\n")


class LibraryRunsTest(unittest.TestCase):
    """The sites of the events that check_double_reads writes for five libraries, with the workload seed
    539365400 (0x20261018), a bound of one value change, the choices 2 and 22 zeros, and no switch. Each cut is
    one at which the tool writes events for its library. A row is the library, the event and the site; each
    comment names the library line that calls the function of the flash layer under the site. The counts of
    events are left to the littlefs run below, whose six events are derived from its trace."""

    def sites(self, library, geometry, cut):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "events.jsonl"
            subprocess.run([TOOL, library, geometry, "539365400", str(cut), "1", CHOICES, str(output)],
                           capture_output=True, text=True, check=True)
            return [row[:3] for row in double_read_sites.rows(TOOL, records.read_records([output]))]

    def test_flashdb_run_names_the_header_read_and_the_status_write(self):
        # read_kv reads the header of a KV with _fdb_flash_read (fdb_kvdb.c:356); del_kv marks a KV deleted with
        # _fdb_write_status (fdb_kvdb.c:964) while move_kv moves it.
        self.assertEqual(
            self.sites("flashdb", "16x4096-prog1", 156),
            [["flashdb", "read_again_by_one_instance", "read_kv"],
             ["flashdb", "read_again_by_a_later_instance", "read_kv"],
             ["flashdb", "programmed_while_unsettled", "del_kv"]])

    def test_flashdb_run_names_the_next_header_search_and_the_erased_tail_scan(self):
        # find_next_kv_addr reads a buffer of the sector with _fdb_flash_read, looking for the next KV header
        # (fdb_kvdb.c:295); read_sector_info scans for the erased tail with _fdb_continue_ff_addr
        # (fdb_kvdb.c:479).
        self.assertEqual(
            self.sites("flashdb", "16x4096-prog1", 159),
            [["flashdb", "read_again_by_one_instance", "find_next_kv_addr"],
             ["flashdb", "read_again_by_one_instance", "read_sector_info"],
             ["flashdb", "read_again_by_a_later_instance", "find_next_kv_addr"]])

    def test_spiffs_run_names_the_name_visitor_and_the_stat(self):
        # spiffs_object_find_object_index_header_by_name_v reads a page header with spiffs_phys_rd to compare its
        # name (spiffs_nucleus.c:1662); spiffs_stat_pix reads the header of the page it is given
        # (spiffs_hydrogen.c:730).
        self.assertEqual(
            self.sites("spiffs", "16x4096-prog1", 239),
            [["spiffs", "read_again_by_one_instance", "spiffs_object_find_object_index_header_by_name_v"],
             ["spiffs", "read_again_by_one_instance", "spiffs_stat_pix"],
             ["spiffs", "read_again_by_a_later_instance", "spiffs_object_find_object_index_header_by_name_v"]])

    def test_spiffs_run_names_the_lookup_visitor(self):
        # spiffs_obj_lu_find_entry_visitor reads the object lookup pages with spiffs_phys_rd
        # (spiffs_nucleus.c:166).
        self.assertEqual(
            self.sites("spiffs", "16x4096-prog1", 238),
            [["spiffs", "read_again_by_one_instance", "spiffs_obj_lu_find_entry_visitor"],
             ["spiffs", "read_again_by_a_later_instance", "spiffs_obj_lu_find_entry_visitor"]])

    def test_zephyr_nvs_run_names_the_startup_compare_and_the_last_entry_recovery(self):
        # nvs_startup compares a region with the erase value with nvs_flash_cmp_const (nvs.c:985); the later
        # instance reads in nvs_recover_last_ate (nvs.c:612) when it recovers the last entry of a sector.
        self.assertEqual(
            self.sites("zephyr_nvs", "16x4096-prog1", 810),
            [["zephyr_nvs", "read_again_by_one_instance", "nvs_startup"],
             ["zephyr_nvs", "read_again_by_a_later_instance", "nvs_recover_last_ate"]])

    def test_zephyr_nvs_run_names_the_entry_walk_and_the_startup_entry_read(self):
        # nvs_prev_ate reads the entries newest first with nvs_flash_ate_rd (nvs.c:639); nvs_startup reads an
        # entry with nvs_flash_ate_rd (nvs.c:1049).
        self.assertEqual(
            self.sites("zephyr_nvs", "16x4096-prog1", 811),
            [["zephyr_nvs", "read_again_by_one_instance", "nvs_prev_ate"],
             ["zephyr_nvs", "read_again_by_one_instance", "nvs_startup"],
             ["zephyr_nvs", "read_again_by_a_later_instance", "nvs_recover_last_ate"]])

    def test_zms_run_names_the_entry_write(self):
        # zms_write stores an entry with zms_flash_write_entry (zms.c:1691), which programs the data with
        # zms_flash_data_wrt and the entry with zms_flash_ate_wrt.
        self.assertEqual(
            self.sites("zms", "16x4096-prog1", 442),
            [["zms", "programmed_while_unsettled", "zms_write"],
             ["zms", "programmed_without_a_read", "zms_write"]])

    def test_zms_run_names_the_entry_walk_and_the_initialisation(self):
        # zms_init reads the first entry of a sector with zms_flash_ate_rd (zms.c:1267); zms_prev_ate reads the
        # entries newest first (zms.c:709); zms_recover_last_ate reads the entries of the sector it recovers
        # (zms.c:644).
        self.assertEqual(
            self.sites("zms", "16x4096-prog1", 443),
            [["zms", "read_again_by_one_instance", "zms_init"],
             ["zms", "read_again_by_one_instance", "zms_prev_ate"],
             ["zms", "read_again_by_a_later_instance", "zms_recover_last_ate"]])

    def test_esp_idf_nvs_run_names_the_page_methods_that_call_the_partition(self):
        # Page::mLoadEntryTable reads the entry table with read_raw (nvs_page.cpp:572); Page::alterEntryState and
        # Page::alterEntryRangeState write the entry table with write_raw (nvs_page.cpp:837 and 865).
        self.assertEqual(
            self.sites("esp_idf_nvs", "16x4096-prog1", 174),
            [["esp_idf_nvs", "read_again_by_a_later_instance", PAGE_LOAD_ENTRY_TABLE],
             ["esp_idf_nvs", "programmed_while_unsettled", PAGE_ALTER_ENTRY_RANGE_STATE],
             ["esp_idf_nvs", "programmed_while_unsettled", PAGE_ALTER_ENTRY_STATE]])


class LittlefsRunTest(unittest.TestCase):
    """The run of tests/harness/double_read_scan/test_double_read_scan.c, written by check_double_reads and
    read by the script through addr2line. The six events of the run are the six later reads of byte 496:
    the reads at operations 39, 41, 47, 49 and 51 are by the instance that read the byte last, which gives
    five read_again_by_one_instance events; the read at operation 44 is by instance 3, while the byte was
    last read by instance 2 at operation 41, which gives one read_again_by_a_later_instance event. All six
    read in lfs_dir_fetchmatch, which calls lfs_bd_read, so the table has one site with two rows."""

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.events = Path(self.directory.name) / "events.jsonl"
        subprocess.run([TOOL, "littlefs", "8x256-prog16", "539365400", "33", "1", CHOICES, str(self.events)],
                       capture_output=True, text=True, check=True)

    def tearDown(self):
        self.directory.cleanup()

    def test_the_script_prints_the_two_event_rows_of_the_littlefs_run(self):
        output = subprocess.run([sys.executable, str(SCRIPT), TOOL, str(self.events)],
                                capture_output=True, text=True, check=True).stdout
        self.assertEqual(
            output,
            "| Library | Event | Site | Events | Runs | Cases |\n"
            "|---|---|---|---|---|---|\n"
            "| littlefs | read_again_by_one_instance | lfs_dir_fetchmatch | 5 | 1 | 1 |\n"
            "| littlefs | read_again_by_a_later_instance | lfs_dir_fetchmatch | 1 | 1 | 1 |\n")


if __name__ == "__main__":
    unittest.main()
