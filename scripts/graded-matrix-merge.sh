#!/usr/bin/env bash
# Merges the units of the graded matrix for the stores that the stores word names. The unit roots given must
# cover the selected units exactly once: a selected unit in no root is a gap, and a unit in two roots is an
# overlap, and either refuses the merge. A unit in a root that is not selected is an extra. Each unit must have
# identical copies. The merge then assembles copy a in index order, writes the SHA-256 manifest, the run
# manifest, the verdicts and one compressed copy. The verdict status is recorded and does not fail the merge:
# verdicts.py exits 1 when monotonicity fails or when a cell is not measured.
#
# Usage: scripts/graded-matrix-merge.sh <unit list> <output directory> <stores> <unit root>...
#   <stores>     store names separated by commas, each one of STUDY_STORES in scripts/study-cells.sh
#   <unit root>  a directory that holds units/, as graded-matrix-run.sh writes it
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
mkdir -p "$2/logs" && OUT=$(cd "$2" && pwd)
STORES=$3
shift 3
for store in ${STORES//,/ }; do
    case " ${STUDY_STORES[*]} " in
        *" $store "*) ;;
        *)
            echo "unknown store '$store'" >&2
            exit 2
            ;;
    esac
done
awk -v stores=",$STORES," 'index(stores, "," $4 ",") > 0' "$FULL_LIST" > "$OUT/logs/selected-units.tsv"
LIST="$OUT/logs/selected-units.tsv"
if [ ! -s "$LIST" ]; then
    echo "no unit of the named stores in $FULL_LIST" >&2
    exit 2
fi

status=0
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
while read -r index _; do
    dir=${owner[$index]:-}
    [ -n "$dir" ] || continue
    if [ -s "$dir/identity.log" ]; then
        echo "copies differ in unit $index; see $dir/identity.log" >&2
        status=1
    fi
done < "$LIST"
if [ "$status" -ne 0 ]; then
    echo "the merge refused the units; no output was written" >&2
    exit 1
fi

rm -rf "$OUT/copy-a" "$OUT/copy-a.tar.gz"
mkdir -p "$OUT/copy-a"
printf 'copy\tlibrary\tfamily\tcut\tcell\tseed\tbound\tattempt\tlimit\tseconds\tbytes\tsummary\tcomplete\n' \
    > "$OUT/manifest-runs.tsv"
: > "$OUT/logs/errors.log"
: > "$OUT/sha256-unsorted.txt"
while read -r index _; do
    dir=${owner[$index]}
    (cd "$dir/copy-a" && find . -type f -name '*.jsonl') | while read -r record; do
        mkdir -p "$OUT/copy-a/$(dirname "$record")"
        cp "$dir/copy-a/$record" "$OUT/copy-a/$record"
    done
    cat "$dir/unit.tsv" >> "$OUT/manifest-runs.tsv"
    cat "$dir/unit.errors" >> "$OUT/logs/errors.log"
    cat "$dir/sha256.txt" >> "$OUT/sha256-unsorted.txt"
done < "$LIST"
sort -k2,2 "$OUT/sha256-unsorted.txt" > "$OUT/manifest-sha256.txt"
rm -f "$OUT/sha256-unsorted.txt"

python3 "$ROOT/analysis/verdicts.py" "$OUT/copy-a" > "$OUT/verdicts.txt" \
    2> "$OUT/logs/verdicts-errors.log"
echo $? > "$OUT/verdict-status.txt"
tar -C "$OUT" -czf "$OUT/copy-a.tar.gz" copy-a && rm -rf "$OUT/copy-a"
echo "GRADED_MATRIX_MERGED units=$(wc -l < "$LIST") verdict_status=$(cat "$OUT/verdict-status.txt")"
