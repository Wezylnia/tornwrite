#!/usr/bin/env bash
# Verifies the properties of the flashkv engine's codec, CRC, sector header, record slot, rounding and anchor record parse
# with CBMC, one property at a time. Each property is a function of tests/cbmc/engine/*.c whose name
# begins with a unit and "_properties_"; CBMC checks it for every value of its nondeterministic
# inputs within the unwinding bound, and reports the bounds, pointer and arithmetic checks that fail.
# The conversion check is left out: the engine narrows integers on purpose when it writes bytes, and
# the compilers' -Wconversion checks those narrowings.
#
# Usage: scripts/cbmc-engine.sh [--explore]
#
# With --explore every property gets a short timeout, to find the slow properties quickly. Such a run
# is not evidence: the recorded run has the full timeout.
#
# Prints one line per property: its name and VERIFICATION SUCCESSFUL, VERIFICATION FAILED or NOT
# CONCLUDED when the property does not finish within PROPERTY_TIMEOUT_SECONDS. Exits 0 when every
# property verifies, 1 otherwise, and 2 when cbmc is not installed.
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
PROPERTY_TIMEOUT_SECONDS=${RECORDED_TIMEOUT_SECONDS}
readonly CHECKS=(--bounds-check --pointer-check --signed-overflow-check --unsigned-overflow-check
    --div-by-zero-check --unwind "${UNWIND}" --unwinding-assertions)

if [ "${1:-}" = --explore ]; then
    PROPERTY_TIMEOUT_SECONDS=${EXPLORE_TIMEOUT_SECONDS}
    echo "exploratory run: ${PROPERTY_TIMEOUT_SECONDS} s per property; its results are not evidence"
elif [ "$#" -gt 0 ]; then
    echo "usage: cbmc-engine.sh [--explore]" >&2
    exit 2
fi

status=0
for file in tests/cbmc/engine/*.c; do
    while IFS= read -r property; do
        result=$(timeout "${PROPERTY_TIMEOUT_SECONDS}" cbmc "${file}" "${SOURCES[@]}" \
            "${INCLUDES[@]}" --function "${property}" "${CHECKS[@]}" 2>&1) && exit_code=0 || exit_code=$?
        if grep -q "VERIFICATION SUCCESSFUL" <<<"${result}"; then
            echo "${property}: VERIFICATION SUCCESSFUL"
        elif [ "${exit_code}" -eq 124 ]; then
            echo "${property}: NOT CONCLUDED (timeout ${PROPERTY_TIMEOUT_SECONDS} s)"
            status=1
        else
            echo "${property}: VERIFICATION FAILED"
            grep -E "FAILURE" <<<"${result}" | head -n 5 | sed 's/^/    /'
            status=1
        fi
    done < <(grep -oE '^void [a-z0-9_]+_properties_[a-z0-9_]+' "${file}" | awk '{ print $2 }')
done
exit "${status}"
