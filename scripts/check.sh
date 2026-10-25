#!/usr/bin/env bash
# Runs the repository checks. With no arguments every step runs in order; otherwise only the named
# steps run. Steps:
#   format    clang-format reports no change for any project C file
#   build     every build preset configures and builds without warnings
#   tidy      clang-tidy reports nothing for production, platform and test sources
#   cppcheck  cppcheck reports nothing for production, platform and test sources; the test run reads
#             the Unity library, and the test sources carry inline suppressions for the findings
#             that remain
#   misra     cppcheck's MISRA C:2012 addon reports nothing for the engine beyond its recorded
#             deviations
#   assertions  every test source has the inexact assertions that the counts file lists for it, and
#             the counter passes its fixtures
#   coverage  the coverage preset, with the sanitizers on, runs every test once; each listed module
#             keeps its minimum line coverage, and the engine its minimum branch coverage
#   footprint the engine's ROM and RAM on a Cortex-M3 stay within their targets, and no function
#             recurses (scripts/engine-footprint.sh)
#   qemu      the store-and-recover program on FreeRTOS passes on the ARM MPS2 AN385 board of QEMU
#             (emulation/qemu/run-freertos-store.sh)
# Exits non-zero at the first failing step.
set -euo pipefail

cd "$(dirname "$0")/.."

readonly ALL_STEPS=(format build tidy cppcheck misra assertions coverage footprint qemu)
readonly BUILD_PRESETS=(gcc clang gcc-sanitizers clang-sanitizers)
readonly ANALYSIS_PRESET=clang
readonly COVERAGE_MODULES=(harness/choice harness/explore harness/flashsim harness/jsonl
    harness/oracle harness/refmodel harness/shrink
    engine)
readonly COVERAGE_MIN_LINE_PERCENT=90
readonly ENGINE_MIN_BRANCH_PERCENT=80
# MISRA C:2012 rules the engine deviates from; docs/misra-deviations.md gives the reason for each.
readonly MISRA_DEVIATIONS=(8.7 12.1 15.5)
# The counts of inexact assertions per test source, and the fixtures of the counter.
readonly INEXACT_COUNTS_FILE=tests/inexact-assertion-counts.txt
readonly INEXACT_FIXTURE_DIR=tests/fixtures/inexact-assertions
# The flags of the FreeRTOS platform sources for the analysis. They are not in the compilation
# database, which holds the host build only. clang-tidy reads them for the ARM target, and the kernel
# headers come in as system headers, whose findings are not reported. cppcheck takes the include
# paths alone.
readonly PLATFORM_TIDY_FLAGS=(-target arm-none-eabi -mcpu=cortex-m3 -mthumb -std=c11
    -I engine/include -I platforms/freertos/include
    -isystem third_party/FreeRTOS-Kernel/include
    -isystem third_party/FreeRTOS-Kernel/portable/GCC/ARM_CM3)
readonly PLATFORM_CPPCHECK_FLAGS=(--std=c11 -I engine/include -I platforms/freertos/include
    -I third_party/FreeRTOS-Kernel/include -I third_party/FreeRTOS-Kernel/portable/GCC/ARM_CM3)

# Prints every project C source and header, excluding vendored code and build output.
project_files() {
    find . \( -path ./third_party -o -path ./build -o -path ./.git \) -prune \
        -o -type f \( -name '*.c' -o -name '*.h' \) -print | sort
}

# Prints the production C sources: everything except tests and the FreeRTOS platform.
production_sources() {
    project_files | grep '\.c$' | grep -v '^\./tests/' | grep -v '^\./platforms/'
}

# Prints the C sources of the FreeRTOS platform.
platform_sources() {
    project_files | grep '\.c$' | grep '^\./platforms/'
}

# Prints the test C sources.
test_sources() {
    project_files | grep '\.c$' | grep '^\./tests/'
}

configure_and_build() {
    cmake --preset "$1" >/dev/null
    cmake --build --preset "$1"
}

step_format() {
    project_files | xargs clang-format --dry-run --Werror
}

step_build() {
    local preset
    for preset in "${BUILD_PRESETS[@]}"; do
        echo "--- preset ${preset}"
        configure_and_build "${preset}"
    done
}

step_tidy() {
    cmake --preset "${ANALYSIS_PRESET}" >/dev/null
    { production_sources; test_sources; } | xargs clang-tidy --quiet -p "build/${ANALYSIS_PRESET}" \
        2> >(grep -v 'warnings generated' >&2)
    local platform_files=()
    mapfile -t platform_files < <(platform_sources)
    clang-tidy --quiet "${platform_files[@]}" -- "${PLATFORM_TIDY_FLAGS[@]}" \
        2> >(grep -v 'warnings generated' >&2)
}

# The options of every cppcheck run of the analysis. constParameterCallback is suppressed because
# interface callbacks such as the kvapi operations take a mutable context pointer by contract, even
# where one implementation only reads through it.
readonly CPPCHECK_OPTIONS=(--enable=warning,style,performance,portability
    --check-level=exhaustive --inline-suppr --suppress=missingIncludeSystem
    --suppress=constParameterCallback --error-exitcode=1 --quiet)

# Runs cppcheck over the sources that the file filters in "$@" select, from the compilation database.
run_cppcheck() {
    cppcheck --project="build/${ANALYSIS_PRESET}/compile_commands.json" \
        "${CPPCHECK_OPTIONS[@]}" "$@"
}

step_cppcheck() {
    cmake --preset "${ANALYSIS_PRESET}" >/dev/null
    local source
    local production_filters=()
    local test_filters=()
    while IFS= read -r source; do
        production_filters+=("--file-filter=${source#./}")
    done < <(production_sources)
    while IFS= read -r source; do
        test_filters+=("--file-filter=${source#./}")
    done < <(test_sources)
    run_cppcheck "${production_filters[@]}"
    echo "cppcheck: ${#production_filters[@]} production sources checked"
    # The test run reads the Unity library, which states that a failed assertion does not return.
    # The line after a failed TEST_ASSERT_NOT_NULL is still reported, because the assertion expands to
    # do/while(0), which cppcheck does not treat as not returning. Those lines carry an inline
    # suppression with that reason.
    run_cppcheck --library=tests/unity.cfg "${test_filters[@]}"
    echo "cppcheck: ${#test_filters[@]} test sources checked"
    local platform_files=()
    mapfile -t platform_files < <(platform_sources)
    cppcheck "${PLATFORM_CPPCHECK_FLAGS[@]}" "${CPPCHECK_OPTIONS[@]}" "${platform_files[@]}"
    echo "cppcheck: ${#platform_files[@]} platform sources checked"
}

step_misra() {
    local suppressions=()
    local rule
    for rule in "${MISRA_DEVIATIONS[@]}"; do
        suppressions+=("--suppress=misra-c2012-${rule}")
    done
    # The exhaustive level analyses every branch of the engine; the normal level limits branches and
    # reports that limit as a finding.
    cppcheck --addon=misra --std=c11 -I engine/include -I engine/src --enable=style \
        --check-level=exhaustive --suppress=missingIncludeSystem "${suppressions[@]}" \
        --error-exitcode=1 --quiet engine/src/*.c
    echo "misra: engine sources checked; deviations ${MISRA_DEVIATIONS[*]}"
}

# Prints the number of inexact assertions in the C file "$1", by the counting rule that
# scripts/count-inexact-assertions.awk states.
count_inexact() {
    awk -f scripts/count-inexact-assertions.awk "$1"
}

# Checks the counter against its fixtures: each fixture has the count that the counts file of the
# fixtures lists for it.
check_inexact_fixtures() {
    local expected fixture actual
    while read -r expected fixture; do
        actual=$(count_inexact "${INEXACT_FIXTURE_DIR}/${fixture}")
        if [ "${actual}" != "${expected}" ]; then
            echo "fixture ${fixture}: ${actual} inexact assertions, expected ${expected}" >&2
            return 1
        fi
    done < "${INEXACT_FIXTURE_DIR}/counts.txt"
}

# Checks the count of each test source against the counts file, in both directions: a file with a
# count that its line does not give fails, and so does a line for a file whose count has changed.
check_inexact_counts() {
    local source count listing expected
    listing=$(while IFS= read -r source; do
        count=$(count_inexact "${source}")
        if [ "${count}" -gt 0 ]; then
            echo "${count} ${source#./}"
        fi
    done < <(test_sources) | sort)
    expected=""
    if [ -f "${INEXACT_COUNTS_FILE}" ]; then
        expected=$(sort "${INEXACT_COUNTS_FILE}")
    fi
    if [ "${listing}" != "${expected}" ]; then
        echo "inexact assertions differ from ${INEXACT_COUNTS_FILE}:" >&2
        diff <(printf '%s\n' "${expected}") <(printf '%s\n' "${listing}") >&2 || true
        return 1
    fi
    echo "inexact assertions: as listed in ${INEXACT_COUNTS_FILE}"
}

step_assertions() {
    check_inexact_fixtures
    check_inexact_counts
}

step_coverage() {
    # Stale .gcno files from removed sources would make gcovr fail, so the coverage tree is rebuilt.
    rm -rf build/coverage
    configure_and_build coverage
    # The only test run of the script. The coverage preset has the sanitizers on, so this run checks
    # the tests under AddressSanitizer and UndefinedBehaviorSanitizer and measures the coverage.
    ctest --preset coverage
    local module
    for module in "${COVERAGE_MODULES[@]}"; do
        gcovr --root . --filter "${module}/src/" --fail-under-line "${COVERAGE_MIN_LINE_PERCENT}" \
            build/coverage
    done
    gcovr --root . --filter "engine/src/" --branches --fail-under-branch "${ENGINE_MIN_BRANCH_PERCENT}" \
        build/coverage
}

step_footprint() {
    bash scripts/engine-footprint.sh
}

step_qemu() {
    bash emulation/qemu/run-freertos-store.sh
}

main() {
    local steps=("$@")
    if [ "${#steps[@]}" -eq 0 ]; then
        steps=("${ALL_STEPS[@]}")
    fi
    local step
    for step in "${steps[@]}"; do
        case "${step}" in
        format | build | tidy | cppcheck | misra | assertions | coverage | footprint | qemu) ;;
        *)
            echo "unknown step: ${step} (expected one of: ${ALL_STEPS[*]})" >&2
            exit 2
            ;;
        esac
    done
    for step in "${steps[@]}"; do
        echo "=== ${step}"
        "step_${step}"
    done
    echo "=== passed: ${steps[*]}"
}

main "$@"
