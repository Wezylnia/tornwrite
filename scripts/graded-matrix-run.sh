#!/usr/bin/env bash
# Runs the units of the graded matrix that a unit list names, for the stores that the stores
# word names. A unit is one model cell of one store, seed, workload family and cut kind;
# scripts/graded-matrix-units.sh writes the unit lists. Each unit runs in two copies, which must be
# identical, and an erase cell that completes at the first deviation bound also runs at the larger one. A unit
# is written to units/<index>/ and marked done by its last step, so a run that stops loses only its running
# units, and a run skips every unit that is done. Units start longest first; the merge puts them back in index
# order. A store that the stores word does not name waits for a later run, and its units keep their indexes.
#
# Usage: scripts/graded-matrix-run.sh <build directory> <output directory> <run limit> <jobs> <unit list> <stores>
#   <build directory>  a CMake build directory that holds tools/run_exploration
#   <run limit>        the runs per case of the first attempt; a cell that stops at the limit runs once more
#                      at ten times the limit
#   <jobs>             the units that run at once, a positive integer; each job runs one explorer
#   <unit list>        lines of "index seconds seed library family cut cell" from graded-matrix-units.sh
#   <stores>           store names separated by commas, each one of STUDY_STORES in scripts/study-cells.sh
#
# Output: selected-units.tsv (the unit lines of the named stores), and per unit, in units/<index>/:
#   copy-a, copy-b     the records of each copy
#   logs/              for each run: a tab-separated line, its errors, and whether its record is complete
#   unit.tsv           the lines of the runs, copy a before copy b
#   unit.errors        the standard error of the explorer
#   identity.log       empty when the two copies are identical
#   sha256.txt         the SHA-256 of each record of copy a
#   done               written last; a unit without it runs again
# The verdict analysis is not run here. graded-matrix-merge.sh runs it and records its status, which does not
# stop a merge. The job count is an argument: the jobs times the peak memory of one explorer must fit in the
# memory of the machine.
set -u
export LC_ALL=C
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/scripts/study-cells.sh"

if [ $# -ne 6 ]; then
    echo "usage: $0 <build directory> <output directory> <run limit> <jobs> <unit list> <stores>" >&2
    exit 2
fi
BUILD=$(cd "$1" && pwd)
mkdir -p "$2" && OUT=$(cd "$2" && pwd)
RUN_LIMIT=$3
JOBS=$4
LIST=$(cd "$(dirname "$5")" && pwd)/$(basename "$5")
STORES=$6
TOOL="$BUILD/tools/run_exploration"
case "$JOBS" in
    ''|*[!0-9]*|0)
        echo "jobs must be a positive integer, not '$JOBS'" >&2
        exit 2
        ;;
esac
for store in ${STORES//,/ }; do
    case " ${STUDY_STORES[*]} " in
        *" $store "*) ;;
        *)
            echo "unknown store '$store'" >&2
            exit 2
            ;;
    esac
done
awk -v stores=",$STORES," 'index(stores, "," $4 ",") > 0' "$LIST" > "$OUT/selected-units.tsv"
if [ ! -s "$OUT/selected-units.tsv" ]; then
    echo "no unit of the named stores in $LIST" >&2
    exit 2
fi
LIST="$OUT/selected-units.tsv"

# family_index <family name>: prints the index of the workload family, or fails.
family_index() {
    local i
    for ((i = 0; i < ${#STUDY_FAMILY_NAMES[@]}; i++)); do
        if [ "${STUDY_FAMILY_NAMES[$i]}" = "$1" ]; then
            echo "$i"
            return 0
        fi
    done
    return 1
}

# cell_index <cell name>: prints the index of the model cell, or fails.
cell_index() {
    local i
    for ((i = 0; i < ${#STUDY_CELL_NAMES[@]}; i++)); do
        if [ "${STUDY_CELL_NAMES[$i]}" = "$1" ]; then
            echo "$i"
            return 0
        fi
    done
    return 1
}

# run_cell <unit directory> <copy> <library> <family> <cut> <cell> <seed> <erase bound>
# Runs one model cell into the copy's directory. A cell that stops at the run limit with no violating run
# runs once more at ten times the limit. The record is written under a temporary name and renamed when the
# explorer completes. Writes logs/<copy>-dev<bound>.tsv, its errors, and .complete (yes or no). Returns 1
# when the explorer fails.
run_cell() {
    local unit="$1" copy="$2" library="$3" family="$4" cut="$5" cell="$6" seed="$7" bound="$8"
    local part="$unit/logs/$copy-dev$bound" cell_name="${STUDY_CELL_NAMES[$cell]}"
    local dir="$unit/$copy/$library/${STUDY_FAMILY_NAMES[$family]}/$cut"
    local file="$dir/$cell_name-$seed-dev$bound.jsonl"
    local limit="$RUN_LIMIT" attempt=1 status=0 start end summary="" complete=yes
    local seconds bytes state=ok
    mkdir -p "$dir" "$unit/logs"
    touch "$part.errors"
    study_build_exploration_args "$family" "$cut" "$cell" "$bound"
    while :; do
        rm -f "$file.tmp"
        start=$(date +%s%N)
        summary=$("$TOOL" "$library" "$STUDY_MAIN_GEOMETRY" "$file.tmp" "$seed" \
            "${STUDY_CELL_VALUE_CHANGES[$cell]}" "$limit" on "${STUDY_EXPLORATION_ARGS[@]}" \
            2>> "$part.errors")
        status=$?
        end=$(date +%s%N)
        if ! study_tool_completed "$status" "$summary"; then
            break
        fi
        if study_needs_larger_limit "$attempt" "$summary" "$file.tmp"; then
            attempt=2
            limit=$((RUN_LIMIT * 10))
            continue
        fi
        break
    done
    if study_tool_completed "$status" "$summary" && [ -f "$file.tmp" ]; then
        if study_record_is_incomplete "$file.tmp"; then
            complete=no
        fi
        mv "$file.tmp" "$file"
    else
        state=failed
        complete=no
    fi
    seconds=$(awk -v s="$start" -v e="$end" 'BEGIN { printf "%.3f", (e - s) / 1000000000 }')
    bytes=$(stat -c %s "$file" 2>/dev/null || echo 0)
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$copy" "$library" \
        "${STUDY_FAMILY_NAMES[$family]}" "$cut" "$cell_name" "$seed" "$bound" "$attempt" "$limit" \
        "$seconds" "$bytes" "${summary//$'\n'/ }" "$complete" > "$part.tsv"
    printf '%s\n' "$complete" > "$part.complete"
    [ "$state" = ok ]
}

# run_unit <index> <seed> <library> <family> <cut> <cell>
# Runs one unit: both copies, the erase cells at the larger bound where the first bound completed, and the
# identity check. Writes the done marker only when every run succeeded and the copies are identical.
run_unit() {
    local index="$1" seed="$2" library="$3" family_name="$4" cut="$5" cell_name="$6"
    local unit="$OUT/units/$(printf '%07d' "$index")" family cell copy state=0
    if [ -f "$unit/done" ]; then
        return 0
    fi
    if ! family=$(family_index "$family_name") || ! cell=$(cell_index "$cell_name"); then
        echo "unit $index names an unknown family or cell" >&2
        return 1
    fi
    rm -rf "$unit"
    mkdir -p "$unit/logs"
    for copy in copy-a copy-b; do
        run_cell "$unit" "$copy" "$library" "$family" "$cut" "$cell" "$seed" \
            "$STUDY_ERASE_DEVIATIONS" || state=1
        [ "$state" -eq 0 ] || break
        if [ "$cut" = erase ] &&
            [ "$(cat "$unit/logs/$copy-dev$STUDY_ERASE_DEVIATIONS.complete")" = yes ]; then
            run_cell "$unit" "$copy" "$library" "$family" "$cut" "$cell" "$seed" \
                "$STUDY_ERASE_DEVIATIONS_LARGER" || state=1
            [ "$state" -eq 0 ] || break
        fi
    done
    if [ "$state" -eq 0 ]; then
        diff -r "$unit/copy-a" "$unit/copy-b" > "$unit/identity.log" 2>&1 || state=1
    fi
    if [ "$state" -eq 0 ]; then
        cat "$unit"/logs/*.tsv > "$unit/unit.tsv"
        cat "$unit"/logs/*.errors > "$unit/unit.errors"
        (cd "$unit/copy-a" && find . -type f -name '*.jsonl' | LC_ALL=C sort | xargs sha256sum) \
            > "$unit/sha256.txt"
        printf 'done\n' > "$unit/done.tmp" && mv "$unit/done.tmp" "$unit/done"
    fi
    return "$state"
}

running=0
while read -r index _ seed library family cut cell; do
    run_unit "$index" "$seed" "$library" "$family" "$cut" "$cell" &
    running=$((running + 1))
    if [ "$running" -ge "$JOBS" ]; then
        wait -n
        running=$((running - 1))
    fi
done < <(LC_ALL=C sort -k2,2gr -k1,1n "$LIST")
wait

missing=0
while read -r index _; do
    [ -f "$OUT/units/$(printf '%07d' "$index")/done" ] || missing=$((missing + 1))
done < "$LIST"
if [ "$missing" -ne 0 ]; then
    echo "$missing unit(s) did not complete; see $OUT/units" >&2
    exit 1
fi
echo "GRADED_MATRIX_UNITS_DONE units=$(wc -l < "$LIST")"
