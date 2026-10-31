"""Recomputes the expected values of tests/harness/maintenance/test_maintenance_run.c and compares
them with the literals that the C file states.

The reference shares no code with the library. It generates the mixed stream from the definition in
workload.h (a SplitMix64 choice driver, a kind drawn below the sum of the weights, a transaction as
a begin, one to three operations and an ending) and walks it with a model of the committed state, of
the held snapshot and of the open transaction, as maintenance.h defines the run:

- the operations that a library executes, or skips for lack of a collection, a snapshot or a
  transaction member;
- the puts and the commits that flashkv refuses at its limit of 32 keys;
- the operation at which a defect of one callback is first detected;
- the operations that a run has counted when a callback fails.

The C file is read as text: the configuration, the arrays and the numbers of each test come from its
source, so a literal that the reference does not reproduce fails here."""

import re
import unittest
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[1] / "harness" / "maintenance" / "test_maintenance_run.c"
TEXT = SOURCE.read_text(encoding="utf-8")

MASK_64 = (1 << 64) - 1
GET, PUT, DELETE, RESTART, COLLECT, SNAPSHOT_CHECK, BEGIN, COMMIT, ABORT = range(9)
KIND_COUNT = 9
FLASHKV_KEY_LIMIT = 32

# The members that each library has, and its limit of keys. The wrapped target of the defect tests
# is flashkv with every maintenance member.
LIBRARIES = {
    "flashkv": ({"snapshot", "transaction"}, FLASHKV_KEY_LIMIT),
    "littlefs": ({"collect"}, None),
    "flashdb": (set(), None),
    "wrapped": ({"collect", "snapshot", "transaction"}, FLASHKV_KEY_LIMIT),
}


class Driver:
    """SplitMix64, drawing a 32-bit value and a bounded value by rejection."""

    def __init__(self, seed):
        self.state = seed & MASK_64

    def next_u32(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK_64
        value = self.state
        value = ((value ^ (value >> 30)) * 0xBF58476D1CE4E5B9) & MASK_64
        value = ((value ^ (value >> 27)) * 0x94D049BB133111EB) & MASK_64
        value ^= value >> 31
        return value & 0xFFFFFFFF

    def below(self, bound):
        threshold = ((1 << 32) - bound) % bound
        while True:
            value = self.next_u32()
            if value >= threshold:
                return value % bound


def generate(seed, key_count, operation_count, weights):
    """The mixed stream as (kind, key, generation) triples."""
    driver = Driver(seed)
    plain_total = sum(weights[GET:BEGIN])
    operations = []
    while len(operations) < operation_count:
        remaining = operation_count - len(operations)
        pick = driver.below(plain_total + (weights[BEGIN] if remaining >= 3 else 0))
        kind, accumulated = None, 0
        for candidate in range(BEGIN + 1):
            accumulated += weights[candidate]
            if pick < accumulated:
                kind = candidate
                break
        if kind in (GET, PUT, DELETE):
            operations.append((kind, driver.below(key_count), len(operations) + 1))
        elif kind != BEGIN:
            operations.append((kind, 0, len(operations) + 1))
        else:
            inner = driver.below(min(3, remaining - 2)) + 1
            operations.append((BEGIN, 0, len(operations) + 1))
            for _ in range(inner):
                put = driver.below(weights[PUT] + weights[DELETE]) < weights[PUT]
                operations.append((PUT if put else DELETE, driver.below(key_count),
                                   len(operations) + 1))
            commit = driver.below(weights[COMMIT] + weights[ABORT]) < weights[COMMIT]
            operations.append((COMMIT if commit else ABORT, 0, len(operations) + 1))
    return operations


def queue_fits(committed, queue, limit):
    """Whether every state along the queued operations holds at most `limit` keys."""
    keys = set(committed)
    for kind, key in queue:
        if kind == DELETE:
            keys.discard(key)
        else:
            keys.add(key)
        if len(keys) > limit:
            return False
    return True


class Walk:
    """What the run does with a stream on a library: counts, refusals and one step per operation.
    A step holds the operation number, the kind, the key, whether the operation lies inside a
    transaction, whether the run compares the whole state after it, and what the model knew at it."""

    def __init__(self, operations, library, restart_drops_snapshot=True):
        members, self.key_limit = LIBRARIES[library]
        self.executed = [0] * KIND_COUNT
        self.skipped = [0] * KIND_COUNT
        self.refused_puts = 0
        self.refused_commits = 0
        self.steps = []
        self.operation_count = len(operations)
        self.committed = {}
        held, staged, queue, in_transaction = None, {}, [], False
        for number, (kind, key, generation) in enumerate(operations, 1):
            inside = in_transaction and kind in (PUT, DELETE)
            step = {"op": number, "kind": kind, "key": key, "inside": inside, "state_check": False}
            if kind in (BEGIN, COMMIT, ABORT) or inside:
                capable = "transaction" in members
            else:
                capable = {COLLECT: "collect" in members,
                           SNAPSHOT_CHECK: "snapshot" in members}.get(kind, True)
            (self.executed if capable else self.skipped)[kind] += 1
            if not capable:
                pass
            elif kind == BEGIN:
                staged, queue = dict(self.committed), []
            elif inside:
                self._queue_operation(step, staged, queue, generation)
            elif kind in (COMMIT, ABORT):
                self._end_transaction(step, staged, queue)
            elif kind == SNAPSHOT_CHECK:
                step["changed"] = held is not None and held != self.committed
                step["keys"] = set(self.committed)
                held = dict(self.committed)
            else:
                self._apply_top_level(step, generation)
                if kind == RESTART and restart_drops_snapshot:
                    held = None
            in_transaction = (kind == BEGIN) or (in_transaction and kind not in (COMMIT, ABORT))
            step["keys_after"] = set(self.committed)
            self.steps.append(step)

    def _queue_operation(self, step, staged, queue, generation):
        if step["kind"] == PUT:
            staged[step["key"]] = generation
            queue.append((PUT, step["key"]))
            return
        step["present"] = step["key"] in staged
        if step["present"]:
            del staged[step["key"]]
            queue.append((DELETE, step["key"]))

    def _end_transaction(self, step, staged, queue):
        step["effective"] = staged != self.committed
        step["state_check"] = True
        refused = step["kind"] == COMMIT and self.key_limit is not None \
            and not queue_fits(self.committed, queue, self.key_limit)
        if refused:
            self.refused_commits += 1
        elif step["kind"] == COMMIT:
            self.committed = dict(staged)

    def _apply_top_level(self, step, generation):
        kind, key = step["kind"], step["key"]
        step["state_check"] = kind != GET
        if kind == PUT:
            if self.key_limit is not None and key not in self.committed \
                    and len(self.committed) >= self.key_limit:
                self.refused_puts += 1
            else:
                self.committed[key] = generation
        elif kind in (GET, DELETE):
            step["present"] = key in self.committed
            if kind == DELETE:
                self.committed.pop(key, None)
        elif kind == RESTART:
            step["has_key_1"] = 1 in self.committed

    def first(self, predicate):
        return next((step["op"] for step in self.steps if predicate(step)), None)

    def counts_through(self, number):
        counts = [0] * KIND_COUNT
        for step in self.steps[:number]:
            counts[step["kind"]] += 1
        return counts


# ---- the text of the C file ----

def numbers(text):
    return [int(value) for value in re.findall(r"\b(\d+)U\b", text)]


def unit(name):
    """The comment and the body of the test function `name`."""
    start = TEXT.index("static void %s(void)\n{" % name)
    return TEXT[TEXT.rfind("\n\n", 0, start) + 2:TEXT.index("\n}\n", start)]


def helper_body(name):
    start = TEXT.index("static struct maintenance_config %s(void)\n{" % name)
    return TEXT[start:TEXT.index("\n}\n", start)]


def named_mixes():
    return {name: numbers(body) for name, body in
            re.findall(r"static const struct wl_mix (\w+) = \{\{([^}]*)\}\}", TEXT)}


def stream_of(text):
    """The stream and the key count of the configuration that a unit runs."""
    for helper in ("short_stream_config", "long_stream_config"):
        if helper + "()" in text:
            text = helper_body(helper)
    seed, keys, count, mix = re.search(
        r"make_config\(\s*UINT64_C\((\w+)\),\s*(\d+)U,\s*(\d+)U,\s*(\w+)\)", text).groups()
    return generate(int(seed, 0), int(keys), int(count), named_mixes()[mix]), int(keys)


def array(text, name):
    return numbers(re.search(r"%s\[KIND_COUNT\] = \{([^}]*)\}" % name, text).group(1))


def number_after(text, pattern):
    match = re.search(pattern, text)
    return int(match.group(1)) if match else 0


def test_names():
    return re.findall(r"static void (test_\w+)\(void\)", TEXT)


# ---- the operation at which a defect is first detected ----

def get_call_owner(walk, key_count, call):
    """(operation, key) of the call-th call of get: a get operation reads one key, and each check
    of the whole state reads the keys 0 to key_count - 1."""
    calls = 0
    for step in walk.steps:
        if step["kind"] == GET:
            calls += 1
            if calls == call:
                return step["op"], step["key"]
        elif step["state_check"]:
            if calls < call <= calls + key_count:
                return step["op"], call - calls - 1
            calls += key_count
    raise AssertionError("the run makes no call %d of get" % call)


def detect_get_denied(walk, key_count, call):
    number, key = get_call_owner(walk, key_count, call)
    step = walk.steps[number - 1]
    present = step["present"] if step["kind"] == GET else key in step["keys_after"]
    assert present, "the denied read finds an absent key"
    return number


def detect_key_removed_by_a_get(walk, operations, key_count, call):
    """The get of call `call` removes the key it reads; the model holds it, so the first later
    check of the whole state, or the final state after the last operation, finds it missing."""
    number, key = get_call_owner(walk, key_count, call)
    assert key in walk.steps[number - 1]["keys_after"], "the removed key is absent"
    assert all(other != key or kind not in (PUT, DELETE) for kind, other, _ in operations[number:]), \
        "a later operation touches the removed key"
    later = [step["op"] for step in walk.steps[number:] if step["state_check"]]
    return later[0] if later else walk.operation_count


def top_level(kind, present=None):
    return lambda s: s["kind"] == kind and not s["inside"] \
        and (present is None or s["present"] == present)


def inside(kind, present=None):
    return lambda s: s["kind"] == kind and s["inside"] \
        and (present is None or s["present"] == present)


def changed_snapshot(step):
    return step["kind"] == SNAPSHOT_CHECK and step.get("changed")


def detections(walk, operations, key_count, call, key):
    """The operation of the first violation of each defect, for the callbacks that one stream
    strikes at a state-dependent operation."""
    with_keys = walk.first(lambda s: s["kind"] == SNAPSHOT_CHECK and s["keys"])
    effective = lambda kind: walk.first(lambda s: s["kind"] == kind and s.get("effective"))
    read_absent = walk.first(lambda s: (s["kind"] == GET and not s["present"])
                             or (s["state_check"] and len(s["keys_after"]) < key_count))
    read_present = walk.first(lambda s: (s["kind"] == GET and s["present"])
                              or (s["state_check"] and s["keys_after"]))
    return {
        "DEFECT_COLLECT_CHANGES_CONTENT": walk.first(lambda s: s["kind"] == COLLECT),
        "DEFECT_SNAPSHOT_READS_LIVE": walk.first(changed_snapshot),
        "DEFECT_SNAPSHOT_READS_LIVE_AND_LATER_TAKE_FAILS": walk.first(changed_snapshot),
        "DEFECT_SNAPSHOT_TAKE_DOES_NOTHING": with_keys,
        "DEFECT_SNAPSHOT_GET_FLIPS_BYTE": with_keys,
        "DEFECT_SNAPSHOT_GET_SHORT_LENGTH": with_keys,
        "DEFECT_SNAPSHOT_GET_DENIES_ONE_KEY":
            walk.first(lambda s: s["kind"] == SNAPSHOT_CHECK and key in s["keys"]),
        "DEFECT_ABORT_COMMITS": effective(ABORT),
        "DEFECT_COMMIT_DOES_NOTHING": effective(COMMIT),
        "DEFECT_PUT_DROPPED": walk.first(top_level(PUT)),
        "DEFECT_GET_DENIES_PRESENT": read_present,
        "DEFECT_DELETE_OK_FOR_ABSENT": walk.first(top_level(DELETE, False)),
        "DEFECT_DELETE_DENIES_PRESENT": walk.first(top_level(DELETE, True)),
        "DEFECT_DELETE_DOES_NOTHING": walk.first(top_level(DELETE, True)),
        "DEFECT_GET_OK_FOR_ABSENT": read_absent,
        "DEFECT_TRANSACTION_REMOVE_OK_FOR_ABSENT": walk.first(inside(DELETE, False)),
        "DEFECT_TRANSACTION_REMOVE_DENIES_PRESENT": walk.first(inside(DELETE, True)),
        "DEFECT_MOUNT_LOSES_A_KEY": walk.first(lambda s: s["kind"] == RESTART and s["has_key_1"]),
        "DEFECT_GET_DENIES_ONE_CALL": detect_get_denied(walk, key_count, call) if call else None,
        "DEFECT_GET_REMOVES_KEY_AT_ONE_CALL":
            detect_key_removed_by_a_get(walk, operations, key_count, call) if call else None,
    }


def defect_tests():
    """The tests that call expect_defect_violation: (name, defect, unit text)."""
    found = []
    for name in test_names():
        text = unit(name)
        match = re.search(r"expect_defect_violation\((DEFECT_\w+),", text)
        if match:
            found.append((name, match.group(1), text))
    return found


class DetectionTest(unittest.TestCase):
    def test_each_defect_is_first_detected_at_the_operation_that_the_c_file_states(self):
        for name, defect, text in defect_tests():
            with self.subTest(test=name):
                operations, key_count = stream_of(text)
                walk = Walk(operations, "wrapped")
                call = number_after(text, r"test_defect_call = (\d+)U")
                key = number_after(text, r"test_defect_key = (\d+)U")
                stated = number_after(text, r'expected = \{\s*"\w+",\s*(\d+)U')
                self.assertEqual(stated, detections(walk, operations, key_count, call, key)[defect])

    def test_every_defect_that_the_reference_detects_has_a_test(self):
        operations, key_count = generate(1, 4, 8, [1, 1, 1, 0, 0, 0, 0, 0, 0]), 4
        reference = set(detections(Walk(operations, "wrapped"), operations, key_count, 0, 0))
        self.assertEqual(reference - {"DEFECT_GET_DENIES_ONE_CALL",
                                      "DEFECT_GET_REMOVES_KEY_AT_ONE_CALL"},
                         {defect for _, defect, _ in defect_tests()}
                         - {"DEFECT_GET_DENIES_ONE_CALL", "DEFECT_GET_REMOVES_KEY_AT_ONE_CALL"})

    def test_a_restart_that_drops_the_held_snapshot_moves_the_detection_later(self):
        text = unit("test_a_restart_drops_the_held_snapshot")
        operations, _ = stream_of(text)
        found = [Walk(operations, "wrapped", restart_drops_snapshot=drops).first(changed_snapshot)
                 for drops in (True, False)]
        self.assertEqual([int(value) for value in re.findall(r"operation (\d+) when", text)], found)


# ---- the counts of a run ----

COUNT_TESTS = {
    "test_flashkv_executes_the_stream_and_skips_its_collections": "flashkv",
    "test_littlefs_executes_the_collections_and_skips_snapshots_and_transactions": "littlefs",
    "test_flashdb_skips_every_maintenance_operation": "flashdb",
    "test_flashkv_refuses_puts_and_commits_beyond_its_key_limit": "flashkv",
    "test_the_same_configuration_gives_the_same_summary": "flashkv",
    "test_a_transaction_delete_sees_the_puts_queued_before_it": "flashkv",
}


class CountTest(unittest.TestCase):
    def test_the_counts_of_each_library_match_the_c_file(self):
        for name, library in COUNT_TESTS.items():
            with self.subTest(test=name):
                text = unit(name)
                walk = Walk(stream_of(text)[0], library)
                self.assertEqual(array(text, "executed"), walk.executed)
                if "skipped[KIND_COUNT]" in text:
                    self.assertEqual(array(text, "skipped"), walk.skipped)
                self.assertEqual(number_after(text, r"EQUAL_UINT64\((\d+)U, \w+\.refused_put_count"),
                                 walk.refused_puts)
                self.assertEqual(
                    number_after(text, r"EQUAL_UINT64\((\d+)U, \w+\.refused_commit_count"),
                    walk.refused_commits)

    def test_the_refused_transaction_puts_are_the_puts_inside_transactions(self):
        text = unit("test_refused_transaction_puts_are_counted_and_leave_the_state_alone")
        walk = Walk(stream_of(text)[0], "wrapped")
        stated = [int(value) for value in re.findall(
            r"\d+", re.search(r"at operations ([\d, and]+)", text).group(1))]
        self.assertEqual(stated, [s["op"] for s in walk.steps if inside(PUT)(s)])
        self.assertEqual(len(stated),
                         number_after(text, r"EQUAL_UINT64\((\d+)U, summary\.refused_put_count"))

    def test_the_run_that_stops_at_the_first_violation_has_counted_the_operations_through_it(self):
        text = unit("test_the_run_stops_at_the_first_violation")
        walk = Walk(stream_of(text)[0], "wrapped")
        stop = number_after(text, r"EQUAL_UINT64\((\d+)U, summary\.violation\.operation")
        self.assertEqual(stop, walk.first(top_level(PUT)))
        self.assertEqual(array(text, "executed"), walk.counts_through(stop))


# ---- the counts of a run that a failing callback stops ----

def counted_when_a_call_fails(walk, defect):
    """The number of operations whose count the failing call sees. A put, a transaction put, a
    begin, a collect, a delete and a transaction delete are counted once their call has succeeded,
    a snapshot check at its start, and a commit and an abort just before their call."""
    after_success = {
        "DEFECT_PUT_FAILS": top_level(PUT),
        "DEFECT_DELETE_FAILS": lambda s: s["kind"] == DELETE and not s["inside"],
        "DEFECT_COLLECT_FAILS": lambda s: s["kind"] == COLLECT,
        "DEFECT_BEGIN_FAILS": lambda s: s["kind"] == BEGIN,
        "DEFECT_TRANSACTION_PUT_FAILS": inside(PUT),
        "DEFECT_TRANSACTION_REMOVE_FAILS": inside(DELETE),
    }
    at_start = {
        "DEFECT_SNAPSHOT_TAKE_FAILS": lambda s: s["kind"] == SNAPSHOT_CHECK,
        "DEFECT_SNAPSHOT_GET_FAILS": lambda s: s["kind"] == SNAPSHOT_CHECK,
        "DEFECT_COMMIT_FAILS": lambda s: s["kind"] == COMMIT,
        "DEFECT_ABORT_FAILS": lambda s: s["kind"] == ABORT,
    }
    if defect in after_success:
        return walk.first(after_success[defect]) - 1
    if defect in at_start:
        return walk.first(at_start[defect])
    # The first get is a get operation, which is not counted when it fails, or the read of the
    # check of the whole state after a put, which is.
    first_read = walk.first(lambda s: s["kind"] == GET or s["state_check"])
    return first_read - (1 if walk.steps[first_read - 1]["kind"] == GET else 0)


class FailingCallTest(unittest.TestCase):
    def test_a_callback_that_fails_stops_the_run_with_the_counts_that_the_c_file_states(self):
        text = unit("test_an_unexpected_status_of_any_callback_is_an_io_error")
        walk = Walk(stream_of(text)[0], "wrapped")
        cases = re.findall(r"\{(DEFECT_\w+), \{([^}]*)\}\}", text)
        self.assertEqual(11, len(cases))
        for defect, counts in cases:
            with self.subTest(defect=defect):
                self.assertEqual(numbers(counts), walk.counts_through(
                    counted_when_a_call_fails(walk, defect)))

    def test_a_mount_that_fails_at_the_first_restart_stops_the_run_before_it(self):
        text = unit("test_a_failed_format_or_restart_mount_is_a_device_error")
        walk = Walk(stream_of(text)[0], "wrapped")
        self.assertEqual(array(text, "before_the_restart"),
                         walk.counts_through(walk.first(lambda s: s["kind"] == RESTART) - 1))


if __name__ == "__main__":
    unittest.main()
