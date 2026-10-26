"""Builds the footprint record of one library: one JSON line whose fields are in the order of docs/library-footprint.md.

The command line takes a JSON file with the library, the workload's key and value sizes, and either the measured
sizes or the first compiler error of a library that did not build, and prints the record. ROM is the text, the
read-only data and the initial data. RAM is the data, the bss, the caller's buffers, and the heap and the stack
when they are measured."""

import json
import sys

SCHEMA_VERSION = 1
RECORD_TYPE = "footprint_result"
LIBRARIES = ("littlefs", "flashdb", "spiffs", "flashkv", "zephyr_nvs", "zms", "esp_idf_nvs")
MEASURED_SIZES = ("text_bytes", "rodata_bytes", "data_bytes", "bss_bytes", "stack_bytes")
HEAP_SIZES = ("heap_peak_bytes", "heap_peak_allocations")


def check_size(name, value):
    """Refuses a size that is not a non-negative integer."""
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        raise ValueError(f"{name} must be a non-negative integer, got {value!r}")


def check_library(library):
    """Refuses a library name that is not one of the seven libraries of the comparison."""
    if library not in LIBRARIES:
        raise ValueError(f"unknown library {library!r}")


def caller_buffer_bytes(key_bytes, value_bytes):
    """Returns the caller's buffers of one workload operation: the key, the value of a put and the value of a get."""
    check_size("key_bytes", key_bytes)
    check_size("value_bytes", value_bytes)
    return key_bytes + 2 * value_bytes


def build_measured_record(library, key_bytes, value_bytes, measured):
    """Returns the record of a library that built. The heap fields and the RAM total are null when the heap sizes
    are absent from measured, which is the case before the heap run."""
    check_library(library)
    caller = caller_buffer_bytes(key_bytes, value_bytes)
    sizes = {name: measured[name] for name in MEASURED_SIZES}
    heap_bytes = measured.get("heap_peak_bytes")
    heap_allocations = measured.get("heap_peak_allocations")
    for name, value in list(sizes.items()) + [(name, measured.get(name)) for name in HEAP_SIZES]:
        if value is not None:
            check_size(name, value)
    ram = None
    if heap_bytes is not None:
        ram = sizes["data_bytes"] + sizes["bss_bytes"] + caller + heap_bytes + sizes["stack_bytes"]
    return {
        "schema_version": SCHEMA_VERSION,
        "record_type": RECORD_TYPE,
        "library": library,
        "status": "measured",
        "reason": None,
        "caller_buffer_bytes": caller,
        "rom_text_bytes": sizes["text_bytes"],
        "rom_rodata_bytes": sizes["rodata_bytes"],
        "rom_data_bytes": sizes["data_bytes"],
        "rom_bytes": sizes["text_bytes"] + sizes["rodata_bytes"] + sizes["data_bytes"],
        "ram_data_bytes": sizes["data_bytes"],
        "ram_bss_bytes": sizes["bss_bytes"],
        "heap_peak_bytes": heap_bytes,
        "heap_peak_allocations": heap_allocations,
        "stack_bytes": sizes["stack_bytes"],
        "ram_bytes": ram,
    }


def build_not_measured_record(library, key_bytes, value_bytes, reason):
    """Returns the record of a library that did not build: the first compiler error as the reason, and null in every
    measured field. The caller's buffers are not a measurement, so they stay."""
    check_library(library)
    if not isinstance(reason, str) or reason == "":
        raise ValueError("a not_measured record needs the first compiler error as its reason")
    return {
        "schema_version": SCHEMA_VERSION,
        "record_type": RECORD_TYPE,
        "library": library,
        "status": "not_measured",
        "reason": reason,
        "caller_buffer_bytes": caller_buffer_bytes(key_bytes, value_bytes),
        "rom_text_bytes": None,
        "rom_rodata_bytes": None,
        "rom_data_bytes": None,
        "rom_bytes": None,
        "ram_data_bytes": None,
        "ram_bss_bytes": None,
        "heap_peak_bytes": None,
        "heap_peak_allocations": None,
        "stack_bytes": None,
        "ram_bytes": None,
    }


def record_from_input(data):
    """Returns the record that an input object describes: a reason makes a not_measured record, and otherwise the
    object holds the measured sizes."""
    if "reason" in data:
        return build_not_measured_record(data["library"], data["key_bytes"], data["value_bytes"], data["reason"])
    return build_measured_record(data["library"], data["key_bytes"], data["value_bytes"], data["measured"])


def to_json_line(record):
    """Returns the record as one JSON line with its fields in their order."""
    return json.dumps(record)


def main(argv):
    """Prints the record of the input file named by argv[1]. Returns 0, or 2 for a wrong argument count."""
    if len(argv) != 2:
        print("usage: footprint_record.py <input.json>", file=sys.stderr)
        return 2
    with open(argv[1], encoding="utf-8") as handle:
        data = json.load(handle)
    print(to_json_line(record_from_input(data)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
