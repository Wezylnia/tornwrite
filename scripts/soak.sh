#!/usr/bin/env bash
# Runs the scan campaigns of every library over a range of workload seeds and keeps the records that
# violate a rule. A campaign covers every fault model: clean cuts, torn programs, torn erases, the
# weak-sector case and the nested recovery case, or, with the word retry, the first three with the
# interrupted update put again.
#
# Usage: scripts/soak.sh <output directory> <first seed> <seed count> [jobs]
#
# The output directory must be outside the repository. The script builds run_scan from the gcc
# preset and writes only into the output directory and the ignored build tree:
#   failing-cases.jsonl   the records with a violated rule, as run_scan wrote them, in campaign order
#   soak-campaigns.txt    one line per campaign: library, geometry, seed, option words, records,
#                         violations, the weak-sector violations among them, and the first line of
#                         its violating records in failing-cases.jsonl (0 when it has none)
# The weak-sector case is a stress case: its violations are kept and counted apart,
# and do not make the script fail. Prints the counts of campaigns run, skipped, failed, records,
# violations and weak-sector violations. Exits 0 when no campaign failed and no record outside the
# weak-sector case violates a rule, and 1 otherwise.
#
# At most <jobs> campaigns run at once, by default as many as there are cores. Each campaign writes
# its own files, and the campaigns are counted and appended to the two lists in campaign order, so
# the outputs do not depend on the number of jobs.
set -euo pipefail

readonly PRESET=gcc
readonly LIBRARIES=(littlefs flashdb spiffs flashkv zephyr_nvs zms esp_idf_nvs)
readonly GEOMETRIES=(8x256-prog16 16x4096-prog1)
# The option words of one campaign; each entry is a space-separated list, and the first is empty.
readonly OPTION_SETS=("" "retry" "preload" "retry preload")
# run_scan exits with this diagnostic when the library does not support the geometry.
readonly UNSUPPORTED_DIAGNOSTIC="Scan failed (status=-1,"

die() {
    echo "soak.sh: $*" >&2
    exit 2
}

if [ "$#" -lt 3 ] || [ "$#" -gt 4 ]; then
    die "usage: scripts/soak.sh <output directory> <first seed> <seed count> [jobs]"
fi
readonly OUTPUT_DIR=$1
readonly FIRST_SEED=$2
readonly SEED_COUNT=$3
JOBS=${4:-$(nproc)}
readonly JOBS
[[ ${FIRST_SEED} =~ ^[0-9]+$ || ${FIRST_SEED} =~ ^0[xX][0-9a-fA-F]+$ ]] ||
    die "the first seed must be a decimal or 0x hexadecimal number: ${FIRST_SEED}"
[[ ${SEED_COUNT} =~ ^[1-9][0-9]*$ ]] || die "the seed count must be a positive decimal number: ${SEED_COUNT}"
[[ ${JOBS} =~ ^[1-9][0-9]*$ ]] || die "the job count must be a positive decimal number: ${JOBS}"

# The output directory is resolved before the script changes directory, and is created only when it
# is outside the repository.
OUTPUT=$(realpath -m -- "${OUTPUT_DIR}")
readonly OUTPUT
cd "$(dirname "$0")/.."
REPOSITORY=$(pwd -P)
readonly REPOSITORY
case "${OUTPUT}/" in
"${REPOSITORY}/"*) die "the output directory is inside the repository: ${OUTPUT}" ;;
esac
mkdir -p "${OUTPUT}"

cmake --preset "${PRESET}" >/dev/null
cmake --build --preset "${PRESET}" --target run_scan >/dev/null
readonly RUN_SCAN="build/${PRESET}/tools/run_scan"

readonly FAILING="${OUTPUT}/failing-cases.jsonl"
readonly CAMPAIGNS="${OUTPUT}/soak-campaigns.txt"
# Each campaign writes its records, summary, diagnostic and exit status here, named by its place in
# campaign order.
readonly CAMPAIGN_FILES="${OUTPUT}/campaign-files"
: >"${FAILING}"
: >"${CAMPAIGNS}"
rm -rf "${CAMPAIGN_FILES}"
mkdir -p "${CAMPAIGN_FILES}"

campaigns_run=0
campaigns_skipped=0
campaigns_failed=0
record_total=0
violation_total=0
stress_total=0
outside_total=0

# Runs one campaign into the files of its place in campaign order.
run_campaign() {
    local base=$1 library=$2 geometry=$3 seed=$4 words=$5
    local status=0
    # shellcheck disable=SC2086 # the option words are separate arguments
    "${RUN_SCAN}" "${library}" "${geometry}" "${base}.jsonl" "${seed}" ${words} \
        >"${base}.summary" 2>"${base}.diagnostic" || status=$?
    echo "${status}" >"${base}.status"
}

# Counts one finished campaign and appends its line to the campaign list.
count_campaign() {
    local base=$1 library=$2 geometry=$3 seed=$4 words=$5
    local status records=0 violations=0 stress=0 outside=0 first_line=0
    status=$(<"${base}.status")
    if [ "${status}" -ne 0 ] && grep -qF "${UNSUPPORTED_DIAGNOSTIC}" "${base}.diagnostic"; then
        campaigns_skipped=$((campaigns_skipped + 1))
        return
    fi
    campaigns_run=$((campaigns_run + 1))
    if [ -s "${base}.jsonl" ]; then
        records=$(wc -l <"${base}.jsonl")
        violations=$(grep -c '"violation_rule":"' "${base}.jsonl" || true)
    fi
    if [ "${violations}" -gt 0 ]; then
        stress=$(grep '"violation_rule":"' "${base}.jsonl" | grep -c '"fault_model":"weak_sector"' || true)
        outside=$((violations - stress))
        first_line=$(($(wc -l <"${FAILING}") + 1))
        grep '"violation_rule":"' "${base}.jsonl" >>"${FAILING}"
    elif [ "${status}" -ne 0 ]; then
        campaigns_failed=$((campaigns_failed + 1))
        echo "campaign failed: ${library} ${geometry} ${seed} ${words}: $(tr '\n' ' ' <"${base}.diagnostic")" >&2
    fi
    record_total=$((record_total + records))
    violation_total=$((violation_total + violations))
    stress_total=$((stress_total + stress))
    outside_total=$((outside_total + outside))
    echo "${library} ${geometry} ${seed} [${words}] records=${records} violations=${violations}" \
        "weak_sector=${stress} first_failing_line=${first_line}" >>"${CAMPAIGNS}"
}

# The campaigns in campaign order, one per line: library, geometry, seed and option words, separated
# by tabs.
campaign_list() {
    local offset library geometry words
    for ((offset = 0; offset < SEED_COUNT; offset++)); do
        for library in "${LIBRARIES[@]}"; do
            for geometry in "${GEOMETRIES[@]}"; do
                for words in "${OPTION_SETS[@]}"; do
                    printf '%s\t%s\t%s\t%s\n' "${library}" "${geometry}" "$((FIRST_SEED + offset))" "${words}"
                done
            done
        done
    done
}

running_jobs=0
index=0
while IFS=$'\t' read -r library geometry seed words; do
    if [ "${running_jobs}" -ge "${JOBS}" ]; then
        wait -n
        running_jobs=$((running_jobs - 1))
    fi
    run_campaign "$(printf '%s/%06d' "${CAMPAIGN_FILES}" "${index}")" "${library}" "${geometry}" "${seed}" \
        "${words}" &
    running_jobs=$((running_jobs + 1))
    index=$((index + 1))
done < <(campaign_list)
wait

index=0
while IFS=$'\t' read -r library geometry seed words; do
    count_campaign "$(printf '%s/%06d' "${CAMPAIGN_FILES}" "${index}")" "${library}" "${geometry}" "${seed}" \
        "${words}"
    index=$((index + 1))
done < <(campaign_list)
rm -rf "${CAMPAIGN_FILES}"

echo "campaigns run: ${campaigns_run}"
echo "campaigns skipped (geometry not supported): ${campaigns_skipped}"
echo "campaigns failed: ${campaigns_failed}"
echo "records: ${record_total}"
echo "violations: ${violation_total}"
echo "weak-sector stress violations: ${stress_total}"
echo "violations outside the weak-sector case: ${outside_total}"
echo "failing cases kept: ${FAILING}"
if [ "${campaigns_failed}" -ne 0 ] || [ "${outside_total}" -ne 0 ]; then
    exit 1
fi
