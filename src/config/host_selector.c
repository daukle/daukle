#include "config/host_selector.h"

#include "util/error.h"

#include <stdio.h>
#include <string.h>

static const char SELECTOR_PREFIX[] = "on ";
#define SELECTOR_PREFIX_LENGTH (sizeof SELECTOR_PREFIX - 1)

static const char *const SYSTEMS[] = { "windows", "linux", "macos" };
static const char *const ARCHITECTURES[] = { "x86_64", "aarch64", "x86" };
static const char *const C_LIBRARIES[] = { "gnu", "musl" };

#define COUNT_OF(list) (sizeof(list) / sizeof *(list))

typedef struct {
    const char *start;
    size_t length;
} text_span;

static fr_host this_machine(void) {
    fr_host host;
#if defined(_WIN32)
    host.system = "windows";
#elif defined(__APPLE__)
    host.system = "macos";
#else
    host.system = "linux";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
    host.architecture = "aarch64";
#elif defined(__x86_64__) || defined(_M_X64)
    host.architecture = "x86_64";
#else
    host.architecture = "x86";
#endif
    return host;
}

static fr_host chosen_host;
static int host_is_chosen;

fr_host fr_host_current(void) {
    return host_is_chosen ? chosen_host : this_machine();
}

void fr_host_set_current(const fr_host *host) {
    host_is_chosen = host != NULL;
    if (host != NULL) chosen_host = *host;
}

size_t fr_host_known_count(void) {
    return COUNT_OF(SYSTEMS) * COUNT_OF(ARCHITECTURES);
}

fr_host fr_host_known(size_t index) {
    fr_host host = { SYSTEMS[index / COUNT_OF(ARCHITECTURES)],
                     ARCHITECTURES[index % COUNT_OF(ARCHITECTURES)] };
    return host;
}

static const char *find_name(const char *const *names, size_t count, text_span word) {
    for (size_t index = 0; index < count; index++) {
        if (strlen(names[index]) == word.length &&
            memcmp(names[index], word.start, word.length) == 0) {
            return names[index];
        }
    }
    return NULL;
}

static int word_is(text_span word, const char *text) {
    return find_name(&text, 1, word) != NULL;
}

static void refuse_unknown_word(text_span word, fr_error *err) {
    char advice[160];
    const char *nearest = fr_host_nearest_name(word.start, word.length);
    if (nearest != NULL) {
        snprintf(advice, sizeof advice, ": did you mean \"%s\"?", nearest);
    } else {
        snprintf(advice, sizeof advice, ". A compiler cannot be named: which one builds is known"
                                        " only after the build is configured");
    }
    fr_error_set(err, "\"%.*s\" is not a system (windows, linux, macos) or an architecture"
                      " (x86_64, aarch64, x86)%s", (int) word.length, word.start, advice);
}

static int refuse_word(text_span word, const fr_host *before, fr_error *err) {
    int length = (int) word.length;
    if (word.length == 0 || memchr(word.start, ',', word.length) != NULL) {
        fr_error_set(err, "words are separated by one space and hosts by a comma and a space, as"
                          " in \"on windows, macos aarch64\"");
    } else if (word_is(word, "not")) {
        fr_error_set(err, "there is no \"not\": name every host the section applies on");
    } else if (find_name(C_LIBRARIES, COUNT_OF(C_LIBRARIES), word) != NULL) {
        int after_linux = before->system != NULL && strcmp(before->system, "linux") == 0;
        fr_error_set(err, after_linux ? "the C library \"%.*s\" is not served yet: name the system"
                                        " and the architecture alone"
                                      : "the C library \"%.*s\" may stand only after linux",
                     length, word.start);
    } else {
        refuse_unknown_word(word, err);
    }
    return FR_ERR;
}

static int read_word(text_span word, fr_host *host, fr_error *err) {
    const char *system = find_name(SYSTEMS, COUNT_OF(SYSTEMS), word);
    const char *architecture = find_name(ARCHITECTURES, COUNT_OF(ARCHITECTURES), word);
    if (system == NULL && architecture == NULL) return refuse_word(word, host, err);
    if (host->architecture != NULL || (system != NULL && host->system != NULL)) {
        fr_error_set(err, "a host is a system, an architecture, or a system then an architecture,"
                          " and \"%.*s\" does not fit there: hosts are separated by a comma",
                     (int) word.length, word.start);
        return FR_ERR;
    }
    if (system != NULL) {
        host->system = system;
    } else {
        host->architecture = architecture;
    }
    return FR_OK;
}

/* Leaves a part the text does not name NULL. */
static int read_host(text_span text, fr_host *out, fr_error *err) {
    memset(out, 0, sizeof *out);
    const char *end = text.start + text.length;
    for (const char *cursor = text.start;; cursor++) {
        const char *space = memchr(cursor, ' ', (size_t) (end - cursor));
        text_span word = { cursor, (size_t) ((space == NULL ? end : space) - cursor) };
        if (read_word(word, out, err) != FR_OK) return FR_ERR;
        if (space == NULL) return FR_OK;
        cursor = space;
    }
}

/* Takes the next host off *rest, which becomes NULL after the last one. */
static text_span next_host(const char **rest) {
    const char *separator = strstr(*rest, ", ");
    text_span host = { *rest, separator == NULL ? strlen(*rest) : (size_t) (separator - *rest) };
    *rest = separator == NULL ? NULL : separator + 2;
    return host;
}

int fr_host_read(const char *text, fr_host *out, fr_error *err) {
    const char *rest = text;
    text_span first = next_host(&rest);
    if (rest != NULL) {
        fr_error_set(err, "\"%s\" names several hosts where one is expected", text);
        return FR_ERR;
    }
    if (read_host(first, out, err) != FR_OK) return FR_ERR;
    fr_host here = fr_host_current();
    if (out->system == NULL) out->system = here.system;
    if (out->architecture == NULL) out->architecture = here.architecture;
    return FR_OK;
}

int fr_host_key_is_selector(const char *key) {
    return strncmp(key, SELECTOR_PREFIX, SELECTOR_PREFIX_LENGTH) == 0;
}

static int names_anything_known(const char *key) {
    const char *rest = key + SELECTOR_PREFIX_LENGTH;
    while (*rest != '\0') {
        size_t length = strcspn(rest, " ,");
        if (fr_host_nearest_name(rest, length) != NULL) return 1;
        rest += length;
        rest += strspn(rest, " ,");
    }
    return 0;
}

/* A key naming no host at all is likely a setting of the project's own, whose author has to hear
   that the name is taken before hearing what a section may name. */
static int refuse_selector(const char *key, const fr_error *reason, fr_error *err) {
    fr_error_set(err, "%s%s", names_anything_known(key) ? ""
                          : "a key that starts with \"on \" belongs to daukle and names a host, so a"
                            " setting of your own needs another name: ", reason->message);
    return FR_ERR;
}

int fr_host_selector_check(const char *key, fr_error *err) {
    const char *rest = key + SELECTOR_PREFIX_LENGTH;
    while (rest != NULL) {
        fr_host pattern;
        fr_error reason;
        if (read_host(next_host(&rest), &pattern, &reason) != FR_OK) {
            return refuse_selector(key, &reason, err);
        }
    }
    return FR_OK;
}

static int facts_named_about(const fr_host *pattern, const fr_host *host) {
    int facts = 0;
    if (pattern->system != NULL) {
        if (strcmp(pattern->system, host->system) != 0) return 0;
        facts++;
    }
    if (pattern->architecture != NULL) {
        if (strcmp(pattern->architecture, host->architecture) != 0) return 0;
        facts++;
    }
    return facts;
}

int fr_host_selector_facts(const char *key, const fr_host *host) {
    int most = 0;
    const char *rest = key + SELECTOR_PREFIX_LENGTH;
    while (rest != NULL) {
        fr_host pattern;
        fr_error unreadable;
        if (read_host(next_host(&rest), &pattern, &unreadable) != FR_OK) return 0;
        int facts = facts_named_about(&pattern, host);
        if (facts > most) most = facts;
    }
    return most;
}
