#!/usr/bin/env bash
# Runs the graded matrix on the given libraries in the main geometry. Every library runs
# each workload family, cut kind and model cell, and each cell writes one record file. Two copies of the
# records run at the same time, one process each, and must be identical. The verdict analysis then reads
# the records, and one copy is kept compressed.
#
# Usage: scripts/graded-matrix-run.sh <build directory> <output directory> <run limit> <library>...
#   <build directory>  a CMake build directory that holds tools/run_exploration
#   <run limit>        the runs per case of the first attempt; a cell that stops at the limit runs once
#                      more at ten times the limit
#
# Output in the output directory:
#   copy-a.tar.gz         the records of the one kept copy
#   manifest-sha256.txt   the SHA-256 of each record file
#   manifest-copy-a.tsv   time, size, summary and status of each cell of copy a (copy b beside it)
#   verdicts.txt          the verdict matrix and the grade of each library
#   verdict-status.txt    the exit status of the verdict analysis (1 when monotonicity fails)
set -u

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
mkdir -p "$OUT/logs"

# run_cell <copy name> <library> <family> <cut> <cell> <erase bound>
# Runs one cell into the copy's directory, runs it once more at ten times the limit when it stops at the
# limit, and appends one line to the copy's manifest. Returns 1 when the tool fails.
run_cell() {
    local copy="$1" library="$2" family="$3" cut="$4" cell="$5" bound="$6"
    local cell_name="${STUDY_CELL_NAMES[$cell]}"
    local dir="$OUT/$copy/$library/${STUDY_FAMILY_NAMES[$family]}/$cut"
    local file="$dir/$cell_name-dev$bound.jsonl"
    local manifest="$OUT/manifest-$copy.tsv"
    local limit="$RUN_LIMIT" attempt=1 status=0 start end summary complete=yes
    local seconds bytes state=ok
    mkdir -p "$dir"
    study_build_exploration_args "$family" "$cut" "$cell" "$bound"
    while :; do
        rm -f "$file"
        start=$(date +%s%N)
        summary=$("$TOOL" "$library" "$STUDY_MAIN_GEOMETRY" "$file" "$STUDY_CAMPAIGN_SEED" \
            "${STUDY_CELL_VALUE_CHANGES[$cell]}" "$limit" on "${STUDY_EXPLORATION_ARGS[@]}" \
            2>> "$OUT/logs/$copy-errors.log")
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
        "$seconds" "$bytes" "${summary//$'\n'/ }" "$complete" >> "$manifest"
    printf '%s\t%s\n' "$state" "$file" >> "$OUT/logs/$copy-status.log"
    [ "$state" = ok ]
}

# run_copy <copy name>
# Runs every cell of every library into the copy's directory, in a fixed order. Returns 1 when any cell
# fails; the other cells still run.
run_copy() {
    local copy="$1" library family cut cell ok=0
    : > "$OUT/manifest-$copy.tsv"
    for library in "${LIBRARIES[@]}"; do
        for ((family = 0; family < ${#STUDY_FAMILY_NAMES[@]}; family++)); do
            for cut in "${STUDY_CUT_KINDS[@]}"; do
                study_cut_applies "$family" "$cut" || continue
                for ((cell = 0; cell < ${#STUDY_CELL_NAMES[@]}; cell++)); do
                    run_cell "$copy" "$library" "$family" "$cut" "$cell" "$STUDY_ERASE_DEVIATIONS" || ok=1
                    if [ "$cut" = erase ] && [ "$(tail -n 1 "$OUT/manifest-$copy.tsv" | cut -f12)" = yes ]; then
                        run_cell "$copy" "$library" "$family" "$cut" "$cell" \
                            "$STUDY_ERASE_DEVIATIONS_LARGER" || ok=1
                    fi
                done
            done
        done
    done
    return "$ok"
}

run_copy copy-a &
pid_a=$!
run_copy copy-b &
pid_b=$!
wait "$pid_a"; status_a=$?
wait "$pid_b"; status_b=$?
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
