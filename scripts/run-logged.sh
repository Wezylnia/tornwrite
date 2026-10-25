#!/usr/bin/env bash
# Runs a command with its output in a log file, and ends the log with a line "EXIT=<code>
# SECONDS=<n>", the exit status of the command and its wall time. The log is created at the start.
# Every background job of the project runs through this script, so its result is read from its log.
# Usage: scripts/run-logged.sh <log file> -- <command> [<argument>...]
set -u

if [ "$#" -lt 3 ] || [ "$2" != "--" ]; then
    echo "usage: run-logged.sh <log file> -- <command> [<argument>...]" >&2
    exit 2
fi
readonly LOG=$1
shift 2

start=$(date +%s)
"$@" > "${LOG}" 2>&1
code=$?
end=$(date +%s)
echo "EXIT=${code} SECONDS=$((end - start))" >> "${LOG}"
exit "${code}"
