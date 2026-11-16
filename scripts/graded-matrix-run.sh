#!/usr/bin/env bash
# Runs the units of the graded matrix that a unit list names, for the stores that the stores
# word names. A unit is one model cell of one store, seed, workload family and cut kind; the unit lists come from
# scripts/graded-matrix-units.sh. Each unit runs in two copies, which must be identical. An erase cell that
# completes at the first erase bound also runs at the larger bound. A cell that stops at the run limit with no
# violating run runs once more at ten times the limit. No cell has a time limit: a cell runs as long as its
# explorer runs, and scripts/graded-matrix-watch.sh reports a unit whose output stops growing. The times in the
# cost table are therefore floors for the stores whose cells timed out.
#
# The output directory holds provenance.txt, written at the first start: the commit of the tree, the SHA-256 of the
# explorer, the run limit, the SHA-256 of the unit list, the stores word and the job count. A later start refuses
# the directory unless its provenance is the same, so a resume needs the same arguments and the same explorer. The
# explorer is copied to tool/run_exploration beside it, and the runs use that copy. A directory is never shared by
# two runs, and one driver runs in it at a time (driver.lock).
#
# A unit is written to units/<index>/ and marked done last. A unit is skipped only when its done marker and its
# unit-line.txt both match the current list line, so a changed line runs the unit again. Units start longest first;
# the merge puts them back in index order. A store that the stores word does not name waits for a later run, and its
# units keep their indexes.
#
# The commit is read from tree-commit.txt at the root of the tree, or from the git HEAD of the tree when that file
# is absent. Start the driver from a private tree (the files of one commit, with tree-commit.txt), never from a
# checkout that other work changes: bash reads this file while it runs. Before a resume, stop any run_exploration
# process that an earlier driver left running.
#
# Usage: scripts/graded-matrix-run.sh <build directory> <output directory> <run limit> <jobs> <unit list> <stores>
#   <build directory>  a CMake build directory that holds tools/run_exploration
#   <run limit>        the runs per case of the first attempt, a positive integer
#   <jobs>             the units that run at once, a positive integer; each job runs one explorer
#   <unit list>        lines of "index seconds seed library family cut cell" from graded-matrix-units.sh
#   <stores>           store names separated by commas, each one of STUDY_STORES in scripts/study-cells.sh
#
# Output: provenance.txt, tool/run_exploration, driver.lock, selected-units.tsv and, per unit, in units/<index>/:
# copy-a and copy-b (the records of each copy), unit-line.txt, logs/ (per run: a tab-separated line, its errors and
# whether its record is complete), unit.tsv, unit.errors, identity.log (empty when the copies are identical),
# sha256.txt (the SHA-256 of each record of copy a) and done, written last. scripts/graded-matrix-merge.sh merges
# the units. The job count is an argument: the jobs times the peak memory of one explorer must fit in the machine's
# memory.
set -u
export LC_ALL=C
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/scripts/study-cells.sh"

if [ $# -ne 6 ]; then
    echo "usage: $0 <build directory> <output directory> <run limit> <jobs> <unit list> <stores>" >&2
    exit 2
fi
BUILD=$(cd "$1" && pwd)
mkdir -p "$2" && OUT=$(cd "$2" && pwd) || exit 2
RUN_LIMIT=$3
JOBS=$4
LIST=$(cd "$(dirname "$5")" && pwd)/$(basename "$5")
STORES=$6
TOOL_BUILD="$BUILD/tools/run_exploration"

case "$RUN_LIMIT" in
    ''|*[!0-9]*|0)
        echo "run limit must be a positive integer, not '$RUN_LIMIT'" >&2
        exit 2
        ;;
esac
case "$JOBS" in
    ''|*[!0-9]*|0)
        echo "jobs must be a positive integer, not '$JOBS'" >&2
        exit 2
        ;;
esac
if ! study_store_word_is_valid "$STORES"; then
    echo "stores must be study store names separated by commas, not '$STORES'" >&2
    exit 2
fi
if [ ! -x "$TOOL_BUILD" ]; then
    echo "no explorer at $TOOL_BUILD" >&2
    exit 2
fi
if [ -f "$ROOT/tree-commit.txt" ]; then
    COMMIT=$(cat "$ROOT/tree-commit.txt")
else
    COMMIT=$(git -C "$ROOT" rev-parse HEAD 2>/dev/null)
fi
if ! [[ "$COMMIT" =~ ^[0-9a-f]{40}$ ]]; then
    echo "the commit of the tree is not known; write it to tree-commit.txt" >&2
    exit 2
fi
TOOL_SHA=$(sha256sum "$TOOL_BUILD" | cut -d ' ' -f 1)
LIST_SHA=$(sha256sum "$LIST" | cut -d ' ' -f 1)

exec 9> "$OUT/driver.lock"
if ! flock -n 9; then
    echo "another driver runs in $OUT" >&2
    exit 2
fi
PROVENANCE=$(printf 'commit=%s\ntool_sha256=%s\nrun_limit=%s\nunit_list_sha256=%s\nstores=%s\njobs=%s' \
    "$COMMIT" "$TOOL_SHA" "$RUN_LIMIT" "$LIST_SHA" "$STORES" "$JOBS")
if [ -e "$OUT/provenance.txt" ]; then
    if [ "$(cat "$OUT/provenance.txt")" != "$PROVENANCE" ]; then
        echo "$OUT belongs to another run; see its provenance.txt" >&2
        exit 2
    fi
else
    mkdir -p "$OUT/tool" && cp "$TOOL_BUILD" "$OUT/tool/run_exploration" || exit 2
    printf '%s\n' "$PROVENANCE" > "$OUT/provenance.txt"
fi
TOOL="$OUT/tool/run_exploration"
if [ "$(sha256sum "$TOOL" | cut -d ' ' -f 1)" != "$TOOL_SHA" ]; then
    echo "the explorer copy in $OUT differs from the build" >&2
    exit 2
fi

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
# Runs one model cell into the copy's directory, at the run limit and, when the first attempt stops at that limit
# with no violating run, again at ten times the limit. The record is written under a temporary name and renamed
# when the explorer completes. Writes logs/<copy>-dev<bound>.tsv (the run's line), .errors and .complete (yes or
# no). The seconds of the line cover every attempt. Returns 1 when the explorer or a write fails.
run_cell() {
    local unit="$1" copy="$2" library="$3" family="$4" cut="$5" cell="$6" seed="$7" bound="$8"
    local part="$unit/logs/$copy-dev$bound" cell_name="${STUDY_CELL_NAMES[$cell]}"
    local dir="$unit/$copy/$library/${STUDY_FAMILY_NAMES[$family]}/$cut"
    local file="$dir/$cell_name-$seed-dev$bound.jsonl"
    local limit="$RUN_LIMIT" attempt=1 status=0 start end summary="" complete=yes
    local seconds bytes state=ok
    mkdir -p "$dir" "$unit/logs" || return 1
    : > "$part.errors" || return 1
    study_build_exploration_args "$family" "$cut" "$cell" "$bound"
    start=$(date +%s%N)
    while :; do
        rm -f "$file.tmp"
        summary=$("$TOOL" "$library" "$STUDY_MAIN_GEOMETRY" "$file.tmp" "$seed" \
            "${STUDY_CELL_VALUE_CHANGES[$cell]}" "$limit" on "${STUDY_EXPLORATION_ARGS[@]}" \
            2>> "$part.errors" 9>&-)
        status=$?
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
    end=$(date +%s%N)
    if study_tool_completed "$status" "$summary" && [ -f "$file.tmp" ]; then
        if study_record_is_incomplete "$file.tmp"; then
            complete=no
        fi
        mv "$file.tmp" "$file" || state=failed
    else
        state=failed
        complete=no
    fi
    seconds=$(awk -v s="$start" -v e="$end" 'BEGIN { printf "%.3f", (e - s) / 1000000000 }')
    bytes=$(stat -c %s "$file" 2>/dev/null || echo 0)
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$copy" "$library" \
        "${STUDY_FAMILY_NAMES[$family]}" "$cut" "$cell_name" "$seed" "$bound" "$attempt" "$limit" \
        "$seconds" "$bytes" "${summary//$'\n'/ }" "$complete" > "$part.tsv" || state=failed
    printf '%s\n' "$complete" > "$part.complete" || state=failed
    [ "$state" = ok ]
}

# run_unit <index> <seed> <library> <family> <cut> <cell>
# Runs one unit: both copies, the erase cells at the larger bound where the first bound completed, and the identity
# check. The unit is marked done only when every run succeeded and the copies are identical.
run_unit() {
    local index="$1" seed="$2" library="$3" family_name="$4" cut="$5" cell_name="$6"
    local unit="$OUT/units/$(printf '%07d' "$index")" family cell copy state=0 line
    line=$(printf '%s %s %s %s %s %s' "$index" "$seed" "$library" "$family_name" "$cut" "$cell_name")
    if [ -f "$unit/done" ] && [ "$(cat "$unit/unit-line.txt" 2>/dev/null)" = "$line" ]; then
        return 0
    fi
    if ! family=$(family_index "$family_name") || ! cell=$(cell_index "$cell_name"); then
        echo "unit $index names an unknown family or cell" >&2
        return 1
    fi
    rm -rf "$unit"
    mkdir -p "$unit/logs" && printf '%s\n' "$line" > "$unit/unit-line.txt" || return 1
    for copy in copy-a copy-b; do
        run_cell "$unit" "$copy" "$library" "$family" "$cut" "$cell" "$seed" "$STUDY_ERASE_DEVIATIONS" || state=1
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
        cat "$unit"/logs/*.tsv > "$unit/unit.tsv" || state=1
        cat "$unit"/logs/*.errors > "$unit/unit.errors" || state=1
        (cd "$unit/copy-a" && find . -type f -name '*.jsonl' | LC_ALL=C sort | xargs -r sha256sum) \
            > "$unit/sha256.txt" || state=1
    fi
    if [ "$state" -eq 0 ]; then
        printf 'done\n' > "$unit/done.tmp" && mv "$unit/done.tmp" "$unit/done" || state=1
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
