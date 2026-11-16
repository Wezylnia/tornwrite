#!/usr/bin/env bash
# Tests the unit driver of the graded matrix: the unit list, resume, longest-first order, the job count, the
# failure exit, the second erase bound, and the merge of two unit lists with its coverage and identity
# checks. run_exploration is a stub that writes one record per call and logs its arguments. Run inside WSL.
set -u
export LC_ALL=C
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T="$REPO/build/graded-cell-jobs/unit-driver-test"
FAILS=0

# check <name> <exit status of the condition>
check() {
    if [ "$2" -eq 0 ]; then
        echo "PASS $1"
    else
        echo "FAIL $1"
        FAILS=$((FAILS + 1))
    fi
}

rm -rf "$T"
mkdir -p "$T/build/tools"
cat > "$T/build/tools/run_exploration" <<'EOF'
#!/usr/bin/env bash
# Stub explorer: logs the arguments of the unit and writes one record that depends only on them. STUB_FAIL
# names a library whose calls exit with status 2; STUB_INCOMPLETE names a library whose records stop at
# the run limit.
echo "$1 $4 $5 $6 $7 ${*:8}" >> "$STUB_LOG"
if [ "${STUB_FAIL:-}" = "$1" ]; then
    exit 2
fi
complete=true
if [ "${STUB_INCOMPLETE:-}" = "$1" ]; then
    complete=false
fi
printf '{"complete":%s,"library":"%s","seed":"%s","value_changes":"%s","words":"%s"}\n' \
    "$complete" "$1" "$4" "$5" "${*:8}" > "$3"
if [ "${STUB_DIFFER:-}" = 1 ] && [[ "$3" == *copy-b* ]]; then
    echo differs >> "$3"
fi
echo "records=1 runs=1 pruned_runs=0 violating_runs=0"
EOF
chmod +x "$T/build/tools/run_exploration"
export STUB_LOG="$T/invocations.log"

printf 'store\tcell\texit\tseconds\tsummary\n' > "$T/costs.tsv"
printf 'alpha\tbase-program\t0\t5\tx\n' >> "$T/costs.tsv"
printf 'alpha\tpreload-program\t0\t5\tx\n' >> "$T/costs.tsv"
printf 'alpha\tpreload-erase\t0\t5\tx\n' >> "$T/costs.tsv"
printf 'beta\tbase-program\t0\t100\tx\n' >> "$T/costs.tsv"
printf 'beta\tpreload-program\t0\t50\tx\n' >> "$T/costs.tsv"
printf 'beta\tpreload-erase\t0\t10\tx\n' >> "$T/costs.tsv"

DRIVER="$REPO/scripts/graded-matrix-run.sh"
MERGE="$REPO/scripts/graded-matrix-merge.sh"
UNITS="$REPO/scripts/graded-matrix-units.sh"

bash "$UNITS" "$T/costs.tsv" alpha beta > "$T/units-full.tsv"
check "the unit list has 480 units for two stores" \
    $([ "$(wc -l < "$T/units-full.tsv")" -eq 480 ]; echo $?)
awk 'NR % 40 == 1' "$T/units-full.tsv" > "$T/units-subset.tsv"
awk 'NR % 2 == 1' "$T/units-subset.tsv" > "$T/list-a.tsv"
awk 'NR % 2 == 0' "$T/units-subset.tsv" > "$T/list-b.tsv"

bash "$DRIVER" "$T/build" "$T/root-j" 1 0 "$T/list-a.tsv" > /dev/null 2>&1
check "the driver refuses a job count of zero" $([ $? -eq 2 ]; echo $?)
bash "$DRIVER" "$T/build" "$T/root-j" 1 abc "$T/list-a.tsv" > /dev/null 2>&1
check "the driver refuses a job count that is not a number" $([ $? -eq 2 ]; echo $?)

bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/list-a.tsv" > "$T/run-a.log" 2>&1
check "the driver runs list a" $?
bash "$DRIVER" "$T/build" "$T/root-b" 1 2 "$T/list-b.tsv" > "$T/run-b.log" 2>&1
check "the driver runs list b" $?

missing=0
while read -r index _; do
    [ -f "$T/root-a/units/$(printf '%07d' "$index")/done" ] || missing=$((missing + 1))
done < "$T/list-a.tsv"
check "every unit of list a has its done marker" $([ "$missing" -eq 0 ]; echo $?)

# Resume: one unit loses its done marker and leaves a partial file behind; only that unit runs again.
first=$(head -n 1 "$T/list-a.tsv" | cut -d ' ' -f 1)
unit="$T/root-a/units/$(printf '%07d' "$first")"
rm -f "$unit/done"
echo junk > "$unit/copy-a/stale.jsonl.tmp"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/list-a.tsv" > "$T/resume.log" 2>&1
check "the resumed run exits 0" $?
check "the resumed run calls the explorer once per copy for the unit only" \
    $([ "$(wc -l < "$STUB_LOG")" -eq 2 ]; echo $?)
check "the resumed unit drops its partial file" $([ ! -e "$unit/copy-a/stale.jsonl.tmp" ]; echo $?)
check "the resumed unit is done again" $([ -f "$unit/done" ]; echo $?)

# Second erase bound: an erase unit whose first bound completes also runs at the larger bound.
erase_line=$(awk '$6 == "erase"' "$T/units-full.tsv" | head -n 1)
erase_library=$(echo "$erase_line" | cut -d ' ' -f 4)
echo "$erase_line" > "$T/one-erase.tsv"
bash "$DRIVER" "$T/build" "$T/root-e" 1 1 "$T/one-erase.tsv" > /dev/null 2>&1
check "an erase unit with a complete first bound runs the second bound in both copies" \
    $([ "$(find "$T/root-e/units" -name '*dev2*.jsonl' | wc -l)" -eq 2 ]; echo $?)
rm -rf "$T/root-i"
STUB_INCOMPLETE="$erase_library" bash "$DRIVER" "$T/build" "$T/root-i" 1 1 "$T/one-erase.tsv" \
    > /dev/null 2>&1
check "an erase unit whose first bound stops at the limit does not run the second bound" \
    $([ "$(find "$T/root-i/units" -name '*dev2*.jsonl' | wc -l)" -eq 0 ]; echo $?)

# A failing explorer fails the run, and its units get no done marker.
STUB_FAIL=beta bash "$DRIVER" "$T/build" "$T/root-f" 1 1 "$T/units-subset.tsv" > "$T/run-f.log" 2>&1
check "a failing explorer makes the driver exit 1" $([ $? -eq 1 ]; echo $?)
alpha_units=$(awk '$4 == "alpha"' "$T/units-subset.tsv" | wc -l)
check "only the units of the healthy store get a done marker" \
    $([ "$(find "$T/root-f/units" -name done | wc -l)" -eq "$alpha_units" ]; echo $?)

# Identity: a unit whose copies differ gets no done marker, and the run exits 1.
rm -rf "$T/root-k"
head -n 1 "$T/list-a.tsv" > "$T/one-first.tsv"
STUB_DIFFER=1 bash "$DRIVER" "$T/build" "$T/root-k" 1 1 "$T/one-first.tsv" > /dev/null 2>&1
check "a unit whose copies differ makes the driver exit 1" $([ $? -eq 1 ]; echo $?)
check "a unit whose copies differ gets no done marker" \
    $([ ! -e "$T/root-k/units/$(printf '%07d' "$first")/done" ]; echo $?)

# Merge: the two lists cover the subset, and the output holds the records of copy a, none partial.
rm -rf "$T/out"
bash "$MERGE" "$T/units-subset.tsv" "$T/out" "$T/root-a" "$T/root-b" > "$T/merge.log" 2>&1
check "the merge of both lists exits 0" $?
mkdir -p "$T/extract"
tar -C "$T/extract" -xzf "$T/out/copy-a.tar.gz"
records=$(cd "$T/extract/copy-a" && find . -name '*.jsonl' | wc -l)
check "the manifest has one line per record" \
    $([ "$records" -eq "$(wc -l < "$T/out/manifest-sha256.txt")" ]; echo $?)
check "the merged copy a holds no partial file" \
    $([ -z "$(find "$T/extract" -name '*.tmp')" ]; echo $?)

bash "$MERGE" "$T/units-subset.tsv" "$T/out-gap" "$T/root-a" > "$T/merge-gap.log" 2>&1
gap_status=$?
check "the merge refuses a gap in the coverage" \
    $([ "$gap_status" -ne 0 ] && grep -q gap "$T/merge-gap.log"; echo $?)

bash "$MERGE" "$T/units-subset.tsv" "$T/out-overlap" "$T/root-a" "$T/root-a" "$T/root-b" \
    > "$T/merge-overlap.log" 2>&1
overlap_status=$?
check "the merge refuses an overlap in the coverage" \
    $([ "$overlap_status" -ne 0 ] && grep -q overlap "$T/merge-overlap.log"; echo $?)

# Longest first: with one job, the first unit that the explorer sees is the most expensive one.
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-c" 1 1 "$T/units-subset.tsv" > "$T/run-c.log" 2>&1
check "the driver runs the whole subset with one job" $?
check "the most expensive unit runs first" \
    $([ "$(head -n 1 "$STUB_LOG" | cut -d ' ' -f 1)" = beta ]; echo $?)

# Job count: one job and three jobs give the same record hashes and the same runs, apart from seconds.
bash "$DRIVER" "$T/build" "$T/root-d" 1 3 "$T/units-subset.tsv" > /dev/null 2>&1
check "the driver runs the whole subset with three jobs" $?
bash "$MERGE" "$T/units-subset.tsv" "$T/out-j1" "$T/root-c" > /dev/null 2>&1
bash "$MERGE" "$T/units-subset.tsv" "$T/out-j3" "$T/root-d" > /dev/null 2>&1
check "one job and three jobs give the same record hashes" \
    $(cmp -s "$T/out-j1/manifest-sha256.txt" "$T/out-j3/manifest-sha256.txt"; echo $?)
check "one job and three jobs give the same runs, apart from seconds" \
    $(cut -f1-9,11-13 "$T/out-j1/manifest-runs.tsv" > "$T/runs-j1.txt"; \
      cut -f1-9,11-13 "$T/out-j3/manifest-runs.tsv" > "$T/runs-j3.txt"; \
      cmp -s "$T/runs-j1.txt" "$T/runs-j3.txt"; echo $?)

echo "failures: $FAILS"
exit "$FAILS"
