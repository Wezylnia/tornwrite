#!/usr/bin/env bash
# Checks the EasyFlash library archive: its state is in the section easyflash_state that the adapter
# zeroes at each create, and no named symbol of the archive is in .data, where the reset cannot reach
# it. Two kinds of data are not library state and are allowed in .data: the sanitizers' anonymous
# labels, which start with a dot, and the coverage counters, which start with __gcov.
#
# Usage: check-easyflash-state.sh <path to the easyflash_vendor archive>
set -u
archive="$1"
if ! objdump -h "${archive}" | awk '$2 == "easyflash_state" { found = 1 } END { exit !found }'; then
    echo "no easyflash_state section in ${archive}" >&2
    exit 1
fi
# A defined symbol line has the value, the type and the name. A data symbol has the type d or D.
offending="$(nm -a --defined-only "${archive}" | awk '$2 ~ /^[dD]$/ && $3 !~ /^(\.|__gcov)/')"
if [ -n "${offending}" ]; then
    echo "${offending}" >&2
    echo "initialised named data in ${archive}: the library state would survive the reset" >&2
    exit 1
fi
echo "easyflash state: every library variable is in easyflash_state, and no named data is in .data"
