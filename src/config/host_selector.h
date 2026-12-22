#ifndef DAUKLE_HOST_SELECTOR_H
#define DAUKLE_HOST_SELECTOR_H

#include "util/types.h"

#include <stddef.h>

/* The machine daukle builds on, in daukle's own spellings, which are not any
   vendor's: x86_64 rather than x64, and linux for every system that is not
   Windows or Apple's. Both names are constants and never freed. */
typedef struct {
    const char *system;
    const char *architecture;
} fr_host;

/* The machine this process answers for: its own unless fr_host_set_current said otherwise. */
fr_host fr_host_current(void);

/* Makes every reader of the manifest answer for host, or for this machine again when NULL. */
void fr_host_set_current(const fr_host *host);

/* Every host a selector can name, so a manifest is checked for all of them on each. */
size_t fr_host_known_count(void);
fr_host fr_host_known(size_t index);

/* Reads one host, such as "windows x86_64". A part left out is this machine's own. */
int fr_host_read(const char *text, fr_host *out, fr_error *err);

/* True for every key the "on <host>" form reserves, a misspelled one included. */
int fr_host_key_is_selector(const char *key);

/* Refuses a reserved key the grammar does not read, saying which word is wrong. */
int fr_host_selector_check(const char *key, fr_error *err);

/* The name of a system or an architecture word is a misspelling or another name of, or NULL. */
const char *fr_host_nearest_name(const char *word, size_t length);

typedef enum { FR_HOST_KEY_PLAIN, FR_HOST_KEY_MISSPELLED, FR_HOST_KEY_SUSPECT } fr_host_key_kind;

/* Whether key, which is no selector, was meant as one, and its right spelling then: misspelled
   when only the case of its letters is wrong, and suspect when it joins its words by dashes or
   underscores, as a name of the project's own may. */
fr_host_key_kind fr_host_key_meant(const char *key, char *spelling, size_t size);

/* How many facts about host the key names, a system and an architecture being one each, or 0
   when it does not apply there. The most exact of several hosts counts. */
int fr_host_selector_facts(const char *key, const fr_host *host);

#endif
