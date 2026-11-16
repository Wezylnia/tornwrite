#!/usr/bin/env bash
# Tests the unit driver of the graded matrix: the store word, the unit list, resume, longest-first order, the
# job count, the failure exit, the second erase bound, the merge of two unit lists with its coverage and
# identity checks, and the watcher. run_exploration is a stub that writes one record per call and logs its
# arguments. Run inside WSL.
set -u
export LC_ALL=C
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T="$REPO/build/graded-cell-jobs/unit-driver-test"
. "$REPO/scripts/study-cells.sh"
FAILS=0
STORES=littlefs,flashdb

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
printf 'littlefs\tbase-program\t0\t5\tx\n' >> "$T/costs.tsv"
printf 'littlefs\tpreload-program\t0\t5\tx\n' >> "$T/costs.tsv"
printf 'littlefs\tpreload-erase\t0\t5\tx\n' >> "$T/costs.tsv"
printf 'flashdb\tbase-program\t0\t100\tx\n' >> "$T/costs.tsv"
printf 'flashdb\tpreload-program\t0\t50\tx\n' >> "$T/costs.tsv"
printf 'flashdb\tpreload-erase\t0\t10\tx\n' >> "$T/costs.tsv"

DRIVER="$REPO/scripts/graded-matrix-run.sh"
MERGE="$REPO/scripts/graded-matrix-merge.sh"
UNITS="$REPO/scripts/graded-matrix-units.sh"
WATCH="$REPO/scripts/graded-matrix-watch.sh"

bash "$UNITS" "$T/costs.tsv" littlefs flashdb > "$T/units-full.tsv"
[ "$(wc -l < "$T/units-full.tsv")" -eq 480 ]
check "the unit list has 480 units for two stores" $?
awk 'NR % 40 == 1' "$T/units-full.tsv" > "$T/units-subset.tsv"
awk 'NR % 2 == 1' "$T/units-subset.tsv" > "$T/list-a.tsv"
awk 'NR % 2 == 0' "$T/units-subset.tsv" > "$T/list-b.tsv"

# The store word: every study store is one the explorer accepts, and the study has ten of them.
[ "${#STUDY_STORES[@]}" -eq 10 ]
check "the study has ten stores" $?
accepted=0
for store in "${STUDY_STORES[@]}"; do
    if grep -qF "strcmp(library_name, \"$store\")" "$REPO/tools/scan_cli.c"; then
        accepted=$((accepted + 1))
    fi
done
[ "$accepted" -eq "${#STUDY_STORES[@]}" ]
check "the explorer accepts each of the study stores" $?

bash "$DRIVER" "$T/build" "$T/root-u" 1 1 "$T/units-subset.tsv" littlefs,nosuchstore > /dev/null 2>&1
status=$?
[ "$status" -eq 2 ]
check "the driver refuses a store that is not a study store" $?
bash "$MERGE" "$T/units-subset.tsv" "$T/out-u" nosuchstore "$T/root-u" > /dev/null 2>&1
status=$?
[ "$status" -eq 2 ]
check "the merge refuses a store that is not a study store" $?

bash "$DRIVER" "$T/build" "$T/root-j" 1 0 "$T/list-a.tsv" "$STORES" > /dev/null 2>&1
status=$?
[ "$status" -eq 2 ]
check "the driver refuses a job count of zero" $?
bash "$DRIVER" "$T/build" "$T/root-j" 1 abc "$T/list-a.tsv" "$STORES" > /dev/null 2>&1
status=$?
[ "$status" -eq 2 ]
check "the driver refuses a job count that is not a number" $?

bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/list-a.tsv" "$STORES" > "$T/run-a.log" 2>&1
check "the driver runs list a" $?
bash "$DRIVER" "$T/build" "$T/root-b" 1 2 "$T/list-b.tsv" "$STORES" > "$T/run-b.log" 2>&1
check "the driver runs list b" $?

missing=0
while read -r index _; do
    [ -f "$T/root-a/units/$(printf '%07d' "$index")/done" ] || missing=$((missing + 1))
done < "$T/list-a.tsv"
[ "$missing" -eq 0 ]
check "every unit of list a has its done marker" $?

# Resume: one unit loses its done marker and leaves a partial file behind; only that unit runs again.
first=$(head -n 1 "$T/list-a.tsv" | cut -d ' ' -f 1)
unit="$T/root-a/units/$(printf '%07d' "$first")"
rm -f "$unit/done"
echo junk > "$unit/copy-a/stale.jsonl.tmp"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/list-a.tsv" "$STORES" > "$T/resume.log" 2>&1
check "the resumed run exits 0" $?
[ "$(wc -l < "$STUB_LOG")" -eq 2 ]
check "the resumed run calls the explorer once per copy for the unit only" $?
[ ! -e "$unit/copy-a/stale.jsonl.tmp" ]
check "the resumed unit drops its partial file" $?
[ -f "$unit/done" ]
check "the resumed unit is done again" $?

# Second erase bound: an erase unit whose first bound completes also runs at the larger bound.
erase_line=$(awk '$6 == "erase"' "$T/units-full.tsv" | head -n 1)
erase_library=$(echo "$erase_line" | cut -d ' ' -f 4)
echo "$erase_line" > "$T/one-erase.tsv"
bash "$DRIVER" "$T/build" "$T/root-e" 1 1 "$T/one-erase.tsv" "$STORES" > /dev/null 2>&1
[ "$(find "$T/root-e/units" -name '*dev2*.jsonl' | wc -l)" -eq 2 ]
check "an erase unit with a complete first bound runs the second bound in both copies" $?
rm -rf "$T/root-i"
STUB_INCOMPLETE="$erase_library" bash "$DRIVER" "$T/build" "$T/root-i" 1 1 "$T/one-erase.tsv" \
    "$STORES" > /dev/null 2>&1
[ "$(find "$T/root-i/units" -name '*dev2*.jsonl' | wc -l)" -eq 0 ]
check "an erase unit whose first bound stops at the limit does not run the second bound" $?

# A failing explorer fails the run, and its units get no done marker.
STUB_FAIL=flashdb bash "$DRIVER" "$T/build" "$T/root-f" 1 1 "$T/units-subset.tsv" "$STORES" \
    > "$T/run-f.log" 2>&1
status=$?
[ "$status" -eq 1 ]
check "a failing explorer makes the driver exit 1" $?
littlefs_units=$(awk '$4 == "littlefs"' "$T/units-subset.tsv" | wc -l)
[ "$(find "$T/root-f/units" -name done | wc -l)" -eq "$littlefs_units" ]
check "only the units of the healthy store get a done marker" $?

# Identity: a unit whose copies differ gets no done marker, and the run exits 1.
rm -rf "$T/root-k"
head -n 1 "$T/list-a.tsv" > "$T/one-first.tsv"
STUB_DIFFER=1 bash "$DRIVER" "$T/build" "$T/root-k" 1 1 "$T/one-first.tsv" "$STORES" > /dev/null 2>&1
status=$?
[ "$status" -eq 1 ]
check "a unit whose copies differ makes the driver exit 1" $?
[ ! -e "$T/root-k/units/$(printf '%07d' "$first")/done" ]
check "a unit whose copies differ gets no done marker" $?

# Store word: a run names one store, and it selects, runs and merges that store's units only.
rm -rf "$T/root-s"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-s" 1 2 "$T/units-subset.tsv" littlefs > "$T/run-s.log" 2>&1
check "the driver runs the named store" $?
[ -s "$STUB_LOG" ] && ! grep -qv '^littlefs ' "$STUB_LOG"
check "the driver calls the explorer for the named store only" $?
selected=$(wc -l < "$T/root-s/selected-units.tsv")
named=$(awk '$4 == "littlefs"' "$T/root-s/selected-units.tsv" | wc -l)
[ "$selected" -eq 6 ] && [ "$named" -eq 6 ]
check "the driver selects the six units of the named store" $?
bash "$MERGE" "$T/units-subset.tsv" "$T/out-s" littlefs "$T/root-s" > "$T/merge-s.log" 2>&1
check "the merge of the named store exits 0" $?
[ "$(grep -c flashdb "$T/out-s/manifest-runs.tsv")" -eq 0 ]
check "the merge of the named store holds no other store's runs" $?

# Merge: the two lists cover the subset, and the output holds the records of copy a, none partial.
rm -rf "$T/out"
bash "$MERGE" "$T/units-subset.tsv" "$T/out" "$STORES" "$T/root-a" "$T/root-b" > "$T/merge.log" 2>&1
check "the merge of both lists exits 0" $?
mkdir -p "$T/extract"
tar -C "$T/extract" -xzf "$T/out/copy-a.tar.gz"
records=$(cd "$T/extract/copy-a" && find . -name '*.jsonl' | wc -l)
[ "$records" -eq "$(wc -l < "$T/out/manifest-sha256.txt")" ]
check "the manifest has one line per record" $?
[ -z "$(find "$T/extract" -name '*.tmp')" ]
check "the merged copy a holds no partial file" $?

bash "$MERGE" "$T/units-subset.tsv" "$T/out-gap" "$STORES" "$T/root-a" > "$T/merge-gap.log" 2>&1
gap_status=$?
[ "$gap_status" -ne 0 ] && grep -q gap "$T/merge-gap.log"
check "the merge refuses a gap in the coverage" $?

bash "$MERGE" "$T/units-subset.tsv" "$T/out-overlap" "$STORES" "$T/root-a" "$T/root-a" "$T/root-b" \
    > "$T/merge-overlap.log" 2>&1
overlap_status=$?
[ "$overlap_status" -ne 0 ] && grep -q overlap "$T/merge-overlap.log"
check "the merge refuses an overlap in the coverage" $?

# Longest first: with one job, the first unit that the explorer sees is the most expensive one.
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-c" 1 1 "$T/units-subset.tsv" "$STORES" > "$T/run-c.log" 2>&1
check "the driver runs the whole subset with one job" $?
[ "$(head -n 1 "$STUB_LOG" | cut -d ' ' -f 1)" = flashdb ]
check "the most expensive unit runs first" $?

# Job count: one job and three jobs give the same record hashes and the same runs, apart from seconds.
bash "$DRIVER" "$T/build" "$T/root-d" 1 3 "$T/units-subset.tsv" "$STORES" > /dev/null 2>&1
check "the driver runs the whole subset with three jobs" $?
bash "$MERGE" "$T/units-subset.tsv" "$T/out-j1" "$STORES" "$T/root-c" > /dev/null 2>&1
bash "$MERGE" "$T/units-subset.tsv" "$T/out-j3" "$STORES" "$T/root-d" > /dev/null 2>&1
cmp -s "$T/out-j1/manifest-sha256.txt" "$T/out-j3/manifest-sha256.txt"
check "one job and three jobs give the same record hashes" $?
cut -f1-9,11-13 "$T/out-j1/manifest-runs.tsv" > "$T/runs-j1.txt"
cut -f1-9,11-13 "$T/out-j3/manifest-runs.tsv" > "$T/runs-j3.txt"
cmp -s "$T/runs-j1.txt" "$T/runs-j3.txt"
check "one job and three jobs give the same runs, apart from seconds" $?

# Watcher: a unit that has just started is logged and not reported; a unit whose bytes have not changed for
# the stall time is reported and keeps its files; a unit whose bytes changed starts its clock again; a done
# unit is not watched.
rm -rf "$T/root-w"
mkdir -p "$T/root-w/units/0000001/copy-a"
printf 'first\n' > "$T/root-w/units/0000001/copy-a/record.jsonl"
head -n 1 "$T/units-full.tsv" > "$T/one-watch.tsv"
bash "$WATCH" "$T/root-w" "$T/one-watch.tsv" soon > /dev/null 2>&1
status=$?
[ "$status" -eq 2 ]
check "the watcher refuses a stall time that is not a whole number" $?

bash "$WATCH" "$T/root-w" "$T/one-watch.tsv" 7200 > "$T/watch-1.log" 2>&1
check "the watcher exits 0" $?
[ ! -s "$T/watch-1.log" ]
check "a unit that has just started is not reported" $?
[ "$(grep -c ' unit 1 ' "$T/root-w/watch.log")" -eq 1 ]
check "the watcher logs the started unit once" $?

bytes=$(wc -c < "$T/root-w/units/0000001/copy-a/record.jsonl")
printf '1\t%s\t%s\n' "$bytes" "$(( $(date +%s) - 10000 ))" > "$T/root-w/watch-state.tsv"
bash "$WATCH" "$T/root-w" "$T/one-watch.tsv" 7200 > "$T/watch-2.log" 2>&1
grep -q '^stalled: unit 1,' "$T/watch-2.log"
check "a unit whose bytes have not changed for the stall time is reported" $?
[ -f "$T/root-w/units/0000001/copy-a/record.jsonl" ]
check "the watcher keeps a stalled unit's files" $?

printf 'second\n' >> "$T/root-w/units/0000001/copy-a/record.jsonl"
bash "$WATCH" "$T/root-w" "$T/one-watch.tsv" 7200 > "$T/watch-3.log" 2>&1
[ ! -s "$T/watch-3.log" ]
check "a unit whose bytes changed starts its clock again" $?

touch "$T/root-w/units/0000001/done"
lines_before=$(wc -l < "$T/root-w/watch.log")
bash "$WATCH" "$T/root-w" "$T/one-watch.tsv" 0 > "$T/watch-4.log" 2>&1
[ ! -s "$T/watch-4.log" ] && [ "$(wc -l < "$T/root-w/watch.log")" -eq "$lines_before" ]
check "a done unit is not watched" $?

echo "failures: $FAILS"
exit "$FAILS"
