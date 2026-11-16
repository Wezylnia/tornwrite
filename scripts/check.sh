#!/usr/bin/env bash
# Runs the repository checks. With no arguments every step runs in order; otherwise only the named
# steps run. Steps:
#   format    clang-format reports no change for any project C or header file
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
#   library_footprint  the static ROM, static RAM and stack of each of the seven libraries are measured,
#             and no library function recurses (scripts/library-footprint.sh)
#   flashdb32 the FlashDB adapter in its four-byte program-unit build: that tree is configured on
#             the sanitizer preset, its word-unit test is built, linted and checked by cppcheck,
#             and the word-unit test runs there (step_flashdb32)
#   qemu     the store-and-recover and shared-store-tasks programs on FreeRTOS pass on the ARM MPS2
#             AN385 board of QEMU (emulation/qemu/run-freertos-store.sh)
#   renode    the store-and-recover and shared-store-tasks programs on FreeRTOS pass on the STM32F407
#             board of Renode 1.17.0, through its model of the STM32F4 flash interface
#             (emulation/renode/run-freertos-store.sh); the sample application records its cycles
#             across random power cuts, and every start checks the store
#             (emulation/renode/run-sample-iot-power-cuts.sh)
#   zephyr    the tests of the flash area port and the store-and-recover program pass on the
#             native_sim board of Zephyr (platforms/zephyr/run-native-sim.sh), and clang-tidy and
#             cppcheck report nothing in the sources that build only in a Zephyr application
#   powercut  three seeded power cuts of the workload on QEMU each recover the state of the last
#             acknowledged operation or of the one in progress (emulation/qemu/run-power-cut.sh)
#   espressif_qemu  the store-and-recover program on FreeRTOS passes on the ESP32 board of the Espressif
#             QEMU fork (emulation/espressif-qemu/run-freertos-store.sh), and power cuts after flash
#             operations 11, 33 and 61 each leave a flash file that replays byte for byte from its trace,
#             from which the recovery program reads a state of the workload
#             (emulation/espressif-qemu/run-power-cut.sh).
#             It needs the Espressif toolchain and QEMU on PATH. This step is local only: the CI workflow
#             does not name it, and docs/porting-guide.md gives the reason.
#   zephyr_prefix_trees  the regression targets that replay a store of a pinned Zephyr tree pass, each
#             built with that tree and its NVS store (step_zephyr_prefix_trees). The trees are read from
#             ZEPHYR_TREE_ROOT, which defaults to third_party/ of the checked tree. This step is local only:
#             the CI workflow does not name it, and docs/porting-guide.md gives the reason.
#
# The quick mode (`check.sh quick`) lists the files that differ from HEAD and the new files with
# scripts/quick-changed-files.sh, and prints their number and their names. It then runs format,
# tidy, cppcheck and assertions on those files, and builds nothing. If git cannot list the files,
# the run fails. With no changed file, the steps pass with nothing to check. Header files take part
# in the format step only; tidy and cppcheck read the .c files that include them. The sources that
# build only in a Zephyr application need its build, so the zephyr step analyses them, and the quick
# mode checks their format only.
#
# Every named step runs, even after one fails. Each step prints its duration, and the run ends with
# "=== failed: <steps>" and exit status 1 when any step failed, or "=== passed: <steps>" otherwise.
set -uo pipefail

readonly SELF="$(cd "$(dirname "$0")" && pwd)/$(basename "$0")"
cd "$(dirname "$0")/.."

readonly ALL_STEPS=(format build tidy cppcheck misra assertions coverage footprint library_footprint qemu renode zephyr powercut espressif_qemu zephyr_prefix_trees flashdb32)
readonly QUICK_STEPS=(format tidy cppcheck assertions)
readonly BUILD_PRESETS=(gcc clang gcc-optimized gcc-sanitizers clang-sanitizers)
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
# paths alone. The FreeRTOS configuration is the one of the mps2-an385 board.
readonly PLATFORM_TIDY_FLAGS=(-target arm-none-eabi -mcpu=cortex-m3 -mthumb -std=c11
    -I engine/include -I platforms/programs/include -I platforms/freertos/include
    -I platforms/freertos/boards/mps2-an385 -I demo/sample_iot/include
    -isystem third_party/FreeRTOS-Kernel/include
    -isystem third_party/FreeRTOS-Kernel/portable/GCC/ARM_CM3)
readonly PLATFORM_CPPCHECK_FLAGS=(--std=c11 -I engine/include -I platforms/programs/include
    -I platforms/freertos/include -I platforms/freertos/boards/mps2-an385 -I demo/sample_iot/include
    -I third_party/FreeRTOS-Kernel/include -I third_party/FreeRTOS-Kernel/portable/GCC/ARM_CM3)
# The host plugin of the power-cut campaign. Its source is checked with the QEMU plugin header and the
# GLib headers, not with the platform flags of the bare-metal programs.
readonly PLUGIN_SOURCE=emulation/qemu/power-cut/cut-plugin.c
# The file with the changed files of a quick run; the steps read it through project_files.
readonly CHANGED_FILES_LIST=build/quick-changed-files.txt

# Prints every project C source and header, excluding vendored code and build output. In a quick run
# it prints the changed files only.
project_files() {
    if [ -n "${CHECK_QUICK:-}" ]; then
        cat "${CHANGED_FILES_LIST}"
        return
    fi
    project_files_all
}

# Prints every project C source and header, whatever the run.
project_files_all() {
    find . \( -path ./third_party -o -path ./build -o -path ./.git \) -prune \
        -o -type f \( -name '*.c' -o -name '*.h' \) -print | sort
}

# Prints the production C sources: everything except tests, the platforms and the emulation programs. The footprint's
# device shim is left out too: it includes a header of the ARM footprint build only, so it has no entry in the
# compilation database, and scripts/library-footprint.sh compiles it with the project warnings.
production_sources() {
    project_files | grep '\.c$' | grep -v '^\./tests/' | grep -v '^\./platforms/' |
        grep -v '^\./emulation/' | grep -v -E '^\./scripts/footprint/flashsim_shim\.c$' || true
}

# Prints the C sources of the bare-metal programs: the FreeRTOS platform, the programs that every
# platform runs and the power-cut programs, except the host plugin, which plugin_source prints. The
# ESP32 sources of the FreeRTOS platform are left out: they are for the Xtensa target, which the ARM
# flags below do not describe. The espressif_qemu step lints them with scripts/lint-espressif-sources.sh
# and compiles them with -Werror, and the host tests of the heap cover its allocator.
platform_sources() {
    project_files | grep '\.c$' | grep -E '^\./(platforms|emulation/qemu/power-cut)/' |
        grep -v '^\./platforms/zephyr/' | grep -v '^\./platforms/freertos/xtensa-esp-idf/' |
        grep -v '^\./platforms/freertos/boards/esp32-qemu/' | grep -v "^\./${PLUGIN_SOURCE}\$" || true
}

# Prints every C source that builds only in a Zephyr application: the Zephyr module and its tests.
zephyr_sources() {
    project_files_all | grep '\.c$' | grep -E '^\./(platforms/zephyr|tests/platforms/zephyr)/' ||
        true
}

# Prints the source of the host plugin when it is among the project files.
plugin_source() {
    project_files | grep -x "\./${PLUGIN_SOURCE}" || true
}

# Prints the include options of the host plugin, one per line: the QEMU plugin header and the GLib
# headers that it includes, each directory with the option "$1" (-isystem for clang-tidy, so that
# the findings of the vendored headers are not reported; -I for cppcheck).
plugin_include_flags() {
    local option=$1
    printf '%s\n' "${option}" third_party/qemu-headers
    pkg-config --cflags-only-I glib-2.0 | tr ' ' '\n' | sed -n 's/^-I//p' |
        while IFS= read -r dir; do
            printf '%s\n' "${option}" "${dir}"
        done
}

# Prints the test C sources of the host build.
test_sources() {
    project_files | grep '\.c$' | grep '^\./tests/' | grep -v '^\./tests/platforms/zephyr/' || true
}

# The test sources of the analysis build. The word-unit test is compiled only in the four-byte
# program-unit tree, so step_flashdb32 checks it there and the analysis build leaves it out.
analysis_test_sources() {
    test_sources | grep -v '^\./tests/adapters/flashdb/test_flashdb_word_units\.c$' || true
}

# Writes the changed and new project files of a quick run to CHANGED_FILES_LIST and prints them.
# Fails when git cannot list them.
write_changed_files() {
    mkdir -p build
    bash scripts/quick-changed-files.sh "${CHANGED_FILES_LIST}"
}

configure_and_build() {
    cmake --preset "$1" >/dev/null
    cmake --build --preset "$1"
}

# Reports every file that clang-format would change, with clang-format's diagnostic. It never
# rewrites a file, in a quick run or in the full check.
step_format() {
    project_files | xargs -r clang-format --dry-run --Werror
}

step_build() {
    local preset
    for preset in "${BUILD_PRESETS[@]}"; do
        echo "--- preset ${preset}"
        configure_and_build "${preset}"
    done
}

# Runs clang-tidy over the files on standard input, in as many processes as there are cores.
run_clang_tidy_parallel() {
    xargs -r -P "$(nproc)" -n 4 clang-tidy --quiet -p "build/${ANALYSIS_PRESET}" \
        2> >(grep -v 'warnings generated' >&2)
}

step_tidy() {
    cmake --preset "${ANALYSIS_PRESET}" >/dev/null
    local status=0
    { production_sources; analysis_test_sources; } | run_clang_tidy_parallel || status=1
    local platform_files=()
    mapfile -t platform_files < <(platform_sources)
    if [ "${#platform_files[@]}" -gt 0 ]; then
        clang-tidy --quiet "${platform_files[@]}" -- "${PLATFORM_TIDY_FLAGS[@]}" \
            2> >(grep -v 'warnings generated' >&2) || status=1
    fi
    local plugin_file
    plugin_file=$(plugin_source)
    if [ -n "${plugin_file}" ]; then
        local plugin_flags=()
        mapfile -t plugin_flags < <(plugin_include_flags -isystem)
        clang-tidy --quiet "${plugin_file}" -- -std=c11 "${plugin_flags[@]}" \
            2> >(grep -v 'warnings generated' >&2) || status=1
    fi
    return "${status}"
}

# The options of every cppcheck run of the analysis. constParameterCallback is suppressed because
# interface callbacks such as the kvapi operations take a mutable context pointer by contract, even
# where one implementation only reads through it.
readonly CPPCHECK_OPTIONS=(--enable=warning,style,performance,portability
    --check-level=exhaustive --inline-suppr --suppress=missingIncludeSystem
    --suppress=constParameterCallback --error-exitcode=1 --quiet)

# Runs cppcheck over the sources that the file filters in "$@" select, from the compilation database,
# in as many processes as there are cores, with its analysis data under the analysis build tree.
run_cppcheck() {
    cppcheck --project="build/${ANALYSIS_PRESET}/compile_commands.json" \
        -j "$(nproc)" --cppcheck-build-dir="build/${ANALYSIS_PRESET}/cppcheck" \
        "${CPPCHECK_OPTIONS[@]}" "$@"
}

step_cppcheck() {
    cmake --preset "${ANALYSIS_PRESET}" >/dev/null
    mkdir -p "build/${ANALYSIS_PRESET}/cppcheck"
    local source
    local production_filters=()
    local test_filters=()
    while IFS= read -r source; do
        production_filters+=("--file-filter=${source#./}")
    done < <(production_sources)
    while IFS= read -r source; do
        test_filters+=("--file-filter=${source#./}")
    done < <(analysis_test_sources)
    local status=0
    if [ "${#production_filters[@]}" -gt 0 ]; then
        run_cppcheck "${production_filters[@]}" || status=1
        echo "cppcheck: ${#production_filters[@]} production sources checked"
    fi
    # The test run reads the Unity library, which states that a failed assertion does not return.
    # The line after a failed TEST_ASSERT_NOT_NULL is still reported, because the assertion expands to
    # do/while(0), which cppcheck does not treat as not returning. Those lines carry an inline
    # suppression with that reason.
    if [ "${#test_filters[@]}" -gt 0 ]; then
        run_cppcheck --library=tests/unity.cfg "${test_filters[@]}" || status=1
        echo "cppcheck: ${#test_filters[@]} test sources checked"
    fi
    local platform_files=()
    mapfile -t platform_files < <(platform_sources)
    if [ "${#platform_files[@]}" -gt 0 ]; then
        cppcheck "${PLATFORM_CPPCHECK_FLAGS[@]}" "${CPPCHECK_OPTIONS[@]}" "${platform_files[@]}" ||
            status=1
        echo "cppcheck: ${#platform_files[@]} platform sources checked"
    fi
    local plugin_file
    plugin_file=$(plugin_source)
    if [ -n "${plugin_file}" ]; then
        local plugin_flags=()
        mapfile -t plugin_flags < <(plugin_include_flags -I)
        cppcheck --std=c11 "${plugin_flags[@]}" "${CPPCHECK_OPTIONS[@]}" "${plugin_file}" || status=1
        echo "cppcheck: the cut plugin checked"
    fi
    return "${status}"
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
# Every test source is counted, also in a quick run.
check_inexact_counts() {
    local source count listing expected
    listing=$(while IFS= read -r source; do
        count=$(count_inexact "${source}")
        if [ "${count}" -gt 0 ]; then
            echo "${count} ${source#./}"
        fi
    done < <(project_files_all | grep '\.c$' | grep '^\./tests/') | sort)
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

# The FlashDB adapter in its four-byte program-unit build. The word-unit test exists only in that
# build, so the step configures that tree on the sanitizer preset, builds it, lints and checks the
# word-unit test against its compilation database, and runs that test.
readonly FLASHDB_WORD_TREE=build/gcc-sanitizers-flashdb-word
readonly FLASHDB_WORD_UNIT_TEST=tests/adapters/flashdb/test_flashdb_word_units.c

step_flashdb32() {
    cmake --preset gcc-sanitizers -B "${FLASHDB_WORD_TREE}" \
        -DFLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS=32 >/dev/null
    cmake --build "${FLASHDB_WORD_TREE}"
    local status=0
    clang-tidy --quiet -p "${FLASHDB_WORD_TREE}" "${FLASHDB_WORD_UNIT_TEST}" \
        2> >(grep -v 'warnings generated' >&2) || status=1
    mkdir -p "${FLASHDB_WORD_TREE}/cppcheck"
    cppcheck --project="${FLASHDB_WORD_TREE}/compile_commands.json" -j "$(nproc)" \
        --cppcheck-build-dir="${FLASHDB_WORD_TREE}/cppcheck" "${CPPCHECK_OPTIONS[@]}" \
        --library=tests/unity.cfg --file-filter="${FLASHDB_WORD_UNIT_TEST}" || status=1
    ctest --test-dir "${FLASHDB_WORD_TREE}" -R '^flashdb[.]word_units$' --output-on-failure || status=1
    return "${status}"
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

step_library_footprint() {
    bash scripts/library-footprint.sh
}

step_qemu() {
    bash emulation/qemu/run-freertos-store.sh store-and-recover &&
        bash emulation/qemu/run-freertos-store.sh shared-store-tasks &&
        bash emulation/qemu/run-freertos-store.sh time-series-clock
}

step_renode() {
    bash emulation/renode/run-freertos-store.sh store-and-recover &&
        bash emulation/renode/run-freertos-store.sh shared-store-tasks &&
        bash emulation/renode/run-sample-iot-power-cuts.sh
}

# The Zephyr applications, each as its directory and the name in its pass line.
readonly ZEPHYR_APPLICATIONS=(tests/platforms/zephyr/flash_area_port:flash-area-port
    platforms/zephyr/apps/store-and-recover:store-and-recover
    tests/platforms/zephyr/lock_port:lock-port
    platforms/zephyr/apps/shared-store-threads:shared-store-threads
    tests/platforms/zephyr/clock_port:clock-port
    platforms/zephyr/apps/time-series-clock:time-series-clock)

# Runs clang-tidy over the Zephyr sources that the application built in "$1" compiles. It reads a copy
# of the build's compilation database without the GCC options that clang refuses, with the headers of
# Zephyr and of the build as system headers (scripts/clang-compile-commands.py).
tidy_zephyr_build() {
    local build=$1
    local root
    root=$(pwd)
    python3 scripts/clang-compile-commands.py "${build}" "${build}/clang" \
        "${root}/third_party/zephyr" "${root}/build" || return 1
    local files=()
    local source
    while IFS= read -r source; do
        if grep -q "\"${root}/${source#./}\"" "${build}/clang/compile_commands.json"; then
            files+=("${source#./}")
        fi
    done < <(zephyr_sources)
    [ "${#files[@]}" -eq 0 ] ||
        clang-tidy --quiet -p "${build}/clang" --header-filter="^${root}/(engine|platforms|tests)/" \
            "${files[@]}" 2> >(grep -v 'warnings generated' >&2)
}

step_zephyr() {
    local status=0
    local application
    for application in "${ZEPHYR_APPLICATIONS[@]}"; do
        # The analysis reads the build's compilation database, so it runs only after a build.
        if bash platforms/zephyr/run-native-sim.sh "${application%%:*}" "${application##*:}"; then
            tidy_zephyr_build "build/zephyr-native-sim/${application##*:}" || status=1
        else
            status=1
        fi
    done
    local files=()
    mapfile -t files < <(zephyr_sources)
    cppcheck --std=c11 -I engine/include -I platforms/programs/include -I platforms/zephyr/include \
        --library=tests/unity.cfg "${CPPCHECK_OPTIONS[@]}" "${files[@]}" || status=1
    return "${status}"
}

step_powercut() {
    bash emulation/qemu/run-power-cut.sh 1 2 3
}

step_espressif_qemu() {
    bash scripts/lint-espressif-sources.sh &&
        bash emulation/espressif-qemu/run-freertos-store.sh store-and-recover &&
        bash emulation/espressif-qemu/run-power-cut.sh 11 0 &&
        bash emulation/espressif-qemu/run-power-cut.sh 33 7 &&
        bash emulation/espressif-qemu/run-power-cut.sh 61 12
}

# The regression targets that replay a store of a pinned Zephyr tree, one row each: the tree, the target
# built for it and the ctest name of its test. Each row is built in its own build tree with the NVS store
# of that tree, and the tree is read from ZEPHYR_TREE_ROOT. The trees without a row have no regression target.
readonly ZEPHYR_PREFIX_REGRESSIONS=(
    "zephyr-at-50ed105d:test_zephyr_nvs_preloaded_torn_erase:regressions.zephyr_nvs.preloaded_torn_erase"
    "zephyr-at-c387a0dd:test_zephyr_nvs_resident_torn_erase:regressions.zephyr_nvs.resident_torn_erase"
    "zephyr-at-c200ff1e:test_zephyr_nvs_collection_preload_probe:regressions.zephyr_nvs.collection_preload_probe"
    "zephyr-at-1c128d59:test_zephyr_nvs_collection_preload_probe:regressions.zephyr_nvs.collection_preload_probe"
    "zephyr-at-004296ca:test_zephyr_nvs_collection_program_cut_probe:regressions.zephyr_nvs.collection_program_cut_probe"
)

# Builds and runs the regression targets of each pinned Zephyr tree with the option that compiles its store.
# It records a failure of one tree and goes on with the others.
step_zephyr_prefix_trees() {
    local root=${ZEPHYR_TREE_ROOT:-$(pwd)/third_party}
    local status=0
    local row tree target test build
    for row in "${ZEPHYR_PREFIX_REGRESSIONS[@]}"; do
        IFS=: read -r tree target test <<< "${row}"
        build="build/prefix-nvs-${tree}"
        echo "--- tree ${tree}, store nvs: ${test}"
        if ! cmake --preset gcc -B "${build}" -DFLASH_DURABILITY_ZEPHYR_TREE_ROOT="${root}" \
            -DFLASH_DURABILITY_ZEPHYR_PREFIX_TREE="${tree}" -DFLASH_DURABILITY_ZEPHYR_PREFIX_STORE=nvs >/dev/null; then
            status=1
            continue
        fi
        cmake --build "${build}" --target "${target}" || {
            status=1
            continue
        }
        ctest --test-dir "${build}" -R "^${test}\$" --no-tests=error --output-on-failure || status=1
    done
    return "${status}"
}

# Runs one step, with its duration, and records a failure without stopping the other steps.
run_step() {
    local step=$1
    local start end
    echo "=== ${step}"
    start=$(date +%s)
    if bash "${SELF}" "${step}"; then
        end=$(date +%s)
        echo "=== ${step}: passed SECONDS=$((end - start))"
        return 0
    fi
    end=$(date +%s)
    echo "=== ${step}: FAILED SECONDS=$((end - start))" >&2
    return 1
}

main() {
    local steps=("$@")
    if [ "${#steps[@]}" -eq 1 ] && [ "${steps[0]}" = quick ]; then
        steps=("${QUICK_STEPS[@]}")
        export CHECK_QUICK=1
        if ! write_changed_files; then
            echo "=== failed: quick"
            return 1
        fi
    fi
    if [ "${#steps[@]}" -eq 0 ]; then
        steps=("${ALL_STEPS[@]}")
    fi
    local step
    for step in "${steps[@]}"; do
        case "${step}" in
        format | build | tidy | cppcheck | misra | assertions | coverage | footprint | library_footprint | qemu | renode | zephyr | powercut | espressif_qemu | zephyr_prefix_trees | flashdb32) ;;
        *)
            echo "unknown step: ${step} (expected one of: ${ALL_STEPS[*]} or quick)" >&2
            exit 2
            ;;
        esac
    done
    if [ "${#steps[@]}" -eq 1 ]; then
        # One step runs in this process, with its own output and exit status.
        echo "=== ${steps[0]}"
        set -e
        "step_${steps[0]}"
        echo "=== passed: ${steps[0]}"
        return 0
    fi
    local failed=()
    for step in "${steps[@]}"; do
        run_step "${step}" || failed+=("${step}")
    done
    if [ "${#failed[@]}" -gt 0 ]; then
        echo "=== failed: ${failed[*]}"
        return 1
    fi
    echo "=== passed: ${steps[*]}"
}

main "$@"
