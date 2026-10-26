"""Renders the analysis tables as Markdown. A null value is written as null, a boolean as yes or no, and a
pipe inside a cell is escaped, so that every row keeps its columns."""


def value_text(value):
    """Returns the text of one table value: null for None, yes or no for a boolean, and the string of any other
    value."""
    if value is None:
        return "null"
    if isinstance(value, bool):
        return "yes" if value else "no"
    return str(value)


def cell(value):
    """Returns the text of one Markdown table cell, with its pipes escaped."""
    return value_text(value).replace("|", "\\|")


def table(headers, rows):
    """Returns a Markdown table with the headers and the rows. A row whose width differs from the headers
    raises a ValueError."""
    lines = ["| " + " | ".join(headers) + " |", "|" + "---|" * len(headers)]
    for row in rows:
        if len(row) != len(headers):
            raise ValueError(f"row of {len(row)} cells under {len(headers)} headers: {row!r}")
        lines.append("| " + " | ".join(cell(value) for value in row) + " |")
    return "\n".join(lines) + "\n"


def titled_tables(sections):
    """Returns the Markdown of the sections, (title, headers, rows) triples, each table under a second-level
    heading of its title."""
    return "\n".join(f"## {title}\n\n{table(headers, rows)}" for title, headers, rows in sections)
