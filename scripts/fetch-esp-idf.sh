#!/usr/bin/env bash
# Checks out the ESP-IDF submodule, third_party/esp-idf, at the commit that HEAD records for it. The
# clone is shallow and blob-filtered, and its sparse checkout holds only the paths that the host build
# of the NVS component and the ESP32 FreeRTOS port read, which docs/third-party.md lists. The submodule's update mode is `none`
# in .gitmodules, so `git submodule update` leaves it alone, also with --recursive; this script is
# the way to check it out, in CI and in a working tree. Running it again moves the checkout to the
# recorded commit and changes nothing else.
#
# Usage: bash scripts/fetch-esp-idf.sh
set -euo pipefail

cd "$(dirname "$0")/.."

readonly SUBMODULE=third_party/esp-idf
readonly SPARSE_PATHS=(
    /LICENSE
    /components/nvs_flash/
    /components/esp_common/include/esp_attr.h
    /components/esp_common/include/esp_bit_defs.h
    /components/esp_common/include/esp_compiler.h
    /components/esp_common/include/esp_err.h
    /components/esp_partition/include/esp_partition.h
    /components/esp_rom/include/esp_rom_crc.h
    /components/esp_rom/linux/esp_rom_crc.c
    /components/freertos/FreeRTOS-Kernel/
    /components/freertos/config/
    /components/freertos/esp_additions/
    /components/freertos/port_common.c
    /components/freertos/port_systick.c
    /components/freertos/port_systick.h
    /components/xtensa/include/
    /components/xtensa/esp32/include/
    /components/xtensa/xtensa_context.S
    /components/xtensa/xtensa_vectors.S
    /components/xtensa/xtensa_intr.c
    /components/xtensa/xtensa_intr_asm.S
    /components/xtensa/xtensa_loadstore_handler.S
    /components/soc/esp32/include/soc/soc_caps.h
    /components/esp_system/include/esp_private/crosscore_int.h
    /components/esp_system/include/esp_private/esp_int_wdt.h
    /components/esp_common/include/esp_assert.h
    /components/esp_common/include/esp_macros.h
)

url=$(git config -f .gitmodules --get "submodule.${SUBMODULE}.url")
commit=$(git rev-parse "HEAD:${SUBMODULE}")

if [ ! -e "${SUBMODULE}/.git" ]; then
    git init --quiet "${SUBMODULE}"
    git -C "${SUBMODULE}" remote add origin "${url}"
fi
# The sources keep their upstream line endings on every platform.
git -C "${SUBMODULE}" config core.autocrlf false
git -C "${SUBMODULE}" config core.sparseCheckout true
git -C "${SUBMODULE}" config core.sparseCheckoutCone false
sparse_file=$(git -C "${SUBMODULE}" rev-parse --path-format=absolute --git-path info/sparse-checkout)
mkdir -p "$(dirname "${sparse_file}")"
printf '%s\n' "${SPARSE_PATHS[@]}" >"${sparse_file}"
git -C "${SUBMODULE}" fetch --quiet --depth 1 --filter=blob:none origin "${commit}"
git -C "${SUBMODULE}" checkout --quiet --detach "${commit}"
echo "${SUBMODULE}: $(git -C "${SUBMODULE}" rev-parse HEAD)"
