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

# expect_status <exit status> <name> <command...>: runs the command with its output in last.log and checks its status.
expect_status() {
    local want="$1" name="$2" status
    shift 2
    "$@" > "$T/last.log" 2>&1
    status=$?
    [ "$status" -eq "$want" ]
    check "$name" $?
}

# done_units <root>: prints the indexes of the units with a done marker, in index order.
done_units() {
    find "$1/units" -name done | sed 's#.*/units/##; s#/done##' | sort | paste -sd' ' -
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
# A status=<file> word and a progress=<file> word each name a file that receives one line; neither word is part of
# the record.
# STUB_FAIL names a library whose calls exit with status 2. STUB_INCOMPLETE names a library whose records stop at
# the run limit. STUB_VIOLATING names a library whose calls report a violating run and exit with status 1.
# STUB_INCOMPLETE_SECOND_BOUND names a library whose calls at the second erase bound stop at their run limit.
echo "$1 $4 $5 $6 $7 ${*:8}" >> "$STUB_LOG"
echo "$3" >> "$STUB_ORDER"
if [ "${STUB_FAIL:-}" = "$1" ]; then
    exit 2
fi
complete=true
if [ "${STUB_INCOMPLETE:-}" = "$1" ]; then
    complete=false
fi
if [ "${STUB_INCOMPLETE_SECOND_BOUND:-}" = "$1" ] && [[ "${*:8}" == *"erase-deviations 2"* ]]; then
    complete=false
fi
violating=0
status=0
if [ "${STUB_VIOLATING:-}" = "$1" ]; then
    violating=1
    status=1
fi
words=""
for word in "${@:8}"; do
    case "$word" in
        status=*) printf 'case=1 cases=1 cut=%s runs=1 violating_runs=%s total_runs=1\n' "$5" "$violating" > "${word#status=}" ;;
        progress=*) printf 'case=1 cases=1 cut=%s runs=1 violating_runs=%s ended=1\n' "$5" "$violating" > "${word#progress=}" ;;
        *) words="${words:+$words }$word" ;;
    esac
done
printf '{"complete":%s,"library":"%s","seed":"%s","value_changes":"%s","words":"%s"}\n' \
    "$complete" "$1" "$4" "$5" "$words" > "$3"
if [ "${STUB_DIFFER:-}" = 1 ] && [[ "$3" == *copy-b* ]]; then
    echo differs >> "$3"
fi
echo "records=1 runs=1 pruned_runs=0 violating_runs=$violating"
exit "$status"
EOF
chmod +x "$T/build/tools/run_exploration"

# The plan finder is a stub too: it logs its arguments and reports a plan that depends only on its seed.
cat > "$T/build/tools/find_preload_plan" <<'EOF'
#!/usr/bin/env bash
# Stub plan finder: logs its arguments, and reports the plan of its seed. STUB_PLAN_FAIL names a seed whose search
# exits with status 2 and prints nothing.
echo "$1 $2 $3 ${*:4}" >> "$STUB_PLAN_LOG"
if [ "${STUB_PLAN_FAIL:-}" = "$3" ]; then
    exit 2
fi
case "$3" in
    0x20261018) echo "reached=1 filler_put_count=1167" ;;
    0x20261019) echo "reached=1 filler_put_count=1201" ;;
    *) echo "reached=0 filler_put_count=0" ;;
esac
EOF
chmod +x "$T/build/tools/find_preload_plan"
export STUB_PLAN_LOG="$T/plan-calls.log"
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

# The run list: every fortieth unit, six of littlefs (indexes 1 to 201) and six of flashdb (indexes 241 to 441).
# The other list holds eleven of those units, so its checksum differs.
awk 'NR % 40 == 1' "$T/units-full.tsv" > "$T/units-subset.tsv"
[ "$(wc -l < "$T/units-subset.tsv")" -eq 12 ]
check "the run list has twelve units" $?
head -n 11 "$T/units-subset.tsv" > "$T/units-other.tsv"
head -n 1 "$T/units-subset.tsv" > "$T/one-first.tsv"

# Refusals of the arguments.
for word in 'littlefs flashdb' 'littlefs,' 'littlefs,nosuchstore'; do
    expect_status 2 "the driver refuses the stores word '$word'" \
        bash "$DRIVER" "$T/build" "$T/root-word" 1 1 "$T/units-subset.tsv" "$word"
done
expect_status 2 "the merge refuses a stores word with a space" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-word" 'littlefs flashdb' "$T/root-word"
for jobs in 0 abc; do
    expect_status 2 "the driver refuses the job count '$jobs'" \
        bash "$DRIVER" "$T/build" "$T/root-jobs" 1 "$jobs" "$T/units-subset.tsv" "$STORES"
done
cp -r "$T/tree" "$T/bare"
rm -f "$T/bare/tree-commit.txt"
expect_status 2 "the driver refuses a tree whose commit is not known" \
    bash "$T/bare/scripts/graded-matrix-run.sh" "$T/build" "$T/root-bare" 1 1 "$T/units-subset.tsv" "$STORES"

# A second driver in the same directory is refused while the first holds the lock.
mkdir -p "$T/root-lock"
exec 8> "$T/root-lock/driver.lock"
flock -n 8
expect_status 2 "a second driver in the same directory exits 2 while the first holds the lock" \
    bash "$DRIVER" "$T/build" "$T/root-lock" 1 1 "$T/units-subset.tsv" "$STORES"
grep -q 'another driver' "$T/last.log"
check "the second driver names the lock it found taken" $?
flock -u 8
exec 8>&-

# The runs: littlefs in root a and flashdb in root b, both from the run list.
bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/units-subset.tsv" littlefs > "$T/run-a.log" 2>&1
check "the driver runs the littlefs units" $?
bash "$DRIVER" "$T/build" "$T/root-b" 1 2 "$T/units-subset.tsv" flashdb > "$T/run-b.log" 2>&1
check "the driver runs the flashdb units" $?
PROV="$T/root-a/provenance.txt"
grep -qx "commit=$COMMIT" "$PROV" \
    && grep -qx "tool_sha256=$(sha256sum "$T/build/tools/run_exploration" | cut -d ' ' -f 1)" "$PROV" \
    && grep -qx 'run_limit=1' "$PROV" \
    && grep -qx "unit_list_sha256=$(sha256sum "$T/units-subset.tsv" | cut -d ' ' -f 1)" "$PROV" \
    && grep -qx 'stores=littlefs' "$PROV" && grep -qx 'jobs=2' "$PROV" \
    && grep -qx 'erase_second_bound=single-run-at-limit-100000' "$PROV" \
    && grep -qx "copy_b_seed=$STUDY_CAMPAIGN_SEED" "$PROV"
check "the provenance names the commit, the explorer, the run limit, the unit list, the stores, the job count and both copy rules" $?
cmp -s "$T/root-a/tool/run_exploration" "$T/build/tools/run_exploration"
check "the driver copies the explorer beside the output" $?
cmp -s "$T/root-a/tool/find_preload_plan" "$T/build/tools/find_preload_plan"
check "the driver copies the plan finder beside the output" $?
grep -qx "plan_finder_sha256=$(sha256sum "$T/build/tools/find_preload_plan" | cut -d ' ' -f 1)" "$PROV"
check "the provenance names the plan finder" $?
[ "$(done_units "$T/root-a")" = "0000001 0000041 0000081 0000121 0000161 0000201" ]
check "root a holds the done markers of the six littlefs units" $?
[ "$(done_units "$T/root-b")" = "0000241 0000281 0000321 0000361 0000401 0000441" ]
check "root b holds the done markers of the six flashdb units" $?

# A resume with another run limit, job count, store word, unit list or explorer is refused, and writes nothing.
mkdir -p "$T/build2/tools"
cp "$T/build/tools/run_exploration" "$T/build/tools/find_preload_plan" "$T/build2/tools/"
echo '# another build' >> "$T/build2/tools/run_exploration"
expect_status 2 "a directory of another run limit is refused" \
    bash "$DRIVER" "$T/build" "$T/root-a" 2 2 "$T/units-subset.tsv" littlefs
expect_status 2 "a directory of another job count is refused" \
    bash "$DRIVER" "$T/build" "$T/root-a" 1 3 "$T/units-subset.tsv" littlefs
expect_status 2 "a directory of another store word is refused" \
    bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/units-subset.tsv" flashdb
expect_status 2 "a directory of another unit list is refused" \
    bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/units-other.tsv" littlefs
expect_status 2 "a directory of another explorer build is refused" \
    bash "$DRIVER" "$T/build2" "$T/root-a" 1 2 "$T/units-subset.tsv" littlefs
rm -rf "$T/root-tc"
cp -r "$T/root-a" "$T/root-tc"
echo '# changed copy' >> "$T/root-tc/tool/run_exploration"
expect_status 2 "a directory whose explorer copy differs from its provenance is refused" \
    bash "$DRIVER" "$T/build" "$T/root-tc" 1 2 "$T/units-subset.tsv" littlefs
mkdir -p "$T/build4/tools" "$T/build5/tools"
cp "$T/build/tools/run_exploration" "$T/build/tools/find_preload_plan" "$T/build4/tools/"
echo '# another finder build' >> "$T/build4/tools/find_preload_plan"
expect_status 2 "a directory of another plan finder build is refused" \
    bash "$DRIVER" "$T/build4" "$T/root-a" 1 2 "$T/units-subset.tsv" littlefs
rm -rf "$T/root-fc"
cp -r "$T/root-a" "$T/root-fc"
echo '# changed copy' >> "$T/root-fc/tool/find_preload_plan"
expect_status 2 "a directory whose plan finder copy differs from its provenance is refused" \
    bash "$DRIVER" "$T/build" "$T/root-fc" 1 2 "$T/units-subset.tsv" littlefs
cp "$T/build/tools/run_exploration" "$T/build5/tools/"
expect_status 2 "a build without a plan finder is refused" \
    bash "$DRIVER" "$T/build5" "$T/root-nf" 1 2 "$T/units-subset.tsv" littlefs
grep -q 'no plan finder' "$T/last.log"
check "the missing plan finder is named" $?

# The resume: a unit without its done marker runs again, drops its partial file, and the done units do not run.
first=1
unit="$T/root-a/units/$(printf '%07d' "$first")"
rm -f "$unit/done"
echo junk > "$unit/copy-a/stale.jsonl.tmp"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/units-subset.tsv" littlefs > "$T/resume.log" 2>&1
check "the resumed run exits 0" $?
[ "$(wc -l < "$STUB_LOG")" -eq 2 ]
check "the resumed run calls the explorer once per copy for the unit only" $?
[ ! -e "$unit/copy-a/stale.jsonl.tmp" ]
check "the resumed unit drops its partial file" $?
[ -f "$unit/done" ]
check "the resumed unit is done again" $?

# A unit whose recorded line differs from its list line runs again alone, and records the list line.
second=41
u2="$T/root-a/units/$(printf '%07d' "$second")"
echo 'an old line' > "$u2/unit-line.txt"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-a" 1 2 "$T/units-subset.tsv" littlefs > /dev/null 2>&1
[ "$(wc -l < "$STUB_LOG")" -eq 2 ]
check "a unit whose recorded line differs runs again alone" $?
[ "$(cat "$u2/unit-line.txt")" = "$(awk '$1 == 41 {print $1, $3, $4, $5, $6, $7}' "$T/units-subset.tsv")" ]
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

# Point 1: the second erase bound runs once per copy at the run limit of 100000, with no rerun at ten times; the first
# erase bound keeps its rerun at ten times; an incomplete second bound is recorded as incomplete.
rm -rf "$T/root-e2"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-e2" 1 1 "$T/one-erase.tsv" "$STORES" > /dev/null 2>&1
[ "$(awk '/erase-deviations 2/ {print $4}' "$STUB_LOG" | paste -sd' ' -)" = "100000 100000" ]
check "the second erase bound runs once per copy at the run limit of 100000" $?
[ "$(awk '/erase-deviations 1/ {print $4}' "$STUB_LOG" | paste -sd' ' -)" = "1 1" ]
check "the first erase bound of a complete cell runs once per copy at the run limit" $?
rm -rf "$T/root-e3"
: > "$STUB_LOG"
STUB_INCOMPLETE_SECOND_BOUND=littlefs bash "$DRIVER" "$T/build" "$T/root-e3" 1 1 "$T/one-erase.tsv" littlefs \
    > /dev/null 2>&1
[ "$(awk '/erase-deviations 2/ {print $4}' "$STUB_LOG" | paste -sd' ' -)" = "100000 100000" ]
check "an incomplete second erase bound runs once per copy, with no rerun at ten times" $?
awk -F'\t' '$7 == 2 && $8 == 1 && $9 == 100000 && $13 == "no"' "$T/root-e3/units/0000026/unit.tsv" | wc -l | grep -qx 2
check "the manifest rows of an incomplete second erase bound name attempt 1, limit 100000 and complete no" $?
rm -rf "$T/root-e4"
: > "$STUB_LOG"
STUB_INCOMPLETE=littlefs bash "$DRIVER" "$T/build" "$T/root-e4" 1 1 "$T/one-erase.tsv" littlefs > /dev/null 2>&1
[ "$(awk '/erase-deviations 1/ {print $4}' "$STUB_LOG" | paste -sd' ' -)" = "1 10 1 10" ]
check "an incomplete first erase bound reruns at ten times in each copy" $?

# The rerun at ten times the limit: an incomplete cell runs at 1 and then at 10 in each copy.
rm -rf "$T/root-r"
: > "$STUB_LOG"
STUB_INCOMPLETE=littlefs bash "$DRIVER" "$T/build" "$T/root-r" 1 1 "$T/one-first.tsv" littlefs > /dev/null 2>&1
[ "$(cut -d ' ' -f 4 "$STUB_LOG" | paste -sd' ' -)" = "1 10 1 10" ]
check "an incomplete cell runs once more at ten times the limit in each copy" $?
awk -F'\t' '$8 == 2 && $9 == 10 && $13 == "no"' "$T/root-r/units/0000001/unit.tsv" | wc -l | grep -qx 2
check "the manifest rows of an incomplete cell name attempt 2, limit 10 and complete no" $?

# Point 2: only the units of the campaign seed run copy b and the identity check. A unit of another seed runs copy a
# alone, and the merge refuses a second copy for such a unit.
awk '$1 == 81' "$T/units-full.tsv" > "$T/one-seed-19.tsv"
[ "$(cut -d ' ' -f 3 "$T/one-seed-19.tsv")" = "0x20261019" ]
check "unit 81 is a unit of seed 0x20261019" $?
rm -rf "$T/root-s19"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-s19" 1 1 "$T/one-seed-19.tsv" littlefs > /dev/null 2>&1
check "the driver runs a unit of another seed" $?
[ "$(wc -l < "$STUB_LOG")" -eq 1 ]
check "a unit of another seed calls the explorer once, for copy a" $?
[ ! -e "$T/root-s19/units/0000081/copy-b" ] && [ ! -e "$T/root-s19/units/0000081/identity.log" ] \
    && [ -f "$T/root-s19/units/0000081/done" ]
check "a unit of another seed has no copy b and no identity check, and is done" $?
[ "$(cut -f1 "$T/root-s19/units/0000081/unit.tsv" | sort -u)" = "copy-a" ]
check "the manifest rows of a unit of another seed are copy a only" $?
bash "$MERGE" "$T/one-seed-19.tsv" "$T/out-s19" littlefs "$T/root-s19" > "$T/merge-s19.log" 2>&1
check "the merge accepts a unit of another seed with copy a only" $?
rm -rf "$T/root-s19b"
cp -r "$T/root-s19" "$T/root-s19b"
mkdir -p "$T/root-s19b/units/0000081/copy-b"
echo 'extra' > "$T/root-s19b/units/0000081/copy-b/extra.jsonl"
expect_status 1 "the merge refuses a second copy for a unit of another seed" \
    bash "$MERGE" "$T/one-seed-19.tsv" "$T/out-s19b" littlefs "$T/root-s19b"
grep -q 'second copy' "$T/last.log"
check "the second copy of another seed is named" $?

# Provenance: a root made under the old rules, without the two rule lines, is refused by the driver and the merge.
rm -rf "$T/root-old"
cp -r "$T/root-a" "$T/root-old"
sed -i '/^erase_second_bound=/d;/^copy_b_seed=/d' "$T/root-old/provenance.txt"
expect_status 2 "a root made under the old rules is refused by the driver" \
    bash "$DRIVER" "$T/build" "$T/root-old" 1 2 "$T/units-subset.tsv" littlefs
expect_status 1 "a root made under the old rules is refused by the merge" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-old" "$STORES" "$T/root-old" "$T/root-b"
grep -q provenance "$T/last.log"
check "the merge names the provenance difference of the old rules" $?

# flashdb's second erase bound runs only on the units of seed 0x20261019, in copy a. On its other seeds
# it stops at the first bound, and the manifest row of the skipped bound says not-run. A flashdb root names the rule
# in its provenance, and a root names it only when its stores word names flashdb.
awk '$1 == 266' "$T/units-full.tsv" > "$T/one-flashdb-campaign.tsv"
awk '$1 == 480' "$T/units-full.tsv" > "$T/one-flashdb-other.tsv"
awk '$3 == "0x20261019" && $4 == "flashdb" && $6 == "erase"' "$T/units-full.tsv" | head -n 1 > "$T/one-flashdb-19.tsv"
[ "$(cut -d ' ' -f 3,4,6 "$T/one-flashdb-campaign.tsv")" = "0x20261018 flashdb erase" ] \
    && [ "$(cut -d ' ' -f 3,4,6 "$T/one-flashdb-other.tsv")" = "0x20261020 flashdb erase" ] \
    && [ "$(cut -d ' ' -f 3,4,6 "$T/one-flashdb-19.tsv")" = "0x20261019 flashdb erase" ]
check "the units of the flashdb tests are a flashdb erase unit of each seed" $?

rm -rf "$T/root-f18"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-f18" 1 1 "$T/one-flashdb-campaign.tsv" flashdb > "$T/run-f18.log" 2>&1
check "the driver runs a flashdb erase unit of the campaign seed" $?
[ "$(awk '/erase-deviations 2/' "$STUB_LOG" | wc -l)" -eq 0 ]
check "a flashdb erase unit of the campaign seed runs no second erase bound" $?
[ "$(awk '/erase-deviations 1/' "$STUB_LOG" | wc -l)" -eq 2 ]
check "a flashdb erase unit of the campaign seed runs the first bound once per copy" $?
[ "$(awk -F'\t' '$7 == 2 && $13 == "not-run"' "$T/root-f18/units/0000266/unit.tsv" | wc -l)" -eq 2 ]
check "the manifest rows of the skipped second bound name not-run in each copy" $?

rm -rf "$T/root-f20"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-f20" 1 1 "$T/one-flashdb-other.tsv" flashdb > "$T/run-f20.log" 2>&1
check "the driver runs a flashdb erase unit of another seed" $?
[ "$(awk '/erase-deviations 2/' "$STUB_LOG" | wc -l)" -eq 0 ]
check "a flashdb erase unit of another seed runs no second erase bound" $?
[ "$(awk -F'\t' '$7 == 2 && $13 == "not-run"' "$T/root-f20/units/0000480/unit.tsv" | wc -l)" -eq 1 ]
check "the manifest row of the skipped second bound of another seed names not-run" $?

u19=$(printf '%07d' "$(cut -d ' ' -f 1 "$T/one-flashdb-19.tsv")")
rm -rf "$T/root-f19"
: > "$STUB_LOG"
bash "$DRIVER" "$T/build" "$T/root-f19" 1 1 "$T/one-flashdb-19.tsv" flashdb > "$T/run-f19.log" 2>&1
check "the driver runs a flashdb erase unit of seed 0x20261019" $?
[ "$(awk '/erase-deviations 2/ {print $4}' "$STUB_LOG" | paste -sd' ' -)" = "100000" ]
check "a flashdb erase unit of seed 0x20261019 runs the second erase bound once, at the run limit of 100000" $?
[ ! -e "$T/root-f19/units/$u19/copy-b" ] \
    && [ "$(awk -F'\t' '$7 == 2 {print $1}' "$T/root-f19/units/$u19/unit.tsv" | paste -sd' ' -)" = "copy-a" ]
check "a flashdb erase unit of seed 0x20261019 runs the second erase bound in copy a only" $?

grep -qx 'flashdb_second_erase_bound_seed=0x20261019' "$T/root-b/provenance.txt"
check "the provenance of a root with flashdb names the second erase bound rule" $?
! grep -q '^flashdb_second_erase_bound_seed=' "$T/root-a/provenance.txt"
check "the provenance of a root without flashdb has no second erase bound rule" $?

rm -rf "$T/root-fold"
cp -r "$T/root-b" "$T/root-fold"
sed -i '/^flashdb_second_erase_bound_seed=/d' "$T/root-fold/provenance.txt"
expect_status 2 "a flashdb root made without the second erase bound rule is refused by the driver" \
    bash "$DRIVER" "$T/build" "$T/root-fold" 1 2 "$T/units-subset.tsv" flashdb
expect_status 1 "a flashdb root made without the second erase bound rule is refused by the merge" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-fold" flashdb "$T/root-fold"
grep -q 'second erase bound' "$T/last.log"
check "the merge names the second erase bound rule of the flashdb root" $?

rm -rf "$T/root-lrule"
cp -r "$T/root-a" "$T/root-lrule"
echo 'flashdb_second_erase_bound_seed=0x20261019' >> "$T/root-lrule/provenance.txt"
expect_status 2 "a littlefs root that carries the flashdb rule is refused by the driver" \
    bash "$DRIVER" "$T/build" "$T/root-lrule" 1 2 "$T/units-subset.tsv" littlefs
expect_status 1 "a littlefs root that carries the flashdb rule is refused by the merge" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-lrule" littlefs "$T/root-lrule"
grep -q 'second erase bound' "$T/last.log"
check "the merge names the flashdb rule that the littlefs root carries" $?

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
[ "$(done_units "$T/root-f")" = "0000001 0000041 0000081 0000121 0000161 0000201" ]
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
check "the driver runs the whole run list with one job" $?
order=$(grep -o 'units/[0-9]\{7\}' "$STUB_ORDER" | sed 's#units/##' | uniq | paste -sd' ' -)
[ "$order" = "0000241 0000321 0000401 0000281 0000361 0000441 0000001 0000041 0000081 0000121 0000161 0000201" ]
check "the units run longest first, and in index order among equal costs" $?

# Job count: one job and three jobs give the same record hashes and the same runs, apart from seconds.
rm -rf "$T/root-d"
bash "$DRIVER" "$T/build" "$T/root-d" 1 3 "$T/units-subset.tsv" "$STORES" > /dev/null 2>&1
check "the driver runs the whole run list with three jobs" $?
rm -rf "$T/out-j1" "$T/out-j3"
bash "$MERGE" "$T/units-subset.tsv" "$T/out-j1" "$STORES" "$T/root-c" > "$T/merge-j1.log" 2>&1
bash "$MERGE" "$T/units-subset.tsv" "$T/out-j3" "$STORES" "$T/root-d" > "$T/merge-j3.log" 2>&1
cmp -s "$T/out-j1/manifest-sha256.txt" "$T/out-j3/manifest-sha256.txt"
check "one job and three jobs give the same record hashes" $?
cut -f1-9,11-13 "$T/out-j1/manifest-runs.tsv" > "$T/runs-j1.txt"
cut -f1-9,11-13 "$T/out-j3/manifest-runs.tsv" > "$T/runs-j3.txt"
cmp -s "$T/runs-j1.txt" "$T/runs-j3.txt"
check "one job and three jobs give the same runs, apart from seconds" $?

# Merge: both roots cover the run list, and the output holds the records of copy a, none partial.
rm -rf "$T/out"
bash "$MERGE" "$T/units-subset.tsv" "$T/out" "$STORES" "$T/root-a" "$T/root-b" > "$T/merge.log" 2>&1
check "the merge of both roots exits 0" $?
mkdir -p "$T/extract"
tar -C "$T/extract" -xzf "$T/out/copy-a.tar.gz"
records=$(cd "$T/extract/copy-a" && find . -name '*.jsonl' | wc -l)
[ "$records" -eq "$(wc -l < "$T/out/manifest-sha256.txt")" ]
check "the manifest has one line per record" $?
[ -z "$(find "$T/extract" -name '*.tmp')" ]
check "the merged copy a holds no partial file" $?

# Coverage: a root alone leaves a gap, and a root given twice is an overlap.
expect_status 1 "the merge refuses a gap in the coverage" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-gap" "$STORES" "$T/root-a"
grep -q gap "$T/last.log"
check "the gap is named" $?
expect_status 1 "the merge refuses an overlap in the coverage" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-overlap" "$STORES" "$T/root-a" "$T/root-a" "$T/root-b"
grep -q overlap "$T/last.log"
check "the overlap is named" $?

# A done unit outside the selection is an extra, even with a provenance that matches.
rm -rf "$T/root-x"
mkdir -p "$T/root-x/units/0000002" "$T/root-x/tool"
cp "$T/root-a/provenance.txt" "$T/root-x/provenance.txt"
cp "$T/build/tools/run_exploration" "$T/root-x/tool/run_exploration"
echo '2 0x20261018 littlefs base program torn-stable-vc0' > "$T/root-x/units/0000002/unit-line.txt"
: > "$T/root-x/units/0000002/identity.log"
touch "$T/root-x/units/0000002/done"
expect_status 1 "the merge refuses a unit that is not selected" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-extra" "$STORES" "$T/root-a" "$T/root-b" "$T/root-x"
grep -q 'extra: units 2' "$T/last.log"
check "the extra unit is named" $?

# Merge refusals: copies that differ, roots of another commit, another unit line, another unit list, another
# explorer copy, and records that changed.
rm -rf "$T/root-f2"
cp -r "$T/root-a" "$T/root-f2"
echo differs > "$T/root-f2/units/0000001/identity.log"
expect_status 1 "the merge refuses a unit whose copies differ" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-id" "$STORES" "$T/root-f2" "$T/root-b"

rm -rf "$T/root-p"
cp -r "$T/root-b" "$T/root-p"
sed -i 's/^commit=.*/commit=2222222222222222222222222222222222222222/' "$T/root-p/provenance.txt"
expect_status 0 "the merge accepts a root of another commit when its explorer equals the reference explorer" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-p" "$STORES" "$T/root-a" "$T/root-p"
awk -F'\t' '$1 == "flashdb" && $3 == "2222222222222222222222222222222222222222"' "$T/out-p/store-sources.tsv" | grep -q .
check "the store sources name the commit of the flashdb root" $?
grep -q 'not rerun' "$T/out-p/explorer-identity.log"
check "a root whose explorer equals the reference explorer is not rerun" $?

rm -rf "$T/root-y"
cp -r "$T/root-a" "$T/root-y"
echo 'some other line' > "$T/root-y/units/0000041/unit-line.txt"
expect_status 1 "the merge refuses a unit whose recorded line is not the list line" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-y" "$STORES" "$T/root-y" "$T/root-b"
grep -q 'not the unit of this list' "$T/last.log"
check "the unit line difference is named" $?

rm -rf "$T/root-z"
expect_status 0 "the driver runs a list of another length for flashdb" \
    bash "$DRIVER" "$T/build" "$T/root-z" 1 2 "$T/units-other.tsv" flashdb
expect_status 1 "the merge refuses a root built from another unit list" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-z" "$STORES" "$T/root-a" "$T/root-z"
grep -q 'not the list of this merge' "$T/last.log"
check "the unit list difference is named" $?

rm -rf "$T/root-tm"
cp -r "$T/root-b" "$T/root-tm"
echo '# changed copy' >> "$T/root-tm/tool/run_exploration"
expect_status 1 "the merge refuses a root whose explorer copy differs from its provenance" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-tm" "$STORES" "$T/root-a" "$T/root-tm"
grep -q 'explorer copy' "$T/last.log"
check "the explorer copy difference is named" $?

rm -rf "$T/root-fm"
cp -r "$T/root-b" "$T/root-fm"
echo '# changed copy' >> "$T/root-fm/tool/find_preload_plan"
expect_status 1 "the merge refuses a root whose plan finder copy differs from its provenance" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-fm" "$STORES" "$T/root-a" "$T/root-fm"
grep -q 'plan finder copy' "$T/last.log"
check "the plan finder copy difference is named" $?

rm -rf "$T/root-q"
cp -r "$T/root-a" "$T/root-q"
rec=$(find "$T/root-q/units/0000001/copy-a" -name '*.jsonl' | head -n 1)
printf 'x' >> "$rec"
expect_status 1 "the merge refuses a record that changed in one copy" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-q" "$STORES" "$T/root-q" "$T/root-b"

rm -rf "$T/root-q2"
cp -r "$T/root-a" "$T/root-q2"
rec=$(find "$T/root-q2/units/0000001/copy-a" -name '*.jsonl' | head -n 1)
printf 'x' >> "$rec"
printf 'x' >> "${rec/copy-a/copy-b}"
expect_status 1 "the merge refuses records that differ from the hashes of their runs" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-q2" "$STORES" "$T/root-q2" "$T/root-b"
grep -q 'record hashes' "$T/last.log"
check "the record hash difference is named" $?

# Roots at different commits merge when their stores are disjoint. An earlier root whose explorer differs from the
# reference explorer (the explorer of the last root named) is rerun, one unit per store, and its records must be
# identical to the rerun. The merge refuses two roots that hold the same store, and a rerun whose records differ.
rm -rf "$T/tree2"
cp -r "$T/tree" "$T/tree2"
printf '%s\n' 2222222222222222222222222222222222222222 > "$T/tree2/tree-commit.txt"
mkdir -p "$T/build3/tools"
sed 's/^echo "records=1/echo differs >> "$3"\necho "records=1/' "$T/build/tools/run_exploration" > "$T/build3/tools/run_exploration"
chmod +x "$T/build3/tools/run_exploration"
cp "$T/build/tools/find_preload_plan" "$T/build3/tools/find_preload_plan"
rm -rf "$T/root-b2" "$T/root-a2" "$T/root-b3" "$T/out-two" "$T/out-ov" "$T/out-dif" "$T/out-r"
bash "$T/tree2/scripts/graded-matrix-run.sh" "$T/build2" "$T/root-b2" 1 2 "$T/units-subset.tsv" flashdb > "$T/run-b2.log" 2>&1
check "a flashdb root runs at another commit with the explorer of another build" $?
expect_status 0 "the merge accepts roots at two commits when their stores are disjoint" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-two" littlefs,flashdb "$T/root-a" "$T/root-b2"
sha1=$(sha256sum "$T/build/tools/run_exploration" | cut -d ' ' -f 1)
sha2=$(sha256sum "$T/build2/tools/run_exploration" | cut -d ' ' -f 1)
awk -F'\t' -v s="$sha1" '$1 == "littlefs" && $3 == "1111111111111111111111111111111111111111" && $4 == s' \
    "$T/out-two/store-sources.tsv" | grep -q .
check "the store sources name the root, the commit and the explorer hash of the littlefs store" $?
awk -F'\t' -v s="$sha2" '$1 == "flashdb" && $3 == "2222222222222222222222222222222222222222" && $4 == s' \
    "$T/out-two/store-sources.tsv" | grep -q .
check "the store sources name the root, the commit and the explorer hash of the flashdb store" $?
grep -q 'identical' "$T/out-two/explorer-identity.log"
check "the identity log holds the identical rerun of the earlier root's littlefs unit" $?

bash "$T/tree2/scripts/graded-matrix-run.sh" "$T/build2" "$T/root-a2" 1 2 "$T/units-subset.tsv" littlefs > "$T/run-a2.log" 2>&1
check "a second littlefs root runs at another commit" $?
expect_status 1 "the merge refuses two roots that hold the same store" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-ov" littlefs,flashdb "$T/root-a" "$T/root-a2" "$T/root-b"
grep -q 'two roots' "$T/last.log"
check "the store named in two roots is named" $?

bash "$T/tree2/scripts/graded-matrix-run.sh" "$T/build3" "$T/root-b3" 1 2 "$T/units-subset.tsv" flashdb > "$T/run-b3.log" 2>&1
check "a flashdb root runs with an explorer that writes a differing record" $?
expect_status 1 "the merge refuses an earlier root whose records differ under the reference explorer" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-dif" littlefs,flashdb "$T/root-a" "$T/root-b3"
grep -q differs "$T/out-dif/explorer-identity.log"
check "the identity log names the difference" $?

rm -rf "$T/root-r"
cp -r "$T/root-b" "$T/root-r"
sed -i 's/^run_limit=.*/run_limit=2/' "$T/root-r/provenance.txt"
expect_status 1 "the merge refuses roots of another run limit" \
    bash "$MERGE" "$T/units-subset.tsv" "$T/out-r" "$STORES" "$T/root-a" "$T/root-r"
grep -q provenance "$T/last.log"
check "the run limit difference is named" $?

# The watcher takes the last sign of life of a unit from the newest status file in the unit's logs, or from the unit's
# unit-line.txt while no status file exists, and keeps no state between runs. A unit that has just started is logged and
# not reported; a unit whose status files are all older than the stall time is reported and keeps its files; a status
# file that is rewritten starts the clock again; the record bytes do not count; a done unit is not watched.
rm -rf "$T/root-w"
mkdir -p "$T/root-w/units/0000001/logs"
printf 'unit line\n' > "$T/root-w/units/0000001/unit-line.txt"
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" soon > /dev/null 2>&1
status=$?
[ "$status" -eq 2 ]
check "the watcher refuses a stall time that is not a whole number" $?
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 7200 > "$T/watch-1.log" 2>&1
check "the watcher exits 0" $?
[ ! -s "$T/watch-1.log" ]
check "a unit that has just started is not reported" $?
[ "$(grep -c ' unit 1 last_change [0-9TZ:-]*$' "$T/root-w/watch.log")" -eq 1 ]
check "the watcher logs the started unit once, with no status text" $?
[ ! -e "$T/root-w/watch-state.tsv" ]
check "the watcher keeps no state file" $?
touch -d '3 hours ago' "$T/root-w/units/0000001/unit-line.txt"
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 7200 > "$T/watch-2.log" 2>&1
grep -q '^stalled: unit 1, status unchanged since ' "$T/watch-2.log"
check "a unit with no status file whose start is older than the stall time is reported" $?
[ -f "$T/root-w/units/0000001/unit-line.txt" ]
check "the watcher keeps a stalled unit's files" $?
printf 'case=1 cases=3 cut=33 runs=1 violating_runs=0 total_runs=1\n' > "$T/root-w/units/0000001/logs/copy-a-dev1.status"
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 7200 > "$T/watch-3.log" 2>&1
[ ! -s "$T/watch-3.log" ]
check "a fresh status file keeps a unit running although the unit started long ago" $?
[ "$(tail -n 1 "$T/root-w/watch.log" | grep -c ' unit 1 last_change [0-9TZ:-]* status case=1 cases=3 cut=33 runs=1 violating_runs=0 total_runs=1$')" -eq 1 ]
check "the watcher ends its line with the status line" $?
touch -d '3 hours ago' "$T/root-w/units/0000001/logs/copy-a-dev1.status"
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 7200 > "$T/watch-4.log" 2>&1
grep -q '^stalled: unit 1, status unchanged since ' "$T/watch-4.log"
check "a unit whose status file has not changed for the stall time is reported" $?
printf 'case=2 cases=3 cut=35 runs=1 violating_runs=0 total_runs=2\n' > "$T/root-w/units/0000001/logs/copy-a-dev1.status.next"
mv "$T/root-w/units/0000001/logs/copy-a-dev1.status.next" "$T/root-w/units/0000001/logs/copy-a-dev1.status"
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 7200 > "$T/watch-5.log" 2>&1
[ ! -s "$T/watch-5.log" ]
check "a status file that is rewritten starts the clock of its unit again" $?
printf 'case=3 cases=3 cut=117 runs=2 violating_runs=0 total_runs=6\n' > "$T/root-w/units/0000001/logs/copy-b-dev1.status"
touch -d '3 hours ago' "$T/root-w/units/0000001/logs/copy-a-dev1.status"
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 7200 > "$T/watch-6.log" 2>&1
[ ! -s "$T/watch-6.log" ] &&
    [ "$(tail -n 1 "$T/root-w/watch.log" | grep -c ' status case=3 cases=3 cut=117 runs=2 violating_runs=0 total_runs=6$')" -eq 1 ]
check "the newest status file of a unit decides its clock and its status line" $?
touch -d '3 hours ago' "$T/root-w/units/0000001/logs/copy-b-dev1.status"
mkdir -p "$T/root-w/units/0000001/copy-a"
printf 'a record\n' >> "$T/root-w/units/0000001/copy-a/record.jsonl"
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 7200 > "$T/watch-7.log" 2>&1
grep -q '^stalled: unit 1, ' "$T/watch-7.log"
check "the record bytes of a unit do not keep it from being reported" $?
touch "$T/root-w/units/0000001/done"
lines_before=$(wc -l < "$T/root-w/watch.log")
bash "$WATCH" "$T/root-w" "$T/one-first.tsv" 0 > "$T/watch-8.log" 2>&1
[ ! -s "$T/watch-8.log" ] && [ "$(wc -l < "$T/root-w/watch.log")" -eq "$lines_before" ]
check "a done unit is not watched" $?
rm -rf "$T/root-we"
mkdir -p "$T/root-we/units/0000001/logs"
printf 'unit line\n' > "$T/root-we/units/0000001/unit-line.txt"
: > "$T/root-we/units/0000001/logs/copy-a-dev1.status"
bash "$WATCH" "$T/root-we" "$T/one-first.tsv" 7200 > /dev/null 2>&1
[ "$(wc -l < "$T/root-we/watch.log")" -eq 1 ] && [ "$(grep -c ' status ' "$T/root-we/watch.log")" -eq 0 ]
check "an empty status file adds no status text to the log line" $?

# Plan words: each preload cell runs with the plan of its store, family and seed, and each such group is searched
# once. The stub finder logs each call and reports a filler count for two seeds; the third seed has no reached plan.
# The stub explorer logs one line per call. Seed 0x20261018 is the campaign seed, so its two preload units (a program
# cell and an erase cell) run copies a and b: four calls. Seed 0x20261019 has one erase unit that runs copy a at the
# first and at the second erase bound: two calls. Seed 0x20261020 has one erase unit with one call. The unit without
# the preload runs copies a and b with no plan word.
# preload_calls <seed>: the calls of the preload units of the seed.
preload_calls() { awk -v seed="$1" '$2 == seed && / preload /' "$STUB_LOG" | wc -l; }
# planned_calls <seed> <plan word>: the calls of the preload units of the seed that carry the plan word.
planned_calls() { awk -v seed="$1" -v word="$2" '$2 == seed && / preload / && index($0, " " word " ") > 0' "$STUB_LOG" | wc -l; }
: > "$STUB_PLAN_LOG"
: > "$STUB_LOG"
printf '%s\n' \
    '1 5 0x20261018 flashdb preload program torn-stable-vc0' \
    '2 5 0x20261018 flashdb preload erase torn-stable-vc0' \
    '3 5 0x20261019 flashdb preload erase torn-stable-vc0' \
    '4 5 0x20261020 flashdb preload erase torn-stable-vc0' \
    '5 5 0x20261018 flashdb base program torn-stable-vc0' > "$T/plan-units.tsv"
expect_status 0 "the driver runs the plan units" \
    bash "$DRIVER" "$T/build" "$T/plan-root" 100 2 "$T/plan-units.tsv" flashdb
want="flashdb $STUDY_MAIN_GEOMETRY 0x20261018 preload|flashdb $STUDY_MAIN_GEOMETRY 0x20261019 preload|flashdb $STUDY_MAIN_GEOMETRY 0x20261020 preload"
[ "$(sort "$STUB_PLAN_LOG" | paste -sd'|' -)" = "$want" ]
check "the finder runs once per store, family and seed of the preload units, with the geometry and the family words" $?
[ "$(preload_calls 0x20261018)" -eq 4 ] && [ "$(planned_calls 0x20261018 plan=1167)" -eq 4 ]
check "the preload cells of seed 0x20261018 run with its plan" $?
[ "$(preload_calls 0x20261019)" -eq 2 ] && [ "$(planned_calls 0x20261019 plan=1201)" -eq 2 ]
check "the preload cells of seed 0x20261019 run with its plan" $?
[ "$(preload_calls 0x20261020)" -eq 1 ] && [ "$(planned_calls 0x20261020 plan=none)" -eq 1 ]
check "a seed without a reached plan runs with plan=none" $?
[ "$(grep -vc ' preload ' "$STUB_LOG")" -eq 2 ] && [ "$(grep -v ' preload ' "$STUB_LOG" | grep -c 'plan=')" -eq 0 ]
check "a cell without the preload word gets no plan word" $?

# A finder that fails fails its unit: no explorer call, no done marker, exit 1.
: > "$STUB_LOG"
printf '%s\n' '1 5 0x20261021 flashdb preload erase torn-stable-vc0' > "$T/plan-fail-units.tsv"
export STUB_PLAN_FAIL=0x20261021
expect_status 1 "the driver fails a unit whose plan search fails" \
    bash "$DRIVER" "$T/build" "$T/plan-fail-root" 100 2 "$T/plan-fail-units.tsv" flashdb
unset STUB_PLAN_FAIL
[ ! -s "$STUB_LOG" ] && [ ! -e "$T/plan-fail-root/units/0000001/done" ]
check "a unit whose plan search fails runs no explorer and has no done marker" $?
grep -q 'no plan' "$T/last.log"
check "the unit without a plan is named" $?

# Status and progress files: each run passes the paths of its status file and its progress file under the unit's logs,
# in that order and last, the explorer writes them, and the words are not part of the record, so the copies of a unit
# stay identical.
: > "$STUB_LOG"
expect_status 0 "the driver runs a unit with status and progress files" \
    bash "$DRIVER" "$T/build" "$T/progress-root" 100 2 "$T/one-first.tsv" littlefs
progress_unit="$T/progress-root/units/$(printf '%07d' "$(cut -d ' ' -f 1 "$T/one-first.tsv")")"
for copy in copy-a copy-b; do
    want="status=$progress_unit/logs/$copy-dev$STUDY_ERASE_DEVIATIONS.status progress=$progress_unit/logs/$copy-dev$STUDY_ERASE_DEVIATIONS.progress"
    [ "$(awk -v want="$want" '$(NF - 1) " " $NF == want' "$STUB_LOG" | wc -l)" -eq 1 ]
    check "the explorer of $copy gets the paths of its status and progress files last" $?
    [ -s "$progress_unit/logs/$copy-dev$STUDY_ERASE_DEVIATIONS.status" ]
    check "the status file of $copy is written" $?
    [ -s "$progress_unit/logs/$copy-dev$STUDY_ERASE_DEVIATIONS.progress" ]
    check "the progress file of $copy is written" $?
done
[ -f "$progress_unit/done" ] && [ ! -s "$progress_unit/identity.log" ]
check "the status and progress words do not make the copies of a unit differ" $?

echo "failures: $FAILS"
exit "$FAILS"
