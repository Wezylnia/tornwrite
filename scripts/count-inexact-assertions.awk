# Counts the inexact assertions of one C test source. An inexact assertion is a Unity assertion whose
# name contains GREATER, LESS, WITHIN or NOT_EQUAL, or a TEST_ASSERT_TRUE or TEST_ASSERT_FALSE, with
# or without _MESSAGE, whose argument, with every "->" removed, contains "<", ">", "||", "strstr" or
# a call whose name contains "contains"; a TEST_ASSERT_TRUE whose argument contains "!=" and a
# TEST_ASSERT_FALSE whose argument contains "==" also count. The argument is read with its
# parentheses balanced across lines. The macros of tests/inexact_assertions.h are not counted. Comments are removed and the
# contents of string and character literals are masked before the assertions are read. Run with:
# awk -f scripts/count-inexact-assertions.awk <file>

# Returns one source line with its comments removed and its literal contents masked. `in_block`
# carries a block comment across lines.
function mask_line(line,    out, i, c, n, len, quote) {
    out = ""
    quote = ""
    len = length(line)
    for (i = 1; i <= len; i++) {
        c = substr(line, i, 1)
        n = substr(line, i + 1, 1)
        if (in_block) {
            if (c == "*" && n == "/") {
                in_block = 0
                i++
            }
            out = out " "
        } else if (quote != "") {
            if (c == "\\") {
                i++
                out = out "_"
            } else if (c == quote) {
                quote = ""
                out = out c
            } else {
                out = out "_"
            }
        } else if (c == "/" && n == "*") {
            in_block = 1
            i++
            out = out " "
        } else if (c == "/" && n == "/") {
            break
        } else if (c == "\"" || c == "'") {
            quote = c
            out = out c
        } else {
            out = out c
        }
    }
    return out " "
}

# Returns the text between the parentheses that open `text`, which starts with "(".
function argument_of(text,    i, c, depth, out, len) {
    depth = 0
    out = ""
    len = length(text)
    for (i = 1; i <= len; i++) {
        c = substr(text, i, 1)
        if (c == "(") {
            depth++
            if (depth == 1) {
                continue
            }
        } else if (c == ")") {
            depth--
            if (depth == 0) {
                break
            }
        }
        out = out c
    }
    return out
}

# Returns 1 when the assertion `name(arg)` is inexact by the counting rule, and 0 otherwise.
function is_inexact(name, arg,    a) {
    if (name ~ /GREATER|LESS|WITHIN|NOT_EQUAL/) {
        return 1
    }
    if (name !~ /^TEST_ASSERT_(TRUE|FALSE)(_MESSAGE)?$/) {
        return 0
    }
    a = arg
    gsub(/->/, "", a)
    if (a ~ /[<>]/ || a ~ /\|\|/ || a ~ /strstr/ || a ~ /contains[A-Za-z0-9_]*[ \t]*\(/) {
        return 1
    }
    if (name ~ /^TEST_ASSERT_TRUE/ && a ~ /!=/) {
        return 1
    }
    if (name ~ /^TEST_ASSERT_FALSE/ && a ~ /==/) {
        return 1
    }
    return 0
}

# Returns the number of inexact assertions in the masked text `s`.
function count_inexact(s,    total, pos, start, k, rest, name, after) {
    total = 0
    pos = 1
    while ((k = index(substr(s, pos), "TEST_ASSERT_")) > 0) {
        start = pos + k - 1
        rest = substr(s, start)
        name = rest
        sub(/[^A-Za-z0-9_].*$/, "", name)
        pos = start + length(name)
        after = substr(rest, length(name) + 1)
        sub(/^[ \t]*/, "", after)
        if (substr(after, 1, 1) == "(" && is_inexact(name, argument_of(after))) {
            total++
        }
    }
    return total
}

BEGIN {
    in_block = 0
    flat = ""
}

{
    flat = flat mask_line($0)
}

END {
    print count_inexact(flat)
}
