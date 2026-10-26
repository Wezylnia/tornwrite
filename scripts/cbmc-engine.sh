#!/usr/bin/env bash
# Verifies the properties of the flashkv engine's codec, CRC, sector header, record slot, rounding and anchor record parse
# with CBMC, one property per CBMC run. Each property is a function of tests/cbmc/engine/*.c whose name
# begins with a unit and "_properties_"; CBMC checks it for every value of its nondeterministic
# inputs within the unwinding bound, and reports the bounds, pointer and arithmetic checks that fail.
# The conversion check is left out: the engine narrows integers on purpose when it writes bytes, and
# the compilers' -Wconversion checks those narrowings.
#
# Usage: scripts/cbmc-engine.sh [--explore] [--jobs <n>]
#
# With --explore every property gets a short timeout, to find the slow properties quickly. Such a run
# is not evidence: the recorded run has the full timeout. At most <n> CBMC runs run at once, by
# default as many as there are cores.
#
# Prints one line per property, in the order of the files and of the properties in each file: its
# name and VERIFICATION SUCCESSFUL, VERIFICATION FAILED, or NOT CONCLUDED when the property does not
# finish within PROPERTY_TIMEOUT_SECONDS or CBMC ends on a signal. Exits 0 when every property
# verifies, 1 otherwise, and 2 when cbmc is not installed or an argument is not valid.
set -euo pipefail

command -v cbmc >/dev/null || {
    echo "cbmc-engine.sh: cbmc is not installed" >&2
    exit 2
}

cd "$(dirname "$0")/.."
readonly SOURCES=(engine/src/anchor.c engine/src/codec.c engine/src/crc32c.c engine/src/format.c)
readonly INCLUDES=(-I engine/src -I engine/include)
# Every loop of a property runs at most this many times: the largest key, value and record copies.
readonly UNWIND=100
# The recorded run gives every property this long. The exploratory run (--explore) gives each
# property EXPLORE_TIMEOUT_SECONDS, to find the slow properties quickly; its results are not evidence.
readonly RECORDED_TIMEOUT_SECONDS=1200
readonly EXPLORE_TIMEOUT_SECONDS=60
# The exit status of timeout when the command ran out of time, and the smallest exit status of a
# command that a signal ended.
readonly TIMEOUT_EXIT=124
readonly SIGNAL_EXIT_BASE=128
PROPERTY_TIMEOUT_SECONDS=${RECORDED_TIMEOUT_SECONDS}
JOBS=$(nproc)
readonly CHECKS=(--bounds-check --pointer-check --signed-overflow-check --unsigned-overflow-check
    --div-by-zero-check --unwind "${UNWIND}" --unwinding-assertions)

usage() {
    echo "usage: cbmc-engine.sh [--explore] [--jobs <n>]" >&2
    exit 2
}

while [ "$#" -gt 0 ]; do
    case "$1" in
    --explore)
        PROPERTY_TIMEOUT_SECONDS=${EXPLORE_TIMEOUT_SECONDS}
        shift
        ;;
    --jobs)
        [ "$#" -ge 2 ] && [[ $2 =~ ^[1-9][0-9]*$ ]] || usage
        JOBS=$2
        shift 2
        ;;
    *) usage ;;
    esac
done
readonly PROPERTY_TIMEOUT_SECONDS JOBS
if [ "${PROPERTY_TIMEOUT_SECONDS}" -eq "${EXPLORE_TIMEOUT_SECONDS}" ]; then
    echo "exploratory run: ${PROPERTY_TIMEOUT_SECONDS} s per property; its results are not evidence"
fi

RESULTS=$(mktemp -d)
readonly RESULTS
trap 'rm -rf "${RESULTS}"' EXIT

# Checks one property and writes its result line, and the first failures when it fails, to a file.
check_property() {
    local file=$1 property=$2 result_file=$3
    local result exit_code
    result=$(timeout "${PROPERTY_TIMEOUT_SECONDS}" cbmc "${file}" "${SOURCES[@]}" \
        "${INCLUDES[@]}" --function "${property}" "${CHECKS[@]}" 2>&1) && exit_code=0 || exit_code=$?
    if grep -q "VERIFICATION SUCCESSFUL" <<<"${result}"; then
        echo "${property}: VERIFICATION SUCCESSFUL" >"${result_file}"
    elif [ "${exit_code}" -eq "${TIMEOUT_EXIT}" ]; then
        echo "${property}: NOT CONCLUDED (timeout ${PROPERTY_TIMEOUT_SECONDS} s)" >"${result_file}"
    elif [ "${exit_code}" -gt "${SIGNAL_EXIT_BASE}" ]; then
        echo "${property}: NOT CONCLUDED (signal $((exit_code - SIGNAL_EXIT_BASE)))" >"${result_file}"
    else
        {
            echo "${property}: VERIFICATION FAILED"
            grep -E "FAILURE" <<<"${result}" | head -n 5 | sed 's/^/    /'
        } >"${result_file}"
    fi
}

running_jobs=0
count=0
for file in tests/cbmc/engine/*.c; do
    while IFS= read -r property; do
        if [ "${running_jobs}" -ge "${JOBS}" ]; then
            wait -n
            running_jobs=$((running_jobs - 1))
        fi
        check_property "${file}" "${property}" "$(printf '%s/%04d' "${RESULTS}" "${count}")" &
        running_jobs=$((running_jobs + 1))
        count=$((count + 1))
    done < <(grep -oE '^void [a-z0-9_]+_properties_[a-z0-9_]+' "${file}" | awk '{ print $2 }')
done
wait

cat "${RESULTS}"/*
if grep -q -v -E ': VERIFICATION SUCCESSFUL$|^    ' "${RESULTS}"/*; then
    exit 1
fi
exit 0
