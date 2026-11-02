#!/usr/bin/env bash
# Builds a program of the FreeRTOS platform for one board, with the engine and FreeRTOS, into
# build/freertos-<board>/<program>/<program>.elf, and prints the path of that image.
#
# Usage: platforms/freertos/build-program.sh BOARD PROGRAM
#
# BOARD names a directory of platforms/freertos/boards: mps2-an385 (Cortex-M3) or stm32f407
# (Cortex-M4). PROGRAM names a directory of platforms/freertos/programs, whose sources are compiled
# with the board-independent sources of platforms/freertos/src, the sources of the board and the
# repository sources that its sources.txt lists, one path per line. The
# program is linked with the board's linker script platforms/freertos/linker/
# <board>.ld. Both boards run the ARM_CM3 port of FreeRTOS: the program uses no floating point, so
# the Cortex-M4 runs it with the FPU off. The engine and the platform are compiled with the warnings
# of the project and -Werror. FreeRTOS is compiled with its own warnings and without -Werror, since
# the kernel is not modified. The script exits 2 when the board or the program is not known or the
# compiler is not installed.
set -euo pipefail

[ "$#" -eq 2 ] || {
    echo "usage: build-program.sh BOARD PROGRAM" >&2
    exit 2
}
readonly BOARD_NAME=$1
readonly PROGRAM_NAME=$2
case "${BOARD_NAME}" in
    mps2-an385)
        readonly CPU=cortex-m3
        ;;
    stm32f407)
        readonly CPU=cortex-m4
        ;;
    *)
        echo "build-program.sh: board ${BOARD_NAME} is not known" >&2
        exit 2
        ;;
esac
command -v arm-none-eabi-gcc >/dev/null || {
    echo "build-program.sh: arm-none-eabi-gcc is not installed" >&2
    exit 2
}

cd "$(dirname "$0")/../.."
readonly PROGRAM="platforms/freertos/programs/${PROGRAM_NAME}"
[ -n "${PROGRAM_NAME}" ] && [ -d "${PROGRAM}" ] || {
    echo "build-program.sh: program ${PROGRAM_NAME} is not known" >&2
    exit 2
}
readonly BUILD="build/freertos-${BOARD_NAME}/${PROGRAM_NAME}"
readonly BOARD="platforms/freertos/boards/${BOARD_NAME}"
readonly KERNEL=third_party/FreeRTOS-Kernel
readonly CPU_FLAGS=(-mcpu="${CPU}" -mthumb -mfloat-abi=soft -Os -std=c11 -ffunction-sections
    -fdata-sections)
readonly WARNING_FLAGS=(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wstrict-prototypes -Werror)
readonly INCLUDES=(-Iplatforms/freertos/include -Iplatforms/programs/include -I"${BOARD}" -I"${KERNEL}/include"
    -I"${KERNEL}/portable/GCC/ARM_CM3" -Iengine/include -Iengine/src -Idemo/sample_iot/include)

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
for source in engine/src/*.c platforms/programs/src/*.c platforms/freertos/src/*.c "${PROGRAM}"/*.c \
    "${BOARD}"/*.c; do
    extra=()
    if [ "$(basename "${source}")" = memory.c ]; then
        extra=(-fno-tree-loop-distribute-patterns -fno-builtin)
    fi
    compile "${source}" "${WARNING_FLAGS[@]}" "${extra[@]}"
done
# A program may name further sources of the repository in sources.txt, one path per line.
if [ -f "${PROGRAM}/sources.txt" ]; then
    while IFS= read -r source; do
        compile "${source}" "${WARNING_FLAGS[@]}"
    done <"${PROGRAM}/sources.txt"
fi
for source in "${KERNEL}"/tasks.c "${KERNEL}"/queue.c "${KERNEL}"/list.c "${KERNEL}"/timers.c \
    "${KERNEL}"/event_groups.c "${KERNEL}"/stream_buffer.c "${KERNEL}"/croutine.c \
    "${KERNEL}"/portable/GCC/ARM_CM3/port.c "${KERNEL}"/portable/MemMang/heap_4.c; do
    compile "${source}" -Wall
done

arm-none-eabi-gcc "${CPU_FLAGS[@]}" -nostdlib -Wl,--gc-sections \
    -T "platforms/freertos/linker/${BOARD_NAME}.ld" -o "${BUILD}/${PROGRAM_NAME}.elf" \
    "${objects[@]}" -lgcc
echo "${BUILD}/${PROGRAM_NAME}.elf"
