#!/usr/bin/env bash
# Cuts the store-and-recover workload on the QEMU mps2-an385 board at an instruction that a seed
# chooses, recovers the flash image that the cut left, and checks the recovered state against the log
# of the workload. A baseline run without a cut is checked the same way. The script exits 0 only when
# every run passes.
#
# Usage: emulation/qemu/run-power-cut.sh SEED...
#
# A seed is a whole number of at most nine digits. The cut instruction is 1 + (seed * 2654435761) mod N,
# where N is the number of instructions of the baseline run. The cut plugin is compiled against the
# vendored QEMU plugin header in third_party/qemu-headers. The script exits 1 when that header does not
# have the SHA-256 that docs/third-party.md records, and 2 when a tool or a seed is not valid.
set -euo pipefail

[ "$#" -gt 0 ] || {
    echo "usage: run-power-cut.sh SEED..." >&2
    exit 2
}
for seed in "$@"; do
    [[ "${seed}" =~ ^[0-9]{1,9}$ ]] || {
        echo "run-power-cut.sh: seed ${seed} is not a whole number of at most nine digits" >&2
        exit 2
    }
done
for tool in arm-none-eabi-gcc qemu-system-arm gcc python3 pkg-config; do
    command -v "${tool}" >/dev/null || {
        echo "run-power-cut.sh: ${tool} is not installed" >&2
        exit 2
    }
done

cd "$(dirname "$0")/../.."
readonly ROOT="$(pwd)"
readonly BUILD="${ROOT}/build/power-cut"
readonly PLUGIN="${BUILD}/cut-plugin.so"
readonly CHECK="${ROOT}/emulation/qemu/power-cut/check_recovered.py"
readonly CPU_FLAGS=(-mcpu=cortex-m3 -mthumb -Os -std=c11 -ffunction-sections -fdata-sections)
readonly WARNING_FLAGS=(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wstrict-prototypes -Werror)
readonly INCLUDES=(-Iplatforms/freertos/include -Iengine/include -Iengine/src)
# Four sectors of 4096 bytes, the size of the file flash of the workload.
readonly FLASH_IMAGE_BYTES=16384
# The exit status of QEMU when the cut plugin stops the run.
readonly CUT_STATUS=42
readonly QEMU=(qemu-system-arm -M mps2-an385 -cpu cortex-m3 -nographic
    -semihosting-config enable=on,target=native)
# Counts the instructions of the run, so that the cut instruction is exact.
readonly ICOUNT=(-icount shift=0,align=off,sleep=off)

# Checks the vendored plugin header against the SHA-256 that docs/third-party.md records for it.
readonly QEMU_HEADER="${ROOT}/third_party/qemu-headers/qemu-plugin.h"
expected_hash=$(grep -o 'SHA-256 of `qemu-plugin.h`: `[0-9a-f]\{64\}`' "${ROOT}/docs/third-party.md" |
    grep -o '[0-9a-f]\{64\}' || true)
actual_hash=$(sha256sum "${QEMU_HEADER}" | cut -d' ' -f1)
if [ -z "${expected_hash}" ] || [ "${actual_hash}" != "${expected_hash}" ]; then
    echo "run-power-cut.sh: ${QEMU_HEADER} does not have the SHA-256 that docs/third-party.md records" >&2
    exit 1
fi

rm -rf "${BUILD}"
mkdir -p "${BUILD}/objects"

# Compiles one source into the objects directory and prints the path of the object. The arguments
# after the source are its flags.
compile() {
    local source=$1
    shift
    local object="${BUILD}/objects/$(echo "${source}" | tr '/' '_').o"
    arm-none-eabi-gcc "${CPU_FLAGS[@]}" "${INCLUDES[@]}" "$@" -c "${source}" -o "${object}"
    echo "${object}"
}

# The loops of memory.c implement the memory functions, and the length loop of file_flash.c must stay
# a loop, so the compiler must not turn either of them into a call of a library function.
common=()
for source in engine/src/*.c platforms/freertos/src/semihosting.c platforms/freertos/src/startup.c \
    platforms/freertos/src/memory.c emulation/qemu/power-cut/model.c \
    emulation/qemu/power-cut/file_flash.c emulation/qemu/power-cut/stubs.c \
    emulation/qemu/power-cut/semihost_call.S; do
    extra=()
    case "$(basename "${source}")" in
        memory.c | file_flash.c)
            extra=(-fno-tree-loop-distribute-patterns -fno-builtin)
            ;;
    esac
    object=$(compile "${source}" "${WARNING_FLAGS[@]}" "${extra[@]}")
    common+=("${object}")
done
for name in workload recover; do
    object=$(compile "emulation/qemu/power-cut/${name}.c" "${WARNING_FLAGS[@]}")
    arm-none-eabi-gcc "${CPU_FLAGS[@]}" -nostdlib -Wl,--gc-sections \
        -T platforms/freertos/linker/mps2-an385.ld -o "${BUILD}/${name}.elf" \
        "${common[@]}" "${object}" -lgcc
done

glib_cflags=$(pkg-config --cflags glib-2.0)
read -r -a glib_flags <<<"${glib_cflags}"
gcc -shared -fPIC -O2 -Wall -Wextra -Werror -I"${ROOT}/third_party/qemu-headers" \
    "${glib_flags[@]}" emulation/qemu/power-cut/cut-plugin.c -o "${PLUGIN}"

# Runs QEMU on the kernel named by its build name, with the output in the current directory. The
# remaining arguments are QEMU's own. Returns the status of QEMU.
run_qemu() {
    local output=$1 kernel=$2
    shift 2
    timeout 600 "${QEMU[@]}" -kernel "${BUILD}/${kernel}.elf" "$@" >"${output}" 2>&1
}

# Runs the workload in a new directory named after the label, with the plugin specification
# PLUGIN_SPEC, and expects QEMU to end with EXPECTED_STATUS. Then the recovery run reads the flash
# image that the workload left, and the recovered state is checked against the log. Prints one verdict
# line and returns 1 when a check fails.
run_and_check() {
    local label=$1 plugin_spec=$2 expected_status=$3
    local dir="${BUILD}/${label}"
    local run_status=0 recover_status=0 verdict=0
    rm -rf "${dir}"
    mkdir -p "${dir}"
    cd "${dir}"
    head -c "${FLASH_IMAGE_BYTES}" /dev/zero | tr '\0' '\377' >flash.img
    run_qemu workload.out workload "${ICOUNT[@]}" -plugin "${plugin_spec}" || run_status=$?
    run_qemu recover.out recover || recover_status=$?
    python3 "${CHECK}" log.txt recovered.txt >verdict.txt 2>&1 || verdict=$?
    cd "${ROOT}"
    if [ "${run_status}" -ne "${expected_status}" ] || [ "${recover_status}" -ne 0 ] ||
        [ "${verdict}" -ne 0 ]; then
        echo "${label}: FAIL run status ${run_status} (expected ${expected_status}), recovery status ${recover_status}; $(cat "${dir}/verdict.txt")"
        return 1
    fi
    echo "${label}: PASS $(cat "${dir}/verdict.txt")"
}

status=0
run_and_check baseline "file=${PLUGIN}" 0 || status=1
total=$(sed -n 's/^instructions=\([0-9]*\)$/\1/p' "${BUILD}/baseline/workload.out")
[[ "${total}" =~ ^[1-9][0-9]*$ ]] || {
    echo "run-power-cut.sh: the baseline run reports no instruction count" >&2
    exit 1
}
echo "baseline instructions: ${total}"
for seed in "$@"; do
    cut_at=$(( 1 + (10#${seed} * 2654435761) % total ))
    run_and_check "seed-${seed}-cut-${cut_at}" "file=${PLUGIN},cut=${cut_at}" "${CUT_STATUS}" ||
        status=1
done
exit "${status}"
