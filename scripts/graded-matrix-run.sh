#!/usr/bin/env bash
# Runs the graded matrix on the given libraries in the main geometry. Every library runs
# each workload family, cut kind and model cell, and each cell writes one record file. Two copies of the
# records run at the same time, and within each copy the cells run in parallel jobs. The two copies must
# be identical. The records, their hashes and the verdicts do not depend on the number of jobs. The
# verdict analysis then reads the records, and one copy is kept compressed.
#
# Usage: scripts/graded-matrix-run.sh <build directory> <output directory> <run limit> <library>...
#   <build directory>   a CMake build directory that holds tools/run_exploration
#   <run limit>         the runs per case of the first attempt; a cell that stops at the limit runs once
#                       more at ten times the limit
#   GRADED_MATRIX_JOBS  an environment variable: the cells that run at once in each copy. It defaults to
#                       the number of cores divided by the two copies, and to one when that is below one.
#
# Output in the output directory:
#   copy-a.tar.gz         the records of the one kept copy
#   manifest-sha256.txt   the SHA-256 of each record file
#   manifest-copy-a.tsv   time, size, summary and status of each cell of copy a (copy b beside it)
#   verdicts.txt          the verdict matrix and the grade of each library
#   verdict-status.txt    the exit status of the verdict analysis (1 when monotonicity fails)
#   logs/                 the errors, the status of each cell and the identity check of each copy
set -u
export LC_ALL=C

ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/scripts/study-cells.sh"

if [ $# -lt 4 ]; then
    echo "usage: $0 <build directory> <output directory> <run limit> <library>..." >&2
    exit 2
fi
BUILD=$(cd "$1" && pwd)
mkdir -p "$2" && OUT=$(cd "$2" && pwd)
RUN_LIMIT=$3
shift 3
LIBRARIES=("$@")
TOOL="$BUILD/tools/run_exploration"
PARTS="$OUT/parts"
mkdir -p "$OUT/logs"

if [ -n "${GRADED_MATRIX_JOBS:-}" ]; then
    JOBS=$GRADED_MATRIX_JOBS
else
    JOBS=$(( $(nproc) / 2 ))
    [ "$JOBS" -ge 1 ] || JOBS=1
fi
case "$JOBS" in
    ''|*[!0-9]*|0)
        echo "GRADED_MATRIX_JOBS must be a positive integer, not '$JOBS'" >&2
        exit 2
        ;;
esac

# run_cell <copy name> <library> <family> <cut> <cell> <erase bound> <part>
# Runs one cell into the copy's directory, runs it once more at ten times the limit when it stops at the
# limit, and writes the part's manifest line, error log and status line. Returns 1 when the tool fails.
run_cell() {
    local copy="$1" library="$2" family="$3" cut="$4" cell="$5" bound="$6" part="$7"
    local cell_name="${STUDY_CELL_NAMES[$cell]}"
    local dir="$OUT/$copy/$library/${STUDY_FAMILY_NAMES[$family]}/$cut"
    local file="$dir/$cell_name-dev$bound.jsonl"
    local limit="$RUN_LIMIT" attempt=1 status=0 start end summary complete=yes
    local seconds bytes state=ok
    mkdir -p "$dir"
    study_build_exploration_args "$family" "$cut" "$cell" "$bound"
    while :; do
        rm -f "$file"
        start=$(date +%s%N)
        summary=$("$TOOL" "$library" "$STUDY_MAIN_GEOMETRY" "$file" "$STUDY_CAMPAIGN_SEED" \
            "${STUDY_CELL_VALUE_CHANGES[$cell]}" "$limit" on "${STUDY_EXPLORATION_ARGS[@]}" \
            2>> "$part.errors")
        status=$?
        end=$(date +%s%N)
        if ! study_tool_completed "$status" "$summary"; then
            break
        fi
        if study_needs_larger_limit "$attempt" "$summary" "$file"; then
            attempt=2
            limit=$((RUN_LIMIT * 10))
            continue
        fi
        if [ -f "$file" ] && study_record_is_incomplete "$file"; then
            complete=no
        fi
        break
    done
    seconds=$(awk -v s="$start" -v e="$end" 'BEGIN { printf "%.3f", (e - s) / 1000000000 }')
    bytes=$(stat -c %s "$file" 2>/dev/null || echo 0)
    if ! study_tool_completed "$status" "$summary"; then
        state=failed
        complete=no
    fi
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$copy" "$library" \
        "${STUDY_FAMILY_NAMES[$family]}" "$cut" "$cell_name" "$bound" "$attempt" "$limit" \
        "$seconds" "$bytes" "${summary//$'\n'/ }" "$complete" >> "$part.tsv"
    printf '%s\t%s\n' "$state" "$file" >> "$part.status"
    [ "$state" = ok ]
}

# run_task <copy name> <task index> <library> <family> <cut> <cell>
# Runs one cell: its first attempt, and for an erase cell that completed, its attempt at the larger erase
# deviation bound. The part files are named by the task index and the attempt, so merge_parts can put
# them back in the order of the loops whatever order the jobs finish in.
run_task() {
    local copy="$1" index="$2" library="$3" family="$4" cut="$5" cell="$6"
    local part="$PARTS/$copy/$(printf '%07d' "$index")"
    run_cell "$copy" "$library" "$family" "$cut" "$cell" "$STUDY_ERASE_DEVIATIONS" "$part-1"
    if [ "$cut" = erase ] && [ "$(cut -f12 "$part-1.tsv")" = yes ]; then
        run_cell "$copy" "$library" "$family" "$cut" "$cell" "$STUDY_ERASE_DEVIATIONS_LARGER" "$part-2"
    fi
}

# merge_parts <copy name>
# Concatenates the part files of a copy, in task order, into its manifest, error log and status log, and
# removes the parts. Returns 1 when a status line names a failed cell.
merge_parts() {
    local copy="$1" dir="$PARTS/$copy"
    cat "$dir"/*.tsv > "$OUT/manifest-$copy.tsv"
    cat "$dir"/*.errors > "$OUT/logs/$copy-errors.log"
    cat "$dir"/*.status > "$OUT/logs/$copy-status.log"
    rm -rf "$dir"
    ! grep -q '^failed' "$OUT/logs/$copy-status.log"
}

# run_copy <copy name>
# Runs every cell of every library into the copy's directory, with JOBS cells at once. The cells are
# numbered in the fixed order of the loops, and merge_parts writes the copy's logs in that order. Returns
# 1 when any cell fails; the other cells still run.
run_copy() {
    local copy="$1" library family cut cell index=0 running=0
    mkdir -p "$PARTS/$copy"
    for library in "${LIBRARIES[@]}"; do
        for ((family = 0; family < ${#STUDY_FAMILY_NAMES[@]}; family++)); do
            for cut in "${STUDY_CUT_KINDS[@]}"; do
                study_cut_applies "$family" "$cut" || continue
                for ((cell = 0; cell < ${#STUDY_CELL_NAMES[@]}; cell++)); do
                    index=$((index + 1))
                    run_task "$copy" "$index" "$library" "$family" "$cut" "$cell" &
                    running=$((running + 1))
                    if [ "$running" -ge "$JOBS" ]; then
                        wait -n
                        running=$((running - 1))
                    fi
                done
            done
        done
    done
    wait
    merge_parts "$copy"
}

run_copy copy-a &
pid_a=$!
run_copy copy-b &
pid_b=$!
wait "$pid_a"; status_a=$?
wait "$pid_b"; status_b=$?
rmdir "$PARTS" 2>/dev/null
if [ "$status_a" -ne 0 ] || [ "$status_b" -ne 0 ]; then
    echo "a cell failed (copy a: $status_a, copy b: $status_b); see $OUT/logs" >&2
    exit 1
fi

if ! diff -r "$OUT/copy-a" "$OUT/copy-b" > "$OUT/logs/copy-identity.log" 2>&1; then
    echo "the two copies differ; see $OUT/logs/copy-identity.log" >&2
    exit 1
fi
(cd "$OUT/copy-a" && find . -type f -name '*.jsonl' | LC_ALL=C sort | xargs sha256sum) \
    > "$OUT/manifest-sha256.txt"

python3 "$ROOT/analysis/verdicts.py" "$OUT/copy-a" > "$OUT/verdicts.txt" \
    2> "$OUT/logs/verdicts-errors.log"
echo $? > "$OUT/verdict-status.txt"

tar -C "$OUT" -czf "$OUT/copy-a.tar.gz" copy-a && rm -rf "$OUT/copy-a" "$OUT/copy-b"
echo "GRADED_MATRIX_DONE verdict_status=$(cat "$OUT/verdict-status.txt")"
