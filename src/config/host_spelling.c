#include "config/host_selector.h"

#include <stdio.h>
#include <string.h>

#define WORD_LIMIT 16

/* What other tools call the systems and architectures. */
static const struct {
    const char *other;
    const char *name;
} OTHER_NAMES[] = {
    { "win", "windows" }, { "win32", "windows" }, { "win64", "windows" },
    { "mac", "macos" }, { "osx", "macos" }, { "darwin", "macos" },
    { "x64", "x86_64" }, { "amd64", "x86_64" }, { "arm64", "aarch64" },
    { "i386", "x86" }, { "i686", "x86" }
};

static void to_lower(char *text) {
    for (; *text != '\0'; text++) {
        if (*text >= 'A' && *text <= 'Z') *text = (char) (*text - 'A' + 'a');
    }
}

static size_t least(size_t left, size_t right) {
    return left < right ? left : right;
}

/* The Levenshtein distance of two words shorter than WORD_LIMIT. */
static size_t edit_distance(const char *left, const char *right) {
    size_t row[WORD_LIMIT];
    size_t columns = strlen(right);
    for (size_t column = 0; column <= columns; column++) row[column] = column;
    for (size_t line = 1; left[line - 1] != '\0'; line++) {
        size_t diagonal = row[0];
        row[0] = line;
        for (size_t column = 1; column <= columns; column++) {
            size_t replaced = diagonal + (left[line - 1] != right[column - 1]);
            diagonal = row[column];
            row[column] = least(replaced, least(row[column], row[column - 1]) + 1);
        }
    }
    return row[columns];
}

/* A short word is close to too much, so it is allowed less. */
static int is_close(const char *word, const char *name) {
    return edit_distance(word, name) <= (strlen(word) < 5 ? 1u : 2u);
}

const char *fr_host_nearest_name(const char *word, size_t length) {
    char lowered[WORD_LIMIT];
    if (length < 3 || length >= sizeof lowered) return NULL;
    memcpy(lowered, word, length);
    lowered[length] = '\0';
    to_lower(lowered);
    for (size_t index = 0; index < sizeof OTHER_NAMES / sizeof *OTHER_NAMES; index++) {
        if (strcmp(OTHER_NAMES[index].other, lowered) == 0) return OTHER_NAMES[index].name;
    }
    for (size_t index = 0; index < fr_host_known_count(); index++) {
        fr_host host = fr_host_known(index);
        if (is_close(lowered, host.system)) return host.system;
        if (is_close(lowered, host.architecture)) return host.architecture;
    }
    return NULL;
}

static int reads_as_selector(const char *key) {
    fr_error unreadable;
    return fr_host_key_is_selector(key) && fr_host_selector_check(key, &unreadable) == FR_OK;
}

static void split_joined_words(char *key) {
    for (char *cursor = key; *cursor != '\0'; cursor++) {
        if (*cursor == '-' || *cursor == '_') *cursor = ' ';
    }
    for (char *found = key; (found = strstr(found, "x86 64")) != NULL; found++) found[3] = '_';
}

fr_host_key_kind fr_host_key_meant(const char *key, char *spelling, size_t size) {
    if (strlen(key) >= size) return FR_HOST_KEY_PLAIN;
    snprintf(spelling, size, "%s", key);
    to_lower(spelling);
    if (reads_as_selector(spelling)) return FR_HOST_KEY_MISSPELLED;
    split_joined_words(spelling);
    return reads_as_selector(spelling) ? FR_HOST_KEY_SUSPECT : FR_HOST_KEY_PLAIN;
}
