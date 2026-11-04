#!/usr/bin/env bash
# Runs the store-and-recover program on the ESP32 board of the Espressif QEMU fork with a power cut after
# its flash operation OPERATION, and checks the cut in three steps:
#  1. the cut run stops with status 0 after its power cut line, and the flash file after the cut equals a
#     replay of the traced erases and programs, byte for byte (check-flash-trace.py);
#  2. the recovery program, booted on that flash with the recovery image of the board, finds one of the
#     states of the workload in the store, and that state is the one after the last acknowledged operation
#     or after the operation in progress. The cut run prints "store-and-recover: acknowledged operation <n>"
#     after each operation that returns OK, so the acknowledged count is the number of those lines;
#  3. the state found is EXPECTED_MATCHED, the exact count that this cut must give.
# Each run ends with the system reset of its program. QEMU runs with -no-reboot, so the reset ends it with
# status 0; the 60-second timeout is a guard only, and a run that reaches it fails.
#
# Usage: emulation/espressif-qemu/run-power-cut.sh OPERATION EXPECTED_MATCHED
#
# OPERATION is the number of erase and program operations after which the run stops. The images are built
# by platforms/freertos/build-esp32-program.sh, and each run works on a copy of its image in its build
# folder, because QEMU writes the store into the file that it is given. The script exits 0 only when all
# steps pass, and 2 without two numbers or when a tool is missing from PATH.
set -euo pipefail

[ "$#" -eq 2 ] || {
    echo "usage: run-power-cut.sh OPERATION EXPECTED_MATCHED" >&2
    exit 2
}
readonly OPERATION=$1
readonly EXPECTED_MATCHED=$2
for number in "${OPERATION}" "${EXPECTED_MATCHED}"; do
    case "${number}" in
        '' | *[!0-9]*)
            echo "run-power-cut.sh: the arguments must be numbers" >&2
            exit 2
            ;;
    esac
done
for tool in xtensa-esp32-elf-gcc python3 qemu-system-xtensa dd; do
    command -v "${tool}" >/dev/null || {
        echo "run-power-cut.sh: ${tool} is not installed" >&2
        exit 2
    }
done

cd "$(dirname "$0")/../.."

# Boots the image in RUN_DIR/flash.bin, keeps the output in RUN_DIR/qemu.log, and prints the QEMU status.
boot() {
    local run_dir=$1
    local status
    set +e
    timeout 60 qemu-system-xtensa -nographic -M esp32 -no-reboot \
        -drive file="${run_dir}/flash.bin",if=mtd,format=raw >"${run_dir}/qemu.log" 2>&1
    status=$?
    set -e
    echo "${status}"
}

# Counts the lines of a run's output that match the pattern, with the carriage returns of the ROM console
# removed. Prints the count.
count_lines() {
    local log=$1
    local pattern=$2
    sed 's/\r$//' "${log}" | grep -c -E "${pattern}" || true
}

cut_image=$(POWER_CUT_AFTER_OPERATIONS="${OPERATION}" bash platforms/freertos/build-esp32-program.sh store-and-recover)
cut_dir="$(dirname "${cut_image}")/run"
rm -rf "${cut_dir}"
mkdir -p "${cut_dir}"
cp "${cut_image}" "${cut_dir}/flash.bin"
cut_status=$(boot "${cut_dir}")
cut_lines=$(count_lines "${cut_dir}/qemu.log" "^power cut after operation ${OPERATION}$")
if [ "${cut_lines}" -ne 1 ] || [ "${cut_status}" -ne 0 ]; then
    echo "store-and-recover power cut after operation ${OPERATION}: FAIL (cut line ${cut_lines}, QEMU status ${cut_status})" >&2
    exit 1
fi
acknowledged=$(count_lines "${cut_dir}/qemu.log" "^store-and-recover: acknowledged operation [0-9]+$")
python3 emulation/espressif-qemu/check-flash-trace.py "${cut_dir}/qemu.log" "${cut_image}" \
    "${cut_dir}/flash.bin" || {
    echo "store-and-recover power cut after operation ${OPERATION}: FAIL (flash trace)" >&2
    exit 1
}

recovery_image=$(bash platforms/freertos/build-esp32-program.sh recover-after-power-cut)
recover_dir="$(dirname "${recovery_image}")/run-after-power-cut-${OPERATION}"
rm -rf "${recover_dir}"
mkdir -p "${recover_dir}"
# The recovery image holds the code below the store, and the store is the one that the cut left.
dd if="${recovery_image}" of="${recover_dir}/flash.bin" bs=1048576 count=1 status=none
dd if="${cut_dir}/flash.bin" of="${recover_dir}/flash.bin" bs=1048576 skip=1 seek=1 conv=notrunc \
    status=none
recover_status=$(boot "${recover_dir}")
recover_lines=$(count_lines "${recover_dir}/qemu.log" \
    "^recover-after-power-cut: PASS matched [0-9]+ of [0-9]+ operations$")
if [ "${recover_lines}" -ne 1 ] || [ "${recover_status}" -ne 0 ]; then
    echo "store-and-recover power cut after operation ${OPERATION}: FAIL (recovery pass lines ${recover_lines}, QEMU status ${recover_status})" >&2
    exit 1
fi
recover_line=$(sed 's/\r$//' "${recover_dir}/qemu.log" | grep -E "^recover-after-power-cut: PASS")
matched=$(printf '%s\n' "${recover_line}" | sed -E 's/^.* matched ([0-9]+) of .*$/\1/')
if [ "${matched}" -lt "${acknowledged}" ] || [ "${matched}" -gt $((acknowledged + 1)) ]; then
    echo "store-and-recover power cut after operation ${OPERATION}: FAIL (matched ${matched}, with ${acknowledged} operations acknowledged)" >&2
    exit 1
fi
if [ "${matched}" -ne "${EXPECTED_MATCHED}" ]; then
    echo "store-and-recover power cut after operation ${OPERATION}: FAIL (matched ${matched}, expected ${EXPECTED_MATCHED})" >&2
    exit 1
fi
echo "${recover_line}"
echo "store-and-recover power cut after operation ${OPERATION}: PASS (${acknowledged} operations acknowledged, matched ${matched})"
