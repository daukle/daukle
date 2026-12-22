#include "config/sections_internal.h"

#include "util/error.h"

#include <stdlib.h>
#include <string.h>

/* A plain value a section put into the document, so a later section setting it again is judged
   against the section that did and not against the base. */
typedef struct {
    const cJSON *value;
    const fr_section *section;
} written_value;

typedef struct {
    const fr_host *host;
    const char *origin;
    const fr_section *section;
    written_value *written;
    size_t written_count;
    fr_error *err;
} merge_run;

static int merge_table(merge_run *run, cJSON *into, cJSON *from, const char *place);

static int out_of_memory(const merge_run *run) {
    fr_error_set(run->err, "out of memory merging the sections of \"%s\"", run->origin);
    return FR_ERR;
}

static const char *kind_of(const cJSON *value) {
    if (cJSON_IsObject(value)) return "a table";
    if (cJSON_IsArray(value)) return "a list";
    return "a plain value";
}

static int is_plain(const cJSON *value) {
    return !cJSON_IsObject(value) && !cJSON_IsArray(value);
}

static written_value *find_written(const merge_run *run, const cJSON *value) {
    for (size_t index = 0; index < run->written_count; index++) {
        if (run->written[index].value == value) return &run->written[index];
    }
    return NULL;
}

static int remember_written(merge_run *run, const cJSON *value) {
    written_value *grown = realloc(run->written, (run->written_count + 1) * sizeof *grown);
    if (grown == NULL) return out_of_memory(run);
    run->written = grown;
    run->written[run->written_count].value = value;
    run->written[run->written_count].section = run->section;
    run->written_count++;
    return FR_OK;
}

static int add_new(merge_run *run, cJSON *into, cJSON *value) {
    if (!cJSON_AddItemToObject(into, value->string, value)) {
        cJSON_Delete(value);
        return out_of_memory(run);
    }
    return is_plain(value) ? remember_written(run, value) : FR_OK;
}

static int refuse_conflict(const merge_run *run, const fr_section *earlier, const char *key) {
    fr_error_set(run->err, "\"%s\": \"%s\" in %s and \"%s\" in %s set \"%s\" differently and both"
                           " apply on %s %s: name hosts that cannot both apply, as in"
                           " \"on linux x86_64\" and \"on linux aarch64\"",
                 run->origin, earlier->table->string, earlier->place, run->section->table->string,
                 run->section->place, key, run->host->system, run->host->architecture);
    return FR_ERR;
}

static int is_as_exact(const merge_run *run, const fr_section *earlier) {
    return fr_host_selector_facts(earlier->table->string, run->host) ==
           fr_host_selector_facts(run->section->table->string, run->host);
}

/* @implNote a section that repeats the value already there has set it too: forgotten, it would
   not contradict a later one as exact as itself, and the order of the two would decide. */
static int set_plain(merge_run *run, cJSON *into, cJSON *existing, cJSON *value) {
    written_value *earlier = find_written(run, existing);
    if (cJSON_Compare(existing, value, 1)) {
        cJSON_Delete(value);
        value = existing;
    } else if (earlier != NULL && is_as_exact(run, earlier->section)) {
        int status = refuse_conflict(run, earlier->section, value->string);
        cJSON_Delete(value);
        return status;
    } else {
        cJSON_ReplaceItemViaPointer(into, existing, value);
    }
    if (earlier == NULL) return remember_written(run, value);
    earlier->value = value;
    earlier->section = run->section;
    return FR_OK;
}

static void append_entries(cJSON *into, cJSON *from) {
    while (from->child != NULL) {
        cJSON_AddItemToArray(into, cJSON_DetachItemViaPointer(from, from->child));
    }
}

static int merge_nested_table(merge_run *run, cJSON *into, cJSON *from, const char *place) {
    char *below = fr_section_place_below(place, from->string);
    int status = below == NULL ? out_of_memory(run) : merge_table(run, into, from, below);
    free(below);
    return status;
}

/* Takes ownership of value. */
static int merge_value(merge_run *run, cJSON *into, cJSON *value, const char *place) {
    cJSON *existing = cJSON_GetObjectItemCaseSensitive(into, value->string);
    if (existing == NULL && cJSON_IsObject(value)) {
        existing = cJSON_AddObjectToObject(into, value->string);
        if (existing == NULL) {
            cJSON_Delete(value);
            return out_of_memory(run);
        }
    }
    if (existing == NULL) return add_new(run, into, value);
    if (is_plain(existing) && is_plain(value)) return set_plain(run, into, existing, value);

    int status = FR_OK;
    if (cJSON_IsArray(existing) && cJSON_IsArray(value)) {
        append_entries(existing, value);
    } else if (cJSON_IsObject(existing) && cJSON_IsObject(value)) {
        status = merge_nested_table(run, existing, value, place);
    } else {
        fr_error_set(run->err, "\"%s\": \"%s\" in %s makes \"%s\" in %s %s, but it is %s there",
                     run->origin, run->section->table->string, run->section->place, value->string,
                     place, kind_of(value), kind_of(existing));
        status = FR_ERR;
    }
    cJSON_Delete(value);
    return status;
}

static int merge_table(merge_run *run, cJSON *into, cJSON *from, const char *place) {
    while (from->child != NULL) {
        cJSON *value = cJSON_DetachItemViaPointer(from, from->child);
        if (merge_value(run, into, value, place) != FR_OK) return FR_ERR;
    }
    return FR_OK;
}

size_t fr_sections_applying(const fr_section_list *sections, const fr_host *host,
                            const fr_section **applying) {
    size_t count = 0;
    for (size_t index = 0; index < sections->count; index++) {
        const fr_section *section = &sections->items[index];
        int facts = fr_host_selector_facts(section->table->string, host);
        if (facts == 0) continue;
        size_t slot = count++;
        while (slot > 0 && fr_host_selector_facts(applying[slot - 1]->table->string, host) > facts) {
            applying[slot] = applying[slot - 1];
            slot--;
        }
        applying[slot] = section;
    }
    return count;
}

int fr_sections_merge(const fr_section_list *sections, const fr_host *host, const char *origin,
                      fr_error *err) {
    if (sections->count == 0) return FR_OK;
    merge_run run = { host, origin, NULL, NULL, 0, err };
    const fr_section **applying = malloc(sections->count * sizeof *applying);
    if (applying == NULL) return out_of_memory(&run);
    size_t count = fr_sections_applying(sections, host, applying);

    for (size_t index = 0; index < sections->count; index++) {
        cJSON_DetachItemViaPointer(sections->items[index].holder, sections->items[index].table);
    }
    int status = FR_OK;
    for (size_t index = 0; index < count && status == FR_OK; index++) {
        run.section = applying[index];
        status = merge_table(&run, run.section->holder, run.section->table, run.section->place);
    }
    for (size_t index = 0; index < sections->count; index++) {
        cJSON_Delete(sections->items[index].table);
    }
    free((void *) applying);
    free(run.written);
    return status;
}
