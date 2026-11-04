#!/usr/bin/env bash
# Builds a program of the FreeRTOS platform for the ESP32 board and runs it in the Espressif QEMU fork
# (qemu-system-xtensa -M esp32). The program prints the line "<program>: PASS" when every check of the
# store holds, and then resets the system, which ends the run. QEMU runs with -no-reboot, so the reset
# ends QEMU with status 0. This script exits 0 only when the line is printed and QEMU ends by that reset.
# The 60-second timeout is a guard only: a run that reaches it fails with status 124.
#
# Usage: emulation/espressif-qemu/run-freertos-store.sh PROGRAM
#
# PROGRAM names a directory of platforms/freertos/programs. The image is built by
# platforms/freertos/build-esp32-program.sh into build/freertos-esp32-qemu/<program>/. Each run works on
# its own copy of the image, in build/freertos-esp32-qemu/<program>/run/, because QEMU writes the store
# into the file that it is given. The output of QEMU is kept in qemu.log in that folder. The script
# exits 2 without PROGRAM or when a tool is missing from PATH.
set -euo pipefail

[ "$#" -eq 1 ] || {
    echo "usage: run-freertos-store.sh PROGRAM" >&2
    exit 2
}
readonly PROGRAM=$1
for tool in xtensa-esp32-elf-gcc python3 qemu-system-xtensa; do
    command -v "${tool}" >/dev/null || {
        echo "run-freertos-store.sh: ${tool} is not installed" >&2
        exit 2
    }
done

cd "$(dirname "$0")/../.."
image=$(bash platforms/freertos/build-esp32-program.sh "${PROGRAM}")
readonly RUN_DIR="$(dirname "${image}")/run"
readonly LOG="${RUN_DIR}/qemu.log"
rm -rf "${RUN_DIR}"
mkdir -p "${RUN_DIR}"
cp "${image}" "${RUN_DIR}/flash.bin"

set +e
timeout 60 qemu-system-xtensa -nographic -M esp32 -no-reboot \
    -drive file="${RUN_DIR}/flash.bin",if=mtd,format=raw >"${LOG}" 2>&1
status=$?
set -e
cat "${LOG}"
# The ROM console ends each line with CR and LF, so the CR is removed before the line is matched.
pass_lines=$(sed 's/\r$//' "${LOG}" | grep -c -x "${PROGRAM}: PASS" || true)
if [ "${pass_lines}" -eq 1 ] && [ "${status}" -eq 0 ]; then
    echo "${PROGRAM} on QEMU esp32: PASS"
    exit 0
fi
echo "${PROGRAM} on QEMU esp32: FAIL (QEMU status ${status})" >&2
exit 1
