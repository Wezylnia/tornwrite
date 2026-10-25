#!/usr/bin/env bash
# Runs TLC on the anchor commit model for one set of constants and prints one summary line.
#
# Usage: formal/run-model-check.sh <output-stem> <CONSTANT=VALUE>...
#   The stem names three files: <stem>.cfg is the generated configuration, <stem>.log is the TLC
#   output, and <stem>.work is a scratch directory that is removed after the run. The constants
#   fill the CONSTANTS block; the four invariants of the model are always checked.
#
# Environment:
#   TLA2TOOLS_JAR  path of tla2tools.jar (required)
#   JAVA           java executable (default: java)
#   TLC_WORKERS    TLC worker threads (default: 2)
#
# Exit code: the TLC exit code, 0 when every invariant holds and 12 when one is violated.

set -u

if [ "$#" -lt 2 ]; then
    echo "usage: $0 <output-stem> <CONSTANT=VALUE>..." >&2
    exit 2
fi
if [ -z "${TLA2TOOLS_JAR:-}" ]; then
    echo "set TLA2TOOLS_JAR to the path of tla2tools.jar" >&2
    exit 2
fi

java_bin="${JAVA:-java}"
workers="${TLC_WORKERS:-2}"
model_dir="$(cd "$(dirname "$0")" && pwd)"

stem_arg="$1"
shift
mkdir -p "$(dirname "$stem_arg")"
out_dir="$(cd "$(dirname "$stem_arg")" && pwd)"
name="$(basename "$stem_arg")"
cfg="$out_dir/$name.cfg"
log="$out_dir/$name.log"
work="$out_dir/$name.work"

{
    echo "SPECIFICATION Spec"
    echo "CONSTANTS"
    for assignment in "$@"; do
        echo "    ${assignment%%=*} = ${assignment#*=}"
    done
    echo "INVARIANTS"
    echo "    NoFallback"
    echo "    Idempotent"
    echo "    LatestAcked"
    echo "    UniqueSeq"
} > "$cfg"

rm -rf "$work"
mkdir -p "$work"
cp "$model_dir/anchor_commit.tla" "$work/"

start=$(date +%s)
(cd "$work" && "$java_bin" -XX:+UseParallelGC -cp "$TLA2TOOLS_JAR" tlc2.TLC \
    -workers "$workers" -metadir "$work/states" -config "$cfg" anchor_commit.tla) > "$log" 2>&1
status=$?
seconds=$(( $(date +%s) - start ))
rm -rf "$work"

outcome="$(grep -E 'Model checking completed|is violated|Finished in|states generated|distinct states|Parsing error' "$log" | tr '\n' ' ')"
echo "$name exit=$status seconds=$seconds $* :: $outcome"
echo "EXIT=$status SECONDS=$seconds" >> "$log"
exit "$status"
