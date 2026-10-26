#!/usr/bin/env bash
# Runs the durability comparison of the seven libraries. For every library,
# seed and option set it runs one fault campaign, the explorations of the same cases, and the sampling
# baselines of those explorations, with matching run counts. For every library and seed it runs one
# workload sampling. The weak-sector case is written in the same files as the other cases, and is counted
# apart by the analysis.
#
# Usage: scripts/comparison-durability.sh <output directory>
#
# The output directory must be outside the repository. The script builds the campaign tools from the gcc
# preset and writes only into the output directory and the ignored build tree:
#   scan/<library>/<seed>-<option>.jsonl                 run_scan records, one file per campaign
#   explore/<library>/<seed>-<option>.jsonl              run_exploration records
#   sample/<library>/<seed>-<option>-<model>.jsonl       sample_cuts records, model per-bit or per-byte
#   workload/<library>/<seed>.jsonl                      sample_workload_cuts records
#   logs/<tool>-<library>-<seed>-<option>.log            the output of each tool run
#   manifest.tsv                                         one line per tool run: tool, library, seed,
#                                                        option, exit status, seconds, bytes, last line
#
# Violations are data, not failures: a tool that finds one exits with status 1 and the script goes on.
# A tool that fails for another reason makes the script exit 1 at the end. The script prints the counts
# of tool runs, failed runs, runs with violations and preload runs whose plan was not reached, and exits
# 0 when no tool run failed.
set -euo pipefail

readonly PRESET=gcc
readonly GEOMETRY=16x4096-prog1
# The seeds and libraries of the comparison, in its order.
readonly SEEDS=(0x4D2A7C91 0x9E13B5F0 0x2C6F08A4 0xB71D3E66 0x5A88D1C3 0xE04F9B2D 0x17C3A6E8 0x6D92F40B
    0xA5E01C7F 0x3B4C8D59 0xF2171E06 0x8078A2B4 0x0E9D5C3A 0xC4B6F1D8 0x7150E92F 0xD9A3046C)
readonly LIBRARIES=(littlefs flashdb spiffs flashkv zephyr_nvs zms esp_idf_nvs)
# The option sets of the comparison: their names, and the words that each one passes to the tools.
readonly OPTION_NAMES=(plain retry preload retry-preload)
readonly OPTION_WORDS=("" "retry" "preload" "retry preload")
# The value-change bound and the run limit of each exploration; the bound
# is also the budget of the per-byte samples of the same exploration.
readonly VALUE_CHANGE_BOUND=2
readonly RUNS_PER_CASE=4096
readonly PRUNING=on
# The workload of the comparison: one size for all libraries. flashkv holds 32 keys by default, so the
# workload keeps 24 keys, which every library holds at this size.
readonly WORKLOAD_KEYS=24
readonly WORKLOAD_OPERATIONS=2000
readonly WORKLOAD_RESTART_INTERVAL=50
readonly WORKLOAD_SAMPLES=1000

die() {
    echo "comparison-durability.sh: $*" >&2
    exit 2
}

if [ "$#" -ne 1 ]; then
    die "usage: scripts/comparison-durability.sh <output directory>"
fi
readonly OUTPUT_DIR=$1

# The output directory is resolved before the script changes directory, and is created only when it is
# outside the repository.
OUTPUT=$(realpath -m -- "${OUTPUT_DIR}")
readonly OUTPUT
cd "$(dirname "$0")/.."
REPOSITORY=$(pwd -P)
readonly REPOSITORY
case "${OUTPUT}/" in
"${REPOSITORY}/"*) die "the output directory is inside the repository: ${OUTPUT}" ;;
esac
mkdir -p "${OUTPUT}/logs"

cmake --preset "${PRESET}" >/dev/null
cmake --build --preset "${PRESET}" --target run_scan run_exploration sample_cuts \
    sample_workload_cuts >/dev/null
readonly TOOLS="build/${PRESET}/tools"

readonly MANIFEST="${OUTPUT}/manifest.tsv"
printf 'tool\tlibrary\tseed\toption\texit\tseconds\tbytes\tlast_line\n' >"${MANIFEST}"

tool_runs=0
failed_runs=0
violating_runs=0
not_reached_runs=0

# Runs one tool, writes its manifest line, and counts the run by its outcome. A run that exits 1 with a
# violation in its log is counted as a violating run; any other non-zero exit is a failed run.
# Arguments: tool name, library, seed, option name, output file, then the command with its arguments.
run_tool() {
    local tool=$1 library=$2 seed=$3 option=$4 output=$5
    shift 5
    local log="${OUTPUT}/logs/${tool}-${library}-${seed}-${option}.log"
    local start=${SECONDS}
    local status=0
    "$@" >"${log}" 2>&1 || status=$?
    local elapsed=$((SECONDS - start))
    local bytes=0
    if [ -f "${output}" ]; then
        bytes=$(wc -c <"${output}")
    fi
    local last_line
    last_line=$(tail -n 1 "${log}" | tr '\t' ' ')
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "${tool}" "${library}" "${seed}" "${option}" "${status}" \
        "${elapsed}" "${bytes}" "${last_line}" >>"${MANIFEST}"
    tool_runs=$((tool_runs + 1))
    if grep -qE 'violations=[1-9]|violating_runs=[1-9]' "${log}"; then
        violating_runs=$((violating_runs + 1))
    elif [ "${status}" -ne 0 ]; then
        failed_runs=$((failed_runs + 1))
        echo "failed: ${tool} ${library} ${seed} ${option} exit=${status}" >&2
    fi
    if grep -q 'preload_not_reached=1' "${log}"; then
        not_reached_runs=$((not_reached_runs + 1))
    fi
}

for seed in "${SEEDS[@]}"; do
    for library in "${LIBRARIES[@]}"; do
        mkdir -p "${OUTPUT}/workload/${library}" "${OUTPUT}/scan/${library}" \
            "${OUTPUT}/explore/${library}" "${OUTPUT}/sample/${library}"
        run_tool workload-sampling "${library}" "${seed}" none "${OUTPUT}/workload/${library}/${seed}.jsonl" \
            "${TOOLS}/sample_workload_cuts" "${library}" "${GEOMETRY}" \
            "${OUTPUT}/workload/${library}/${seed}.jsonl" "${seed}" "${WORKLOAD_KEYS}" \
            "${WORKLOAD_OPERATIONS}" "${WORKLOAD_RESTART_INTERVAL}" "${WORKLOAD_SAMPLES}"
        for index in "${!OPTION_NAMES[@]}"; do
            option=${OPTION_NAMES[index]}
            words=${OPTION_WORDS[index]}
            scan_output="${OUTPUT}/scan/${library}/${seed}-${option}.jsonl"
            explore_output="${OUTPUT}/explore/${library}/${seed}-${option}.jsonl"
            # shellcheck disable=SC2086 # the option words are separate arguments
            run_tool run_scan "${library}" "${seed}" "${option}" "${scan_output}" \
                "${TOOLS}/run_scan" "${library}" "${GEOMETRY}" "${scan_output}" "${seed}" ${words}
            # shellcheck disable=SC2086
            run_tool run_exploration "${library}" "${seed}" "${option}" "${explore_output}" \
                "${TOOLS}/run_exploration" "${library}" "${GEOMETRY}" "${explore_output}" "${seed}" \
                "${VALUE_CHANGE_BOUND}" "${RUNS_PER_CASE}" "${PRUNING}" ${words}
            for model in per-bit per-byte; do
                sample_output="${OUTPUT}/sample/${library}/${seed}-${option}-${model}.jsonl"
                # shellcheck disable=SC2086
                run_tool sample_cuts "${library}" "${seed}" "${option}-${model}" "${sample_output}" \
                    "${TOOLS}/sample_cuts" "${library}" "${GEOMETRY}" "${sample_output}" "${seed}" \
                    "${model}" "${VALUE_CHANGE_BOUND}" "${explore_output}" ${words}
            done
        done
    done
done

echo "tool runs: ${tool_runs}"
echo "failed runs: ${failed_runs}"
echo "runs with violations: ${violating_runs}"
echo "preload runs not reached: ${not_reached_runs}"
echo "manifest: ${MANIFEST}"
if [ "${failed_runs}" -ne 0 ]; then
    exit 1
fi
