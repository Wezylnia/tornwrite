"""Renders the analysis tables as one static HTML page, the results board. The page has a part for each input that
was given, and a section for each table of the part, with the same rows as the Markdown tables. A null value is
written as null, a boolean as yes or no, and the characters that HTML reads as markup are escaped. The page has no
script, no external file and no timestamp, so two runs over the same records write the same bytes."""

import markdown

TITLE = "Flash durability results"
STYLE_LINES = (
    "body { font-family: system-ui, sans-serif; margin: 16px; line-height: 1.4; color: #1c1c1e; background: #fff; }",
    "h1 { font-size: 1.5em; }",
    "h2 { font-size: 1.25em; margin-top: 2em; }",
    "h3 { font-size: 1em; margin-top: 1.5em; }",
    ".scroll { overflow-x: auto; }",
    "table { border-collapse: collapse; font-size: 0.9em; }",
    "th, td { border: 1px solid #c7c7cc; padding: 4px 8px; text-align: left; vertical-align: top; }",
    "td { white-space: nowrap; }",
    "th { background: #f2f2f7; }",
)
MARKUP_ESCAPES = (("&", "&amp;"), ("<", "&lt;"), (">", "&gt;"), ('"', "&quot;"))


def escape(text):
    """Returns the text with the characters that HTML reads as markup escaped. The ampersand is escaped first."""
    for character, entity in MARKUP_ESCAPES:
        text = text.replace(character, entity)
    return text


def html_cell(value):
    """Returns the HTML text of one table value: the text of markdown.value_text, escaped."""
    return escape(markdown.value_text(value))


def html_table(headers, rows):
    """Returns an HTML table with a head row of the headers and a body row for each row. A row whose width
    differs from the headers raises a ValueError."""
    lines = ["<table>", "<thead>",
             "<tr>" + "".join(f"<th>{escape(str(header))}</th>" for header in headers) + "</tr>",
             "</thead>", "<tbody>"]
    for row in rows:
        if len(row) != len(headers):
            raise ValueError(f"row of {len(row)} cells under {len(headers)} headers: {row!r}")
        lines.append("<tr>" + "".join(f"<td>{html_cell(value)}</td>" for value in row) + "</tr>")
    lines += ["</tbody>", "</table>"]
    return "\n".join(lines) + "\n"


def render_board(parts):
    """Returns the HTML document of the board. The parts are pairs of a part title and the sections of that part,
    where each section is a (title, headers, rows) triple. Each part is a second-level heading, and each section a
    third-level heading over its table, which sits in a box that scrolls sideways on a narrow screen."""
    lines = [
        "<!DOCTYPE html>",
        '<html lang="en">',
        "<head>",
        '<meta charset="utf-8">',
        '<meta name="viewport" content="width=device-width, initial-scale=1">',
        f"<title>{TITLE}</title>",
        "<style>",
        *STYLE_LINES,
        "</style>",
        "</head>",
        "<body>",
        f"<h1>{TITLE}</h1>",
    ]
    for part_title, sections in parts:
        lines.append(f"<h2>{escape(part_title)}</h2>")
        for title, headers, rows in sections:
            lines.append(f"<h3>{escape(title)}</h3>")
            lines.append('<div class="scroll">')
            lines.append(html_table(headers, rows).rstrip("\n"))
            lines.append("</div>")
    lines += ["</body>", "</html>"]
    return "\n".join(lines) + "\n"
