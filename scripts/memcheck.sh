#!/usr/bin/env bash
# Runs the tests of the gcc preset under valgrind memcheck, through CTest, and fails when valgrind
# reports an error for any test: an invalid read or write, a use of an uninitialised value, an
# invalid free, or a definitely or possibly lost block. Reachable blocks at exit are not errors.
# The scope is every test of the preset except those of EXCLUDED_TESTS. scripts/valgrind.supp suppresses the errors that start in
# third-party code; it names each one and the document that describes it.
#
# Usage: bash scripts/memcheck.sh [ctest option ...]
#
# The options go to ctest after its own, so that `-R <regular expression>` runs only the tests whose
# names match.
#
# The gcc preset is built without the sanitizers, because valgrind and AddressSanitizer cannot run
# together. The log of each test is build/gcc/Testing/Temporary/MemoryChecker.<test number>.log;
# the script prints the logs that hold errors.
set -euo pipefail

cd "$(dirname "$0")/.."

readonly PRESET=gcc
readonly BUILD_DIR="build/${PRESET}"
readonly LOG_DIR="${BUILD_DIR}/Testing/Temporary"
# This test counts more than 16 million flash operations before its cut, which takes hours under
# valgrind. The other tests of the Zephyr settings adapter run the same adapter code.
readonly EXCLUDED_TESTS='^regressions\.zephyr_settings\.walk_read_budget$'
# A test under valgrind runs tens of times slower than natively; the limit is per test, in seconds.
readonly TEST_TIMEOUT_SECONDS=3600
readonly VALGRIND_OPTIONS="--tool=memcheck --error-exitcode=1 --leak-check=full \
--errors-for-leak-kinds=definite,possible --show-leak-kinds=definite,possible --track-origins=yes \
--suppressions=${PWD}/scripts/valgrind.supp"

cmake --preset "${PRESET}" >/dev/null
cmake --build --preset "${PRESET}"
rm -f "${LOG_DIR}"/MemoryChecker.*.log

status=0
ctest --test-dir "${BUILD_DIR}" -T memcheck -E "${EXCLUDED_TESTS}" --output-on-failure -j "$(nproc)" \
    --timeout "${TEST_TIMEOUT_SECONDS}" --overwrite "MemoryCheckCommandOptions=${VALGRIND_OPTIONS}" \
    "$@" || status=$?

if [ "${status}" -ne 0 ]; then
    for log in "${LOG_DIR}"/MemoryChecker.*.log; do
        if grep -qE 'ERROR SUMMARY: [1-9]' "${log}"; then
            echo "--- ${log}"
            cat "${log}"
        fi
    done
    echo "memcheck: valgrind reported errors or a test failed" >&2
else
    echo "memcheck: no errors in $(find "${LOG_DIR}" -name 'MemoryChecker.*.log' | wc -l) tests"
fi
exit "${status}"
