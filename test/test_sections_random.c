#include "greatest.h"

#include "config/sections.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DOCUMENT_COUNT 10000u

static const char *const KEYS[] = { "a", "b", "l" };
static const char *const SELECTORS[] = {
    "on linux", "on x86_64", "on windows", "on linux x86_64", "on macos, linux x86_64",
    "on linux, macos", "on aarch64"
};
#define COUNT_OF(list) ((int) (sizeof(list) / sizeof *(list)))

static const fr_host LINUX = { "linux", "x86_64" };

static unsigned random_state;

static int random_below(int limit) {
    random_state = random_state * 1103515245u + 12345u;
    return (int) ((random_state >> 16) % (unsigned) limit);
}

static cJSON *random_table(int depth, int with_sections);

static cJSON *random_list(int depth, int with_sections) {
    cJSON *list = cJSON_CreateArray();
    for (int left = random_below(3); left > 0; left--) {
        cJSON *entry = random_below(2) == 0 ? cJSON_CreateNumber(random_below(3))
                                            : random_table(depth - 1, with_sections);
        cJSON_AddItemToArray(list, entry);
    }
    return list;
}

static cJSON *random_value(int depth, int with_sections) {
    int kind = random_below(depth > 0 ? 4 : 2);
    if (kind == 2) return random_table(depth, with_sections);
    if (kind == 3) return random_list(depth, with_sections);
    return cJSON_CreateNumber(random_below(3));
}

static void add_random_keys(cJSON *table, int depth, int with_sections) {
    for (int left = random_below(3) + (depth > 0); left > 0; left--) {
        const char *key = KEYS[random_below(COUNT_OF(KEYS))];
        if (cJSON_HasObjectItem(table, key)) continue;
        cJSON_AddItemToObject(table, key, random_value(depth - 1, with_sections));
    }
}

static cJSON *random_table(int depth, int with_sections) {
    cJSON *table = cJSON_CreateObject();
    add_random_keys(table, depth, with_sections);
    for (int left = with_sections ? random_below(4) : 0; left > 0; left--) {
        const char *key = SELECTORS[random_below(COUNT_OF(SELECTORS))];
        if (cJSON_HasObjectItem(table, key)) continue;
        cJSON_AddItemToObject(table, key, random_table(depth - 1, 0));
    }
    return table;
}

static cJSON *random_document(unsigned seed) {
    random_state = seed;
    cJSON *document = cJSON_CreateObject();
    cJSON *toolchains = cJSON_AddObjectToObject(document, "toolchains");
    cJSON_AddItemToObject(toolchains, "stub", random_table(3, 1));
    if (random_below(2) == 0) return document;
    cJSON *section = cJSON_CreateObject();
    cJSON_AddItemToObject(section, "stub", random_table(2, 0));
    cJSON_AddItemToObject(toolchains, SELECTORS[random_below(COUNT_OF(SELECTORS))], section);
    return document;
}

static int is_section(const cJSON *value) {
    return value->string != NULL && fr_host_key_is_selector(value->string);
}

static int holds_a_section(const cJSON *value) {
    for (const cJSON *child = value->child; child != NULL; child = child->next) {
        if (is_section(child) || holds_a_section(child)) return 1;
    }
    return 0;
}

static void reverse_sections_of(cJSON *table) {
    cJSON *taken[COUNT_OF(SELECTORS)];
    int count = 0;
    cJSON *next = NULL;
    for (cJSON *child = table->child; child != NULL; child = next) {
        next = child->next;
        if (is_section(child)) taken[count++] = cJSON_DetachItemViaPointer(table, child);
    }
    while (count > 0) {
        cJSON *section = taken[--count];
        cJSON_AddItemToObject(table, section->string, section);
    }
}

static void reverse_sections(cJSON *value) {
    if (cJSON_IsObject(value)) reverse_sections_of(value);
    for (cJSON *child = value->child; child != NULL; child = child->next) reverse_sections(child);
}

/* Equal sections append in the order they stand, so only what is no list has to stay the same. */
static void empty_lists(cJSON *value) {
    while (cJSON_IsArray(value) && value->child != NULL) cJSON_DeleteItemFromArray(value, 0);
    for (cJSON *child = value->child; child != NULL; child = child->next) empty_lists(child);
}

/* NULL, or what is wrong with merging document. */
static const char *merge_twice_and_reversed(const cJSON *document) {
    fr_error err;
    const char *wrong = NULL;
    cJSON *merged = cJSON_Duplicate(document, 1);
    cJSON *reversed = cJSON_Duplicate(document, 1);
    reverse_sections(reversed);
    int status = fr_sections_apply(merged, &LINUX, "daukle.toml", NULL, &err);
    if (status != fr_sections_apply(reversed, &LINUX, "daukle.toml", NULL, &err)) {
        wrong = "accepted in one order of its sections alone";
    } else if (status == FR_OK) {
        cJSON *again = cJSON_Duplicate(merged, 1);
        if (holds_a_section(merged)) wrong = "a section is left";
        fr_sections_apply(again, &LINUX, "daukle.toml", NULL, &err);
        if (!cJSON_Compare(again, merged, 1)) wrong = "a second merge changes it";
        empty_lists(merged);
        empty_lists(reversed);
        if (!cJSON_Compare(merged, reversed, 1)) wrong = "a value depends on the order";
        cJSON_Delete(again);
    }
    cJSON_Delete(merged);
    cJSON_Delete(reversed);
    return wrong;
}

TEST the_order_of_sections_decides_neither_a_refusal_nor_a_value(void) {
    static char message[2048];
    for (unsigned seed = 1; seed <= DOCUMENT_COUNT; seed++) {
        cJSON *document = random_document(seed);
        const char *wrong = merge_twice_and_reversed(document);
        if (wrong != NULL) {
            char *text = cJSON_PrintUnformatted(document);
            snprintf(message, sizeof message, "seed %u, %s: %s", seed, wrong, text);
            free(text);
        }
        cJSON_Delete(document);
        ASSERTm(message, wrong == NULL);
    }
    PASS();
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
    GREATEST_MAIN_BEGIN();
    RUN_TEST(the_order_of_sections_decides_neither_a_refusal_nor_a_value);
    GREATEST_MAIN_END();
}
