#!/usr/bin/env bash
# Runs the scan part of the graded matrix on the given libraries in the main geometry: one
# eager scan campaign per workload family, with the family's words, over every cut of the update. The
# campaigns give the uncut record and the case records that the fault-free and clean-cut verdicts read. Two
# copies run one after the other and must be identical. The verdict analysis then reads the campaign records
# together with the explore records of the same copy, which the caller passes in.
#
# Usage: scripts/graded-matrix-scan-run.sh <build directory> <output directory> <explore records> <library>...
#   <build directory>  a CMake build directory that holds tools/run_scan
#   <explore records>  a file or directory of the explore records of the same copy (the graded run's copy a)
#
# Output in the output directory:
#   copy-a.tar.gz        the campaign records of the one kept copy
#   manifest-sha256.txt  the SHA-256 of each campaign file
#   verdicts.txt         the verdict matrix and the grade of each library
#   verdict-status.txt   the exit status of the verdict analysis (1 when monotonicity fails)
#   logs/                the summary line and the errors of each campaign, per copy
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/scripts/study-cells.sh"

if [ $# -lt 4 ]; then
    echo "usage: $0 <build directory> <output directory> <explore records> <library>..." >&2
    exit 2
fi
BUILD=$(cd "$1" && pwd)
mkdir -p "$2" && OUT=$(cd "$2" && pwd)
EXPLORE=$(cd "$(dirname "$3")" && pwd)/$(basename "$3")
shift 3
LIBRARIES=("$@")
TOOL="$BUILD/tools/run_scan"
mkdir -p "$OUT/logs"

# run_campaign <copy name> <library> <family index>
# Runs one scan campaign of the family into the copy's directory and appends one line to the copy's campaign
# log. Returns 1 when the tool fails or writes no file; a campaign that finds violations exits with 1 and
# still counts as complete.
run_campaign() {
    local copy="$1" library="$2" family="$3"
    local name="${STUDY_FAMILY_NAMES[$family]}"
    local dir="$OUT/$copy/$library/$name"
    local file="$dir/campaign.jsonl"
    local log="$OUT/logs/$copy-campaigns.tsv"
    local words=() word status=0
    for word in ${STUDY_FAMILY_WORDS[$family]}; do
        words+=("$word")
    done
    mkdir -p "$dir"
    rm -f "$file"
    "$TOOL" "$library" "$STUDY_MAIN_GEOMETRY" "$file" "$STUDY_CAMPAIGN_SEED" "${words[@]}" \
        > "$OUT/logs/$copy-$library-$name.out" 2>> "$OUT/logs/$copy-errors.log"
    status=$?
    printf '%s\t%s\t%s\t%s\n' "$library" "$name" "$status" "$(wc -c < "$file" 2>/dev/null || echo 0)" >> "$log"
    [ "$status" -le 1 ] && [ -s "$file" ]
}

# run_copy <copy name>
# Runs every family of every library into the copy's directory, one campaign at a time. Returns 1 when any
# campaign fails; the other campaigns still run.
run_copy() {
    local copy="$1" library family ok=0
    : > "$OUT/logs/$copy-campaigns.tsv"
    for library in "${LIBRARIES[@]}"; do
        for ((family = 0; family < ${#STUDY_FAMILY_NAMES[@]}; family++)); do
            run_campaign "$copy" "$library" "$family" || ok=1
        done
    done
    return "$ok"
}

run_copy copy-a || { echo "a campaign failed in copy a; see $OUT/logs" >&2; exit 1; }
run_copy copy-b || { echo "a campaign failed in copy b; see $OUT/logs" >&2; exit 1; }

if ! diff -r "$OUT/copy-a" "$OUT/copy-b" > "$OUT/logs/copy-identity.log" 2>&1; then
    echo "the two copies differ; see $OUT/logs/copy-identity.log" >&2
    exit 1
fi
rm -rf "$OUT/copy-b"
(cd "$OUT/copy-a" && find . -type f -name '*.jsonl' | LC_ALL=C sort | xargs sha256sum) \
    > "$OUT/manifest-sha256.txt"

python3 "$ROOT/analysis/verdicts.py" "$EXPLORE" "$OUT/copy-a" > "$OUT/verdicts.txt" \
    2> "$OUT/logs/verdicts-errors.log"
echo $? > "$OUT/verdict-status.txt"

tar -C "$OUT" -czf "$OUT/copy-a.tar.gz" copy-a && rm -rf "$OUT/copy-a"
echo "GRADED_SCAN_DONE verdict_status=$(cat "$OUT/verdict-status.txt")"
