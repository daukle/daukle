#include "config/sections_internal.h"

#include "config/manifest_internal.h"
#include "util/error.h"
#include "util/strbuf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const SECTIONED_TABLES[] = { "toolchains", "publish", "tasks", "modules" };

typedef struct {
    const char *origin;
    fr_section_list *found;
    fr_error *err;
} collection;

/* Where the walk is: whether a section may stand here, and in which toolchain instance. The keys
   of a table holding names, such as tasks, are the project's to choose. */
typedef struct {
    const char *place;
    int allowed;
    int holds_names;
    int holds_instances;
    int is_instance;
    const char *instance;
} position;

static int collect_in(collection *run, cJSON *value, const position *at);

char *fr_section_place_below(const char *parent, const char *key) {
    fr_strbuf buffer;
    fr_strbuf_init(&buffer);
    if (parent[0] != '\0') fr_strbuf_append_format(&buffer, "%s.", parent);
    fr_strbuf_append(&buffer, key);
    return fr_strbuf_release(&buffer);
}

static char *place_of_entry(const char *list, const cJSON *entry, int index) {
    fr_strbuf buffer;
    fr_strbuf_init(&buffer);
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(entry, "name");
    if (cJSON_IsString(name)) {
        fr_strbuf_append_format(&buffer, "%s \"%s\"", list, name->valuestring);
    } else {
        fr_strbuf_append_format(&buffer, "%s[%d]", list, index);
    }
    return fr_strbuf_release(&buffer);
}

static int allows_sections(const char *root_table) {
    for (size_t index = 0; index < sizeof SECTIONED_TABLES / sizeof *SECTIONED_TABLES; index++) {
        if (strcmp(SECTIONED_TABLES[index], root_table) == 0) return 1;
    }
    return 0;
}

static const cJSON *first_section_within(const cJSON *value) {
    const cJSON *child = NULL;
    cJSON_ArrayForEach(child, value) {
        if (child->string != NULL && fr_host_key_is_selector(child->string)) return child;
        const cJSON *inner = first_section_within(child);
        if (inner != NULL) return inner;
    }
    return NULL;
}

static int refuse_place(const collection *run, const cJSON *section, const position *at) {
    if (at->place[0] == '\0') {
        fr_error_set(run->err, "\"%s\": \"%s\" stands at the root, but a project has one identity"
                               " on every host: write it inside the table it changes",
                     run->origin, section->string);
    } else {
        fr_error_set(run->err, "\"%s\": \"%s\" in %s: a section may stand only in toolchains,"
                               " publish, tasks and modules. A pin that differs by host would be"
                               " checked only on the host that uses it",
                     run->origin, section->string, at->place);
    }
    return FR_ERR;
}

static int check_shape(const collection *run, const cJSON *section, const position *at) {
    if (!cJSON_IsObject(section)) {
        fr_error_set(run->err, "\"%s\": \"%s\" in %s must be a table: a section holds the keys it"
                               " changes", run->origin, section->string, at->place);
        return FR_ERR;
    }
    const cJSON *inner = first_section_within(section);
    if (inner != NULL) {
        fr_error_set(run->err, "\"%s\": \"%s\" in %s holds the section \"%s\": name both facts in"
                               " one key instead, as in \"on linux aarch64\"",
                     run->origin, section->string, at->place, inner->string);
        return FR_ERR;
    }
    return FR_OK;
}

/* An instance's own table keeps these two, which decide the plugin that owns it and the
   directory its files are in. */
static int check_instance_keys(const collection *run, const cJSON *section, const position *at) {
    static const char *const FIXED[] = { "toolchain", "dir" };
    for (size_t index = 0; index < sizeof FIXED / sizeof *FIXED; index++) {
        if (cJSON_GetObjectItemCaseSensitive(section, FIXED[index]) == NULL) continue;
        fr_error_set(run->err, "\"%s\": \"%s\" in %s may not set \"%s\": a toolchain keeps its"
                               " plugin and its directory on every host",
                     run->origin, section->string, at->place, FIXED[index]);
        return FR_ERR;
    }
    return FR_OK;
}

static int record(collection *run, fr_section **items, size_t *count, cJSON *holder,
                  cJSON *section, const position *at) {
    fr_section *grown = realloc(*items, (*count + 1) * sizeof *grown);
    if (grown != NULL) *items = grown;
    char *place = grown == NULL ? NULL : fr_manifest_duplicate(at->place);
    if (place == NULL) {
        fr_error_set(run->err, "out of memory reading the sections of \"%s\"", run->origin);
        return FR_ERR;
    }
    fr_section entry = { holder, section, place, at->instance };
    (*items)[(*count)++] = entry;
    return FR_OK;
}

/* on.windows.key reads as a table "on" holding a table "windows". */
static int refuse_split_key(const collection *run, const cJSON *table, const position *at) {
    const cJSON *child = NULL;
    cJSON_ArrayForEach(child, table) {
        char spelling[FR_SELECTOR_SPELLING_SIZE];
        fr_error unreadable;
        int length = snprintf(spelling, sizeof spelling, "on %s", child->string);
        if (!cJSON_IsObject(child) || length >= (int) sizeof spelling) continue;
        if (fr_host_selector_check(spelling, &unreadable) != FR_OK) continue;
        fr_error_set(run->err, "\"%s\": on.%s in %s is two keys and no section: write \"%s\", in"
                               " quotes, as one key", run->origin, child->string, at->place, spelling);
        return FR_ERR;
    }
    return FR_OK;
}

static int look_for_near_miss(collection *run, cJSON *holder, cJSON *child, const position *at) {
    if (!cJSON_IsObject(child)) return FR_OK;
    if (strcmp(child->string, "on") == 0) return refuse_split_key(run, child, at);
    char spelling[FR_SELECTOR_SPELLING_SIZE];
    fr_host_key_kind kind = fr_host_key_meant(child->string, spelling, sizeof spelling);
    if (kind == FR_HOST_KEY_MISSPELLED) {
        fr_error_set(run->err, "\"%s\": \"%s\" in %s is no section: write \"%s\"", run->origin,
                     child->string, at->place, spelling);
        return FR_ERR;
    }
    if (kind == FR_HOST_KEY_PLAIN || at->holds_names) return FR_OK;
    return record(run, &run->found->suspects, &run->found->suspect_count, holder, child, at);
}

static int collect_section(collection *run, cJSON *holder, cJSON *section, const position *at) {
    fr_error unreadable;
    if (!at->allowed) return refuse_place(run, section, at);
    if (fr_host_selector_check(section->string, &unreadable) != FR_OK) {
        fr_error_set(run->err, "\"%s\": \"%s\" in %s: %s", run->origin, section->string, at->place,
                     unreadable.message);
        return FR_ERR;
    }
    if (check_shape(run, section, at) != FR_OK) return FR_ERR;
    if (at->is_instance && check_instance_keys(run, section, at) != FR_OK) return FR_ERR;
    return record(run, &run->found->items, &run->found->count, holder, section, at);
}

static int collect_child(collection *run, cJSON *child, char *place, const position *parent) {
    if (place == NULL) {
        fr_error_set(run->err, "out of memory reading the sections of \"%s\"", run->origin);
        return FR_ERR;
    }
    position at = *parent;
    int below_root = parent->place[0] == '\0';
    at.place = place;
    at.holds_instances = below_root && strcmp(child->string, "toolchains") == 0;
    at.is_instance = parent->holds_instances;
    if (below_root) at.allowed = allows_sections(child->string);
    at.holds_names = below_root && at.allowed;
    if (at.is_instance) at.instance = child->string;
    int status = collect_in(run, child, &at);
    free(place);
    return status;
}

static int collect_sections_of(collection *run, cJSON *table, const position *at) {
    for (cJSON *child = table->child; child != NULL; child = child->next) {
        int status = FR_OK;
        if (fr_host_key_is_selector(child->string)) {
            status = collect_section(run, table, child, at);
        } else if (at->allowed) {
            status = look_for_near_miss(run, table, child, at);
        }
        if (status != FR_OK) return FR_ERR;
    }
    return FR_OK;
}

static int collect_in(collection *run, cJSON *value, const position *at) {
    if (cJSON_IsObject(value) && collect_sections_of(run, value, at) != FR_OK) return FR_ERR;
    int index = 0;
    for (cJSON *child = value->child; child != NULL; child = child->next, index++) {
        int in_a_list = cJSON_IsArray(value);
        if (child->child == NULL) continue;
        if (!in_a_list && fr_host_key_is_selector(child->string)) continue;
        char *place = in_a_list ? place_of_entry(at->place, child, index)
                                : fr_section_place_below(at->place, child->string);
        if (collect_child(run, child, place, at) != FR_OK) return FR_ERR;
    }
    return FR_OK;
}

int fr_sections_collect(cJSON *document, const char *origin, fr_section_list *out, fr_error *err) {
    memset(out, 0, sizeof *out);
    if (!cJSON_IsObject(document)) return FR_OK;
    collection run = { origin, out, err };
    position root = { "", 0, 0, 0, 0, NULL };
    if (collect_in(&run, document, &root) == FR_OK) return FR_OK;
    fr_section_list_free(out);
    return FR_ERR;
}

void fr_section_list_free(fr_section_list *sections) {
    for (size_t index = 0; index < sections->count; index++) free(sections->items[index].place);
    for (size_t index = 0; index < sections->suspect_count; index++) {
        free(sections->suspects[index].place);
    }
    free(sections->items);
    free(sections->suspects);
    memset(sections, 0, sizeof *sections);
}
