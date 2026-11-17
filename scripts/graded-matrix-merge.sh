#!/usr/bin/env bash
# Merges the units of the graded matrix for the stores that the stores word names. The unit roots given must cover
# the selected units exactly once: a selected unit in no root is a gap, a unit in two roots is an overlap, and a unit
# in a root that is not selected is an extra. Every root must hold the provenance of the same run (commit, explorer,
# run limit, unit list), and its explorer copy must match it. Each selected unit must be the unit of the list (its unit-line.txt), its copies must be identical for the campaign seed and absent otherwise,
# and the merged records must have the hashes that their runs recorded. Any failure refuses the merge and writes no
# output. The verdict analysis runs on the merged records. Its status is recorded; verdicts.py exits 1 for a
# monotonicity failure or a cell that is not measured, which are results, and a status above 1 fails the merge.
#
# Usage: scripts/graded-matrix-merge.sh <unit list> <output directory> <stores> <unit root>...
#   <stores>     store names separated by commas, each one of STUDY_STORES in scripts/study-cells.sh
#   <unit root>  a directory that holds units/ and provenance.txt, as graded-matrix-run.sh writes them
# Output: copy-a.tar.gz, manifest-sha256.txt, manifest-runs.tsv, verdicts.txt, verdict-status.txt, logs/
set -u
export LC_ALL=C
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/scripts/study-cells.sh"

if [ $# -lt 4 ]; then
    echo "usage: $0 <unit list> <output directory> <stores> <unit root>..." >&2
    exit 2
fi
FULL_LIST=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
mkdir -p "$2/logs" && OUT=$(cd "$2" && pwd) || exit 2
STORES=$3
shift 3
if ! study_store_word_is_valid "$STORES"; then
    echo "stores must be study store names separated by commas, not '$STORES'" >&2
    exit 2
fi
awk -v stores=",$STORES," 'index(stores, "," $4 ",") > 0' "$FULL_LIST" > "$OUT/logs/selected-units.tsv"
LIST="$OUT/logs/selected-units.tsv"
if [ ! -s "$LIST" ]; then
    echo "no unit of the named stores in $FULL_LIST" >&2
    exit 2
fi

LIST_SHA=$(sha256sum "$FULL_LIST" | cut -d ' ' -f 1)
status=0
first=1
first_identity=""
# Each root names the flashdb second erase bound rule in its provenance exactly when its stores word names flashdb.
for root in "$@"; do
    if [ ! -f "$root/provenance.txt" ]; then
        echo "no provenance.txt in $root" >&2
        status=1
        continue
    fi
    identity=$(grep -E '^(commit|tool_sha256|run_limit|unit_list_sha256|erase_second_bound|copy_b_seed)=' "$root/provenance.txt")
    if [ "$first" -eq 1 ]; then
        first_identity=$identity
        first=0
    elif [ "$identity" != "$first_identity" ]; then
        echo "provenance of $root differs from the first root" >&2
        status=1
    fi
    if [ "$(sed -n 's/^unit_list_sha256=//p' "$root/provenance.txt")" != "$LIST_SHA" ]; then
        echo "the unit list of $root is not the list of this merge" >&2
        status=1
    fi
    tool_sha=$(sha256sum "$root/tool/run_exploration" 2>/dev/null | cut -d ' ' -f 1)
    if [ -z "$tool_sha" ] || [ "$tool_sha" != "$(sed -n 's/^tool_sha256=//p' "$root/provenance.txt")" ]; then
        echo "the explorer copy of $root differs from its provenance" >&2
        status=1
    fi
    root_stores=$(sed -n 's/^stores=//p' "$root/provenance.txt")
    rule=$(sed -n 's/^flashdb_second_erase_bound_seed=//p' "$root/provenance.txt")
    case ",$root_stores," in
        *,flashdb,*)
            if [ "$rule" != "$STUDY_FLASHDB_SECOND_BOUND_SEED" ]; then
                echo "the second erase bound rule is missing from the flashdb root $root" >&2
                status=1
            fi
            ;;
        *)
            if grep -q '^flashdb_second_erase_bound_seed=' "$root/provenance.txt"; then
                echo "the second erase bound rule of $root is for flashdb, and its stores word has no flashdb" >&2
                status=1
            fi
            ;;
    esac
done

declare -A owner=()
for root in "$@"; do
    for unit in "$root"/units/*/; do
        [ -f "$unit/done" ] || continue
        index=$((10#$(basename "$unit")))
        if [ -n "${owner[$index]:-}" ]; then
            echo "overlap: unit $index is in ${owner[$index]} and in $root" >&2
            status=1
        fi
        owner[$index]=$(cd "$unit" && pwd)
    done
done

cut -d ' ' -f 1 "$LIST" | sort > "$OUT/logs/list-indexes.txt"
printf '%s\n' "${!owner[@]}" | sort > "$OUT/logs/unit-indexes.txt"
gaps=$(comm -23 "$OUT/logs/list-indexes.txt" "$OUT/logs/unit-indexes.txt" | tr '\n' ' ')
extras=$(comm -13 "$OUT/logs/list-indexes.txt" "$OUT/logs/unit-indexes.txt" | tr '\n' ' ')
if [ -n "$gaps" ]; then
    echo "gap: units $gaps are in no root" >&2
    status=1
fi
if [ -n "$extras" ]; then
    echo "extra: units $extras are not selected" >&2
    status=1
fi

while read -r index _ seed library family cut cell; do
    dir=${owner[$index]:-}
    [ -n "$dir" ] || continue
    expected=$(printf '%s %s %s %s %s %s' "$index" "$seed" "$library" "$family" "$cut" "$cell")
    if [ "$(cat "$dir/unit-line.txt" 2>/dev/null)" != "$expected" ]; then
        echo "unit $index in $dir is not the unit of this list" >&2
        status=1
    fi
    if [ "$seed" = "$STUDY_CAMPAIGN_SEED" ]; then
        if [ -s "$dir/identity.log" ] || ! diff -r "$dir/copy-a" "$dir/copy-b" > /dev/null 2>&1; then
            echo "copies differ in unit $index; see $dir" >&2
            status=1
        fi
    elif [ -e "$dir/copy-b" ] || [ -e "$dir/identity.log" ]; then
        echo "unit $index in $dir has a second copy but its seed is not the campaign seed" >&2
        status=1
    fi
done < "$LIST"
if [ "$status" -ne 0 ]; then
    echo "the merge refused the units; no output was written" >&2
    exit 1
fi

rm -rf "$OUT/copy-a" "$OUT/copy-a.tar.gz" "$OUT/manifest-runs.tsv" "$OUT/manifest-sha256.txt"
mkdir -p "$OUT/copy-a" || exit 1
printf 'copy\tlibrary\tfamily\tcut\tcell\tseed\tbound\tattempt\tlimit\tseconds\tbytes\tsummary\tcomplete\n' \
    > "$OUT/manifest-runs.tsv"
: > "$OUT/logs/errors.log"
: > "$OUT/logs/expected-sha256.txt"
while read -r index _; do
    dir=${owner[$index]}
    while read -r record; do
        mkdir -p "$OUT/copy-a/$(dirname "$record")" && cp "$dir/copy-a/$record" "$OUT/copy-a/$record" || status=1
    done < <(cd "$dir/copy-a" && find . -type f -name '*.jsonl')
    cat "$dir/unit.tsv" >> "$OUT/manifest-runs.tsv" || status=1
    cat "$dir/unit.errors" >> "$OUT/logs/errors.log" || status=1
    cat "$dir/sha256.txt" >> "$OUT/logs/expected-sha256.txt" || status=1
done < "$LIST"
if [ "$status" -ne 0 ]; then
    echo "copying the units failed; no output was kept" >&2
    rm -rf "$OUT/copy-a"
    exit 1
fi

# The manifest is computed from the merged files and compared with the hashes that the runs recorded, so a record
# changed in a transfer fails here.
LC_ALL=C sort "$OUT/logs/expected-sha256.txt" > "$OUT/logs/expected-sha256-sorted.txt"
(cd "$OUT/copy-a" && find . -type f -name '*.jsonl' | LC_ALL=C sort | xargs -r sha256sum) \
    | LC_ALL=C sort > "$OUT/manifest-sha256.txt"
if ! cmp -s "$OUT/logs/expected-sha256-sorted.txt" "$OUT/manifest-sha256.txt"; then
    echo "the merged records differ from the record hashes of their runs" >&2
    rm -rf "$OUT/copy-a"
    exit 1
fi

python3 "$ROOT/analysis/verdicts.py" "$OUT/copy-a" > "$OUT/verdicts.txt" 2> "$OUT/logs/verdicts-errors.log"
verdict=$?
echo "$verdict" > "$OUT/verdict-status.txt"
if [ "$verdict" -gt 1 ]; then
    echo "the verdict analysis failed with status $verdict" >&2
    rm -rf "$OUT/copy-a"
    exit 1
fi

if ! tar -C "$OUT" -czf "$OUT/copy-a.tar.gz" copy-a; then
    echo "archiving the merged records failed" >&2
    exit 1
fi
rm -rf "$OUT/copy-a"
echo "GRADED_MATRIX_MERGED units=$(wc -l < "$LIST") verdict_status=$verdict"
