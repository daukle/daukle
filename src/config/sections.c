#include "config/sections.h"

#include "config/sections_internal.h"
#include "util/error.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void (*notice_sink)(const char *message);

void fr_sections_set_notice_sink(void (*sink)(const char *message)) {
    notice_sink = sink;
}

static int out_of_memory(const char *origin, fr_error *err) {
    fr_error_set(err, "out of memory reading the sections of \"%s\"", origin);
    return FR_ERR;
}

static int merged_copy(const cJSON *document, const fr_host *host, const char *origin,
                       cJSON **out, fr_error *err) {
    fr_section_list sections;
    *out = cJSON_Duplicate(document, 1);
    if (*out == NULL) return out_of_memory(origin, err);
    if (fr_sections_collect(*out, origin, &sections, err) != FR_OK) return FR_ERR;
    int status = fr_sections_merge(&sections, host, origin, err);
    fr_section_list_free(&sections);
    return status;
}

static void describe_setting(const cJSON *setting, char *out, size_t size) {
    char *printed = setting == NULL ? NULL : cJSON_PrintUnformatted(setting);
    snprintf(out, size, "%.80s", printed == NULL ? "none" : printed);
    free(printed);
}

static int same_setting(const cJSON *left, const cJSON *right) {
    if (left == NULL || right == NULL) return left == right;
    return cJSON_Compare(left, right, 1);
}

static int check_same_instance(const cJSON *left, const fr_host *left_host, const cJSON *right,
                               const fr_host *right_host, const char *origin, fr_error *err) {
    static const char *const FIXED[] = { "toolchain", "dir" };
    for (size_t index = 0; index < sizeof FIXED / sizeof *FIXED; index++) {
        const cJSON *left_setting = cJSON_GetObjectItemCaseSensitive(left, FIXED[index]);
        const cJSON *right_setting = cJSON_GetObjectItemCaseSensitive(right, FIXED[index]);
        if (same_setting(left_setting, right_setting)) continue;
        char left_text[96];
        char right_text[96];
        describe_setting(left_setting, left_text, sizeof left_text);
        describe_setting(right_setting, right_text, sizeof right_text);
        fr_error_set(err, "\"%s\": toolchains.%s has the \"%s\" %s on %s %s and %s on %s %s: a"
                          " toolchain keeps its plugin and its directory on every host",
                     origin, left->string, FIXED[index], left_text, left_host->system,
                     left_host->architecture, right_text, right_host->system,
                     right_host->architecture);
        return FR_ERR;
    }
    return FR_OK;
}

static const cJSON *instances_of(const cJSON *document) {
    return cJSON_GetObjectItemCaseSensitive(document, "toolchains");
}

/* Compares each instance of the last document with the first one that has it. */
static int check_instances(cJSON *const *merged, size_t last, const char *origin, fr_error *err) {
    fr_host host = fr_host_known(last);
    const cJSON *instance = NULL;
    cJSON_ArrayForEach(instance, instances_of(merged[last])) {
        for (size_t index = 0; index < last; index++) {
            const cJSON *other = cJSON_GetObjectItemCaseSensitive(instances_of(merged[index]),
                                                                  instance->string);
            if (other == NULL) continue;
            fr_host other_host = fr_host_known(index);
            if (check_same_instance(other, &other_host, instance, &host, origin, err) != FR_OK) {
                return FR_ERR;
            }
            break;
        }
    }
    return FR_OK;
}

static int check_every_host(const cJSON *document, const char *origin, fr_error *err) {
    size_t host_count = fr_host_known_count();
    cJSON **merged = calloc(host_count, sizeof *merged);
    if (merged == NULL) return out_of_memory(origin, err);
    int status = FR_OK;
    for (size_t index = 0; index < host_count && status == FR_OK; index++) {
        fr_host host = fr_host_known(index);
        status = merged_copy(document, &host, origin, &merged[index], err);
        if (status == FR_OK) status = check_instances(merged, index, origin, err);
    }
    for (size_t index = 0; index < host_count; index++) cJSON_Delete(merged[index]);
    free(merged);
    return status;
}

int fr_sections_check(const cJSON *document, const char *origin, fr_error *err) {
    fr_section_list sections;
    cJSON *borrowed = (cJSON *) document;
    if (fr_sections_collect(borrowed, origin, &sections, err) != FR_OK) return FR_ERR;
    size_t count = sections.count;
    fr_section_list_free(&sections);
    return count == 0 ? FR_OK : check_every_host(document, origin, err);
}

static void tell_of_suspects(const fr_section_list *sections, const char *origin) {
    if (notice_sink == NULL) return;
    for (size_t index = 0; index < sections->suspect_count; index++) {
        const fr_section *suspect = &sections->suspects[index];
        char spelling[FR_SELECTOR_SPELLING_SIZE];
        fr_error message;
        fr_host_key_meant(suspect->table->string, spelling, sizeof spelling);
        fr_error_set(&message, "\"%s\": \"%s\" in %s is kept as a key of that name. If it was meant"
                               " for one system, write \"%s\"",
                     origin, suspect->table->string, suspect->place, spelling);
        notice_sink(message.message);
    }
}

static int describe_into(const fr_section_list *sections, const cJSON *document,
                         const fr_host *host, const char *origin, fr_section_report *report,
                         fr_error *err) {
    if (report == NULL) return FR_OK;
    tell_of_suspects(sections, origin);
    if (fr_sections_describe(sections, document, host, report) == FR_OK) return FR_OK;
    return out_of_memory(origin, err);
}

int fr_sections_apply(cJSON *document, const fr_host *host, const char *origin,
                      fr_section_report *report, fr_error *err) {
    if (report != NULL) memset(report, 0, sizeof *report);
    if (fr_sections_check(document, origin, err) != FR_OK) return FR_ERR;
    fr_section_list sections;
    if (fr_sections_collect(document, origin, &sections, err) != FR_OK) return FR_ERR;
    int status = describe_into(&sections, document, host, origin, report, err);
    if (status == FR_OK) status = fr_sections_merge(&sections, host, origin, err);
    if (status != FR_OK && report != NULL) fr_section_report_free(report);
    fr_section_list_free(&sections);
    return status;
}

int fr_sections_refuse_late(const cJSON *document, const char *origin, fr_error *err) {
    fr_section_list sections;
    if (fr_sections_collect((cJSON *) document, origin, &sections, err) != FR_OK) return FR_ERR;
    if (sections.count == 0) {
        fr_section_list_free(&sections);
        return FR_OK;
    }
    fr_error_set(err, "\"%s\": \"%s\" in %s comes from a script, and a section is read only from a"
                      " manifest that is data: ask daukle.host in the script, or read the manifest"
                      " with daukle.parse",
                 origin, sections.items[0].table->string, sections.items[0].place);
    fr_section_list_free(&sections);
    return FR_ERR;
}
