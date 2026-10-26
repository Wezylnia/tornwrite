#!/usr/bin/env bash
# Measures the static footprint of the seven libraries of the comparison with the cross compiler and flags of
# scripts/engine-footprint.sh. For each library it reports the ROM of the library and its
# port (the text, read-only data and initial data of their objects), the static RAM (data and bss), and the deepest
# stack of the library's operations plus the deepest stack of its port callbacks, which is an upper bound. The C
# library and the C++ runtime are linked but not counted. The heap and the caller buffers are not measured here.
#
# Usage: scripts/library-footprint.sh [build directory]
# The build directory defaults to build/library-footprint, inside the repository's ignored build tree. The script
# prints one footprint record per library (scripts/footprint/footprint_record.py) and writes them to records.jsonl in
# the build directory. A library whose sources do not build has a record with status not_measured and the first
# compiler error as its reason. The script exits 0 when no library recurses, 1 when a library recurses or a
# measurement step fails, and 2 when a tool is missing.
set -euo pipefail

readonly CROSS_FLAGS=(-mcpu=cortex-m3 -mthumb -Os -ffunction-sections -fdata-sections -fstack-usage)
# The warnings of the project sources are errors, as in the engine's footprint. The vendor headers are included as
# system headers, so their warnings do not reach this build.
readonly WARNING_FLAGS=(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wstrict-prototypes -Werror)
readonly COMMON_INCLUDES=(harness/kvapi/include harness/flashsim/include harness/choice/include)
readonly SUPPORT_SOURCES=(scripts/footprint/flashsim_shim.c)
readonly LIBRARIES=(littlefs flashdb spiffs flashkv zephyr_nvs zms esp_idf_nvs)

die() {
    echo "library-footprint.sh: $*" >&2
    exit 2
}

fail() {
    echo "library-footprint.sh: $*" >&2
    exit 1
}

for tool in arm-none-eabi-gcc arm-none-eabi-g++ arm-none-eabi-size arm-none-eabi-objdump python3; do
    command -v "${tool}" >/dev/null || die "${tool} is not installed"
done

cd "$(dirname "$0")/.."
readonly BUILD=${1:-build/library-footprint}
rm -rf "${BUILD}"
mkdir -p "${BUILD}"
readonly KEY_BYTES=$(awk '$2 == "WL_KEY_BYTES" { sub(/U$/, "", $3); print $3 }' harness/workload/include/workload/workload.h)
readonly VALUE_BYTES=$(awk '$2 == "WL_VALUE_BYTES" { sub(/U$/, "", $3); print $3 }' harness/workload/include/workload/workload.h)
readonly RECORDS="${BUILD}/records.jsonl"
: >"${RECORDS}"
RECURSION_CYCLES=0
DEEPEST_BYTES=0

# The sources, include directories and entries of each library. Vendor sources are compiled without the project
# warnings and are not edited. Project sources are the engine and the port and key-value files of the adapter.
# OPERATIONS are the key-value operations that the workload calls through the kv_store table. ROOTS are the functions
# that create the adapter and build that table. CALLBACKS are the port functions that the library calls through a
# function pointer. A call that the library makes directly needs no callback entry, because stack-depth.py follows it.
reset_spec() {
    VENDOR_SOURCES=()
    PROJECT_SOURCES=()
    INCLUDES=()
    VENDOR_DEFINES=()
    VENDOR_C_STD=gnu11
    LINK_DRIVER=arm-none-eabi-gcc
    OPERATIONS=()
    ROOTS=()
    CALLBACKS=()
}

configure_littlefs() {
    VENDOR_SOURCES=(third_party/littlefs/lfs.c third_party/littlefs/lfs_util.c)
    PROJECT_SOURCES=(adapters/littlefs/src/littlefs_kv.c)
    INCLUDES=(adapters/littlefs/include adapters/littlefs/src third_party/littlefs)
    OPERATIONS=(lfs_kv_put lfs_kv_get lfs_kv_remove lfs_kv_sync lfs_kv_reopen)
    ROOTS=(lfs_kv_as_store lfs_kv_create lfs_kv_format_and_mount lfs_kv_mount)
    CALLBACKS=(lfs_kv_read_block lfs_kv_program_block lfs_kv_erase_block lfs_kv_sync_block)
}

configure_flashdb() {
    VENDOR_SOURCES=(third_party/flashdb/src/fdb.c third_party/flashdb/src/fdb_kvdb.c
        third_party/flashdb/src/fdb_utils.c third_party/flashdb/port/fal/src/fal.c
        third_party/flashdb/port/fal/src/fal_flash.c third_party/flashdb/port/fal/src/fal_partition.c)
    PROJECT_SOURCES=(adapters/flashdb/src/flashdb_kv.c)
    INCLUDES=(third_party/flashdb/inc third_party/flashdb/port/fal/inc adapters/flashdb/config
        adapters/flashdb/include adapters/flashdb/src)
    OPERATIONS=(flashdb_put flashdb_get flashdb_remove flashdb_sync flashdb_reopen)
    ROOTS=(flashdb_kv_as_store flashdb_kv_create flashdb_kv_format flashdb_kv_mount)
    CALLBACKS=(flashdb_fal_read flashdb_fal_write flashdb_fal_erase)
}

configure_spiffs() {
    VENDOR_SOURCES=(third_party/spiffs/src/spiffs_cache.c third_party/spiffs/src/spiffs_check.c
        third_party/spiffs/src/spiffs_gc.c third_party/spiffs/src/spiffs_hydrogen.c
        third_party/spiffs/src/spiffs_nucleus.c)
    PROJECT_SOURCES=(adapters/spiffs/src/spiffs_kv.c adapters/spiffs/src/crc32c.c)
    INCLUDES=(third_party/spiffs/src adapters/spiffs/config adapters/spiffs/include adapters/spiffs/src)
    OPERATIONS=(spiffs_kv_put spiffs_kv_get spiffs_kv_remove spiffs_kv_sync spiffs_kv_reopen)
    ROOTS=(spiffs_kv_as_store spiffs_kv_create spiffs_kv_format spiffs_kv_mount)
    CALLBACKS=(spiffs_kv_hal_read spiffs_kv_hal_write spiffs_kv_hal_erase)
}

configure_flashkv() {
    PROJECT_SOURCES=(engine/src/*.c adapters/flashkv/src/flashkv_port.c adapters/flashkv/src/flashkv_kv.c)
    INCLUDES=(engine/include engine/src adapters/flashkv/include adapters/flashkv/src)
    OPERATIONS=(flashkv_kv_put flashkv_kv_get flashkv_kv_remove flashkv_kv_sync flashkv_kv_reopen)
    ROOTS=(flashkv_kv_as_store flashkv_kv_create flashkv_kv_format flashkv_kv_mount flashkv_port_from_device)
    CALLBACKS=(flashkv_port_read flashkv_port_program flashkv_port_erase)
}

configure_zephyr_nvs() {
    VENDOR_SOURCES=(third_party/zephyr/subsys/kvss/nvs/nvs.c third_party/zephyr/subsys/crc/crc8_sw.c)
    PROJECT_SOURCES=(adapters/zephyr_nvs/src/flash_device.c adapters/zephyr_nvs/src/zephyr_nvs_kv.c)
    INCLUDES=(adapters/zephyr_nvs/compat adapters/zephyr_nvs/include adapters/zephyr_nvs/src
        third_party/zephyr/include)
    OPERATIONS=(zephyr_nvs_kv_put zephyr_nvs_kv_get zephyr_nvs_kv_remove zephyr_nvs_kv_sync zephyr_nvs_kv_reopen)
    ROOTS=(zephyr_nvs_kv_as_store zephyr_nvs_kv_create zephyr_nvs_kv_format zephyr_nvs_kv_mount)
}

configure_zms() {
    VENDOR_SOURCES=(third_party/zephyr/subsys/kvss/zms/zms.c third_party/zephyr/subsys/crc/crc8_sw.c)
    PROJECT_SOURCES=(adapters/zms/src/flash_device.c adapters/zms/src/zms_kv.c)
    INCLUDES=(adapters/zms/compat adapters/zms/include adapters/zms/src third_party/zephyr/include)
    OPERATIONS=(zms_kv_put zms_kv_get zms_kv_remove zms_kv_sync zms_kv_reopen)
    ROOTS=(zms_kv_as_store zms_kv_create zms_kv_format zms_kv_mount)
}

# The ESP-IDF NVS vendor sources are C++. They are compiled with the standard and the defines of the ESP-IDF host build
# (adapters/esp_idf_nvs/CMakeLists.txt): ESP_PLATFORM and LINUX_TARGET, the host build without encryption support.
configure_esp_idf_nvs() {
    local nvs=third_party/esp-idf/components/nvs_flash/src
    VENDOR_SOURCES=("${nvs}/nvs_api.cpp" "${nvs}/nvs_cxx_api.cpp" "${nvs}/nvs_item_hash_list.cpp"
        "${nvs}/nvs_page.cpp" "${nvs}/nvs_pagemanager.cpp" "${nvs}/nvs_storage.cpp"
        "${nvs}/nvs_handle_simple.cpp" "${nvs}/nvs_handle_locked.cpp" "${nvs}/nvs_partition.cpp"
        "${nvs}/nvs_partition_lookup.cpp" "${nvs}/nvs_partition_manager.cpp" "${nvs}/nvs_types.cpp"
        "${nvs}/nvs_platform.cpp" third_party/esp-idf/components/esp_rom/linux/esp_rom_crc.c)
    PROJECT_SOURCES=(adapters/esp_idf_nvs/src/partition.c adapters/esp_idf_nvs/src/esp_idf_nvs_kv.c)
    INCLUDES=(adapters/esp_idf_nvs/compat adapters/esp_idf_nvs/include adapters/esp_idf_nvs/src
        third_party/esp-idf/components/nvs_flash/include third_party/esp-idf/components/nvs_flash/private_include
        third_party/esp-idf/components/esp_rom/include third_party/esp-idf/components/esp_common/include
        third_party/esp-idf/components/esp_partition/include)
    VENDOR_DEFINES=(ESP_PLATFORM LINUX_TARGET)
    VENDOR_C_STD=gnu17
    LINK_DRIVER=arm-none-eabi-g++
    OPERATIONS=(esp_idf_nvs_kv_put esp_idf_nvs_kv_get esp_idf_nvs_kv_remove esp_idf_nvs_kv_sync esp_idf_nvs_kv_reopen)
    ROOTS=(esp_idf_nvs_kv_as_store esp_idf_nvs_kv_create esp_idf_nvs_kv_format esp_idf_nvs_kv_mount)
}

# Prints the object file of a source, in the directory of its library.
object_path() {
    local source=$1 directory=$2
    echo "${directory}/$(basename "${source%.*}").o"
}

# Compiles one source. Vendor sources get the vendor standard and their defines; project sources get the project
# warnings. A C++ source is compiled with the C++ standard, without exceptions and RTTI.
compile_source() {
    local kind=$1 source=$2 directory=$3
    local compiler=arm-none-eabi-gcc include define
    local -a language includes=() defines=()
    for include in "${INCLUDES[@]}" "${COMMON_INCLUDES[@]}"; do
        case "${include}" in
        third_party/*) includes+=(-isystem "${include}") ;;
        *) includes+=("-I${include}") ;;
        esac
    done
    if [ "${kind}" = vendor ]; then
        language=("-std=${VENDOR_C_STD}")
        for define in "${VENDOR_DEFINES[@]}"; do
            defines+=("-D${define}")
        done
    else
        language=(-std=c11 "${WARNING_FLAGS[@]}")
    fi
    case "${source}" in
    *.cpp)
        compiler=arm-none-eabi-g++
        language=(-std=gnu++2b -fno-exceptions -fno-rtti)
        ;;
    esac
    "${compiler}" "${CROSS_FLAGS[@]}" "${language[@]}" "${includes[@]}" "${defines[@]}" \
        -c "${source}" -o "$(object_path "${source}" "${directory}")"
}

# Compiles the sources of the library and the support stubs. Returns 1 at the first failing source.
compile_library() {
    local directory=$1 log=$2 source
    : >"${log}"
    for source in "${VENDOR_SOURCES[@]}"; do
        compile_source vendor "${source}" "${directory}" >>"${log}" 2>&1 || return 1
    done
    for source in "${PROJECT_SOURCES[@]}" "${SUPPORT_SOURCES[@]}"; do
        compile_source project "${source}" "${directory}" >>"${log}" 2>&1 || return 1
    done
}

# Prints the first compiler error of a log: the line that names the file and the error.
first_error() {
    grep -m1 -E ': (fatal )?error:' "$1" || tail -n 1 "$1"
}

# Appends the record of the input file to the records, and prints it.
emit_record() {
    python3 scripts/footprint/footprint_record.py "$1" | tee -a "${RECORDS}"
}

# Sets DEEPEST_BYTES to the deepest stack of the entries, and adds the recursion cycles of the listing to
# RECURSION_CYCLES. A missing entry stops the script.
measure_stack() {
    local directory=$1 listing=$2 entries=$3 output status=0
    output=$(python3 scripts/stack-depth.py "${listing}" "${directory}" "${entries}") || status=$?
    [ "${status}" -le 1 ] || fail "stack-depth.py failed for ${entries} (exit ${status})"
    RECURSION_CYCLES=$((RECURSION_CYCLES + $(awk '$1 == "recursion_cycles" { print $2 }' <<<"${output}")))
    DEEPEST_BYTES=$(awk '$1 == "deepest_stack_bytes" { print $2 }' <<<"${output}")
}

measure_library() {
    local library=$1 directory="${BUILD}/$1"
    local source root text rodata data bss reason reason_json entries elf listing
    local stack_bytes callback_bytes=0
    local -a objects=() link_inputs=() root_flags=()
    mkdir -p "${directory}"
    reset_spec
    "configure_${library}"

    if ! compile_library "${directory}" "${directory}/build.log"; then
        reason=$(first_error "${directory}/build.log")
        reason_json=$(python3 -c 'import json,sys; print(json.dumps(sys.argv[1]))' "${reason}")
        printf '{"library": "%s", "key_bytes": %s, "value_bytes": %s, "reason": %s}\n' \
            "${library}" "${KEY_BYTES}" "${VALUE_BYTES}" "${reason_json}" >"${directory}/input.json"
        emit_record "${directory}/input.json"
        return
    fi

    for source in "${VENDOR_SOURCES[@]}" "${PROJECT_SOURCES[@]}"; do
        objects+=("$(object_path "${source}" "${directory}")")
    done
    link_inputs=("${objects[@]}")
    for source in "${SUPPORT_SOURCES[@]}"; do
        link_inputs+=("$(object_path "${source}" "${directory}")")
    done
    for root in "${ROOTS[@]}"; do
        root_flags+=("-Wl,-u,${root}")
    done
    elf="${directory}/${library}.elf"
    listing="${directory}/${library}.dis"
    "${LINK_DRIVER}" -mcpu=cortex-m3 -mthumb -specs=nosys.specs -nostartfiles -Wl,--gc-sections \
        "-Wl,-e,${ROOTS[0]}" "${root_flags[@]}" "${link_inputs[@]}" \
        -o "${elf}" >"${directory}/link.log" 2>&1 || fail "${library} does not link, see ${directory}/link.log"
    # The call graph keeps the functions that the library's own objects define, those with a line in a .su file. The C
    # library is linked for the calls that the library makes into it, but a cycle inside it is not the library's, and
    # its frames are not counted.
    arm-none-eabi-objdump -d "${elf}" >"${directory}/${library}.full.dis"
    cat "${directory}"/*.su | awk -F'\t' 'function base(name) { while (match(name, /\.(constprop|isra|part|lto_priv|cold)(\.[0-9]+)*$/)) name = substr(name, 1, RSTART - 1); return name } { count = split($1, parts, ":"); print base(parts[count]) }' \
        | sort -u >"${directory}/own-functions.txt"
    awk 'function base(name) { while (match(name, /\.(constprop|isra|part|lto_priv|cold)(\.[0-9]+)*$/)) name = substr(name, 1, RSTART - 1); return name }
        NR == FNR { own[$0] = 1; next }
        /^[0-9a-f]+ <.+>:$/ { name = $0; sub(/^[0-9a-f]+ </, "", name); sub(/>:$/, "", name); keep = (base(name) in own) }
        keep' "${directory}/own-functions.txt" "${directory}/${library}.full.dis" >"${listing}"

    entries=$(IFS=,; echo "${OPERATIONS[*]},${ROOTS[*]}")
    measure_stack "${directory}" "${listing}" "${entries}"
    stack_bytes=${DEEPEST_BYTES}
    if [ "${#CALLBACKS[@]}" -gt 0 ]; then
        measure_stack "${directory}" "${listing}" "$(IFS=,; echo "${CALLBACKS[*]}")"
        callback_bytes=${DEEPEST_BYTES}
    fi

    read -r text rodata data bss <<<"$(arm-none-eabi-size -A "${objects[@]}" | awk '$1 ~ /^\.text/ { t += $2 } $1 ~ /^\.(rodata|init_array|fini_array|preinit_array)/ { r += $2 } $1 ~ /^\.data/ { d += $2 } $1 ~ /^\.bss/ { b += $2 } END { print t + 0, r + 0, d + 0, b + 0 }')"
    printf '{"library": "%s", "key_bytes": %s, "value_bytes": %s, "measured": {"text_bytes": %s, "rodata_bytes": %s, "data_bytes": %s, "bss_bytes": %s, "stack_bytes": %s}}\n' \
        "${library}" "${KEY_BYTES}" "${VALUE_BYTES}" "${text}" "${rodata}" "${data}" "${bss}" \
        "$((stack_bytes + callback_bytes))" >"${directory}/input.json"
    emit_record "${directory}/input.json"
}

for library in "${LIBRARIES[@]}"; do
    measure_library "${library}"
done

if [ "${RECURSION_CYCLES}" -ne 0 ]; then
    fail "${RECURSION_CYCLES} recursion cycle(s) in the linked libraries"
fi
