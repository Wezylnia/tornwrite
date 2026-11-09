#include "site_table.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <double_read/double_read.h>
#include <double_read/record.h>

/* The number of sites that the table holds after its first growth. */
#define DOUBLE_READ_SCAN_FIRST_SITE_CAPACITY 8U

/* Tells whether the site has the kind and the call stack of the entry. */
static bool site_matches(const struct double_read_scan_site_entry *site,
                         const struct double_read_scan_entry *entry)
{
    return site->site.kind == entry->event.kind && site->frame_count == entry->frame_count &&
           memcmp(site->offsets, entry->offsets, entry->frame_count * sizeof(*entry->offsets)) == 0;
}

/* Returns the site of the entry's kind and call stack, or NULL when the table has none. */
static struct double_read_scan_site_entry *find_site(struct double_read_scan_site_table *table,
                                                     const struct double_read_scan_entry *entry)
{
    for (size_t index = 0U; index < table->count; ++index) {
        if (site_matches(&table->sites[index], entry)) {
            return &table->sites[index];
        }
    }
    return NULL;
}

/* Makes room for one more site. Returns false when the table cannot grow. */
static bool reserve_site(struct double_read_scan_site_table *table)
{
    if (table->count < table->capacity) {
        return true;
    }
    size_t capacity = DOUBLE_READ_SCAN_FIRST_SITE_CAPACITY;
    if (table->capacity != 0U) {
        if (table->capacity > SIZE_MAX / 2U / sizeof(*table->sites)) {
            return false;
        }
        capacity = table->capacity * 2U;
    }
    struct double_read_scan_site_entry *sites = realloc(table->sites, capacity * sizeof(*sites));
    if (sites == NULL) {
        return false;
    }
    table->sites = sites;
    table->capacity = capacity;
    return true;
}

/* Opens a site whose first event is the entry's event, in the run `run_number` that took the
 * `choice_count` choices of `choices`. */
static enum double_read_status open_site(struct double_read_scan_site_table *table,
                                         const struct double_read_scan_entry *entry,
                                         uint64_t run_number, const uint32_t *choices,
                                         size_t choice_count)
{
    if (choice_count > SIZE_MAX / sizeof(*choices) || !reserve_site(table)) {
        return DOUBLE_READ_STATUS_NO_MEMORY;
    }
    uint32_t *first_choices = NULL;
    if (choice_count > 0U) {
        first_choices = malloc(choice_count * sizeof(*first_choices));
        if (first_choices == NULL) {
            return DOUBLE_READ_STATUS_NO_MEMORY;
        }
        memcpy(first_choices, choices, choice_count * sizeof(*first_choices));
    }
    struct double_read_scan_site_entry *site = &table->sites[table->count];
    site->site = (struct double_read_site){.kind = entry->event.kind,
                                           .stack = {NULL, 0U},
                                           .event_count = 1U,
                                           .run_count = 1U,
                                           .first_run = run_number,
                                           .first_event = entry->event};
    site->frame_count = entry->frame_count;
    memcpy(site->offsets, entry->offsets, entry->frame_count * sizeof(*entry->offsets));
    site->first_choices = first_choices;
    site->first_choice_count = choice_count;
    site->last_run = run_number;
    ++table->count;
    return DOUBLE_READ_STATUS_OK;
}

/* Adds one event of the run `run_number` to its site, or opens the site. */
static enum double_read_status add_event(struct double_read_scan_site_table *table,
                                         const struct double_read_scan_entry *entry,
                                         uint64_t run_number, const uint32_t *choices,
                                         size_t choice_count)
{
    struct double_read_scan_site_entry *site = find_site(table, entry);
    if (site == NULL) {
        return open_site(table, entry, run_number, choices, choice_count);
    }
    ++site->site.event_count;
    if (site->last_run != run_number) {
        ++site->site.run_count;
        site->last_run = run_number;
    }
    return DOUBLE_READ_STATUS_OK;
}

enum double_read_status double_read_scan_sites_add_run(struct double_read_scan_site_table *table,
                                                       const struct double_read_scan_log *log,
                                                       uint64_t run_number, const uint32_t *choices,
                                                       size_t choice_count)
{
    for (size_t index = 0U; index < log->entry_count; ++index) {
        const enum double_read_status status =
            add_event(table, &log->entries[index], run_number, choices, choice_count);
        if (status != DOUBLE_READ_STATUS_OK) {
            return status;
        }
    }
    return DOUBLE_READ_STATUS_OK;
}

enum double_read_status
double_read_scan_sites_write(const struct double_read_scan_site_table *table, FILE *stream,
                             const struct double_read_run *run)
{
    for (size_t index = 0U; index < table->count; ++index) {
        const struct double_read_scan_site_entry *entry = &table->sites[index];
        struct double_read_run site_run = *run;
        site_run.choices = entry->first_choices;
        site_run.choice_count = entry->first_choice_count;
        struct double_read_site site = entry->site;
        site.stack = (struct double_read_call_stack){entry->offsets, entry->frame_count};
        const enum double_read_status status = double_read_write_site(stream, &site_run, &site);
        if (status != DOUBLE_READ_STATUS_OK) {
            return status;
        }
    }
    return DOUBLE_READ_STATUS_OK;
}

/* Returns the index of the site of the entry's kind and call stack, or the number of sites when the
 * table has none. */
static size_t find_site_index(const struct double_read_scan_site_table *table,
                              const struct double_read_scan_entry *entry)
{
    for (size_t index = 0U; index < table->count; ++index) {
        if (site_matches(&table->sites[index], entry)) {
            return index;
        }
    }
    return table->count;
}

/* Stores the one-based numbers of the marked sites, in ascending order, in a new array. */
static enum double_read_status collect_marked_numbers(const bool *marked, size_t site_count,
                                                      uint64_t **numbers_out, size_t *count_out)
{
    size_t count = 0U;
    for (size_t index = 0U; index < site_count; ++index) {
        if (marked[index]) {
            ++count;
        }
    }
    if (count == 0U) {
        return DOUBLE_READ_STATUS_OK;
    }
    uint64_t *numbers = malloc(count * sizeof(*numbers));
    if (numbers == NULL) {
        return DOUBLE_READ_STATUS_NO_MEMORY;
    }
    size_t position = 0U;
    for (size_t index = 0U; index < site_count; ++index) {
        if (marked[index]) {
            numbers[position++] = (uint64_t)index + 1U;
        }
    }
    *numbers_out = numbers;
    *count_out = count;
    return DOUBLE_READ_STATUS_OK;
}

enum double_read_status
double_read_scan_sites_numbers_of_run(const struct double_read_scan_site_table *table,
                                      const struct double_read_scan_log *log,
                                      uint64_t **numbers_out, size_t *count_out)
{
    bool *marked = NULL;
    if (table->count > 0U) {
        marked = calloc(table->count, sizeof(*marked));
        if (marked == NULL) {
            return DOUBLE_READ_STATUS_NO_MEMORY;
        }
    }
    enum double_read_status status = DOUBLE_READ_STATUS_OK;
    for (size_t index = 0U; status == DOUBLE_READ_STATUS_OK && index < log->entry_count; ++index) {
        const size_t site = find_site_index(table, &log->entries[index]);
        if (site == table->count) {
            status = DOUBLE_READ_STATUS_INVALID_ARGUMENT;
        } else {
            marked[site] = true;
        }
    }
    uint64_t *numbers = NULL;
    size_t count = 0U;
    if (status == DOUBLE_READ_STATUS_OK) {
        status = collect_marked_numbers(marked, table->count, &numbers, &count);
    }
    free(marked);
    if (status == DOUBLE_READ_STATUS_OK) {
        *numbers_out = numbers;
        *count_out = count;
    }
    return status;
}

void double_read_scan_sites_release(struct double_read_scan_site_table *table)
{
    for (size_t index = 0U; index < table->count; ++index) {
        free(table->sites[index].first_choices);
    }
    free(table->sites);
    *table = (struct double_read_scan_site_table){NULL, 0U, 0U};
}
