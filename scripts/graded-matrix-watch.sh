#!/usr/bin/env bash
# Watches the units of a graded run. For each unit of the unit list that has started and has no done marker,
# it sums the bytes of the unit's files, takes the time its bytes last changed from the state of the previous
# run, and appends one line to watch.log. It prints each unit whose bytes have not changed for the stall time,
# and it never stops a unit. The state is kept in watch-state.tsv, so each run compares with the one before it.
# A run reads the files only; a unit's output is never written here.
#
# Usage: scripts/graded-matrix-watch.sh <output directory> <unit list> <stall seconds>
#   <stall seconds>  a unit whose bytes have not changed for this long is printed; 7200 is two hours
# Output: stdout, one "stalled: unit <index>" line per stalled unit; watch.log, one line per started unit.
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
STATE="$OUT/watch-state.tsv"
NOW=$(date +%s)
touch "$STATE"
declare -A last_bytes=() last_change=()
while read -r index bytes change; do
    last_bytes[$index]=$bytes
    last_change[$index]=$change
done < "$STATE"
: > "$STATE.new"

while read -r index _; do
    unit="$OUT/units/$(printf '%07d' "$index")"
    [ -d "$unit" ] || continue
    [ -f "$unit/done" ] && continue
    bytes=$(find "$unit" -type f -printf '%s\n' | awk '{ sum += $1 } END { print sum + 0 }')
    change=${last_change[$index]:-$NOW}
    if [ -z "${last_bytes[$index]:-}" ] || [ "$bytes" != "${last_bytes[$index]}" ]; then
        change=$NOW
    fi
    printf '%s\t%s\t%s\n' "$index" "$bytes" "$change" >> "$STATE.new"
    printf '%s unit %s bytes %s last_change %s\n' "$(date -u -d "@$NOW" +%Y-%m-%dT%H:%M:%SZ)" \
        "$index" "$bytes" "$(date -u -d "@$change" +%Y-%m-%dT%H:%M:%SZ)" >> "$OUT/watch.log"
    if [ $((NOW - change)) -ge "$STALL" ]; then
        echo "stalled: unit $index, bytes unchanged since $(date -u -d "@$change" +%Y-%m-%dT%H:%M:%SZ)"
    fi
done < "$LIST"
mv "$STATE.new" "$STATE"
