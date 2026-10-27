#!/usr/bin/env bash
# Builds a Zephyr application of the repository for the native_sim board, 64-bit, with the flashkv
# module of platforms/zephyr, and runs it. The application prints the line "<name>: PASS" and exits
# with status 0 when every check holds. This script exits 0 only when both hold.
#
# Usage: platforms/zephyr/run-native-sim.sh APPLICATION NAME
#
# APPLICATION is the directory of the application, relative to the repository, and NAME the name in
# its pass line. The build uses Zephyr v4.4.2 of third_party/zephyr, the host compiler, dtc and the
# Python packages of Zephyr's build (pyelftools, PyYAML, pykwalify, jsonschema, packaging); without a
# west workspace, the module is passed in ZEPHYR_MODULES. The build goes to
# build/zephyr-native-sim/<name>, inside the repository's ignored build tree, with the output of the
# configure, the build and the run in configure.log, build.log and run.log there. The script exits 2
# without its arguments or when a tool is missing.
set -euo pipefail

[ "$#" -eq 2 ] || {
    echo "usage: run-native-sim.sh APPLICATION NAME" >&2
    exit 2
}
readonly APPLICATION=$1
readonly NAME=$2
# The simulated time after which a run that has not exited is stopped, in seconds.
readonly STOP_AT_SECONDS=60

for tool in cmake ninja gcc dtc python3; do
    command -v "${tool}" >/dev/null || {
        echo "run-native-sim.sh: ${tool} is not installed" >&2
        exit 2
    }
done

cd "$(dirname "$0")/../.."
readonly ROOT=$(pwd)
readonly BUILD="build/zephyr-native-sim/${NAME}"
readonly LOG="${BUILD}/run.log"
mkdir -p "${BUILD}"

ZEPHYR_BASE="${ROOT}/third_party/zephyr" ZEPHYR_TOOLCHAIN_VARIANT=host \
    cmake -G Ninja -B "${BUILD}" -S "${APPLICATION}" -DBOARD=native_sim/native/64 \
    -DZEPHYR_MODULES="${ROOT}/platforms/zephyr" -DPython3_EXECUTABLE="$(command -v python3)" \
    >"${BUILD}/configure.log" 2>&1 || {
    cat "${BUILD}/configure.log" >&2
    echo "${NAME} on native_sim: FAIL (configure)" >&2
    exit 1
}
ninja -C "${BUILD}" >"${BUILD}/build.log" 2>&1 || {
    cat "${BUILD}/build.log" >&2
    echo "${NAME} on native_sim: FAIL (build)" >&2
    exit 1
}

# The simulated flash lives in RAM and starts erased, so a run leaves no file and does not depend on an
# earlier run.
set +e
"${BUILD}/zephyr/zephyr.exe" -stop_at="${STOP_AT_SECONDS}" -flash_in_ram >"${LOG}" 2>&1
status=$?
set -e
cat "${LOG}"
if grep -q -x "${NAME}: PASS" "${LOG}" && [ "${status}" -eq 0 ]; then
    echo "${NAME} on native_sim: PASS"
    exit 0
fi
echo "${NAME} on native_sim: FAIL (status ${status})" >&2
exit 1
