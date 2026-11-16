#!/usr/bin/env bash
# Tests the unit driver, the merge and the watcher of the graded matrix. The tests run in a private directory, on a
# copy of the scripts with a fixed tree commit, so they neither read nor write the checkout. run_exploration is a
# stub: it logs its arguments and the output path of each call, and writes one record that depends only on its
# arguments. Runs in bash.
set -u
export LC_ALL=C
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/graded-matrix-driver-test.XXXXXX") || exit 3
trap 'rm -rf "$T"' EXIT
. "$REPO/scripts/study-cells.sh"
FAILS=0
COMMIT=1111111111111111111111111111111111111111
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

mkdir -p "$T/tree/scripts" "$T/tree/analysis" "$T/build/tools"
cp "$REPO/scripts/study-cells.sh" "$REPO/scripts/graded-matrix-run.sh" "$REPO/scripts/graded-matrix-merge.sh" \
    "$REPO/scripts/graded-matrix-units.sh" "$REPO/scripts/graded-matrix-watch.sh" "$T/tree/scripts/"
cp "$REPO/analysis/verdicts.py" "$T/tree/analysis/"
printf '%s\n' "$COMMIT" > "$T/tree/tree-commit.txt"
DRIVER="$T/tree/scripts/graded-matrix-run.sh"
MERGE="$T/tree/scripts/graded-matrix-merge.sh"
UNITS="$T/tree/scripts/graded-matrix-units.sh"
WATCH="$T/tree/scripts/graded-matrix-watch.sh"

cat > "$T/build/tools/run_exploration" <<'EOF'
#!/usr/bin/env bash
# Stub explorer: logs its arguments and its output path, and writes one record that depends only on its arguments.
# STUB_FAIL names a library whose calls exit with status 2. STUB_INCOMPLETE names a library whose records stop at
# the run limit. STUB_VIOLATING names a library whose calls report a violating run and exit with status 1.
echo "$1 $4 $5 $6 $7 ${*:8}" >> "$STUB_LOG"
echo "$3" >> "$STUB_ORDER"
if [ "${STUB_FAIL:-}" = "$1" ]; then
    exit 2
fi
complete=true
if [ "${STUB_INCOMPLETE:-}" = "$1" ]; then
    complete=false
fi
violating=0
status=0
if [ "${STUB_VIOLATING:-}" = "$1" ]; then
    violating=1
    status=1
fi
printf '{"complete":%s,"library":"%s","seed":"%s","value_changes":"%s","words":"%s"}\n' \
    "$complete" "$1" "$4" "$5" "${*:8}" > "$3"
if [ "${STUB_DIFFER:-}" = 1 ] && [[ "$3" == *copy-b* ]]; then
    echo differs >> "$3"
fi
echo "records=1 runs=1 pruned_runs=0 violating_runs=$violating"
exit "$status"
EOF
chmod +x "$T/build/tools/run_exploration"
export STUB_LOG="$T/invocations.log" STUB_ORDER="$T/order.log"
: > "$STUB_LOG"
: > "$STUB_ORDER"

printf 'store\tcell\texit\tseconds\tsummary\n' > "$T/costs.tsv"
printf 'littlefs\tbase-program\t0\t5\tx\n' >> "$T/costs.tsv"
printf 'littlefs\tpreload-program\t0\t5\tx\n' >> "$T/costs.tsv"
printf 'littlefs\tpreload-erase\t0\t5\tx\n' >> "$T/costs.tsv"
printf 'flashdb\tbase-program\t0\t100\tx\n' >> "$T/costs.tsv"
printf 'flashdb\tpreload-program\t0\t50\tx\n' >> "$T/costs.tsv"
printf 'flashdb\tpreload-erase\t0\t10\tx\n' >> "$T/costs.tsv"

# The unit list: literal lines, the cost kinds, and a library without costs.
bash "$UNITS" "$T/costs.tsv" littlefs flashdb > "$T/units-full.tsv"
[ "$(wc -l < "$T/units-full.tsv")" -eq 480 ]
check "the unit list has 480 units for two stores" $?
sed -n '1p;26p;261p;266p;480p' "$T/units-full.tsv" > "$T/units-literal.txt"
printf '%s\n' \
    '1 5 0x20261018 littlefs base program torn-stable-vc0' \
    '26 5 0x20261018 littlefs preload erase torn-stable-vc0' \
    '261 50 0x20261018 flashdb preload program torn-stable-vc0' \
    '266 10 0x20261018 flashdb preload erase torn-stable-vc0' \
    '480 10 0x20261020 flashdb preload-collection erase unsettled-program-vc2' > "$T/units-expected.txt"
cmp -s "$T/units-literal.txt" "$T/units-expected.txt"
check "the unit list has the literal lines of the first unit, the first erase unit, two flashdb units and the last unit" $?
bash "$UNITS" "$T/costs.tsv" zms | head -n 1 > "$T/zms-first.txt"
printf '1 0 0x20261018 zms base program torn-stable-vc0\n' > "$T/zms-expected.txt"
cmp -s "$T/zms-first.txt" "$T/zms-expected.txt"
check "a library without costs gets zero seconds" $?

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

awk 'NR % 40 == 1' "$T/units-full.tsv" > "$T/units-subset.tsv"
awk 'NR % 2 == 1' "$T/units-subset.tsv" > "$T/list-a.tsv"
awk 'NR % 2 == 0' "$T/units-subset.tsv" > "$T/list-b.tsv"
head -n 1 "$T/list-a.tsv" > "$T/one-first.tsv"

# Refusals of the arguments.
for word in 'littlefs flashdb' 'littlefs,' 'littlefs,nosuchstore'; do
    bash "$DRIVER" "$T/build" "$T/root-word" 1 1 "$T/units-subset.tsv" "$word" > /dev/null 2>&1
    status=$?
    [ "$status" -eq 2 ]
    check "the driver refuses the stores word '$word'" $?
done
bash "$MERGE" "$T/units-subset.tsv" "$T/out-word" 'littlefs flashdb' "$T/root-word" > /dev/null 2>&1
status=$?
[ "$status" -eq 2 ]
check "the merge refuses a stores word with a space" $?
for jobs in 0 abc; do
    bash "$DRIVER" "$T/build" "$T/root-jobs" 1 "$jobs" "$T/list-a.tsv" "$STORES" > /dev/null 2>&1
    status=$?
    [ "$status" -eq 2 ]
    check "the driver refuses the job count '$jobs'" $?
done
cp -r "$T/tree" "$T/bare"
rm -f "$T/bare/tree-commit.txt"
bash "$T/bare/scripts/graded-matrix-run.sh" "$T/build" "$T/root-bare" 1 1 "$T/list-a.tsv" "$STORES" > /dev/null 2>&1
status=$?
[ "$status" -eq 2 ]
check "the driver refuses a tree whose commit is not known" $?

# A second driver in the same directory is refused while the first holds the lock.
mkdir -p "$T/root-lock"
exec 8> "$T/root-lock/driver.lock"
flock -n 8
bash "$DRIVER" "$T/build" "$T/root-lock" 1 1 "$T/list-a.tsv" "$STORES" > "$T/lock.log" 2>&1
status=$?
flock -u 8
exec 8>&-
[ "$status" -eq 2 ] && grep -q 'another driver' "$T/lock.log"
check "a second driver in the same directory exits 2 while the first holds the lock" $?

# The runs of both lists, the provenance, and the resume.
bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/list-a.tsv" "$STORES" > "$T/run-a.log" 2>&1
check "the driver runs list a" $?
bash "$DRIVER" "$T/build" "$T/root-b" 1 2 "$T/list-b.tsv" "$STORES" > "$T/run-b.log" 2>&1
check "the driver runs list b" $?
grep -qx "commit=$COMMIT" "$T/root-a/provenance.txt"
check "the provenance names the commit of the tree" $?
missing=0
while read -r index _; do
    [ -f "$T/root-a/units/$(printf '%07d' "$index")/done" ] || missing=$((missing + 1))
done < "$T/list-a.tsv"
[ "$missing" -eq 0 ]
check "every unit of list a has its done marker" $?
bash "$DRIVER" "$T/build" "$T/root-a" 2 1 "$T/list-a.tsv" "$STORES" > /dev/null 2>&1
status=$?
[ "$status" -eq 2 ]
check "a directory of another run limit is refused" $?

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

second=$(sed -n 2p "$T/list-a.tsv" | cut -d ' ' -f 1)
u2="$T/root-a/units/$(printf '%07d' "$second")"
echo 'an old line' > "$u2/unit-line.txt"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/list-a.tsv" "$STORES" > /dev/null 2>&1
[ "$(wc -l < "$STUB_LOG")" -eq 2 ]
check "a unit whose recorded line differs runs again alone" $?
[ "$(cat "$u2/unit-line.txt")" = "$(sed -n 2p "$T/list-a.tsv" | awk '{print $1, $3, $4, $5, $6, $7}')" ]
check "a rerun unit records the line of the list" $?

# The erase cells: the second bound runs only after a complete first bound.
erase_line=$(awk '$6 == "erase"' "$T/units-full.tsv" | head -n 1)
erase_library=$(echo "$erase_line" | cut -d ' ' -f 4)
echo "$erase_line" > "$T/one-erase.tsv"
rm -rf "$T/root-e"
bash "$DRIVER" "$T/build" "$T/root-e" 1 1 "$T/one-erase.tsv" "$STORES" > /dev/null 2>&1
[ "$(find "$T/root-e/units" -name '*dev2*.jsonl' | wc -l)" -eq 2 ]
check "an erase unit with a complete first bound runs the second bound in both copies" $?
rm -rf "$T/root-i"
STUB_INCOMPLETE="$erase_library" bash "$DRIVER" "$T/build" "$T/root-i" 1 1 "$T/one-erase.tsv" "$STORES" \
    > /dev/null 2>&1
[ "$(find "$T/root-i/units" -name '*dev2*.jsonl' | wc -l)" -eq 0 ]
check "an erase unit whose first bound stops at the limit does not run the second bound" $?

# The rerun at ten times the limit: an incomplete cell runs at 1 and then at 10 in each copy.
rm -rf "$T/root-r"
: > "$STUB_LOG"
STUB_INCOMPLETE=littlefs bash "$DRIVER" "$T/build" "$T/root-r" 1 1 "$T/one-first.tsv" littlefs > /dev/null 2>&1
[ "$(cut -d ' ' -f 4 "$STUB_LOG" | paste -sd' ' -)" = "1 10 1 10" ]
check "an incomplete cell runs once more at ten times the limit in each copy" $?
awk -F'\t' '$8 == 2 && $9 == 10 && $13 == "no"' "$T/root-r/units/0000001/unit.tsv" | wc -l | grep -qx 2
check "the manifest rows of an incomplete cell name attempt 2, limit 10 and complete no" $?

# A violating cell is a result: it runs once per copy, without the larger limit.
rm -rf "$T/root-v"
: > "$STUB_LOG"
STUB_VIOLATING=littlefs bash "$DRIVER" "$T/build" "$T/root-v" 1 1 "$T/one-first.tsv" littlefs > /dev/null 2>&1
status=$?
[ "$status" -eq 0 ]
check "a violating cell is a result: the driver exits 0" $?
[ "$(wc -l < "$STUB_LOG")" -eq 2 ]
check "a violating cell runs once per copy, without the larger limit" $?
awk -F'\t' '$8 == 1 && $9 == 1 && $13 == "yes"' "$T/root-v/units/0000001/unit.tsv" | wc -l | grep -qx 2
check "the manifest rows of a violating cell name attempt 1 and complete yes" $?

# A failing explorer fails the run, and its units get no done marker.
rm -rf "$T/root-f"
STUB_FAIL=flashdb bash "$DRIVER" "$T/build" "$T/root-f" 1 1 "$T/units-subset.tsv" "$STORES" > "$T/run-f.log" 2>&1
status=$?
[ "$status" -eq 1 ]
check "a failing explorer makes the driver exit 1" $?
littlefs_units=$(awk '$4 == "littlefs"' "$T/units-subset.tsv" | wc -l)
[ "$(find "$T/root-f/units" -name done | wc -l)" -eq "$littlefs_units" ]
check "only the units of the healthy store get a done marker" $?

# Identity: a unit whose copies differ gets no done marker, and the run exits 1.
rm -rf "$T/root-k"
STUB_DIFFER=1 bash "$DRIVER" "$T/build" "$T/root-k" 1 1 "$T/one-first.tsv" "$STORES" > /dev/null 2>&1
status=$?
[ "$status" -eq 1 ]
check "a unit whose copies differ makes the driver exit 1" $?
[ ! -e "$T/root-k/units/0000001/done" ]
check "a unit whose copies differ gets no done marker" $?

# The stores word: one store runs, and only its units are selected and logged.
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

# Longest first: with one job, the units run by cost, and by index among equal costs.
rm -rf "$T/root-c"
: > "$STUB_ORDER"
bash "$DRIVER" "$T/build" "$T/root-c" 1 1 "$T/units-subset.tsv" "$STORES" > "$T/run-c.log" 2>&1
check "the driver runs the whole subset with one job" $?
order=$(grep -o 'units/[0-9]\{7\}' "$STUB_ORDER" | sed 's#units/##' | uniq | paste -sd' ' -)
[ "$order" = "0000241 0000321 0000401 0000281 0000361 0000441 0000001 0000041 0000081 0000121 0000161 0000201" ]
check "the units run longest first, and in index order among equal costs" $?

# Job count: one job and three jobs give the same record hashes and the same runs, apart from seconds.
rm -rf "$T/root-d"
bash "$DRIVER" "$T/build" "$T/root-d" 1 3 "$T/units-subset.tsv" "$STORES" > /dev/null 2>&1
check "the driver runs the whole subset with three jobs" $?
rm -rf "$T/out-j1" "$T/out-j3"
bash "$MERGE" "$T/units-subset.tsv" "$T/out-j1" "$STORES" "$T/root-c" > "$T/merge-j1.log" 2>&1
bash "$MERGE" "$T/units-subset.tsv" "$T/out-j3" "$STORES" "$T/root-d" > "$T/merge-j3.log" 2>&1
cmp -s "$T/out-j1/manifest-sha256.txt" "$T/out-j3/manifest-sha256.txt"
check "one job and three jobs give the same record hashes" $?
cut -f1-9,11-13 "$T/out-j1/manifest-runs.tsv" > "$T/runs-j1.txt"
cut -f1-9,11-13 "$T/out-j3/manifest-runs.tsv" > "$T/runs-j3.txt"
cmp -s "$T/runs-j1.txt" "$T/runs-j3.txt"
check "one job and three jobs give the same runs, apart from seconds" $?

# Merge: both lists cover the subset, and the output holds the records of copy a, none partial.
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
gap=$?
[ "$gap" -eq 1 ] && grep -q gap "$T/merge-gap.log"
check "the merge refuses a gap in the coverage" $?
bash "$MERGE" "$T/units-subset.tsv" "$T/out-overlap" "$STORES" "$T/root-a" "$T/root-a" "$T/root-b" \
    > "$T/merge-overlap.log" 2>&1
overlap=$?
[ "$overlap" -eq 1 ] && grep -q overlap "$T/merge-overlap.log"
check "the merge refuses an overlap in the coverage" $?

# A done unit outside the selection is an extra, even with a provenance that matches.
rm -rf "$T/root-x"
mkdir -p "$T/root-x/units/0000002"
cp "$T/root-a/provenance.txt" "$T/root-x/provenance.txt"
echo '2 0x20261018 littlefs base program torn-stable-vc0' > "$T/root-x/units/0000002/unit-line.txt"
: > "$T/root-x/units/0000002/identity.log"
touch "$T/root-x/units/0000002/done"
bash "$MERGE" "$T/units-subset.tsv" "$T/out-extra" "$STORES" "$T/root-a" "$T/root-b" "$T/root-x" \
    > "$T/merge-extra.log" 2>&1
extra=$?
[ "$extra" -eq 1 ] && grep -q 'extra: units 2' "$T/merge-extra.log"
check "the merge refuses a unit that is not selected" $?

# Merge refusals of a unit with differing copies, of another commit, of another unit line, of a changed record.
rm -rf "$T/root-f2"
cp -r "$T/root-a" "$T/root-f2"
echo differs > "$T/root-f2/units/0000001/identity.log"
bash "$MERGE" "$T/units-subset.tsv" "$T/out-id" "$STORES" "$T/root-f2" "$T/root-b" > "$T/merge-id.log" 2>&1
id=$?
[ "$id" -eq 1 ]
check "the merge refuses a unit whose copies differ" $?

rm -rf "$T/root-p"
cp -r "$T/root-b" "$T/root-p"
sed -i 's/^commit=.*/commit=2222222222222222222222222222222222222222/' "$T/root-p/provenance.txt"
bash "$MERGE" "$T/units-subset.tsv" "$T/out-p" "$STORES" "$T/root-a" "$T/root-p" > "$T/merge-p.log" 2>&1
p=$?
[ "$p" -eq 1 ] && grep -q provenance "$T/merge-p.log"
check "the merge refuses roots of another commit" $?

rm -rf "$T/root-y"
cp -r "$T/root-b" "$T/root-y"
echo 'some other line' > "$T/root-y/units/0000041/unit-line.txt"
bash "$MERGE" "$T/units-subset.tsv" "$T/out-y" "$STORES" "$T/root-a" "$T/root-y" > "$T/merge-y.log" 2>&1
y=$?
[ "$y" -eq 1 ] && grep -q 'not the unit of this list' "$T/merge-y.log"
check "the merge refuses a unit whose recorded line is not the list line" $?

rm -rf "$T/root-q"
cp -r "$T/root-a" "$T/root-q"
rec=$(find "$T/root-q/units/0000001/copy-a" -name '*.jsonl' | head -n 1)
printf 'x' >> "$rec"
bash "$MERGE" "$T/units-subset.tsv" "$T/out-q" "$STORES" "$T/root-q" "$T/root-b" > "$T/merge-q.log" 2>&1
q=$?
[ "$q" -eq 1 ]
check "the merge refuses a record that changed in one copy" $?

rm -rf "$T/root-q2"
cp -r "$T/root-a" "$T/root-q2"
rec=$(find "$T/root-q2/units/0000001/copy-a" -name '*.jsonl' | head -n 1)
printf 'x' >> "$rec"
printf 'x' >> "${rec/copy-a/copy-b}"
bash "$MERGE" "$T/units-subset.tsv" "$T/out-q2" "$STORES" "$T/root-q2" "$T/root-b" > "$T/merge-q2.log" 2>&1
q2=$?
[ "$q2" -eq 1 ] && grep -q 'record hashes' "$T/merge-q2.log"
check "the merge refuses records that differ from the hashes of their runs" $?

# The watcher: a unit that has just started is logged and not reported; a unit whose bytes have not changed for the
# stall time is reported and keeps its files; a unit whose bytes changed starts its clock again; a done unit is not
# watched.
rm -rf "$T/root-w"
mkdir -p "$T/root-w/units/0000001/copy-a"
printf 'first\n' > "$T/root-w/units/0000001/copy-a/record.jsonl"
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" soon > /dev/null 2>&1
status=$?
[ "$status" -eq 2 ]
check "the watcher refuses a stall time that is not a whole number" $?
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 7200 > "$T/watch-1.log" 2>&1
check "the watcher exits 0" $?
[ ! -s "$T/watch-1.log" ]
check "a unit that has just started is not reported" $?
[ "$(grep -c ' unit 1 ' "$T/root-w/watch.log")" -eq 1 ]
check "the watcher logs the started unit once" $?
bytes=$(wc -c < "$T/root-w/units/0000001/copy-a/record.jsonl")
printf '1\t%s\t%s\n' "$bytes" "$(( $(date +%s) - 10000 ))" > "$T/root-w/watch-state.tsv"
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 7200 > "$T/watch-2.log" 2>&1
grep -q '^stalled: unit 1,' "$T/watch-2.log"
check "a unit whose bytes have not changed for the stall time is reported" $?
[ -f "$T/root-w/units/0000001/copy-a/record.jsonl" ]
check "the watcher keeps a stalled unit's files" $?
printf 'second\n' >> "$T/root-w/units/0000001/copy-a/record.jsonl"
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 7200 > "$T/watch-3.log" 2>&1
[ ! -s "$T/watch-3.log" ]
check "a unit whose bytes changed starts its clock again" $?
touch "$T/root-w/units/0000001/done"
lines_before=$(wc -l < "$T/root-w/watch.log")
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 0 > "$T/watch-4.log" 2>&1
[ ! -s "$T/watch-4.log" ] && [ "$(wc -l < "$T/root-w/watch.log")" -eq "$lines_before" ]
check "a done unit is not watched" $?

echo "failures: $FAILS"
exit "$FAILS"
