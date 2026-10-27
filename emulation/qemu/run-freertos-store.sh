#!/usr/bin/env bash
# Builds the store-and-recover program for the ARM MPS2 AN385 board of QEMU, with FreeRTOS, and runs it
# in QEMU. The program prints its pass line and exits with status 0 when every check of the store holds.
# This script exits 0 only when both hold.
#
# Usage: emulation/qemu/run-freertos-store.sh
#
# The program is built by platforms/freertos/build-program.sh into
# build/freertos-mps2-an385/store-and-recover, inside the repository's ignored build tree, and the
# output of QEMU is kept there in qemu.log.
set -euo pipefail

for tool in arm-none-eabi-gcc qemu-system-arm; do
    command -v "${tool}" >/dev/null || {
        echo "run-freertos-store.sh: ${tool} is not installed" >&2
        exit 2
    }
done

cd "$(dirname "$0")/../.."
image=$(bash platforms/freertos/build-program.sh mps2-an385 store-and-recover)
readonly LOG="$(dirname "${image}")/qemu.log"

set +e
timeout 60 qemu-system-arm -M mps2-an385 -cpu cortex-m3 -nographic \
    -semihosting-config enable=on,target=native -kernel "${image}" >"${LOG}" 2>&1
status=$?
set -e
cat "${LOG}"
if grep -q -x "store-and-recover: PASS" "${LOG}" && [ "${status}" -eq 0 ]; then
    echo "store and recover on QEMU mps2-an385: PASS"
    exit 0
fi
echo "store and recover on QEMU mps2-an385: FAIL (QEMU status ${status})" >&2
exit 1
