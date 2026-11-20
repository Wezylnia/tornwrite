#!/usr/bin/env bash
# Watches the units of a graded run. For each unit of the unit list that has started and has no done marker,
# it takes the unit's last sign of life from its status files: each explorer run rewrites logs/<copy>-dev<bound>.status
# after every run, so the newest of them moves with the unit's work, and a run that never ends stops moving it. Until
# a unit has a status file, its sign of life is the time of its unit-line.txt, which the driver writes when the unit
# starts. The record bytes do not count: a unit writes its records as its cases end, which can be far apart.
# The script appends one line per unit to watch.log, ending with the first line of that newest status file, which shows
# the case, the cut and the run count at the time of the check. It prints each unit whose last sign of life is at
# least the stall time old, and it never stops a unit. A run reads the files only, and nothing is kept between runs.
#
# Usage: scripts/graded-matrix-watch.sh <output directory> <unit list> <stall seconds>
#   <stall seconds>  a unit whose last sign of life is at least this old is printed; 1800 is half an hour
# Output: stdout, one "stalled: unit <index>, status unchanged since <time>" line per stalled unit; watch.log, one line
# per started unit, "<time> unit <index> last_change <time>", followed by " status <line>" when the unit has a status
# line.
set -u
export LC_ALL=C

if [ $# -ne 3 ]; then
    echo "usage: $0 <output directory> <unit list> <stall seconds>" >&2
    exit 2
fi
case "$3" in
    ''|*[!0-9]*)
        echo "stall seconds must be a whole number, not '$3'" >&2
        exit 2
        ;;
esac
OUT=$(cd "$1" && pwd)
LIST=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
STALL=$3
NOW=$(date +%s)

# newest_status <unit directory>: prints "<modification time> <path>" of the status file in the unit's logs that changed
# last, and nothing when the unit has no status file.
newest_status() {
    find "$1/logs" -name '*.status' -type f -printf '%T@ %p\n' 2> /dev/null | sort -n | tail -n 1
}

while read -r index _; do
    unit="$OUT/units/$(printf '%07d' "$index")"
    [ -d "$unit" ] || continue
    [ -f "$unit/done" ] && continue
    newest=$(newest_status "$unit")
    status_line=""
    if [ -n "$newest" ]; then
        change=${newest%%.*}
        status_line=$(head -n 1 "${newest#* }")
    elif [ -f "$unit/unit-line.txt" ]; then
        change=$(stat -c %Y "$unit/unit-line.txt")
    else
        change=$(stat -c %Y "$unit")
    fi
    printf '%s unit %s last_change %s%s\n' "$(date -u -d "@$NOW" +%Y-%m-%dT%H:%M:%SZ)" "$index" \
        "$(date -u -d "@$change" +%Y-%m-%dT%H:%M:%SZ)" "${status_line:+ status $status_line}" >> "$OUT/watch.log"
    if [ $((NOW - change)) -ge "$STALL" ]; then
        echo "stalled: unit $index, status unchanged since $(date -u -d "@$change" +%Y-%m-%dT%H:%M:%SZ)"
    fi
done < "$LIST"
