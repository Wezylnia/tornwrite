#!/usr/bin/env bash
# Prints the units of the graded matrix for the given libraries, one line per unit, in the
# loop order of the study: library, seed, workload family, cut kind, model cell. Each line is
#   <index> <estimated seconds> <seed> <library> <family> <cut kind> <cell>
# The estimate is the seconds of the timed cell of the unit's kind in the cost table: base-program for a
# program cut without preload, preload-program for a program cut with preload, preload-erase for an erase
# cut. The cost table is a tab-separated file with the columns store, cell, exit, seconds, summary, as the
# cost probe writes it. A store without a timed cell of the kind gets 0.
#
# Usage: scripts/graded-matrix-units.sh <cost table> <library>...
set -eu
export LC_ALL=C
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/scripts/study-cells.sh"

if [ $# -lt 2 ]; then
    echo "usage: $0 <cost table> <library>..." >&2
    exit 2
fi
COSTS=$1
shift
index=0
for library in "$@"; do
    for seed in "${STUDY_SEEDS[@]}"; do
        for ((family = 0; family < ${#STUDY_FAMILY_NAMES[@]}; family++)); do
            for cut in "${STUDY_CUT_KINDS[@]}"; do
                study_cut_applies "$family" "$cut" || continue
                if [ "$cut" = erase ]; then
                    kind=preload-erase
                elif [[ " ${STUDY_FAMILY_WORDS[$family]} " == *" preload "* ]]; then
                    kind=preload-program
                else
                    kind=base-program
                fi
                seconds=$(awk -F '\t' -v store="$library" -v cell="$kind" \
                    'NR > 1 && $1 == store && $2 == cell { print $4; found = 1 }
                     END { if (!found) print 0 }' "$COSTS")
                for ((cell = 0; cell < ${#STUDY_CELL_NAMES[@]}; cell++)); do
                    index=$((index + 1))
                    printf '%d %s %s %s %s %s %s\n' "$index" "$seconds" "$seed" "$library" \
                        "${STUDY_FAMILY_NAMES[$family]}" "$cut" "${STUDY_CELL_NAMES[$cell]}"
                done
            done
        done
    done
done
