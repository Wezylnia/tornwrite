"""Renders the analysis tables as Markdown. A null value is written as null, a boolean as yes or no, and a
pipe inside a cell is escaped, so that every row keeps its columns."""


def cell(value):
    """Returns the text of one table cell."""
    if value is None:
        text = "null"
    elif isinstance(value, bool):
        text = "yes" if value else "no"
    else:
        text = str(value)
    return text.replace("|", "\\|")


def table(headers, rows):
    """Returns a Markdown table with the headers and the rows. A row whose width differs from the headers
    raises a ValueError."""
    lines = ["| " + " | ".join(headers) + " |", "|" + "---|" * len(headers)]
    for row in rows:
        if len(row) != len(headers):
            raise ValueError(f"row of {len(row)} cells under {len(headers)} headers: {row!r}")
        lines.append("| " + " | ".join(cell(value) for value in row) + " |")
    return "\n".join(lines) + "\n"
