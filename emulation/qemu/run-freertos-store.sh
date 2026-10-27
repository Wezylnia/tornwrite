#!/usr/bin/env bash
# Builds a program of the FreeRTOS platform for the ARM MPS2 AN385 board of QEMU, with FreeRTOS, and
# runs it in QEMU. The program prints the line "<program>: PASS" and exits with status 0 when every
# check of the store holds. This script exits 0 only when both hold.
#
# Usage: emulation/qemu/run-freertos-store.sh PROGRAM
#
# PROGRAM names a directory of platforms/freertos/programs. The program is built by
# platforms/freertos/build-program.sh into build/freertos-mps2-an385/<program>, inside the repository's
# ignored build tree, and the output of QEMU is kept there in qemu.log. The script exits 2 without
# PROGRAM or when a tool is missing.
set -euo pipefail

[ "$#" -eq 1 ] || {
    echo "usage: run-freertos-store.sh PROGRAM" >&2
    exit 2
}
readonly PROGRAM=$1

for tool in arm-none-eabi-gcc qemu-system-arm; do
    command -v "${tool}" >/dev/null || {
        echo "run-freertos-store.sh: ${tool} is not installed" >&2
        exit 2
    }
done

cd "$(dirname "$0")/../.."
image=$(bash platforms/freertos/build-program.sh mps2-an385 "${PROGRAM}")
readonly LOG="$(dirname "${image}")/qemu.log"

set +e
timeout 60 qemu-system-arm -M mps2-an385 -cpu cortex-m3 -nographic \
    -semihosting-config enable=on,target=native -kernel "${image}" >"${LOG}" 2>&1
status=$?
set -e
cat "${LOG}"
if grep -q -x "${PROGRAM}: PASS" "${LOG}" && [ "${status}" -eq 0 ]; then
    echo "${PROGRAM} on QEMU mps2-an385: PASS"
    exit 0
fi
echo "${PROGRAM} on QEMU mps2-an385: FAIL (QEMU status ${status})" >&2
exit 1
