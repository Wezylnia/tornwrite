#!/usr/bin/env bash
# Builds a program of the FreeRTOS platform for the ESP32 board of the Espressif QEMU fork, with the
# engine and the FreeRTOS kernel of ESP-IDF, into build/freertos-esp32-qemu/<program>/, and prints the
# path of its flash image. The image holds the ESP image of the program's ELF file at flash offset
# 0x1000 (emulation/espressif-qemu/write-flash-image.py).
#
# Usage: platforms/freertos/build-esp32-program.sh PROGRAM
#
# With POWER_CUT_AFTER_OPERATIONS=<n> set, the board is built with a power cut after the flash operation
# n, into build/freertos-esp32-qemu/<program>-power-cut-after-<n>/.
#
# PROGRAM names a directory of platforms/freertos/programs. The program is compiled with the engine,
# platforms/programs, platforms/freertos/src/freertos_lock.c, the board sources of
# platforms/freertos/boards/esp32-qemu, the port sources of platforms/freertos/xtensa-esp-idf, and the
# FreeRTOS kernel and Xtensa port of third_party/esp-idf (checked out by scripts/fetch-esp-idf.sh). The
# repository sources are compiled as C11 with the warnings of the project and -Werror; -fasm keeps the
# asm keyword that the headers of the ESP-IDF port use. The ESP-IDF sources are compiled as GNU C11
# without -Werror, because they are not modified. The program is linked with
# platforms/freertos/linker/esp32-qemu.ld. The script exits 2 when the program is not known or when
# xtensa-esp32-elf-gcc or python3 is not on PATH.
set -euo pipefail

[ "$#" -eq 1 ] || {
    echo "usage: build-esp32-program.sh PROGRAM" >&2
    exit 2
}
readonly PROGRAM_NAME=$1
for tool in xtensa-esp32-elf-gcc python3; do
    command -v "${tool}" >/dev/null || {
        echo "build-esp32-program.sh: ${tool} is not installed" >&2
        exit 2
    }
done

cd "$(dirname "$0")/../.."
readonly PROGRAM="platforms/freertos/programs/${PROGRAM_NAME}"
[ -n "${PROGRAM_NAME}" ] && [ -d "${PROGRAM}" ] || {
    echo "build-esp32-program.sh: program ${PROGRAM_NAME} is not known" >&2
    exit 2
}
# POWER_CUT_AFTER_OPERATIONS, when set, builds the board with the power cut after that many flash
# operations (flash_port.c). The cut build goes to a folder of its own, so the clean image stays.
readonly CUT_OPERATIONS=${POWER_CUT_AFTER_OPERATIONS:-}
if [ -n "${CUT_OPERATIONS}" ]; then
    case "${CUT_OPERATIONS}" in
        '' | *[!0-9]*)
            echo "build-esp32-program.sh: POWER_CUT_AFTER_OPERATIONS must be a number" >&2
            exit 2
            ;;
    esac
    readonly BUILD_NAME="${PROGRAM_NAME}-power-cut-after-${CUT_OPERATIONS}"
    readonly BOARD_FLAGS=(-DPOWER_CUT_AFTER_OPERATIONS="${CUT_OPERATIONS}")
else
    readonly BUILD_NAME="${PROGRAM_NAME}"
    readonly BOARD_FLAGS=()
fi
readonly BUILD="build/freertos-esp32-qemu/${BUILD_NAME}"
readonly BOARD=platforms/freertos/boards/esp32-qemu
readonly PORT=platforms/freertos/xtensa-esp-idf
readonly IDF=third_party/esp-idf/components
readonly COMMON_FLAGS=(-mlongcalls -Os -ffunction-sections -fdata-sections -DESP_PLATFORM)
readonly REPOSITORY_FLAGS=(-std=c11 -fasm -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wstrict-prototypes -Werror)
readonly IDF_FLAGS=(-std=gnu11 -Wall)
readonly INCLUDES=(
    -Iplatforms/freertos/include -Iplatforms/programs/include -I"${BOARD}" -I"${PORT}" -I"${PORT}/compat"
    -Iengine/include -Iengine/src
    -I"${IDF}/freertos/config/include" -I"${IDF}/freertos/config/include/freertos"
    -I"${IDF}/freertos/config/xtensa/include" -I"${IDF}/freertos/config/xtensa/include/freertos"
    -I"${IDF}/freertos/FreeRTOS-Kernel/include" -I"${IDF}/freertos/FreeRTOS-Kernel/include/freertos"
    -I"${IDF}/freertos/FreeRTOS-Kernel/portable/xtensa/include"
    -I"${IDF}/freertos/FreeRTOS-Kernel/portable/xtensa/include/freertos"
    -I"${IDF}/freertos/esp_additions/include" -I"${IDF}/freertos/esp_additions/include/freertos"
    -I"${IDF}/freertos/esp_additions" -I"${IDF}/freertos"
    -I"${IDF}/xtensa/include" -I"${IDF}/xtensa/esp32/include"
    -I"${IDF}/esp_common/include" -I"${IDF}/esp_system/include" -I"${IDF}/soc/esp32/include"
)

rm -rf "${BUILD}"
mkdir -p "${BUILD}/objects"
objects=()

# Compiles one source into the objects directory. The arguments after the source are its flags, which
# come after the common flags, so they replace the language standard of the common flags.
compile() {
    local source=$1
    shift
    local object="${BUILD}/objects/$(echo "${source}" | tr '/' '_').o"
    xtensa-esp32-elf-gcc "${COMMON_FLAGS[@]}" "${INCLUDES[@]}" "$@" -c "${source}" -o "${object}"
    objects+=("${object}")
}

for source in engine/src/*.c platforms/programs/src/*.c platforms/freertos/src/freertos_lock.c \
    "${PROGRAM}"/*.c "${PORT}"/*.c; do
    compile "${source}" "${REPOSITORY_FLAGS[@]}"
done
for source in "${BOARD}"/*.c; do
    compile "${source}" "${REPOSITORY_FLAGS[@]}" "${BOARD_FLAGS[@]}"
done
for source in "${PORT}"/*.S; do
    compile "${source}" -std=gnu11
done
for source in \
    "${IDF}/freertos/FreeRTOS-Kernel/tasks.c" \
    "${IDF}/freertos/FreeRTOS-Kernel/queue.c" \
    "${IDF}/freertos/FreeRTOS-Kernel/list.c" \
    "${IDF}/freertos/FreeRTOS-Kernel/event_groups.c" \
    "${IDF}/freertos/FreeRTOS-Kernel/stream_buffer.c" \
    "${IDF}/freertos/FreeRTOS-Kernel/portable/xtensa/port.c" \
    "${IDF}/freertos/FreeRTOS-Kernel/portable/xtensa/xtensa_init.c" \
    "${IDF}/freertos/port_systick.c" \
    "${IDF}/freertos/port_common.c" \
    "${IDF}/freertos/FreeRTOS-Kernel/portable/xtensa/portasm.S" \
    "${IDF}/xtensa/xtensa_context.S" \
    "${IDF}/xtensa/xtensa_vectors.S" \
    "${IDF}/xtensa/xtensa_intr.c" \
    "${IDF}/xtensa/xtensa_intr_asm.S" \
    "${IDF}/xtensa/xtensa_loadstore_handler.S"; do
    compile "${source}" "${IDF_FLAGS[@]}"
done

xtensa-esp32-elf-gcc "${COMMON_FLAGS[@]}" -nostdlib -Wl,--gc-sections \
    -T platforms/freertos/linker/esp32-qemu.ld -Wl,-Map,"${BUILD}/${PROGRAM_NAME}.map" \
    -o "${BUILD}/${PROGRAM_NAME}.elf" "${objects[@]}" -lc -lgcc
python3 emulation/espressif-qemu/write-flash-image.py "${BUILD}/${PROGRAM_NAME}.elf" \
    "${BUILD}/flash.bin" >"${BUILD}/image.log"
echo "${BUILD}/flash.bin"
