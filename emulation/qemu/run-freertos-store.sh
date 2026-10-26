#!/usr/bin/env bash
# Builds the store-and-recover program for the ARM MPS2 AN385 board of QEMU, with FreeRTOS, and runs it
# in QEMU. The program prints its pass line and exits with status 0 when every check of the store holds.
# This script exits 0 only when both hold.
#
# Usage: emulation/qemu/run-freertos-store.sh
#
# The build directory is build/freertos-mps2-an385, inside the repository's ignored build tree. The
# engine and the platform are compiled with the warnings of the project and -Werror. FreeRTOS is
# compiled with its own warnings and without -Werror, since the kernel is not modified.
set -euo pipefail

for tool in arm-none-eabi-gcc qemu-system-arm; do
    command -v "${tool}" >/dev/null || {
        echo "run-freertos-store.sh: ${tool} is not installed" >&2
        exit 2
    }
done

cd "$(dirname "$0")/../.."
readonly BUILD=build/freertos-mps2-an385
readonly KERNEL=third_party/FreeRTOS-Kernel
readonly CPU_FLAGS=(-mcpu=cortex-m3 -mthumb -Os -std=c11 -ffunction-sections -fdata-sections)
readonly WARNING_FLAGS=(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wstrict-prototypes -Werror)
readonly BOARD=platforms/freertos/boards/mps2-an385
readonly INCLUDES=(-Iplatforms/freertos/include -I"${BOARD}" -I"${KERNEL}/include"
    -I"${KERNEL}/portable/GCC/ARM_CM3" -Iengine/include -Iengine/src)

rm -rf "${BUILD}"
mkdir -p "${BUILD}/objects"
objects=()

# Compiles one source into the objects directory. The arguments after the source are its flags.
compile() {
    local source=$1
    shift
    local object="${BUILD}/objects/$(echo "${source}" | tr '/' '_').o"
    arm-none-eabi-gcc "${CPU_FLAGS[@]}" "${INCLUDES[@]}" "$@" -c "${source}" -o "${object}"
    objects+=("${object}")
}

# memory.c implements the memory functions, so the compiler must not turn its loops into calls of them.
for source in engine/src/*.c platforms/freertos/src/*.c "${BOARD}"/*.c; do
    extra=()
    if [ "$(basename "${source}")" = memory.c ]; then
        extra=(-fno-tree-loop-distribute-patterns -fno-builtin)
    fi
    compile "${source}" "${WARNING_FLAGS[@]}" "${extra[@]}"
done
for source in "${KERNEL}"/tasks.c "${KERNEL}"/queue.c "${KERNEL}"/list.c "${KERNEL}"/timers.c \
    "${KERNEL}"/event_groups.c "${KERNEL}"/stream_buffer.c "${KERNEL}"/croutine.c \
    "${KERNEL}"/portable/GCC/ARM_CM3/port.c "${KERNEL}"/portable/MemMang/heap_4.c; do
    compile "${source}" -Wall
done

arm-none-eabi-gcc "${CPU_FLAGS[@]}" -nostdlib -Wl,--gc-sections \
    -T platforms/freertos/linker/mps2-an385.ld -o "${BUILD}/store-and-recover.elf" \
    "${objects[@]}" -lgcc

set +e
timeout 60 qemu-system-arm -M mps2-an385 -cpu cortex-m3 -nographic \
    -semihosting-config enable=on,target=native -kernel "${BUILD}/store-and-recover.elf" \
    >"${BUILD}/qemu.log" 2>&1
status=$?
set -e
cat "${BUILD}/qemu.log"
if grep -q "store and recover: PASS" "${BUILD}/qemu.log" && [ "${status}" -eq 0 ]; then
    echo "store and recover on QEMU mps2-an385: PASS"
    exit 0
fi
echo "store and recover on QEMU mps2-an385: FAIL (QEMU status ${status})" >&2
exit 1
