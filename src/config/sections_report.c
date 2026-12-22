#include "config/sections.h"
#include "config/sections_internal.h"

#include "config/manifest_internal.h"
#include "util/strbuf.h"

#include <stdlib.h>
#include <string.h>

static char *name_section(const fr_section *section) {
    fr_strbuf buffer;
    fr_strbuf_init(&buffer);
    fr_strbuf_append_format(&buffer, "\"%s\" in %s", section->table->string, section->place);
    return fr_strbuf_release(&buffer);
}

static int add_instance(fr_section_report *report, const char *name, const fr_section *section) {
    if (fr_section_of_instance(report, name) != NULL) return FR_OK;
    fr_section_instance *grown =
        realloc(report->instances, (report->instance_count + 1) * sizeof *grown);
    if (grown == NULL) return FR_ERR;
    report->instances = grown;
    fr_section_instance *added = &report->instances[report->instance_count++];
    added->name = fr_manifest_duplicate(name);
    added->section = name_section(section);
    return added->name == NULL || added->section == NULL ? FR_ERR : FR_OK;
}

static int is_declared_elsewhere(const fr_section_list *sections, const fr_section *section,
                                 const char *instance) {
    if (cJSON_GetObjectItemCaseSensitive(section->holder, instance) != NULL) return 1;
    for (size_t index = 0; index < sections->count; index++) {
        const fr_section *other = &sections->items[index];
        if (other == section || other->holder != section->holder) continue;
        if (cJSON_GetObjectItemCaseSensitive(other->table, instance) != NULL) return 1;
    }
    return 0;
}

/* @implNote an instance that one section alone declares reads alike wherever it exists, so it
   does not count as differing. */
static int add_instances_within(const fr_section_list *sections, const fr_section *section,
                                fr_section_report *report) {
    const cJSON *instance = NULL;
    cJSON_ArrayForEach(instance, section->table) {
        if (!is_declared_elsewhere(sections, section, instance->string)) continue;
        if (add_instance(report, instance->string, section) != FR_OK) return FR_ERR;
    }
    return FR_OK;
}

static void append_key(fr_strbuf *keys, const char *key) {
    if (keys->length > 0) fr_strbuf_append(keys, "; ");
    fr_strbuf_append(keys, key);
}

/* The keys of holder's sections among the first count of list, joined. */
static char *join_keys(const fr_section *const *list, size_t count, const cJSON *holder) {
    fr_strbuf keys;
    fr_strbuf_init(&keys);
    fr_strbuf_append(&keys, "");
    for (size_t index = 0; index < count; index++) {
        if (list[index]->holder == holder) append_key(&keys, list[index]->table->string);
    }
    return fr_strbuf_release(&keys);
}

static size_t find_skipped(const fr_section_list *sections, const fr_host *host,
                           const fr_section **skipped) {
    size_t count = 0;
    for (size_t index = 0; index < sections->count; index++) {
        const fr_section *section = &sections->items[index];
        if (fr_host_selector_facts(section->table->string, host) == 0) skipped[count++] = section;
    }
    return count;
}

static int is_first_of_its_table(const fr_section_list *sections, size_t position) {
    for (size_t index = 0; index < position; index++) {
        if (sections->items[index].holder == sections->items[position].holder) return 0;
    }
    return 1;
}

static int add_places(const fr_section_list *sections, const fr_host *host,
                      const fr_section **applying, const fr_section **skipped,
                      fr_section_report *report) {
    size_t applying_count = fr_sections_applying(sections, host, applying);
    size_t skipped_count = find_skipped(sections, host, skipped);
    for (size_t index = 0; index < sections->count; index++) {
        if (!is_first_of_its_table(sections, index)) continue;
        const fr_section *section = &sections->items[index];
        fr_section_place *added = &report->places[report->place_count++];
        added->place = fr_manifest_duplicate(section->place);
        added->applied = join_keys(applying, applying_count, section->holder);
        added->skipped = join_keys(skipped, skipped_count, section->holder);
        if (added->place == NULL || added->applied == NULL || added->skipped == NULL) return FR_ERR;
    }
    return FR_OK;
}

static int describe_places(const fr_section_list *sections, const fr_host *host,
                           fr_section_report *report) {
    if (sections->count == 0) return FR_OK;
    const fr_section **applying = malloc(sections->count * sizeof *applying);
    const fr_section **skipped = malloc(sections->count * sizeof *skipped);
    report->places = calloc(sections->count, sizeof *report->places);
    int status = applying == NULL || skipped == NULL || report->places == NULL
        ? FR_ERR : add_places(sections, host, applying, skipped, report);
    free((void *) applying);
    free((void *) skipped);
    return status;
}

int fr_sections_describe(const fr_section_list *sections, const cJSON *document,
                         const fr_host *host, fr_section_report *out) {
    memset(out, 0, sizeof *out);
    const cJSON *toolchains = cJSON_GetObjectItemCaseSensitive(document, "toolchains");
    int status = describe_places(sections, host, out);
    for (size_t index = 0; index < sections->count && status == FR_OK; index++) {
        const fr_section *section = &sections->items[index];
        if (section->instance != NULL) {
            status = add_instance(out, section->instance, section);
        } else if (section->holder == toolchains) {
            status = add_instances_within(sections, section, out);
        }
    }
    if (status != FR_OK) fr_section_report_free(out);
    return status;
}

const char *fr_section_of_instance(const fr_section_report *report, const char *name) {
    for (size_t index = 0; index < report->instance_count; index++) {
        if (strcmp(report->instances[index].name, name) == 0) return report->instances[index].section;
    }
    return NULL;
}

void fr_section_report_free(fr_section_report *report) {
    for (size_t index = 0; index < report->place_count; index++) {
        free(report->places[index].place);
        free(report->places[index].applied);
        free(report->places[index].skipped);
    }
    free(report->places);
    for (size_t index = 0; index < report->instance_count; index++) {
        free(report->instances[index].name);
        free(report->instances[index].section);
    }
    free(report->instances);
    memset(report, 0, sizeof *report);
}
