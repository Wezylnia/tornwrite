#!/usr/bin/env bash
# Runs the sample application on the STM32F407 board of Renode 1.17.0 with random power cuts. A cut is
# a reset of the emulated machine at a random instant, and the flash contents are kept. Each start
# checks the store against literal expected values on USART2, then resumes recording at the last
# recovered reading. The script exits 0 only when every start prints an intact check, there is one
# start more than there are cuts, the last start records all 24 cycles with 6 events, and the program
# exits with the semihosting exit of an application exit (reason 0x20026).
#
# Usage: emulation/renode/run-sample-iot-power-cuts.sh [CUTS]
#
# CUTS is the number of cuts (default 5). The cut instants come from a fixed seed, so a run repeats
# exactly. RENODE names the Renode executable (default: renode). The script exits 2 when the arguments
# are wrong, when a tool is missing or when Renode is not version 1.17.0. The program is built by
# platforms/freertos/build-program.sh into build/freertos-stm32f407/sample-iot-power-cuts; the bytes
# of USART2 are kept in usart2.txt, the schedule of the cuts in power-cuts.resc and the output of
# Renode in renode.log.
set -euo pipefail

[ "$#" -le 1 ] || {
    echo "usage: run-sample-iot-power-cuts.sh [CUTS]" >&2
    exit 2
}
readonly CUTS=${1:-5}
case "${CUTS}" in
    '' | *[!0-9]*)
        echo "run-sample-iot-power-cuts.sh: CUTS must be a whole number" >&2
        exit 2
        ;;
esac

readonly PROGRAM=sample-iot-power-cuts
readonly RENODE=${RENODE:-renode}
readonly RENODE_VERSION=1.17.0
# The image is linked at FLASH_BASE_ADDRESS. After each reset the schedule sets the vector table offset
# register of the core (SCB VTOR) to that address, as a reset that boots from flash does; the reset
# leaves it at 0, where nothing is mapped.
readonly FLASH_BASE_ADDRESS=0x08000000
readonly VTOR_ADDRESS=0xE000ED08
# The cut instants are drawn from a linear congruential generator with this seed. Each cut falls 180
# to 239 milliseconds after the start before it. A start prints its check about 130 milliseconds of
# virtual time after it begins, and a cycle takes about 30 milliseconds, so each cut lands after its
# start's check and during the recording. The count of starts that the run checks shows whether every
# start reached its check.
readonly SEED=20261102
readonly MIN_CUT_MS=180
readonly CUT_SPAN_MS=60
# The virtual time that the last start may run for, and the status line of a complete run.
readonly RUN_SECONDS=10
readonly APPLICATION_EXIT=0x00020026
readonly COMPLETE_LINE="${PROGRAM}: complete readings=24 events=6"

for tool in arm-none-eabi-gcc arm-none-eabi-objdump "${RENODE}"; do
    command -v "${tool}" >/dev/null || {
        echo "run-sample-iot-power-cuts.sh: ${tool} is not installed" >&2
        exit 2
    }
done
"${RENODE}" --version | grep -q "^Renode v${RENODE_VERSION}\$" || {
    echo "run-sample-iot-power-cuts.sh: ${RENODE} is not Renode ${RENODE_VERSION}" >&2
    exit 2
}

cd "$(dirname "$0")/../.."
image=$(bash platforms/freertos/build-program.sh stm32f407 "${PROGRAM}")
readonly BUILD="$(pwd)/$(dirname "${image}")"
readonly USART="${BUILD}/usart2.txt"
readonly LOG="${BUILD}/renode.log"
readonly SCHEDULE="${BUILD}/power-cuts.resc"
rm -f "${USART}"

# The first two words of the flash vector table are the initial stack pointer and the reset handler,
# both little-endian. After each reset the schedule sets these two registers, as the core loads them
# from the vector table at a reset.
vector_bytes=$(arm-none-eabi-objdump -s --start-address="${FLASH_BASE_ADDRESS}" \
    --stop-address=$((FLASH_BASE_ADDRESS + 8)) "${image}" | awk '$1 ~ /^0*8000000$/ { print $2, $3 }')
read -r stack_bytes handler_bytes <<<"${vector_bytes}"
little_endian_word() {
    printf '0x%s%s%s%s' "${1:6:2}" "${1:4:2}" "${1:2:2}" "${1:0:2}"
}
initial_stack_pointer=$(little_endian_word "${stack_bytes}")
reset_handler=$(little_endian_word "${handler_bytes}")

# Writes the schedule: each cut runs the machine for its delay, resets it, points the core at the
# vector table in flash and sets the registers of the reset; the last start runs to the end of the
# program; then the exit reason is printed and Renode quits.
state=${SEED}
{
    for ((cut = 0; cut < CUTS; cut++)); do
        state=$(((state * 1103515245 + 12345) % 2147483648))
        delay_ms=$((MIN_CUT_MS + (state / 65536) % CUT_SPAN_MS))
        printf 'emulation RunFor "0.%03d"\n' "${delay_ms}"
        echo "machine Reset"
        printf 'sysbus WriteDoubleWord 0x%X 0x%X\n' "${VTOR_ADDRESS}" "${FLASH_BASE_ADDRESS}"
        echo "cpu SP ${initial_stack_pointer}"
        echo "cpu PC ${reset_handler}"
    done
    printf 'emulation RunFor "%s"\n' "${RUN_SECONDS}"
    echo "cpu.semihosting ExitReason"
    echo "quit"
} >"${SCHEDULE}"

# Standard input is empty, so Renode ends after the schedule's last command.
set +e
timeout 300 "${RENODE}" --disable-gui --console --plain -e "\$image=@$(pwd)/${image}; \
\$usart=@${USART}; include @$(pwd)/emulation/renode/stm32f407-store.resc; include @${SCHEDULE}" \
    </dev/null >"${LOG}" 2>&1
status=$?
set -e
cat "${USART}" 2>/dev/null || true
# The monitor ends its lines with a carriage return.
exit_reason=$(tr -d '\r' <"${LOG}" | grep -x '0x[0-9A-F]\{8\}' | tail -n 1 || true)
starts=$(grep -c "^${PROGRAM}: start-up " "${USART}" 2>/dev/null || true)
intact_starts=$(grep -c "^${PROGRAM}: start-up .* intact\$" "${USART}" 2>/dev/null || true)
if [ "${status}" -eq 0 ] && [ "${starts}" -eq $((CUTS + 1)) ] &&
    [ "${intact_starts}" -eq $((CUTS + 1)) ] && grep -q -x "${COMPLETE_LINE}" "${USART}" &&
    grep -q -x "${PROGRAM}: PASS" "${USART}" && [ "${exit_reason}" = "${APPLICATION_EXIT}" ]; then
    echo "${PROGRAM} with ${CUTS} power cuts on Renode stm32f407: PASS (${starts} starts)"
    exit 0
fi
echo "${PROGRAM} with ${CUTS} power cuts on Renode stm32f407: FAIL (Renode status ${status}," \
    "${starts} starts, ${intact_starts} intact, exit reason ${exit_reason:-none}; log ${LOG})" >&2
exit 1
