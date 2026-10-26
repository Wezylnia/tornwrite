#!/usr/bin/env bash
# Builds the store-and-recover program of the FreeRTOS platform for one board, with the engine and
# FreeRTOS, into build/freertos-<board>/store-and-recover.elf, and prints the path of that image.
#
# Usage: platforms/freertos/build-store-and-recover.sh BOARD
#
# BOARD names a directory of platforms/freertos/boards: mps2-an385 (Cortex-M3) or stm32f407
# (Cortex-M4). The program is linked with the board's linker script platforms/freertos/linker/
# <board>.ld. Both boards run the ARM_CM3 port of FreeRTOS: the program uses no floating point, so
# the Cortex-M4 runs it with the FPU off. The engine and the platform are compiled with the warnings
# of the project and -Werror. FreeRTOS is compiled with its own warnings and without -Werror, since
# the kernel is not modified. The script exits 2 when the board is not known or the compiler is not
# installed.
set -euo pipefail

[ "$#" -eq 1 ] || {
    echo "usage: build-store-and-recover.sh BOARD" >&2
    exit 2
}
readonly BOARD_NAME=$1
case "${BOARD_NAME}" in
    mps2-an385)
        readonly CPU=cortex-m3
        ;;
    stm32f407)
        readonly CPU=cortex-m4
        ;;
    *)
        echo "build-store-and-recover.sh: board ${BOARD_NAME} is not known" >&2
        exit 2
        ;;
esac
command -v arm-none-eabi-gcc >/dev/null || {
    echo "build-store-and-recover.sh: arm-none-eabi-gcc is not installed" >&2
    exit 2
}

cd "$(dirname "$0")/../.."
readonly BUILD="build/freertos-${BOARD_NAME}"
readonly BOARD="platforms/freertos/boards/${BOARD_NAME}"
readonly KERNEL=third_party/FreeRTOS-Kernel
readonly CPU_FLAGS=(-mcpu="${CPU}" -mthumb -mfloat-abi=soft -Os -std=c11 -ffunction-sections
    -fdata-sections)
readonly WARNING_FLAGS=(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wstrict-prototypes -Werror)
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
    -T "platforms/freertos/linker/${BOARD_NAME}.ld" -o "${BUILD}/store-and-recover.elf" \
    "${objects[@]}" -lgcc
echo "${BUILD}/store-and-recover.elf"
