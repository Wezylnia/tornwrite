"""The footprint table: the ROM and RAM sizes of each library, from its footprint records. A library may have a
record with the static sizes and a second record with the heap and the stack, and the second one holds the
RAM total. The table takes the record that holds the RAM total, and refuses a library whose records do not
decide its row."""

import libraries
import markdown
import records

HEADERS = ["library", "status", "reason", "caller buffer bytes", "rom text bytes", "rom rodata bytes",
           "rom data bytes", "rom bytes", "ram data bytes", "ram bss bytes", "heap peak bytes",
           "heap peak allocations", "stack bytes", "ram bytes"]


def chosen_record(library, group):
    """Returns the record of a library that holds its RAM total, or the only record when no record holds one.
    Two records that hold a RAM total, or several records without one, raise a ValueError."""
    complete = [record for record in group if record["ram_bytes"] is not None]
    if len(complete) > 1:
        raise ValueError(f"{library}: more than one footprint record holds a RAM total")
    if complete:
        return complete[0]
    if len(group) != 1:
        raise ValueError(f"{library}: {len(group)} footprint records and none holds a RAM total")
    return group[0]


def table_rows(footprint_records):
    """Returns one row per library, in the table order, with the sizes of the chosen record."""
    groups = {}
    for record in footprint_records:
        groups.setdefault(record["library"], []).append(record)
    rows = []
    for library in sorted(groups, key=libraries.order):
        record = chosen_record(library, groups[library])
        rows.append([library, record["status"], record["reason"], record["caller_buffer_bytes"],
                     record["rom_text_bytes"], record["rom_rodata_bytes"], record["rom_data_bytes"],
                     record["rom_bytes"], record["ram_data_bytes"], record["ram_bss_bytes"],
                     record["heap_peak_bytes"], record["heap_peak_allocations"], record["stack_bytes"],
                     record["ram_bytes"]])
    return rows


def table_sections(all_records):
    """Returns the footprint table as a (title, headers, rows) triple in a list, computed from the footprint
    records."""
    return [("Footprint", HEADERS, table_rows(records.select(all_records, "footprint_result")))]


def render_sections(sections):
    """Returns the Markdown of the sections: each table without a heading, since the footprint table is the
    whole file."""
    return "".join(markdown.table(headers, rows) for _, headers, rows in sections)


def render(all_records):
    """Returns the Markdown of the footprint table, computed from the footprint records."""
    return render_sections(table_sections(all_records))
