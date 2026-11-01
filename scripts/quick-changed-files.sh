#!/usr/bin/env bash
# Lists the files that a quick run of scripts/check.sh checks: the C sources and headers that differ
# from HEAD or are new and not ignored, that still exist, and that are not in a vendored or build
# tree. Submodule changes are ignored, so the listing does not depend on the submodule links of the
# checkout. Writes the files, with a "./" prefix, to the list file given as its argument, and prints
# their number and their names. Fails, and removes the list file, when git cannot list the files.
# Usage: scripts/quick-changed-files.sh <list file>
set -u

if [ "$#" -ne 1 ]; then
    echo "usage: quick-changed-files.sh <list file>" >&2
    exit 2
fi
readonly LIST_FILE=$1
rm -f "${LIST_FILE}"

readonly DIFF_COMMAND="git -c diff.ignoreSubmodules=all diff --name-only HEAD"
if ! differing=$(${DIFF_COMMAND}); then
    echo "quick: cannot list the changed files: '${DIFF_COMMAND}' failed" >&2
    exit 1
fi
if ! untracked=$(git ls-files --others --exclude-standard); then
    echo "quick: cannot list the new files: 'git ls-files --others --exclude-standard' failed" >&2
    exit 1
fi

candidates=$(printf '%s\n%s\n' "${differing}" "${untracked}" | grep -E '\.(c|h)$' |
    grep -v -E '^(third_party|build)/' | sort -u)

: > "${LIST_FILE}"
count=0
while IFS= read -r file; do
    if [ -f "${file}" ]; then
        printf './%s\n' "${file}" >> "${LIST_FILE}"
        count=$((count + 1))
    fi
done <<< "${candidates}"

if [ "${count}" -eq 0 ]; then
    echo "quick: no changed files, so the quick steps have nothing to check"
    exit 0
fi
echo "quick: changed files: ${count}"
sed 's/^/  /' "${LIST_FILE}"
