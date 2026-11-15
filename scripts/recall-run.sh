#!/usr/bin/env bash
# Runs the recall of the graded study: each defect of the manifest is run by four rows at the cut where it
# occurs. The exploration explores every cut of the defect's workload family, cut kind and model cell, so the
# defects of one cell share one exploration and its samples. The per-byte sampling draws one sample per run of
# the exploration at each cut. The per-bit eager row draws one per-bit sample per run of the exploration at each
# cut. The per-bit row is the per-bit tear model, a model of its own: it differs in its model from the cell
# whose exploration runs beside it, and it is not a sample of that cell. The native eager campaign runs the scan
# campaign at the defect's cut only, with the words of the defect's family, and its case count is a count of its
# own. Its cases run with the settle switch off, since run_scan takes no settle word.
# analysis/recall_table.py classifies the outputs.
#
# Usage: scripts/recall-run.sh <manifest> <build root> <output directory> <run limit>
#   <manifest>    a tab-separated file with the header
#                 defect, tree, library, family, cut_kind, cut_operation_index, cell
#                 where family and cell are names of scripts/study-cells.sh and tree names a directory of
#                 <build root>. The file has no blank lines.
#   <build root>  holds <tree>/tools/run_exploration, sample_cuts and run_scan
#   <run limit>   the runs per case of the first attempt; an exploration that stops at the limit without a
#                 violation runs once more at ten times the limit, as the graded run does
#
# Output in the output directory:
#   runs.tsv              one line per defect: the file and the state of each row
#   recall-table.tsv      the recall table of analysis/recall_table.py
#   explorations/         the exploration, per-byte sample and per-bit sample files of each cell
#   defects/<defect>/     the native eager campaign file of each defect
#   logs/                 the standard error of each tool
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/scripts/study-cells.sh"

if [ $# -ne 4 ]; then
    echo "usage: $0 <manifest> <build root> <output directory> <run limit>" >&2
    exit 2
fi
MANIFEST=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
BUILD_ROOT=$(cd "$2" && pwd)
mkdir -p "$3" && OUT=$(cd "$3" && pwd)
RUN_LIMIT=$4
mkdir -p "$OUT/explorations" "$OUT/defects" "$OUT/logs"
RUNS="$OUT/runs.tsv"
printf 'defect\ttree\tlibrary\tfamily\tcut_kind\tcut_operation_index\tcell\texploration_file\texploration_state\tsampling_file\tsampling_state\teager_file\teager_state\tnative_file\tnative_state\n' > "$RUNS"

die() {
    echo "recall-run: $1" >&2
    exit 2
}

# study_index_of <name> <names...>
# Prints the zero-based index of the name among the names, and fails when the name is not among them.
study_index_of() {
    local name="$1" index=0 candidate
    shift
    for candidate in "$@"; do
        if [ "$candidate" = "$name" ]; then
            echo "$index"
            return 0
        fi
        index=$((index + 1))
    done
    return 1
}

# tool_state <status> <output file>
# Prints ok when the tool exited with 0 or 1 (1 marks a result with a violation) and wrote its output, and
# failed:<status> otherwise.
tool_state() {
    if [ "$1" -le 1 ] && [ -s "$2" ]; then
        echo ok
    else
        echo "failed:$1"
    fi
}

# explore_cell <tools directory> <library> <family index> <cut kind> <cell index> <output file>
# Runs the exploration of one cell into its output file, once more at ten times the run limit when it stops
# at the limit without a violation, and prints the state of the run.
explore_cell() {
    local tools="$1" library="$2" family="$3" cut="$4" cell="$5" file="$6"
    local limit="$RUN_LIMIT" attempt=1 status=0 summary=""
    study_build_exploration_args "$family" "$cut" "$cell" "$STUDY_ERASE_DEVIATIONS"
    while :; do
        rm -f "$file"
        summary=$("$tools/run_exploration" "$library" "$STUDY_MAIN_GEOMETRY" "$file" \
            "$STUDY_CAMPAIGN_SEED" "${STUDY_CELL_VALUE_CHANGES[$cell]}" "$limit" on \
            "${STUDY_EXPLORATION_ARGS[@]}" 2>> "$OUT/logs/explore-errors.log")
        status=$?
        if ! study_tool_completed "$status" "$summary"; then
            break
        fi
        if study_needs_larger_limit "$attempt" "$summary" "$file"; then
            attempt=2
            limit=$((RUN_LIMIT * 10))
            continue
        fi
        break
    done
    tool_state "$status" "$file"
}

# sample_cell <tools directory> <library> <model> <exploration file> <output file>
# Draws the samples of the exploration's cuts under the model, per-byte or per-bit, into the output file, and
# prints the state of the run.
sample_cell() {
    local tools="$1" library="$2" model="$3" explore="$4" file="$5" status=0
    rm -f "$file"
    "$tools/sample_cuts" "$library" "$STUDY_MAIN_GEOMETRY" "$file" "$model" "$explore" \
        2>> "$OUT/logs/sample-errors.log"
    status=$?
    tool_state "$status" "$file"
}

# native_cell <tools directory> <library> <family index> <cut> <output file>
# Runs the scan campaign at one cut with the words of the family, in the order run_scan takes them, into the
# output file, and prints the state of the run.
native_cell() {
    local tools="$1" library="$2" family="$3" cut="$4" file="$5" status=0 word
    local -a words=()
    for word in retry units preload resident-keys collection; do
        case " ${STUDY_FAMILY_WORDS[$family]} " in
            *" $word "*) words+=("$word") ;;
        esac
    done
    rm -f "$file"
    "$tools/run_scan" "$library" "$STUDY_MAIN_GEOMETRY" "$file" "$STUDY_CAMPAIGN_SEED" \
        "${words[@]}" "cuts=$cut-$cut" 2>> "$OUT/logs/native-errors.log"
    status=$?
    tool_state "$status" "$file"
}

declare -A EXPLORE_STATE=()
declare -A SAMPLE_STATE=()
declare -A BIT_SAMPLE_STATE=()
rows=0
while IFS=$'\t' read -r defect tree library family_name cut_kind cut cell_name; do
    [ -n "$defect" ] || continue
    family=$(study_index_of "$family_name" "${STUDY_FAMILY_NAMES[@]}") \
        || die "unknown family $family_name of $defect"
    cell=$(study_index_of "$cell_name" "${STUDY_CELL_NAMES[@]}") || die "unknown cell $cell_name of $defect"
    study_cut_applies "$family" "$cut_kind" \
        || die "cut kind $cut_kind does not apply to family $family_name of $defect"
    tools="$BUILD_ROOT/$tree/tools"
    for tool in run_exploration sample_cuts run_scan; do
        [ -x "$tools/$tool" ] || die "no $tool under $tools"
    done

    base="explorations/$tree/$library/$family_name/$cut_kind/$cell_name"
    explore="$OUT/$base.jsonl"
    samples="$OUT/$base-samples.jsonl"
    bit_samples="$OUT/$base-bit-samples.jsonl"
    mkdir -p "$(dirname "$explore")" "$OUT/defects/$defect"
    if [ -z "${EXPLORE_STATE[$base]:-}" ]; then
        EXPLORE_STATE[$base]=$(explore_cell "$tools" "$library" "$family" "$cut_kind" "$cell" "$explore")
        if [ "${EXPLORE_STATE[$base]}" = ok ]; then
            SAMPLE_STATE[$base]=$(sample_cell "$tools" "$library" per-byte "$explore" "$samples")
            BIT_SAMPLE_STATE[$base]=$(sample_cell "$tools" "$library" per-bit "$explore" "$bit_samples")
        else
            SAMPLE_STATE[$base]="skipped:exploration"
            BIT_SAMPLE_STATE[$base]="skipped:exploration"
        fi
    fi
    native="defects/$defect/native.jsonl"
    native_state=$(native_cell "$tools" "$library" "$family" "$cut" "$OUT/$native")
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$defect" "$tree" "$library" \
        "$family_name" "$cut_kind" "$cut" "$cell_name" "$base.jsonl" "${EXPLORE_STATE[$base]}" \
        "$base-samples.jsonl" "${SAMPLE_STATE[$base]}" "$base-bit-samples.jsonl" "${BIT_SAMPLE_STATE[$base]}" \
        "$native" "$native_state" >> "$RUNS"
    rows=$((rows + 1))
done < <(tail -n +2 "$MANIFEST")

python3 "$ROOT/analysis/recall_table.py" "$RUNS" > "$OUT/recall-table.tsv" \
    2> "$OUT/logs/recall-table-errors.log"
table_status=$?
echo "RECALL_RUN_DONE table_status=$table_status rows=$rows"
exit "$table_status"
