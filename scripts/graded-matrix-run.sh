#!/usr/bin/env bash
# Runs the units of the graded matrix that a unit list names, for the stores that the stores
# word names. A unit is one model cell of one store, seed, workload family and cut kind; the unit lists come from
# scripts/graded-matrix-units.sh. Every unit runs copy a. The units of the campaign seed also run copy b, and the two
# copies must be identical. An erase cell that completes at the first erase bound runs once more at the larger bound,
# at the fixed run limit of STUDY_ERASE_LARGER_RUN_LIMIT, with no rerun. A cell that stops at the run limit with no
# violating run at the first bound runs once more at ten times the limit. No cell has a time limit: a cell runs as long as its
# explorer runs, and scripts/graded-matrix-watch.sh reports a unit whose output stops growing. The times in the
# cost table are therefore floors for the stores whose cells timed out.
# The second erase bound of flashdb runs only on the units of seed STUDY_FLASHDB_SECOND_BOUND_SEED.
# On its other seeds the manifest row of the second bound says not-run, and the provenance of a flashdb root names the
# seed.
#
# Every run writes two files beside its logs, as docs/exploration.md describes. logs/<copy>-dev<bound>.status is
# rewritten after every run with the case, the cut, the runs of the case and the runs of the explorer so far, so its
# modification time moves while the explorer works. logs/<copy>-dev<bound>.progress gets one line after every 1000
# runs of a case and one at the end of each case. The records are flushed as each case ends. Neither file changes the
# records.
# scripts/graded-matrix-watch.sh reports a unit whose newest status file has stopped changing, and shows its line.
#
# A cell of a family with the preload runs with the plan word of its store, family and seed: plan=<filler put count>
# when tools/find_preload_plan reaches a plan for the family's words, and plan=none when it reaches none. The finder
# runs once per store, family and seed, the first time a unit needs it, and its line is kept in
# plans/<store>-<family>-<seed>.txt; units of the same group wait for that search. A cell without the preload gets no
# plan word. The explorer checks a given plan before its first run.
#
# The output directory holds provenance.txt, written at the first start: the commit of the tree, the SHA-256 of the
# explorer, the SHA-256 of the plan finder, the run limit, the SHA-256 of the unit list, the stores word, the job
# count, the two copy rules and, for a flashdb root, the seed of its second erase bound. A later start refuses the
# directory unless its provenance is the same, so a resume needs the same arguments, the same explorer and the same
# plan finder. The explorer and the plan finder are copied to tool/run_exploration and tool/find_preload_plan beside
# it, and the runs use those copies. A directory is never shared by two runs, and one driver runs in it at a time (driver.lock).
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
#   <build directory>  a CMake build directory that holds tools/run_exploration and tools/find_preload_plan
#   <run limit>        the runs per case of the first attempt, a positive integer
#   <jobs>             the units that run at once, a positive integer; each job runs one explorer
#   <unit list>        lines of "index seconds seed library family cut cell" from graded-matrix-units.sh
#   <stores>           store names separated by commas, each one of STUDY_STORES in scripts/study-cells.sh
#
# Output: provenance.txt, tool/run_exploration, tool/find_preload_plan, plans/, driver.lock, selected-units.tsv and,
# per unit, in units/<index>/:
# copy-a and, for the campaign seed, copy-b (the records of each copy), unit-line.txt, logs/ (per run: a tab-separated
# line, its errors, whether its record is complete, its status file and its progress file), unit.tsv, unit.errors,
# identity.log (for the campaign seed: empty when the copies are identical),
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
FINDER_BUILD="$BUILD/tools/find_preload_plan"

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
if [ ! -x "$FINDER_BUILD" ]; then
    echo "no plan finder at $FINDER_BUILD" >&2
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
FINDER_SHA=$(sha256sum "$FINDER_BUILD" | cut -d ' ' -f 1)
LIST_SHA=$(sha256sum "$LIST" | cut -d ' ' -f 1)

exec 9> "$OUT/driver.lock"
if ! flock -n 9; then
    echo "another driver runs in $OUT" >&2
    exit 2
fi
PROVENANCE=$(printf 'commit=%s\ntool_sha256=%s\nplan_finder_sha256=%s\nrun_limit=%s\nunit_list_sha256=%s\nstores=%s\njobs=%s\nerase_second_bound=single-run-at-limit-%s\ncopy_b_seed=%s' \
    "$COMMIT" "$TOOL_SHA" "$FINDER_SHA" "$RUN_LIMIT" "$LIST_SHA" "$STORES" "$JOBS" "$STUDY_ERASE_LARGER_RUN_LIMIT" "$STUDY_CAMPAIGN_SEED")
case ",$STORES," in
    *,flashdb,*)
        PROVENANCE=$(printf '%s\nflashdb_second_erase_bound_seed=%s' "$PROVENANCE" "$STUDY_FLASHDB_SECOND_BOUND_SEED")
        ;;
esac
if [ -e "$OUT/provenance.txt" ]; then
    if [ "$(cat "$OUT/provenance.txt")" != "$PROVENANCE" ]; then
        echo "$OUT belongs to another run; see its provenance.txt" >&2
        exit 2
    fi
else
    mkdir -p "$OUT/tool" && cp "$TOOL_BUILD" "$OUT/tool/run_exploration" &&
        cp "$FINDER_BUILD" "$OUT/tool/find_preload_plan" || exit 2
    printf '%s\n' "$PROVENANCE" > "$OUT/provenance.txt"
fi
TOOL="$OUT/tool/run_exploration"
FINDER="$OUT/tool/find_preload_plan"
if [ "$(sha256sum "$TOOL" | cut -d ' ' -f 1)" != "$TOOL_SHA" ]; then
    echo "the explorer copy in $OUT differs from the build" >&2
    exit 2
fi
if [ "$(sha256sum "$FINDER" | cut -d ' ' -f 1)" != "$FINDER_SHA" ]; then
    echo "the plan finder copy in $OUT differs from the build" >&2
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

# plan_word <library> <family index> <seed>: prints the plan word of the cells of a family with the preload, plan=<n>
# for a plan of n filler puts and plan=none for a plan that is not reached, and prints nothing for a family without
# the preload. The finder runs once per library, family and seed; its line is kept in plans/<key>.txt, and a unit that
# needs the same plan waits for the search on a lock. Returns 1, after a diagnostic, when the finder fails or prints a
# line that is not reached=<0|1> filler_put_count=<n>.
plan_word() {
    local library="$1" family="$2" seed="$3" key file reached count
    case " ${STUDY_FAMILY_WORDS[$family]} " in
        *" preload "*) ;;
        *) return 0 ;;
    esac
    key="$library-${STUDY_FAMILY_NAMES[$family]}-$seed"
    file="$OUT/plans/$key.txt"
    mkdir -p "$OUT/plans" || return 1
    (
        flock 8
        [ -s "$file" ] && exit 0
        # shellcheck disable=SC2086
        "$FINDER" "$library" "$STUDY_MAIN_GEOMETRY" "$seed" ${STUDY_FAMILY_WORDS[$family]} \
            > "$file.tmp" 2> "$file.errors" 9>&- && mv "$file.tmp" "$file"
    ) 8> "$OUT/plans/$key.lock"
    reached=$(sed -n 's/^reached=\([01]\) filler_put_count=[0-9][0-9]*$/\1/p' "$file" 2> /dev/null)
    count=$(sed -n 's/^reached=[01] filler_put_count=\([0-9][0-9]*\)$/\1/p' "$file" 2> /dev/null)
    if [ "$reached" = 1 ]; then
        printf 'plan=%s\n' "$count"
    elif [ "$reached" = 0 ]; then
        printf 'plan=none\n'
    else
        echo "the plan finder gave no plan for $key; see $OUT/plans/$key.errors" >&2
        return 1
    fi
}

# run_cell <unit directory> <copy> <library> <family> <cut> <cell> <seed> <erase bound> <plan word>
# Runs one model cell into the copy's directory. The first bound runs at the run limit and, when the first attempt
# stops at that limit with no violating run, again at ten times the limit. The second bound runs once, at the fixed
# run limit STUDY_ERASE_LARGER_RUN_LIMIT, with no rerun. The plan word, empty for a family without the preload, goes
# to the explorer after the exploration words. The record is written under a temporary name and renamed
# when the explorer completes. Writes logs/<copy>-dev<bound>.tsv (the run's line), .errors and .complete (yes or
# no). The seconds of the line cover every attempt. Returns 1 when the explorer or a write fails.
run_cell() {
    local unit="$1" copy="$2" library="$3" family="$4" cut="$5" cell="$6" seed="$7" bound="$8" plan="$9"
    local part="$unit/logs/$copy-dev$bound" cell_name="${STUDY_CELL_NAMES[$cell]}"
    local dir="$unit/$copy/$library/${STUDY_FAMILY_NAMES[$family]}/$cut"
    local file="$dir/$cell_name-$seed-dev$bound.jsonl"
    local limit="$RUN_LIMIT" rerun=1 attempt=1 status=0 start end summary="" complete=yes
    local seconds bytes state=ok
    if [ "$bound" = "$STUDY_ERASE_DEVIATIONS_LARGER" ]; then
        limit=$STUDY_ERASE_LARGER_RUN_LIMIT
        rerun=0
    fi
    mkdir -p "$dir" "$unit/logs" || return 1
    : > "$part.errors" || return 1
    study_build_exploration_args "$family" "$cut" "$cell" "$bound"
    start=$(date +%s%N)
    while :; do
        rm -f "$file.tmp"
        summary=$("$TOOL" "$library" "$STUDY_MAIN_GEOMETRY" "$file.tmp" "$seed" \
            "${STUDY_CELL_VALUE_CHANGES[$cell]}" "$limit" on "${STUDY_EXPLORATION_ARGS[@]}" \
            ${plan:+"$plan"} "status=$part.status" "progress=$part.progress" 2>> "$part.errors" 9>&-)
        status=$?
        if ! study_tool_completed "$status" "$summary"; then
            break
        fi
        if [ "$rerun" -eq 1 ] && study_needs_larger_limit "$attempt" "$summary" "$file.tmp"; then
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

# record_second_bound_skipped <unit directory> <copy> <library> <family> <cut> <cell> <seed>
# Writes the manifest row of the second erase bound of a cell that does not run it on its seed
# (study_second_erase_bound_applies): attempt 0, limit 0, no seconds and no bytes, complete not-run.
record_second_bound_skipped() {
    local unit="$1" copy="$2" library="$3" family="$4" cut="$5" cell="$6" seed="$7"
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t0\t0\t0.000\t0\t%s\tnot-run\n' "$copy" "$library" \
        "${STUDY_FAMILY_NAMES[$family]}" "$cut" "${STUDY_CELL_NAMES[$cell]}" "$seed" \
        "$STUDY_ERASE_DEVIATIONS_LARGER" \
        "second erase bound not run: flashdb runs it on seed $STUDY_FLASHDB_SECOND_BOUND_SEED only" \
        > "$unit/logs/$copy-dev$STUDY_ERASE_DEVIATIONS_LARGER.tsv"
}

# run_unit <index> <seed> <library> <family> <cut> <cell>
# Runs one unit: copy a, copy b when the unit has the campaign seed, the second erase bound where the first bound
# completed, and the identity check of the campaign seed. The unit is marked done only when every run succeeded and,
# for the campaign seed, the copies are identical.
run_unit() {
    local index="$1" seed="$2" library="$3" family_name="$4" cut="$5" cell_name="$6"
    local unit="$OUT/units/$(printf '%07d' "$index")" family cell copy copies state=0 line plan
    line=$(printf '%s %s %s %s %s %s' "$index" "$seed" "$library" "$family_name" "$cut" "$cell_name")
    if [ -f "$unit/done" ] && [ "$(cat "$unit/unit-line.txt" 2>/dev/null)" = "$line" ]; then
        return 0
    fi
    if ! family=$(family_index "$family_name") || ! cell=$(cell_index "$cell_name"); then
        echo "unit $index names an unknown family or cell" >&2
        return 1
    fi
    if ! plan=$(plan_word "$library" "$family" "$seed"); then
        echo "unit $index has no plan" >&2
        return 1
    fi
    rm -rf "$unit"
    mkdir -p "$unit/logs" && printf '%s\n' "$line" > "$unit/unit-line.txt" || return 1
    copies=copy-a
    if [ "$seed" = "$STUDY_CAMPAIGN_SEED" ]; then
        copies="copy-a copy-b"
    fi
    for copy in $copies; do
        run_cell "$unit" "$copy" "$library" "$family" "$cut" "$cell" "$seed" "$STUDY_ERASE_DEVIATIONS" \
            "$plan" || state=1
        [ "$state" -eq 0 ] || break
        if [ "$cut" = erase ] &&
            [ "$(cat "$unit/logs/$copy-dev$STUDY_ERASE_DEVIATIONS.complete")" = yes ]; then
            if study_second_erase_bound_applies "$library" "$seed"; then
                run_cell "$unit" "$copy" "$library" "$family" "$cut" "$cell" "$seed" \
                    "$STUDY_ERASE_DEVIATIONS_LARGER" "$plan" || state=1
            else
                record_second_bound_skipped "$unit" "$copy" "$library" "$family" "$cut" "$cell" "$seed" || state=1
            fi
            [ "$state" -eq 0 ] || break
        fi
    done
    if [ "$state" -eq 0 ] && [ "$seed" = "$STUDY_CAMPAIGN_SEED" ]; then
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
