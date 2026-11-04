#!/usr/bin/env bash
# Lints the ESP32 sources of the FreeRTOS platform that the espressif_qemu step builds: the Xtensa port,
# the board and the two programs that run on the board. cppcheck reads them with the include directories
# of their build (platforms/freertos/esp32-include-dirs.txt). clang-tidy reads them as 32-bit C with the
# newlib headers of the Xtensa toolchain. It reports only the findings in this repository's files, since
# the vendored ESP-IDF headers are not changed. Exits 1 on a cppcheck finding, on a clang-tidy finding in
# a repository file, or on a clang-tidy error that stops a file from being analysed.
set -euo pipefail

cd "$(dirname "$0")/.."
for tool in xtensa-esp32-elf-gcc cppcheck clang-tidy clang; do
    command -v "${tool}" >/dev/null || {
        echo "lint-espressif-sources.sh: ${tool} is not installed" >&2
        exit 2
    }
done

readonly LINT_DIR=build/espressif-lint
readonly PROGRAMS=(store-and-recover recover-after-power-cut)
mapfile -t include_flags < platforms/freertos/esp32-include-dirs.txt

sources=()
for program in "${PROGRAMS[@]}"; do
    sources+=("platforms/freertos/programs/${program}"/*.c)
done
sources+=(platforms/freertos/xtensa-esp-idf/*.c platforms/freertos/boards/esp32-qemu/*.c)

mkdir -p "${LINT_DIR}"
cppcheck_status=0
cppcheck --std=c11 --enable=warning,style,performance,portability --inline-suppr \
    --suppress=missingIncludeSystem --error-exitcode=1 -DESP_PLATFORM "${include_flags[@]}" \
    "${sources[@]}" >"${LINT_DIR}/cppcheck.log" 2>&1 || cppcheck_status=$?
if [ "${cppcheck_status}" -ne 0 ]; then
    grep -E '^\[|: (error|warning|style|performance|portability):' "${LINT_DIR}/cppcheck.log" >&2 || true
    echo "lint-espressif-sources.sh: cppcheck reported findings (exit ${cppcheck_status})" >&2
    exit 1
fi

sysroot=$(xtensa-esp32-elf-gcc -print-sysroot)
resource_dir=$(clang -print-resource-dir)
: >"${LINT_DIR}/clang-tidy.log"
for source in "${sources[@]}"; do
    # clang-tidy exits 1 for findings in the vendored headers, which the repository filter leaves out, so its
    # exit status is not read; the log is checked below.
    clang-tidy --quiet --header-filter='^(platforms|engine)/' "${source}" -- -std=c11 -m32 -fasm \
        -DESP_PLATFORM -nostdinc -isystem "${resource_dir}/include" -isystem "${sysroot}/include" \
        "${include_flags[@]}" >>"${LINT_DIR}/clang-tidy.log" 2>&1 || true
done
findings=$(grep -E '(^|/)(platforms|engine)/[^:]*:[0-9]+:[0-9]+: (warning|error):' "${LINT_DIR}/clang-tidy.log" || true)
parse_errors=$(grep -c 'clang-diagnostic-error' "${LINT_DIR}/clang-tidy.log" || true)
if [ -n "${findings}" ] || [ "${parse_errors}" -ne 0 ]; then
    printf '%s\n' "${findings}" >&2
    grep 'clang-diagnostic-error' "${LINT_DIR}/clang-tidy.log" >&2 || true
    echo "lint-espressif-sources.sh: clang-tidy reported findings or parse errors" >&2
    exit 1
fi
echo "lint-espressif-sources.sh: ${#sources[@]} ESP32 sources checked by cppcheck and clang-tidy"
