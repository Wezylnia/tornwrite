#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <kvapi/kvapi.h>
#include <scan/workload_sample.h>
#include <unity.h>
#include <workload/workload.h>

/* The sampled campaign over a multi-key workload, on the engine's scan target in its comparison
 * geometry. The tests compare the campaign with a direct run of the same workload written here:
 * the operations of wl_generate applied through kvapi, with the restarts, counting the flash
 * operations after formatting, the kind of each, the flash operations of each workload step and
 * the refused puts. The engine reads its flash only when it mounts, so a cut lands on a program or
 * an erase of a put or a delete, or on a read of a restart.
 *
 * Statuses that no test returns: IO_ERROR for an operation that the engine fails without a cut,
 * which it does not do on the simulator; COUNTER_OVERFLOW, which needs more than 2^32 flash
 * operations; NO_MEMORY and DEVICE_ERROR, which come only from allocations and a simulator that
 * the tests do not fail. */

#define DIRECT_MAX_STEPS      2048U
#define DIRECT_MAX_OPERATIONS 65536U
#define DIRECT_MAX_KEYS       128U
/* The keys that the engine holds, FKV_MAX_KEYS in its default configuration. */
#define ENGINE_KEY_CAPACITY 32U

/* The pass details of the two state rules, as the campaign states them. */
#define CUT_ATOMICITY_PASS                                                                         \
    "recovered state matches the state before or after the interrupted operation"
#define COMMITTED_STATE_PASS "recovered state matches the state before the interrupted step"

/* The engine in its comparison geometry: 24 keys, 600 operations, no restart, six samples. */
static const struct scan_workload_config plain_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261025),
    .key_count = 24U,
    .operation_count = 600U,
    .restart_interval = 0U,
    .sample_count = 6U,
};

/* One workload step of the direct run: its flash operations, by absolute one-based index. */
struct direct_step {
    uint64_t first_operation;
    uint64_t last_operation;
    uint64_t workload_operation;
    enum scan_workload_step kind;
    size_t live_before;
};

/* The direct run and its model of the live keys: a get and a delete find a live key, and a put of a
 * new key is refused while ENGINE_KEY_CAPACITY keys are live. */
struct direct_run {
    uint64_t base_operation_count;
    uint64_t flash_operation_count;
    uint64_t refused_put_count;
    uint64_t restart_count;
    bool live[DIRECT_MAX_KEYS];
    size_t live_count;
    struct direct_step steps[DIRECT_MAX_STEPS];
    size_t step_count;
    enum fsim_trace_operation kinds[DIRECT_MAX_OPERATIONS];
    uint64_t lengths[DIRECT_MAX_OPERATIONS];
};

static struct direct_run direct;

/* A wrapper of the engine's target whose mounts are numbered from 1 in each test, counting the
 * mounts of the measured run. The instance of mount `empty_mount` finds no key, the instance of
 * mount `ghost_mount` finds a value under every absent key, or only under `ghost_key_id` when
 * `ghost_one_key` is set, mount `failed_mount` fails, and the instance of mount `failing_put_mount`
 * fails every put; 0 changes nothing. With `reading_gets` set, every get first reads the first
 * WRAPPED_GET_READ_BYTES bytes of the flash. */
struct wrapped_adapter {
    void *inner;
    struct fsim_device *device;
    unsigned int mount_number;
};

#define WRAPPED_GET_READ_BYTES 4U

static unsigned int wrapped_mounts;
static unsigned int empty_mount;
static unsigned int ghost_mount;
static unsigned int failed_mount;
static unsigned int failing_put_mount;
static bool ghost_one_key;
static uint32_t ghost_key_id;
static bool reading_gets;
/* The live count of the workload keys at which the wrapped store refuses the probe key with
 * NO_SPACE, or 0 when it refuses no probe. The store refuses no workload put. */
static size_t probe_refusal_live_count;
/* Whether the store refuses the first put of a run, which lands in an empty store, and the state of
 * that refusal in the current run. */
static bool refuse_first_put;
static bool first_put_pending;
/* Whether the wrapped store refuses the deletion of a present key with NO_SPACE, and changes
 * nothing. */
static bool refuse_removes;
/* How many deletions the wrapped store refused with NO_SPACE in the current run. */
static uint64_t refused_delete_count;

void setUp(void)
{
    wrapped_mounts = 0U;
    empty_mount = 0U;
    ghost_mount = 0U;
    failed_mount = 0U;
    failing_put_mount = 0U;
    ghost_one_key = false;
    ghost_key_id = 0U;
    reading_gets = false;
    refuse_removes = false;
    refused_delete_count = 0U;
    probe_refusal_live_count = 0U;
    refuse_first_put = false;
    first_put_pending = false;
}

void tearDown(void)
{
}

static void record_kind(void *context, uint64_t operation_index,
                        enum fsim_trace_operation operation, uint64_t address_bytes,
                        uint64_t length_bytes)
{
    struct direct_run *run = context;

    (void)address_bytes;
    if (operation_index > DIRECT_MAX_OPERATIONS) {
        TEST_FAIL_MESSAGE("the direct run has more flash operations than it records");
    }
    run->kinds[operation_index - 1U] = operation;
    run->lengths[operation_index - 1U] = length_bytes;
}

static uint64_t operation_count(const struct fsim_device *device)
{
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    return stats.operation_count;
}

static void add_step(struct direct_run *run, uint64_t first, const struct fsim_device *device,
                     uint64_t workload_operation, enum scan_workload_step kind, size_t live_before)
{
    if (run->step_count == DIRECT_MAX_STEPS) {
        TEST_FAIL_MESSAGE("the direct run has more steps than it records");
    }
    run->steps[run->step_count] = (struct direct_step){.first_operation = first,
                                                       .last_operation = operation_count(device),
                                                       .workload_operation = workload_operation,
                                                       .kind = kind,
                                                       .live_before = live_before};
    ++run->step_count;
}

/* Opens a temporary stream; the test fails when none can be opened. */
static FILE *open_stream(void)
{
    FILE *stream = tmpfile();

    TEST_ASSERT_NOT_NULL_MESSAGE(stream, "tmpfile failed");
    return stream;
}

/* Reports whether the instance was mounted by mount `number`, which 0 never names; the instance
 * that formats the flash has the mount number 0. */
static bool mounted_by(const struct wrapped_adapter *adapter, unsigned int number)
{
    return number != 0U && adapter->mount_number == number;
}

static bool wrapped_supports_geometry(const struct fsim_geometry *geometry)
{
    return flashkv_scan_target()->supports_geometry(geometry);
}

static enum scan_status wrapped_create(struct fsim_device *device, void **adapter_out)
{
    struct wrapped_adapter *adapter = calloc(1U, sizeof(*adapter));

    if (adapter == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    const enum scan_status status = flashkv_scan_target()->create(device, &adapter->inner);
    if (status != SCAN_STATUS_OK) {
        free(adapter);
        return status;
    }
    adapter->device = device;
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void wrapped_destroy(void *adapter_pointer)
{
    struct wrapped_adapter *adapter = adapter_pointer;

    if (adapter != NULL) {
        flashkv_scan_target()->destroy(adapter->inner);
        free(adapter);
    }
}

static enum scan_status wrapped_format_and_mount(void *adapter_pointer)
{
    const struct wrapped_adapter *adapter = adapter_pointer;

    first_put_pending = refuse_first_put;
    return flashkv_scan_target()->format_and_mount(adapter->inner);
}

static enum scan_status wrapped_mount(void *adapter_pointer)
{
    struct wrapped_adapter *adapter = adapter_pointer;

    ++wrapped_mounts;
    adapter->mount_number = wrapped_mounts;
    if (mounted_by(adapter, failed_mount)) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return flashkv_scan_target()->mount(adapter->inner);
}

/* Reports whether the ghost value goes under key. */
static bool ghost_covers(const uint8_t *key, size_t key_length_bytes)
{
    uint8_t ghost_key[WL_KEY_BYTES];

    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(ghost_key_id, ghost_key));
    return !ghost_one_key || (key_length_bytes == sizeof(ghost_key) &&
                              memcmp(key, ghost_key, sizeof(ghost_key)) == 0);
}

static struct kv_store inner_store(const struct wrapped_adapter *adapter)
{
    return flashkv_scan_target()->as_store(adapter->inner);
}

/* The number of keys of the probe tests, whose probe key is the next key id. */
#define PROBE_REFUSAL_KEY_COUNT 4U

/* Reports whether `key` is the probe key of a workload of PROBE_REFUSAL_KEY_COUNT keys. */
static bool is_probe_key_of_probe_refusal_workload(const uint8_t *key, size_t key_length_bytes)
{
    uint8_t probe_key[WL_KEY_BYTES];

    return wl_encode_key(PROBE_REFUSAL_KEY_COUNT, probe_key) == WL_STATUS_OK &&
           key_length_bytes == sizeof(probe_key) && memcmp(key, probe_key, sizeof(probe_key)) == 0;
}

/* Counts the workload keys 0 to PROBE_REFUSAL_KEY_COUNT - 1 that the store holds. */
static size_t live_probe_refusal_keys(const struct kv_store *store)
{
    size_t live = 0U;

    for (uint32_t key_id = 0U; key_id < PROBE_REFUSAL_KEY_COUNT; ++key_id) {
        uint8_t key[WL_KEY_BYTES];
        uint8_t value[WL_VALUE_BYTES];
        size_t length = 0U;

        if (wl_encode_key(key_id, key) == WL_STATUS_OK &&
            store->get(store->context, key, sizeof(key), value, sizeof(value), &length) ==
                KV_STATUS_OK) {
            ++live;
        }
    }
    return live;
}

static enum kv_status wrapped_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                  const uint8_t *value, size_t value_length_bytes)
{
    const struct wrapped_adapter *adapter = context;
    const struct kv_store store = inner_store(adapter);

    if (mounted_by(adapter, failing_put_mount)) {
        return KV_STATUS_IO_ERROR;
    }
    if (first_put_pending) {
        first_put_pending = false;
        return KV_STATUS_NO_SPACE;
    }
    if (probe_refusal_live_count > 0U &&
        is_probe_key_of_probe_refusal_workload(key, key_length_bytes) &&
        live_probe_refusal_keys(&store) >= probe_refusal_live_count) {
        return KV_STATUS_NO_SPACE;
    }
    return store.put(store.context, key, key_length_bytes, value, value_length_bytes);
}

static enum kv_status wrapped_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                  uint8_t *value, size_t value_capacity_bytes,
                                  size_t *value_length_out)
{
    const struct wrapped_adapter *adapter = context;
    const struct kv_store store = inner_store(adapter);
    uint8_t first_bytes[WRAPPED_GET_READ_BYTES];

    if (reading_gets &&
        fsim_read(adapter->device, 0U, first_bytes, sizeof(first_bytes)) != FSIM_STATUS_OK) {
        return KV_STATUS_IO_ERROR;
    }
    const enum kv_status status = store.get(store.context, key, key_length_bytes, value,
                                            value_capacity_bytes, value_length_out);

    if (mounted_by(adapter, empty_mount)) {
        return KV_STATUS_NOT_FOUND;
    }
    if (mounted_by(adapter, ghost_mount) && status == KV_STATUS_NOT_FOUND &&
        ghost_covers(key, key_length_bytes)) {
        *value_length_out = 1U;
        if (value_capacity_bytes == 0U) {
            return KV_STATUS_BUFFER_TOO_SMALL;
        }
        value[0] = 0x47U;
        return KV_STATUS_OK;
    }
    return status;
}

static enum kv_status wrapped_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    const struct wrapped_adapter *adapter = context;
    const struct kv_store store = inner_store(adapter);
    uint8_t value[WL_VALUE_BYTES];
    size_t length = 0U;

    if (refuse_removes && store.get(store.context, key, key_length_bytes, value, sizeof(value),
                                    &length) == KV_STATUS_OK) {
        ++refused_delete_count;
        return KV_STATUS_NO_SPACE;
    }
    return store.remove(store.context, key, key_length_bytes);
}

static enum kv_status wrapped_sync(void *context)
{
    const struct wrapped_adapter *adapter = context;
    const struct kv_store store = inner_store(adapter);

    return store.sync(store.context);
}

static enum kv_status wrapped_reopen(void *context)
{
    const struct wrapped_adapter *adapter = context;
    const struct kv_store store = inner_store(adapter);

    return store.reopen(store.context);
}

static struct kv_store wrapped_as_store(void *adapter_pointer)
{
    const struct kv_store store = {.context = adapter_pointer,
                                   .put = wrapped_put,
                                   .get = wrapped_get,
                                   .remove = wrapped_remove,
                                   .sync = wrapped_sync,
                                   .reopen = wrapped_reopen};
    return store;
}

static const struct scan_target wrapped_target = {
    .name = "wrapped_flashkv",
    .supports_geometry = wrapped_supports_geometry,
    .create = wrapped_create,
    .destroy = wrapped_destroy,
    .format_and_mount = wrapped_format_and_mount,
    .mount = wrapped_mount,
    .as_store = wrapped_as_store,
};

/* Applies a put through kvapi and expects the status of the model. */
static void apply_put(const struct kv_store *store, const struct wl_operation *operation,
                      const uint8_t *key, struct direct_run *run)
{
    uint8_t value[WL_VALUE_BYTES];
    const bool refused = !run->live[operation->key_id] && run->live_count == ENGINE_KEY_CAPACITY;

    if (first_put_pending) {
        first_put_pending = false;
        ++run->refused_put_count;
        return;
    }
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK,
                          wl_encode_value(operation->key_id, operation->generation, value));
    TEST_ASSERT_EQUAL_INT(refused ? KV_STATUS_NO_SPACE : KV_STATUS_OK,
                          store->put(store->context, key, WL_KEY_BYTES, value, sizeof(value)));
    if (refused) {
        ++run->refused_put_count;
    } else if (!run->live[operation->key_id]) {
        run->live[operation->key_id] = true;
        ++run->live_count;
    }
}

/* Applies one workload operation through kvapi, expects the status of the model and returns the
 * operation's kind. */
static enum scan_workload_step apply_operation(const struct kv_store *store,
                                               const struct wl_operation *operation,
                                               struct direct_run *run)
{
    uint8_t key[WL_KEY_BYTES];
    const bool live = run->live[operation->key_id];

    if (operation->key_id >= DIRECT_MAX_KEYS) {
        TEST_FAIL_MESSAGE("the workload names more keys than the direct run follows");
    }
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_encode_key(operation->key_id, key));
    if (operation->kind == WL_OPERATION_GET) {
        uint8_t value[WL_VALUE_BYTES];
        size_t value_length = 0U;

        TEST_ASSERT_EQUAL_INT(
            live ? KV_STATUS_OK : KV_STATUS_NOT_FOUND,
            store->get(store->context, key, sizeof(key), value, sizeof(value), &value_length));
        return SCAN_WORKLOAD_STEP_GET;
    }
    if (operation->kind == WL_OPERATION_DELETE) {
        const bool refused = refuse_removes && live;
        enum kv_status expected = live ? KV_STATUS_OK : KV_STATUS_NOT_FOUND;
        if (refused) {
            expected = KV_STATUS_NO_SPACE;
        }
        TEST_ASSERT_EQUAL_INT(expected, store->remove(store->context, key, sizeof(key)));
        if (!refused) {
            run->live_count -= live ? 1U : 0U;
            run->live[operation->key_id] = false;
        }
        return SCAN_WORKLOAD_STEP_DELETE;
    }
    apply_put(store, operation, key, run);
    return SCAN_WORKLOAD_STEP_PUT;
}

/* Drops the instance and mounts the flash with a new one, as a cold restart without a cut. */
static void restart(const struct scan_target *target, struct fsim_device *device, void **adapter)
{
    target->destroy(*adapter);
    *adapter = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(device, adapter));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->mount(*adapter));
}

/* Runs the workload of config on the engine without a fault and fills `direct`. */
static void run_directly(const struct scan_workload_config *config)
{
    first_put_pending = refuse_first_put;
    refused_delete_count = 0U;
    const struct scan_target *target = refuse_removes ? &wrapped_target : flashkv_scan_target();
    struct fsim_device *device = NULL;
    void *adapter = NULL;
    struct wl_operation *operations = calloc(config->operation_count, sizeof(*operations));

    memset(&direct, 0, sizeof(direct));
    TEST_ASSERT_NOT_NULL(operations);
    TEST_ASSERT_EQUAL_INT(WL_STATUS_OK, wl_generate(config->workload_seed, config->key_count,
                                                    operations, config->operation_count));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&config->flash_geometry,
                                                             &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(device, record_kind, &direct));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->format_and_mount(adapter));
    direct.base_operation_count = operation_count(device);
    for (uint32_t index = 0U; index < config->operation_count; ++index) {
        const struct kv_store store = target->as_store(adapter);
        uint64_t first = operation_count(device) + 1U;
        const size_t live_before = direct.live_count;
        enum scan_workload_step kind = apply_operation(&store, &operations[index], &direct);

        add_step(&direct, first, device, index + 1U, kind, live_before);
        if (config->restart_interval > 0U && (index + 1U) % config->restart_interval == 0U &&
            index + 1U < config->operation_count) {
            first = operation_count(device) + 1U;
            restart(target, device, &adapter);
            add_step(&direct, first, device, index + 1U, SCAN_WORKLOAD_STEP_RESTART,
                     direct.live_count);
            ++direct.restart_count;
        }
    }
    direct.flash_operation_count = operation_count(device) - direct.base_operation_count;
    target->destroy(adapter);
    fsim_device_destroy(device);
    free(operations);
}

/* Adds the flash work of `step` of the direct run to `work`, field by field as the largest. */
static void take_largest_work(const struct direct_step *step, struct scan_flash_work *work)
{
    struct scan_flash_work step_work = {0U, 0U, 0U, 0U, 0U};

    for (uint64_t operation = step->first_operation; operation <= step->last_operation;
         ++operation) {
        const enum fsim_trace_operation kind = direct.kinds[operation - 1U];
        const uint64_t length = direct.lengths[operation - 1U];

        step_work.erase_count += kind == FSIM_TRACE_OPERATION_ERASE ? 1U : 0U;
        step_work.program_count += kind == FSIM_TRACE_OPERATION_PROGRAM ? 1U : 0U;
        step_work.program_bytes += kind == FSIM_TRACE_OPERATION_PROGRAM ? length : 0U;
        step_work.read_count += kind == FSIM_TRACE_OPERATION_READ ? 1U : 0U;
        step_work.read_bytes += kind == FSIM_TRACE_OPERATION_READ ? length : 0U;
    }
    work->erase_count =
        step_work.erase_count > work->erase_count ? step_work.erase_count : work->erase_count;
    work->program_count = step_work.program_count > work->program_count ? step_work.program_count
                                                                        : work->program_count;
    work->program_bytes = step_work.program_bytes > work->program_bytes ? step_work.program_bytes
                                                                        : work->program_bytes;
    work->read_count =
        step_work.read_count > work->read_count ? step_work.read_count : work->read_count;
    work->read_bytes =
        step_work.read_bytes > work->read_bytes ? step_work.read_bytes : work->read_bytes;
}

/* Expects the largest work of the summary to be that of the direct run's puts and deletes, and of
 * its restarts. */
static void expect_largest_work(const struct scan_workload_summary *summary)
{
    struct scan_flash_work write = {0U, 0U, 0U, 0U, 0U};
    struct scan_flash_work restart_work = {0U, 0U, 0U, 0U, 0U};

    for (size_t index = 0U; index < direct.step_count; ++index) {
        const struct direct_step *step = &direct.steps[index];

        if (step->kind == SCAN_WORKLOAD_STEP_PUT || step->kind == SCAN_WORKLOAD_STEP_DELETE) {
            take_largest_work(step, &write);
        } else if (step->kind == SCAN_WORKLOAD_STEP_RESTART) {
            take_largest_work(step, &restart_work);
        }
    }
    TEST_ASSERT_EQUAL_MEMORY(&write, &summary->largest_write_work, sizeof(write));
    TEST_ASSERT_EQUAL_MEMORY(&restart_work, &summary->largest_restart_work, sizeof(restart_work));
}

/* Returns the step of the direct run that holds cut, counted from the first flash operation after
 * formatting. */
static const struct direct_step *step_of_cut(uint64_t cut)
{
    uint64_t absolute = direct.base_operation_count + cut;

    for (size_t index = 0U; index < direct.step_count; ++index) {
        if (direct.steps[index].first_operation <= absolute &&
            absolute <= direct.steps[index].last_operation) {
            return &direct.steps[index];
        }
    }
    TEST_FAIL_MESSAGE("the cut lies in no step of the direct run");
    return NULL;
}

static enum fsim_trace_operation kind_of_cut(uint64_t cut)
{
    return direct.kinds[direct.base_operation_count + cut - 1U];
}

/* The fault that a cut on an operation of `kind` gets from a model draw. */
static enum scan_fault_model expected_fault(enum fsim_trace_operation kind, uint32_t model_draw)
{
    if (kind == FSIM_TRACE_OPERATION_READ || model_draw == 0U) {
        return SCAN_FAULT_CLEAN_CUT;
    }
    return kind == FSIM_TRACE_OPERATION_PROGRAM ? SCAN_FAULT_TORN_PROGRAM : SCAN_FAULT_TORN_ERASE;
}

/* Runs sample `sample_index` of config and expects the cut and the fault of its seeded draws, the
 * step of the direct run that holds the cut, and no violation; returns that step. A get, a refused
 * put and a delete of an absent key make no flash operation in the engine, so a cut in a put or a
 * delete is in one that the engine accepts. */
static const struct direct_step *expect_sample(const struct scan_workload_config *config,
                                               uint64_t sample_index)
{
    const uint64_t seed = config->workload_seed + (sample_index << 32U);
    struct choice_driver *reference = NULL;
    struct choice_driver *choices = NULL;
    struct scan_workload_outcome outcome;
    uint32_t cut_draw = 0U;
    uint32_t model_draw = 0U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(seed, &reference));
    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_pick(reference, (uint32_t)direct.flash_operation_count, &cut_draw));
    const enum fsim_trace_operation kind = kind_of_cut(cut_draw + 1U);
    if (kind != FSIM_TRACE_OPERATION_READ) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(reference, 2U, &model_draw));
    }
    const struct direct_step *step = step_of_cut(cut_draw + 1U);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(seed, &choices));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_run_workload_sample(flashkv_scan_target(), config, choices, &outcome));
    TEST_ASSERT_EQUAL_UINT64(cut_draw + 1U, outcome.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(expected_fault(kind, model_draw), outcome.fault_model);
    TEST_ASSERT_EQUAL_UINT64(step->workload_operation, outcome.interrupted_operation);
    TEST_ASSERT_EQUAL_INT(step->kind, outcome.interrupted_step);
    TEST_ASSERT_NULL(outcome.rule);
    TEST_ASSERT_EQUAL_STRING(step->kind == SCAN_WORKLOAD_STEP_PUT ||
                                     step->kind == SCAN_WORKLOAD_STEP_DELETE
                                 ? CUT_ATOMICITY_PASS
                                 : COMMITTED_STATE_PASS,
                             outcome.details);
    TEST_ASSERT_EQUAL_UINT32(cut_draw, outcome.choices[0]);
    scan_workload_outcome_destroy(&outcome);
    choice_driver_destroy(choices);
    choice_driver_destroy(reference);
    return step;
}

/* Runs sample `sample_index` alone with a driver seeded with the workload seed plus the index times
 * 2^32, writes its record into `line`, and returns the line. */
static const char *sample_line(const struct scan_workload_config *config, uint64_t sample_index,
                               char *line, size_t line_bytes)
{
    struct choice_driver *choices = NULL;
    struct scan_workload_outcome outcome;
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_random(config->workload_seed + (sample_index << 32U), &choices));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_run_workload_sample(flashkv_scan_target(), config, choices, &outcome));
    const struct scan_workload_record record = {.library = "flashkv",
                                                .workload_seed = config->workload_seed,
                                                .key_count = config->key_count,
                                                .operation_count = config->operation_count,
                                                .restart_interval = config->restart_interval,
                                                .sample_index = sample_index,
                                                .outcome = &outcome};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_workload_record_write(stream, &record));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_NOT_NULL(fgets(line, (int)line_bytes, stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    scan_workload_outcome_destroy(&outcome);
    choice_driver_destroy(choices);
    return line;
}

/* Expects the lines of `stream` to be the records of samples 0 to `sample_count` - 1, each as the
 * sample writes it when it runs alone. */
static void expect_campaign_lines(const struct scan_workload_config *config, FILE *stream)
{
    char line[1024];
    char expected[1024];

    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    for (uint64_t sample = 0U; sample < config->sample_count; ++sample) {
        TEST_ASSERT_NOT_NULL(fgets(line, (int)sizeof(line), stream));
        TEST_ASSERT_EQUAL_STRING(sample_line(config, sample, expected, sizeof(expected)), line);
    }
    TEST_ASSERT_NULL(fgets(line, (int)sizeof(line), stream));
}

/* Counts the LF bytes of a stream. */
static size_t count_lines(FILE *stream)
{
    size_t lines = 0U;
    int byte = 0;

    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    while ((byte = fgetc(stream)) != EOF) {
        lines += byte == '\n' ? 1U : 0U;
    }
    return lines;
}

/* Returns the erases of the direct run after formatting. */
static uint64_t direct_erase_count(void)
{
    uint64_t erases = 0U;

    for (uint64_t operation = direct.base_operation_count + 1U;
         operation <= direct.base_operation_count + direct.flash_operation_count; ++operation) {
        erases += direct.kinds[operation - 1U] == FSIM_TRACE_OPERATION_ERASE ? 1U : 0U;
    }
    return erases;
}

/* Expects each field of `work` to be zero. */
static void expect_no_work(const struct scan_flash_work *work)
{
    TEST_ASSERT_EQUAL_UINT64(0U, work->erase_count);
    TEST_ASSERT_EQUAL_UINT64(0U, work->program_count);
    TEST_ASSERT_EQUAL_UINT64(0U, work->program_bytes);
    TEST_ASSERT_EQUAL_UINT64(0U, work->read_count);
    TEST_ASSERT_EQUAL_UINT64(0U, work->read_bytes);
}

/* The workload erases four sectors: the first put's snapshot sector and three chain sectors, so the
 * chain stays within its limit of four and no write compacts. The largest write is then the first
 * put: an erase, the sector header (16 bytes), the COMMIT of the empty snapshot (16), the put's
 * OPERATIONS record (12 + 4 + 4 + 16 = 36 bytes) and its COMMIT (16), 4 programs of 84 bytes, and
 * the program of the
 * snapshot's 12-byte anchor, which is read back once. A later write programs at most a header,
 * a record and a COMMIT. Without restarts there is no restart work. */
static void test_workload_sampling_measures_the_workload_and_writes_one_record_per_sample(void)
{
    struct scan_workload_summary summary;
    FILE *stream = open_stream();

    run_directly(&plain_config);
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_run_workload_sampling(flashkv_scan_target(), &plain_config, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(direct.flash_operation_count, summary.flash_operation_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.refused_put_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.restart_count);
    TEST_ASSERT_EQUAL_UINT64(6U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    expect_largest_work(&summary);
    TEST_ASSERT_EQUAL_UINT64(4U, direct_erase_count());
    TEST_ASSERT_EQUAL_UINT64(1U, summary.largest_write_work.erase_count);
    /* The snapshot of the write also programs its anchor: one program more than the write without
     * it. */
    TEST_ASSERT_EQUAL_UINT64(5U, summary.largest_write_work.program_count);
    /* The programs of the write are its header (16 bytes), the COMMIT of the empty snapshot (16),
     * the operations record of the put (36 bytes: a 12-byte record header, a 4-byte entry header,
     * a 4-byte key and a 16-byte value), its COMMIT (16) and the snapshot's anchor (12): 96 bytes.
     * The read-back of the anchor slot is the write's one read. */
    TEST_ASSERT_EQUAL_UINT64(96U, summary.largest_write_work.program_bytes);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.largest_write_work.read_count);
    TEST_ASSERT_EQUAL_UINT64(12U, summary.largest_write_work.read_bytes);
    expect_no_work(&summary.largest_restart_work);
    TEST_ASSERT_EQUAL_UINT(6U, count_lines(stream));
    expect_campaign_lines(&plain_config, stream);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_workload_sample_draws_its_cut_and_fault_from_its_seeded_driver(void)
{
    run_directly(&plain_config);
    (void)expect_sample(&plain_config, 0U);
    (void)expect_sample(&plain_config, 1U);
    (void)expect_sample(&plain_config, 5U);
}

static void test_workload_sample_replayed_from_its_choices_gives_the_same_outcome(void)
{
    struct choice_driver *random = NULL;
    struct choice_driver *replay = NULL;
    struct scan_workload_outcome first;
    struct scan_workload_outcome second;

    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_random(plain_config.workload_seed + (UINT64_C(2) << 32U), &random));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_workload_sample(flashkv_scan_target(),
                                                                   &plain_config, random, &first));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(first.choices, first.choice_count, &replay));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_workload_sample(flashkv_scan_target(),
                                                                   &plain_config, replay, &second));
    TEST_ASSERT_EQUAL_UINT64(first.cut_operation_index, second.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(first.fault_model, second.fault_model);
    TEST_ASSERT_EQUAL_UINT64(first.interrupted_operation, second.interrupted_operation);
    TEST_ASSERT_EQUAL_INT(first.interrupted_step, second.interrupted_step);
    TEST_ASSERT_EQUAL_PTR(first.rule, second.rule);
    TEST_ASSERT_EQUAL_STRING(first.details, second.details);
    TEST_ASSERT_EQUAL_UINT(first.choice_count, second.choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(first.choices, second.choices, first.choice_count);
    TEST_ASSERT_FALSE(choice_replay_exhausted(replay));
    scan_workload_outcome_destroy(&first);
    scan_workload_outcome_destroy(&second);
    choice_driver_destroy(replay);
    choice_driver_destroy(random);
}

/* Returns the most live keys of the direct run before one of its restarts. */
static size_t most_live_keys_at_a_restart(void)
{
    size_t most = 0U;

    for (size_t index = 0U; index < direct.step_count; ++index) {
        const struct direct_step *step = &direct.steps[index];

        if (step->kind == SCAN_WORKLOAD_STEP_RESTART && step->live_before > most) {
            most = step->live_before;
        }
    }
    return most;
}

/* With a restart after every 50 of 600 operations, the campaign restarts the engine 11 times: after
 * operations 50 to 550, not after the last. A replayed cut on the first flash operation of the
 * first restart, a read of the engine's mount, is clean; its phase choice 0 cuts before the read.
 * Each restart's open writes a snapshot of the live keys in a new sector: an erase, the header (16
 * bytes), one operations record of 12 bytes plus 24 per live key (a 4-byte entry header, a 4-byte
 * key and a 16-byte value), a COMMIT (16) and the anchor (12). At most 15 keys are live at a
 * restart, so the largest restart programs 416 bytes in 4 slots: the header, a record of 372 bytes,
 * the COMMIT and the anchor. */
static void test_workload_sampling_restarts_after_every_interval_but_the_last(void)
{
    struct scan_workload_config config = plain_config;
    struct scan_workload_summary summary;
    struct choice_driver *replay = NULL;
    struct scan_workload_outcome outcome;
    FILE *stream = open_stream();

    config.restart_interval = 50U;
    config.sample_count = 2U;
    run_directly(&config);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_workload_sampling(flashkv_scan_target(), &config,
                                                                     stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(11U, summary.restart_count);
    TEST_ASSERT_EQUAL_UINT64(11U, direct.restart_count);
    expect_largest_work(&summary);
    TEST_ASSERT_EQUAL_UINT(15U, most_live_keys_at_a_restart());
    TEST_ASSERT_EQUAL_UINT64(1U, summary.largest_restart_work.erase_count);
    /* The open programs its header, the operations record of its snapshot, the commit of the
     * snapshot and the anchor of the snapshot: 4 programs, since the 15 live keys fit one record.
     */
    TEST_ASSERT_EQUAL_UINT64(4U, summary.largest_restart_work.program_count);
    /* The open's bytes: its header, 16; its operations record, 12 + 4 * 15 + 300, where 300 is the
     * keys and values of its 15 entries; its commit, 16; and the anchor, 12: 416 bytes. */
    TEST_ASSERT_EQUAL_UINT64(416U, summary.largest_restart_work.program_bytes);
    TEST_ASSERT_EQUAL_UINT64(direct.flash_operation_count, summary.flash_operation_count);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));

    const struct direct_step *first_restart = &direct.steps[50];
    TEST_ASSERT_EQUAL_INT(SCAN_WORKLOAD_STEP_RESTART, first_restart->kind);
    const uint32_t choices[2] = {
        (uint32_t)(first_restart->first_operation - direct.base_operation_count - 1U), 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_READ, kind_of_cut(choices[0] + 1U));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, 2U, &replay));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_run_workload_sample(flashkv_scan_target(), &config, replay, &outcome));
    TEST_ASSERT_EQUAL_UINT64(choices[0] + 1U, outcome.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(SCAN_FAULT_CLEAN_CUT, outcome.fault_model);
    TEST_ASSERT_EQUAL_UINT64(50U, outcome.interrupted_operation);
    TEST_ASSERT_EQUAL_INT(SCAN_WORKLOAD_STEP_RESTART, outcome.interrupted_step);
    TEST_ASSERT_NULL(outcome.rule);
    TEST_ASSERT_EQUAL_STRING(COMMITTED_STATE_PASS, outcome.details);
    TEST_ASSERT_EQUAL_UINT(2U, outcome.choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(choices, outcome.choices, 2U);
    scan_workload_outcome_destroy(&outcome);
    choice_driver_destroy(replay);
}

/* Returns the number of steps of `kind` in the direct run. */
static size_t direct_step_count(enum scan_workload_step kind)
{
    size_t count = 0U;

    for (size_t index = 0U; index < direct.step_count; ++index) {
        count += direct.steps[index].kind == kind ? 1U : 0U;
    }
    return count;
}

/* With a wrapper whose every get reads 4 bytes of the flash, the measured workload has one flash
 * operation per get beyond those of the plain run; wl_generate draws 199 gets among the 600
 * operations of the plain configuration. The largest write counts only puts and deletes, so it
 * stays the first put's erase, its 4 programs of 80 bytes and the anchor's program, and the
 * read-back of that anchor is its only read. */
static void test_workload_sampling_counts_no_get_as_a_write(void)
{
    struct scan_workload_config config = plain_config;
    struct scan_workload_summary summary;
    FILE *stream = open_stream();

    run_directly(&plain_config);
    reading_gets = true;
    config.sample_count = 1U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_workload_sampling(&wrapped_target, &config, stream, &summary));
    TEST_ASSERT_EQUAL_UINT(199U, direct_step_count(SCAN_WORKLOAD_STEP_GET));
    TEST_ASSERT_EQUAL_UINT64(direct.flash_operation_count + 199U, summary.flash_operation_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.largest_write_work.erase_count);
    /* The snapshot of the write also programs its anchor: one program more than the write without
     * it. */
    TEST_ASSERT_EQUAL_UINT64(5U, summary.largest_write_work.program_count);
    /* The operations record of the put is 36 bytes (a 12-byte record header, a 4-byte entry header,
     * a 4-byte key and a 16-byte value), so the write programs 96 bytes with its header, its COMMIT
     * and the snapshot's 12-byte anchor. */
    TEST_ASSERT_EQUAL_UINT64(96U, summary.largest_write_work.program_bytes);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.largest_write_work.read_count);
    TEST_ASSERT_EQUAL_UINT64(12U, summary.largest_write_work.read_bytes);
    expect_no_work(&summary.largest_restart_work);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The 24-key workload of the plain configuration, with every deletion of a held key refused with
 * NO_SPACE. The run refuses 178 deletions, one for each operation of its 600 that deletes a held
 * key, and no put: the refused deletions keep their keys, and no put is refused. The run's
 * threshold is 15 live keys, the live count of its first refused deletion. The sample goes on past
 * the refusals with no violation. */
static void test_workload_sampling_goes_on_past_a_deletion_refused_for_no_space(void)
{
    struct scan_workload_config config = plain_config;
    struct scan_workload_summary summary;
    FILE *stream = open_stream();

    refuse_removes = true;
    config.sample_count = 1U;
    run_directly(&config);
    TEST_ASSERT_EQUAL_UINT64(0U, direct.refused_put_count);
    TEST_ASSERT_EQUAL_UINT64(178U, refused_delete_count);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_workload_sampling(&wrapped_target, &config, stream, &summary));
    refuse_removes = false;
    TEST_ASSERT_EQUAL_UINT64(0U, summary.refused_put_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* With 100 keys, the puts of a new key while 32 keys are live are refused with NO_SPACE: 77 of
 * them, as the model of the direct run counts; the campaign counts as many. Sample 1 tears a put
 * while 32 keys are live. The cut of each sample is drawn over the flash operations of the direct
 * run, which include the read-backs of the anchors, so the step it tears is the one the direct
 * run's table gives for that cut. */
static void test_workload_sampling_above_the_engine_capacity_counts_the_refused_puts(void)
{
    struct scan_workload_config config = plain_config;
    struct scan_workload_summary summary;
    FILE *stream = open_stream();

    config.key_count = 100U;
    config.sample_count = 2U;
    run_directly(&config);
    TEST_ASSERT_EQUAL_UINT64(77U, direct.refused_put_count);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_workload_sampling(flashkv_scan_target(), &config,
                                                                     stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(77U, summary.refused_put_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.record_count);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    const struct direct_step *step = expect_sample(&config, 1U);
    TEST_ASSERT_EQUAL_INT(SCAN_WORKLOAD_STEP_PUT, step->kind);
    TEST_ASSERT_EQUAL_UINT(32U, step->live_before);
}

/* Returns the first step of the direct run that starts with `live` keys live. */
static const struct direct_step *first_step_starting_with(size_t live)
{
    for (size_t index = 0U; index < direct.step_count; ++index) {
        if (direct.steps[index].live_before == live) {
            return &direct.steps[index];
        }
    }
    TEST_FAIL_MESSAGE("no step of the direct run starts with that many live keys");
    return NULL;
}

/* Runs the sample on `target` that cuts before the first flash operation of `step`, a clean cut, so
 * that the recovered store holds the keys that the steps before `step` left live. */
static void sample_cut_before(const struct scan_target *target,
                              const struct scan_workload_config *config,
                              const struct direct_step *step, struct scan_workload_outcome *outcome)
{
    const uint64_t cut = step->first_operation - direct.base_operation_count;
    const uint32_t values[] = {(uint32_t)(cut - 1U), 0U};
    struct choice_driver *choices = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(values, 2U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_workload_sample(target, config, choices, outcome));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_UINT64(cut, outcome->cut_operation_index);
}

/* The workload of the two tests below has PROBE_REFUSAL_KEY_COUNT keys, so its probe key is the
 * next key id. Its uncut run refuses no put: the wrapped store refuses only the probe key. */
static void run_probe_refusal_workload(struct scan_workload_config *config)
{
    config->key_count = PROBE_REFUSAL_KEY_COUNT;
    run_directly(config);
    TEST_ASSERT_EQUAL_UINT64(0U, direct.refused_put_count);
}

/* The store of the wrapped target refuses the probe key with NO_SPACE while 2 keys are live, and
 * the target declares a limit of 2 keys. The cut before the first step that starts with 2 keys live
 * leaves those keys, so the declared limit excuses the refusal and the sample reports no violation.
 */
static void test_a_probe_refused_at_the_declared_key_limit_is_excused_without_a_refused_put(void)
{
    struct scan_workload_config config = plain_config;
    struct scan_workload_outcome outcome;
    struct scan_target declared = wrapped_target;

    declared.key_limit = 2U;
    probe_refusal_live_count = 2U;
    run_probe_refusal_workload(&config);
    sample_cut_before(&declared, &config, first_step_starting_with(2U), &outcome);
    probe_refusal_live_count = 0U;
    TEST_ASSERT_NULL(outcome.rule);
    scan_workload_outcome_destroy(&outcome);
}

/* The same refusal on a target that declares 3 keys: the store holds fewer keys than that limit, so
 * the refusal is not explained by it and the sample reports a violation. */
static void test_a_probe_refused_below_the_declared_key_limit_is_a_violation(void)
{
    struct scan_workload_config config = plain_config;
    struct scan_workload_outcome outcome;
    struct scan_target above = wrapped_target;

    above.key_limit = 3U;
    probe_refusal_live_count = 2U;
    run_probe_refusal_workload(&config);
    sample_cut_before(&above, &config, first_step_starting_with(2U), &outcome);
    probe_refusal_live_count = 0U;
    TEST_ASSERT_NOT_NULL(outcome.rule);
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable", outcome.rule);
    TEST_ASSERT_EQUAL_STRING("store could not write, read back and remove the probe key",
                             outcome.details);
    scan_workload_outcome_destroy(&outcome);
}

/* The first put of a run lands in an empty store, so this run's uncut workload refuses one put at
 * zero live keys. That refusal does not lower the declared limit of 2 keys, so the probe refused at
 * the limit is excused. A refusal at zero live keys that lowered the threshold to 0 would report a
 * violation. */
static void test_a_refused_put_into_an_empty_store_keeps_the_declared_key_limit(void)
{
    struct scan_workload_config config = plain_config;
    struct scan_workload_outcome outcome;
    struct scan_target declared = wrapped_target;

    declared.key_limit = 2U;
    probe_refusal_live_count = 2U;
    refuse_first_put = true;
    config.key_count = PROBE_REFUSAL_KEY_COUNT;
    run_directly(&config);
    TEST_ASSERT_EQUAL_UINT64(1U, direct.refused_put_count);
    sample_cut_before(&declared, &config, first_step_starting_with(2U), &outcome);
    TEST_ASSERT_NULL(outcome.rule);
    scan_workload_outcome_destroy(&outcome);
}

static void test_workload_sampling_refuses_invalid_configurations(void)
{
    struct scan_workload_config config = plain_config;
    struct scan_workload_summary summary;
    struct scan_workload_outcome outcome;
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_workload_sampling(NULL, &config, stream, &summary));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_workload_sampling(flashkv_scan_target(), NULL, stream, &summary));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_workload_sampling(flashkv_scan_target(), &config, NULL, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_workload_sampling(flashkv_scan_target(), &config, stream, NULL));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_workload_sample(flashkv_scan_target(), &config, NULL, &outcome));
    config.flash_geometry.sector_count = 8U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_workload_sampling(flashkv_scan_target(), &config, stream, &summary));
    config = plain_config;
    config.key_count = 0U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_workload_sampling(flashkv_scan_target(), &config, stream, &summary));
    config = plain_config;
    config.operation_count = 0U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_workload_sampling(flashkv_scan_target(), &config, stream, &summary));
    config = plain_config;
    config.sample_count = 0U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_workload_sampling(flashkv_scan_target(), &config, stream, &summary));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    TEST_ASSERT_EQUAL_INT(0L, ftell(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A replay whose cut choice lies past the flash operations of the workload names no cut. */
static void test_workload_sample_refuses_a_replay_past_the_workload(void)
{
    struct choice_driver *replay = NULL;
    struct scan_workload_outcome outcome;
    uint32_t choices[1];

    run_directly(&plain_config);
    choices[0] = (uint32_t)direct.flash_operation_count;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, 1U, &replay));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_workload_sample(flashkv_scan_target(), &plain_config, replay, &outcome));
    choice_driver_destroy(replay);
}

/* Writes `record` to a temporary stream and expects the line `expected`. */
static void expect_record_text(const struct scan_workload_record *record, const char *expected)
{
    char actual[640] = {0};
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_workload_record_write(stream, record));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_UINT(strlen(expected), fread(actual, 1U, sizeof(actual) - 1U, stream));
    TEST_ASSERT_EQUAL_STRING(expected, actual);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_workload_record_without_a_violation_writes_every_field(void)
{
    uint32_t choices[3] = {1233U, 1U, 5U};
    const struct scan_workload_outcome outcome = {.cut_operation_index = 1234U,
                                                  .fault_model = SCAN_FAULT_TORN_PROGRAM,
                                                  .interrupted_operation = 321U,
                                                  .interrupted_step = SCAN_WORKLOAD_STEP_PUT,
                                                  .rule = NULL,
                                                  .details = "x",
                                                  .choices = choices,
                                                  .choice_count = 3U};
    const struct scan_workload_record record = {.library = "flashkv",
                                                .workload_seed = 7U,
                                                .key_count = 40U,
                                                .operation_count = 600U,
                                                .restart_interval = 50U,
                                                .sample_index = 3U,
                                                .outcome = &outcome};

    expect_record_text(
        &record,
        "{\"schema_version\":1,\"record_type\":\"workload_sample_result\",\"library\":\"flashkv\","
        "\"workload_seed\":7,\"key_count\":40,\"operation_count\":600,\"restart_interval\":50,"
        "\"sample_index\":3,\"cut_operation_index\":1234,\"fault_model\":\"torn_program\","
        "\"interrupted_operation\":321,\"interrupted_step\":\"put\","
        "\"choice_sequence\":[1233,1,5],\"violation_rule\":null,\"details\":\"x\"}\n");
}

/* The other names of the fields: each fault model a sample can get and each step kind. */
static void test_workload_record_names_every_fault_model_and_step(void)
{
    const struct scan_workload_outcome restart_outcome = {.cut_operation_index = 1U,
                                                          .fault_model = SCAN_FAULT_CLEAN_CUT,
                                                          .interrupted_operation = 1U,
                                                          .interrupted_step =
                                                              SCAN_WORKLOAD_STEP_RESTART,
                                                          .rule = "ghost_value",
                                                          .details = "y",
                                                          .choices = NULL,
                                                          .choice_count = 0U};
    struct scan_workload_outcome erase = restart_outcome;
    struct scan_workload_outcome get = restart_outcome;
    const struct scan_workload_record record = {.library = "flashkv",
                                                .workload_seed = UINT64_MAX,
                                                .key_count = 1U,
                                                .operation_count = 1U,
                                                .restart_interval = 0U,
                                                .sample_index = 0U,
                                                .outcome = &restart_outcome};
    struct scan_workload_record erase_record = record;
    struct scan_workload_record get_record = record;

    expect_record_text(
        &record,
        "{\"schema_version\":1,\"record_type\":\"workload_sample_result\",\"library\":\"flashkv\","
        "\"workload_seed\":18446744073709551615,\"key_count\":1,\"operation_count\":1,"
        "\"restart_interval\":0,\"sample_index\":0,\"cut_operation_index\":1,"
        "\"fault_model\":\"clean_cut\",\"interrupted_operation\":1,\"interrupted_step\":"
        "\"restart\","
        "\"choice_sequence\":[],\"violation_rule\":\"ghost_value\",\"details\":\"y\"}\n");
    erase.fault_model = SCAN_FAULT_TORN_ERASE;
    erase.interrupted_step = SCAN_WORKLOAD_STEP_DELETE;
    erase_record.outcome = &erase;
    expect_record_text(
        &erase_record,
        "{\"schema_version\":1,\"record_type\":\"workload_sample_result\",\"library\":\"flashkv\","
        "\"workload_seed\":18446744073709551615,\"key_count\":1,\"operation_count\":1,"
        "\"restart_interval\":0,\"sample_index\":0,\"cut_operation_index\":1,"
        "\"fault_model\":\"torn_erase\",\"interrupted_operation\":1,\"interrupted_step\":"
        "\"delete\","
        "\"choice_sequence\":[],\"violation_rule\":\"ghost_value\",\"details\":\"y\"}\n");
    get.interrupted_step = SCAN_WORKLOAD_STEP_GET;
    get_record.outcome = &get;
    expect_record_text(
        &get_record,
        "{\"schema_version\":1,\"record_type\":\"workload_sample_result\",\"library\":\"flashkv\","
        "\"workload_seed\":18446744073709551615,\"key_count\":1,\"operation_count\":1,"
        "\"restart_interval\":0,\"sample_index\":0,\"cut_operation_index\":1,"
        "\"fault_model\":\"clean_cut\",\"interrupted_operation\":1,\"interrupted_step\":\"get\","
        "\"choice_sequence\":[],\"violation_rule\":\"ghost_value\",\"details\":\"y\"}\n");
}

/* Expects the record to be refused with no bytes written. */
static void expect_record_refused(const struct scan_workload_record *record, const char *name)
{
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT_MESSAGE(SCAN_STATUS_INVALID_ARGUMENT,
                                  scan_workload_record_write(stream, record), name);
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    TEST_ASSERT_EQUAL_INT_MESSAGE(0L, ftell(stream), name);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Expects a record of `outcome` to be refused with no bytes written. */
static void expect_outcome_refused(const struct scan_workload_outcome *outcome, const char *name)
{
    const struct scan_workload_record record = {.library = "flashkv", .outcome = outcome};

    expect_record_refused(&record, name);
}

static void test_workload_record_refuses_invalid_records(void)
{
    const struct scan_workload_outcome valid = {.cut_operation_index = 1U,
                                                .fault_model = SCAN_FAULT_CLEAN_CUT,
                                                .interrupted_operation = 1U,
                                                .interrupted_step = SCAN_WORKLOAD_STEP_GET,
                                                .rule = NULL,
                                                .details = "z",
                                                .choices = NULL,
                                                .choice_count = 0U};
    const struct scan_workload_record no_outcome = {.library = "flashkv", .outcome = NULL};
    const struct scan_workload_record no_library = {.library = NULL, .outcome = &valid};
    struct scan_workload_outcome no_details = valid;
    struct scan_workload_outcome zero_cut = valid;
    struct scan_workload_outcome zero_operation = valid;
    struct scan_workload_outcome weak_sector = valid;
    struct scan_workload_outcome invalid_fault = valid;
    struct scan_workload_outcome invalid_step = valid;
    struct scan_workload_outcome choices_without_sequence = valid;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_workload_record_write(NULL, &no_library));
    expect_record_refused(NULL, "NULL record");
    expect_record_refused(&no_outcome, "NULL outcome");
    expect_record_refused(&no_library, "NULL library");
    no_details.details = NULL;
    expect_outcome_refused(&no_details, "NULL details");
    zero_cut.cut_operation_index = 0U;
    expect_outcome_refused(&zero_cut, "zero cut index");
    zero_operation.interrupted_operation = 0U;
    expect_outcome_refused(&zero_operation, "zero interrupted operation");
    weak_sector.fault_model = SCAN_FAULT_WEAK_SECTOR;
    expect_outcome_refused(&weak_sector, "weak sector");
    invalid_fault.fault_model = SCAN_FAULT_INVALID;
    expect_outcome_refused(&invalid_fault, "invalid fault model");
    invalid_step.interrupted_step = SCAN_WORKLOAD_STEP_INVALID;
    expect_outcome_refused(&invalid_step, "invalid step");
    choices_without_sequence.choice_count = 1U;
    expect_outcome_refused(&choices_without_sequence, "choices without a sequence");
}

/* Runs sample 0 of config on the wrapped target and expects its rule and details. */
static void expect_wrapped_sample(const struct scan_workload_config *config, const char *rule,
                                  const char *details)
{
    struct choice_driver *choices = NULL;
    struct scan_workload_outcome outcome;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(config->workload_seed, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_workload_sample(&wrapped_target, config, choices, &outcome));
    TEST_ASSERT_EQUAL_STRING(rule, outcome.rule);
    TEST_ASSERT_EQUAL_STRING(details, outcome.details);
    scan_workload_outcome_destroy(&outcome);
    choice_driver_destroy(choices);
}

/* Without restarts, the engine's flash operations are those of puts and deletes, so the cut of
 * sample 0 interrupts one of them, and its state rule is cut atomicity. Mount 1 is the recovery
 * mount, mount 2 the second cold mount. A recovery instance that finds no key holds neither the
 * state before nor the state after the operation. */
static void test_workload_sample_reports_a_recovered_state_that_is_neither_side_of_its_cut(void)
{
    empty_mount = 1U;
    expect_wrapped_sample(&plain_config, "cut_partial_value",
                          "recovered state is neither the state before nor the state after the "
                          "interrupted operation");
}

static void test_workload_sample_reports_a_recovery_mount_that_fails(void)
{
    failed_mount = 1U;
    expect_wrapped_sample(&plain_config, "recovery_mount_failed",
                          "library did not mount after interruption");
}

static void test_workload_sample_reports_a_second_mount_that_differs(void)
{
    empty_mount = 2U;
    expect_wrapped_sample(&plain_config, "mount_divergence",
                          "second cold mount differs from the first");
}

static void test_workload_sample_reports_a_second_mount_that_fails(void)
{
    failed_mount = 2U;
    expect_wrapped_sample(&plain_config, "mount_divergence",
                          "second cold mount failed after the first one succeeded");
}

/* The second mount finds a value under the probe key, id 24, which the workload never writes. */
static void test_workload_sample_reports_a_value_under_the_probe_key(void)
{
    ghost_mount = 2U;
    ghost_one_key = true;
    ghost_key_id = 24U;
    expect_wrapped_sample(&plain_config, "ghost_value",
                          "never-written probe key has a value after recovery");
}

static void test_workload_sample_reports_a_store_that_cannot_write_the_probe(void)
{
    failing_put_mount = 2U;
    expect_wrapped_sample(&plain_config, "recovery_not_writable",
                          "store could not write, read back and remove the probe key");
}

/* With a restart after every 50 of 600 operations, the measured run mounts 11 times, and the sample
 * mounts once at each of its restarts before the cut. The cut on the first read of the first
 * restart, replayed with its phase 0, makes that restart mount 12 and the recovery mount 13. The
 * state rule of a restart is the committed state before it; it fails, so no second cold mount
 * follows. */
static void expect_restart_cut(const char *rule)
{
    struct scan_workload_config config = plain_config;
    struct choice_driver *replay = NULL;
    struct scan_workload_outcome outcome;

    config.restart_interval = 50U;
    run_directly(&config);
    const uint32_t choices[2] = {
        (uint32_t)(direct.steps[50].first_operation - direct.base_operation_count - 1U), 0U};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, 2U, &replay));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_workload_sample(&wrapped_target, &config, replay, &outcome));
    TEST_ASSERT_EQUAL_INT(SCAN_WORKLOAD_STEP_RESTART, outcome.interrupted_step);
    TEST_ASSERT_EQUAL_STRING(rule, outcome.rule);
    TEST_ASSERT_EQUAL_STRING("recovered state differs from the state before the interrupted step",
                             outcome.details);
    TEST_ASSERT_EQUAL_UINT(13U, wrapped_mounts);
    scan_workload_outcome_destroy(&outcome);
    choice_driver_destroy(replay);
}

/* The recovery instance finds no key, so a key that is live before the restart is missing. */
static void test_workload_sample_reports_a_live_key_missing_after_a_restart_cut(void)
{
    empty_mount = 13U;
    expect_restart_cut("confirmed_write_missing");
}

/* The recovery instance finds a value under every absent key, which the committed state rejects
 * for a never-written or a deleted key alike. */
static void test_workload_sample_reports_a_value_under_an_absent_key_after_a_restart_cut(void)
{
    ghost_mount = 13U;
    expect_restart_cut("ghost_value");
}

/* The refused deletions of the probe refusal workload first find 3 live keys, and the others find 3
 * or 4, so the threshold of its run is 3. The wrapped store refuses the probe key with NO_SPACE
 * while 3 keys are live, and the cut before the first step that starts with 3 live keys leaves
 * them: the threshold excuses the refusal, and the sample reports no violation. */
static void test_a_probe_refused_at_a_deletion_threshold_is_excused(void)
{
    struct scan_workload_config config = plain_config;
    struct scan_workload_outcome outcome;

    refuse_removes = true;
    probe_refusal_live_count = 3U;
    run_probe_refusal_workload(&config);
    sample_cut_before(&wrapped_target, &config, first_step_starting_with(3U), &outcome);
    probe_refusal_live_count = 0U;
    refuse_removes = false;
    TEST_ASSERT_NULL(outcome.rule);
    scan_workload_outcome_destroy(&outcome);
}

/* The same probe refusal one key below that threshold: the store holds 2 keys, fewer than the
 * threshold of 3 set by the refused deletions, so the refusal is a violation. */
static void test_a_probe_refused_below_a_deletion_threshold_is_a_violation(void)
{
    struct scan_workload_config config = plain_config;
    struct scan_workload_outcome outcome;

    refuse_removes = true;
    probe_refusal_live_count = 2U;
    run_probe_refusal_workload(&config);
    sample_cut_before(&wrapped_target, &config, first_step_starting_with(2U), &outcome);
    probe_refusal_live_count = 0U;
    refuse_removes = false;
    TEST_ASSERT_NOT_NULL(outcome.rule);
    TEST_ASSERT_EQUAL_STRING("recovery_not_writable", outcome.rule);
    TEST_ASSERT_EQUAL_STRING("store could not write, read back and remove the probe key",
                             outcome.details);
    scan_workload_outcome_destroy(&outcome);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_workload_sampling_measures_the_workload_and_writes_one_record_per_sample);
    RUN_TEST(test_workload_sample_draws_its_cut_and_fault_from_its_seeded_driver);
    RUN_TEST(test_workload_sample_replayed_from_its_choices_gives_the_same_outcome);
    RUN_TEST(test_workload_sampling_restarts_after_every_interval_but_the_last);
    RUN_TEST(test_workload_sampling_counts_no_get_as_a_write);
    RUN_TEST(test_a_probe_refused_at_a_deletion_threshold_is_excused);
    RUN_TEST(test_a_probe_refused_below_a_deletion_threshold_is_a_violation);
    RUN_TEST(test_workload_sampling_goes_on_past_a_deletion_refused_for_no_space);
    RUN_TEST(test_workload_sampling_above_the_engine_capacity_counts_the_refused_puts);
    RUN_TEST(test_a_probe_refused_at_the_declared_key_limit_is_excused_without_a_refused_put);
    RUN_TEST(test_a_probe_refused_below_the_declared_key_limit_is_a_violation);
    RUN_TEST(test_a_refused_put_into_an_empty_store_keeps_the_declared_key_limit);
    RUN_TEST(test_workload_sampling_refuses_invalid_configurations);
    RUN_TEST(test_workload_sample_refuses_a_replay_past_the_workload);
    RUN_TEST(test_workload_sample_reports_a_recovered_state_that_is_neither_side_of_its_cut);
    RUN_TEST(test_workload_sample_reports_a_recovery_mount_that_fails);
    RUN_TEST(test_workload_sample_reports_a_second_mount_that_differs);
    RUN_TEST(test_workload_sample_reports_a_second_mount_that_fails);
    RUN_TEST(test_workload_sample_reports_a_value_under_the_probe_key);
    RUN_TEST(test_workload_sample_reports_a_store_that_cannot_write_the_probe);
    RUN_TEST(test_workload_sample_reports_a_live_key_missing_after_a_restart_cut);
    RUN_TEST(test_workload_sample_reports_a_value_under_an_absent_key_after_a_restart_cut);
    RUN_TEST(test_workload_record_without_a_violation_writes_every_field);
    RUN_TEST(test_workload_record_names_every_fault_model_and_step);
    RUN_TEST(test_workload_record_refuses_invalid_records);
    return UNITY_END();
}
