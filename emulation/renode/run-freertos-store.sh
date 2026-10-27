#!/usr/bin/env bash
# Builds a program of the FreeRTOS platform for the STM32F407 board, with FreeRTOS, and runs it
# headless on the STM32F4 platform of Renode (stm32f407-store.resc). The store writes through Renode's
# model of the STM32F4 flash interface. The program prints the line "<program>: PASS" on USART2 and
# ends with the semihosting exit of an application exit (reason 0x20026) when every check of the store
# holds. This script exits 0 only when both hold.
#
# Usage: emulation/renode/run-freertos-store.sh PROGRAM
#
# PROGRAM names a directory of platforms/freertos/programs. RENODE names the Renode executable
# (default: renode). The script exits 2 without PROGRAM, when a tool is missing or when Renode is not
# version 1.17.0. The program is built by platforms/freertos/build-program.sh into
# build/freertos-stm32f407/<program>, inside the repository's ignored build tree; the bytes of USART2
# are kept there in usart2.txt and the output of Renode in renode.log.
set -euo pipefail

[ "$#" -eq 1 ] || {
    echo "usage: run-freertos-store.sh PROGRAM" >&2
    exit 2
}
readonly PROGRAM=$1

readonly RENODE=${RENODE:-renode}
readonly RENODE_VERSION=1.17.0
# The virtual time the program may run for. A run uses less than a second of it, and the time after the
# exit passes at once.
readonly RUN_SECONDS=10
readonly APPLICATION_EXIT=0x00020026

for tool in arm-none-eabi-gcc "${RENODE}"; do
    command -v "${tool}" >/dev/null || {
        echo "run-freertos-store.sh: ${tool} is not installed" >&2
        exit 2
    }
done
"${RENODE}" --version | grep -q "^Renode v${RENODE_VERSION}\$" || {
    echo "run-freertos-store.sh: ${RENODE} is not Renode ${RENODE_VERSION}" >&2
    exit 2
}

cd "$(dirname "$0")/../.."
image=$(bash platforms/freertos/build-program.sh stm32f407 "${PROGRAM}")
readonly BUILD="$(pwd)/$(dirname "${image}")"
readonly USART="${BUILD}/usart2.txt"
readonly LOG="${BUILD}/renode.log"
rm -f "${USART}"

# The monitor runs the platform script, lets the machine run, and prints the exit reason that the
# semihosting handler recorded; standard input is empty, so Renode ends after the last command.
set +e
timeout 300 "${RENODE}" --disable-gui --console --plain -e "\$image=@$(pwd)/${image}; \
\$usart=@${USART}; include @$(pwd)/emulation/renode/stm32f407-store.resc; \
emulation RunFor \"${RUN_SECONDS}\"; cpu.semihosting ExitReason; quit" </dev/null >"${LOG}" 2>&1
status=$?
set -e
cat "${USART}" 2>/dev/null || true
# The monitor ends its lines with a carriage return.
exit_reason=$(tr -d '\r' <"${LOG}" | grep -x '0x[0-9A-F]\{8\}' | tail -n 1 || true)
if grep -q -x "${PROGRAM}: PASS" "${USART}" 2>/dev/null &&
    [ "${exit_reason}" = "${APPLICATION_EXIT}" ] && [ "${status}" -eq 0 ]; then
    echo "${PROGRAM} on Renode stm32f407: PASS"
    exit 0
fi
echo "${PROGRAM} on Renode stm32f407: FAIL (Renode status ${status}, exit reason" \
    "${exit_reason:-none}; log ${LOG})" >&2
exit 1
