#!/usr/bin/env bash
# Builds the flashkv engine for a Cortex-M3 with arm-none-eabi-gcc -Os and measures its footprint
# against its targets: the ROM of the engine's text and data at most 16 KiB,
# and the RAM at most 6 KiB. The RAM is the sum of sizeof(struct fkv_store), sizeof(struct fkv_series)
# and the deepest stack of the public calls of flashkv.h and series.h. The caller holds the context of
# each store, so an application that keeps sensor records and settings holds both.
# It also reports whether any function recurses (the no-recursion rule),
# and the size of struct fkv_snapshot, which each reader task that takes snapshots allocates beside
# the store; that size has no target.
#
# Usage: scripts/engine-footprint.sh [build directory]
#        scripts/engine-footprint.sh --small-capacities
# The second form builds the small configuration, with 8 keys of up to 8 bytes,
# values of up to 16 bytes, transactions of up to 2 operations and a chain limit of 2.
#
# The build directory defaults to build/cross-cortex-m3 and is created inside the repository's
# ignored build tree. The script prints one line per measurement, and exits 0 when every target holds
# and no function recurses, 1 otherwise, and 2 when a tool or a measurement is missing.
set -euo pipefail

readonly TARGET_ROM_BYTES=16384
readonly TARGET_RAM_BYTES=6144
readonly CROSS_FLAGS=(-mcpu=cortex-m3 -mthumb -Os)
readonly WARNING_FLAGS=(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wstrict-prototypes -Werror)

die() {
    echo "engine-footprint.sh: $*" >&2
    exit 2
}

for tool in arm-none-eabi-gcc arm-none-eabi-size arm-none-eabi-nm arm-none-eabi-objdump python3; do
    command -v "${tool}" >/dev/null || die "${tool} is not installed"
done

cd "$(dirname "$0")/.."
# The capacities of the small configuration. The default build keeps the
# capacities of config.h.
readonly SMALL_CAPACITY_FLAGS=(-DFKV_MAX_KEYS=8U -DFKV_MAX_KEY_BYTES=8U -DFKV_MAX_VALUE_BYTES=16U
    -DFKV_MAX_TRANSACTION_OPERATIONS=2U -DFKV_MAX_CHAIN_SECTORS=2U)
if [ "${1:-}" = "--small-capacities" ]; then
    CAPACITY_FLAGS=("${SMALL_CAPACITY_FLAGS[@]}")
    readonly BUILD=build/cross-cortex-m3-small-capacities
else
    CAPACITY_FLAGS=()
    readonly BUILD=${1:-build/cross-cortex-m3}
fi
readonly ENGINE_BUILD="${BUILD}/engine"
readonly SUPPORT_BUILD="${BUILD}/support"
rm -rf "${BUILD}"
mkdir -p "${ENGINE_BUILD}" "${SUPPORT_BUILD}"

# The public functions of the engine: the names of the prototypes of flashkv.h and series.h.
readonly ENTRIES=$(grep -hE '^[^ /*#].*\bfkv_[a-z_]+\(' engine/include/flashkv/flashkv.h \
    engine/include/flashkv/series.h | grep -oE 'fkv_[a-z_]+\(' | tr -d '(' | sort -u |
    paste -sd, -)
[ -n "${ENTRIES}" ] || die "no public function found in engine/include/flashkv"
readonly FIRST_ENTRY=${ENTRIES%%,*}

# The engine's objects, with one .su file of frame sizes each.
for source in engine/src/*.c; do
    name=$(basename "${source}" .c)
    arm-none-eabi-gcc "${CROSS_FLAGS[@]}" -std=c11 "${WARNING_FLAGS[@]}" -ffunction-sections \
        -fdata-sections -fstack-usage -Iengine/include -Iengine/src "${CAPACITY_FLAGS[@]}" \
        -c "${source}" -o "${ENGINE_BUILD}/${name}.o" || die "${source} does not build"
done

# Prints the size of a type that the caller allocates: a probe array of its size, read from its
# symbol. The arguments are the type and the name of the probe.
size_of() {
    local type=$1
    local probe=$2
    local hex
    printf '#include <flashkv/flashkv.h>\n#include <flashkv/series.h>\nchar %s[sizeof(%s)] __attribute__((used));\n' \
        "${probe}" "${type}" >"${SUPPORT_BUILD}/${probe}.c"
    arm-none-eabi-gcc "${CROSS_FLAGS[@]}" -std=c11 -Iengine/include "${CAPACITY_FLAGS[@]}" \
        -c "${SUPPORT_BUILD}/${probe}.c" -o "${SUPPORT_BUILD}/${probe}.o"
    hex=$(arm-none-eabi-nm -S "${SUPPORT_BUILD}/${probe}.o" |
        awk -v probe="${probe}" '$4 == probe { print $2 }')
    [ -n "${hex}" ] || die "no size of ${type}"
    echo $((16#${hex}))
}
readonly STORE_BYTES=$(size_of "struct fkv_store" fkv_store_probe)
readonly SERIES_BYTES=$(size_of "struct fkv_series" fkv_series_probe)
readonly SNAPSHOT_BYTES=$(size_of "struct fkv_snapshot" fkv_snapshot_probe)

# Memory functions for the link. The engine calls them, and the call graph does not follow them.
cat >"${SUPPORT_BUILD}/memory_functions.c" <<'EOF'
#include <stddef.h>
#include <stdint.h>
void *memset(void *destination, int value, size_t length)
{
    uint8_t *bytes = destination;
    while (length-- > 0U) {
        *bytes++ = (uint8_t)value;
    }
    return destination;
}
void *memcpy(void *destination, const void *source, size_t length)
{
    uint8_t *to = destination;
    const uint8_t *from = source;
    while (length-- > 0U) {
        *to++ = *from++;
    }
    return destination;
}
void *memmove(void *destination, const void *source, size_t length)
{
    uint8_t *to = destination;
    const uint8_t *from = source;
    if (to < from) {
        while (length-- > 0U) {
            *to++ = *from++;
        }
    } else {
        to += length;
        from += length;
        while (length-- > 0U) {
            *--to = *--from;
        }
    }
    return destination;
}
int memcmp(const void *first, const void *second, size_t length)
{
    const uint8_t *a = first;
    const uint8_t *b = second;
    for (; length > 0U; --length, ++a, ++b) {
        if (*a != *b) {
            return *a < *b ? -1 : 1;
        }
    }
    return 0;
}
size_t strlen(const char *text)
{
    size_t length = 0U;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}
EOF
arm-none-eabi-gcc "${CROSS_FLAGS[@]}" -std=c11 "${WARNING_FLAGS[@]}" -ffunction-sections \
    -c "${SUPPORT_BUILD}/memory_functions.c" -o "${SUPPORT_BUILD}/memory_functions.o"

# The linked engine, with every public function kept, for the call graph.
readonly UNDEFINED=$(for entry in ${ENTRIES//,/ }; do printf -- '-Wl,-u,%s ' "${entry}"; done)
# shellcheck disable=SC2086 # the undefined-symbol options are separate arguments
arm-none-eabi-gcc "${CROSS_FLAGS[@]}" -nostdlib -Wl,--gc-sections -Wl,-e,"${FIRST_ENTRY}" \
    ${UNDEFINED} "${ENGINE_BUILD}"/*.o "${SUPPORT_BUILD}/memory_functions.o" \
    -o "${BUILD}/engine.elf"
arm-none-eabi-objdump -d "${BUILD}/engine.elf" >"${BUILD}/engine.dis"

# ROM: the text and the data of the engine's objects. Their bss is not stored in the flash.
readonly ROM_BYTES=$(arm-none-eabi-size -t "${ENGINE_BUILD}"/*.o | awk 'END { print $1 + $2 }')

readonly DEPTH_OUTPUT=$(python3 scripts/stack-depth.py "${BUILD}/engine.dis" "${ENGINE_BUILD}" \
    "${ENTRIES}") || depth_status=$?
readonly DEEPEST_ENTRY=$(awk '$1 == "deepest_entry" { print $2 }' <<<"${DEPTH_OUTPUT}")
readonly DEEPEST_STACK_BYTES=$(awk '$1 == "deepest_stack_bytes" { print $2 }' <<<"${DEPTH_OUTPUT}")
readonly RECURSION_CYCLES=$(awk '$1 == "recursion_cycles" { print $2 }' <<<"${DEPTH_OUTPUT}")
readonly LARGEST_FRAME=$(awk '$1 == "largest_frame" { print $2, $3 }' <<<"${DEPTH_OUTPUT}")
readonly RAM_BYTES=$((STORE_BYTES + SERIES_BYTES + DEEPEST_STACK_BYTES))

echo "rom_bytes ${ROM_BYTES} target ${TARGET_ROM_BYTES}"
echo "store_bytes ${STORE_BYTES}"
echo "series_bytes ${SERIES_BYTES}"
echo "snapshot_bytes ${SNAPSHOT_BYTES}"
echo "deepest_entry ${DEEPEST_ENTRY} stack_bytes ${DEEPEST_STACK_BYTES}"
echo "ram_bytes ${RAM_BYTES} target ${TARGET_RAM_BYTES}"
echo "largest_frame ${LARGEST_FRAME}"
echo "recursion_cycles ${RECURSION_CYCLES}"

status=0
if [ "${ROM_BYTES}" -gt "${TARGET_ROM_BYTES}" ]; then
    echo "ROM target not met" >&2
    status=1
fi
if [ "${RAM_BYTES}" -gt "${TARGET_RAM_BYTES}" ]; then
    echo "RAM target not met" >&2
    status=1
fi
if [ "${RECURSION_CYCLES}" -ne 0 ] || [ "${depth_status:-0}" -ne 0 ]; then
    echo "a function recurses" >&2
    status=1
fi
exit "${status}"
