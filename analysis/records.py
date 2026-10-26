"""Reads JSON Lines records from files and from the .jsonl files of directories, and selects the records
of one type."""

import json
from pathlib import Path


def expand_paths(paths):
    """Returns the files named by the paths. A directory stands for its .jsonl files, in sorted order."""
    files = []
    for entry in paths:
        path = Path(entry)
        if path.is_dir():
            files.extend(sorted(path.rglob("*.jsonl")))
        else:
            files.append(path)
    return files


def read_records(paths):
    """Returns every record of the files named by the paths, in file order and line order. Blank lines are
    skipped. A line that is not JSON raises a ValueError that names the file and the line."""
    records = []
    for path in expand_paths(paths):
        with path.open(encoding="utf-8") as stream:
            for line_number, line in enumerate(stream, start=1):
                if not line.strip():
                    continue
                try:
                    records.append(json.loads(line))
                except json.JSONDecodeError as error:
                    raise ValueError(f"{path}:{line_number}: {error}") from error
    return records


def select(records, record_type):
    """Returns the records whose record_type is record_type, in their order."""
    return [record for record in records if record.get("record_type") == record_type]
