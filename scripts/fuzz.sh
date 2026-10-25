#!/usr/bin/env bash
# Fuzzes the engine with corrupted flash images. The libFuzzer target open_image_fuzz turns each
# input into the image of a four-sector RAM NOR device, opens it, reads, writes and closes the
# store, and opens it again; a memory error, an undefined behaviour or an acknowledged put that
# the next open does not find ends the run with a crash input.
#
# Usage: scripts/fuzz.sh <seconds> <corpus directory>
#
# The corpus directory must be outside the repository. The script builds the fuzz preset (Clang),
# writes the seed images of the run into the corpus directory, and fuzzes for the given number of
# seconds on the corpus, which libFuzzer extends with the inputs that reach new code. A crash input
# goes to <corpus directory>-crashes. Prints the size of the corpus and the crash inputs. Exits 0
# when the run found no crash and with libFuzzer's status 77 when it did.
set -euo pipefail

readonly PRESET=fuzz
# The size of the flash image, in bytes: five sectors of 4096 bytes.
readonly MAX_INPUT_BYTES=20480
# libFuzzer's exit status for a crash.
readonly CRASH_STATUS=77
# A run that takes longer than this many seconds is a crash.
readonly RUN_TIMEOUT_SECONDS=10

die() {
    echo "fuzz.sh: $*" >&2
    exit 2
}

if [ "$#" -ne 2 ]; then
    die "usage: scripts/fuzz.sh <seconds> <corpus directory>"
fi
readonly SECONDS_TO_RUN=$1
readonly CORPUS_ARGUMENT=$2
[[ ${SECONDS_TO_RUN} =~ ^[1-9][0-9]*$ ]] ||
    die "the seconds must be a positive decimal number: ${SECONDS_TO_RUN}"

# The corpus directory is resolved before the script changes directory, and is created only when it
# is outside the repository.
CORPUS=$(realpath -m -- "${CORPUS_ARGUMENT}")
readonly CORPUS
readonly CRASHES="${CORPUS}-crashes"
cd "$(dirname "$0")/.."
REPOSITORY=$(pwd -P)
readonly REPOSITORY
case "${CORPUS}/" in
"${REPOSITORY}/"*) die "the corpus directory is inside the repository: ${CORPUS}" ;;
esac
mkdir -p "${CORPUS}" "${CRASHES}"

cmake --preset "${PRESET}" >/dev/null
cmake --build --preset "${PRESET}" >/dev/null
"build/${PRESET}/tests/write_open_image_seeds" "${CORPUS}"

status=0
ASAN_OPTIONS=abort_on_error=0:detect_leaks=1 "build/${PRESET}/tests/open_image_fuzz" \
    -max_len="${MAX_INPUT_BYTES}" -max_total_time="${SECONDS_TO_RUN}" \
    -timeout="${RUN_TIMEOUT_SECONDS}" -error_exitcode="${CRASH_STATUS}" -print_final_stats=1 \
    -artifact_prefix="${CRASHES}/" "${CORPUS}" || status=$?

echo "corpus files: $(find "${CORPUS}" -type f | wc -l)"
echo "corpus bytes: $(find "${CORPUS}" -type f -printf '%s\n' | awk '{ total += $1 } END { print total + 0 }')"
echo "crash inputs: $(find "${CRASHES}" -type f | wc -l)"
exit "${status}"
