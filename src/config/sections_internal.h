#ifndef DAUKLE_SECTIONS_INTERNAL_H
#define DAUKLE_SECTIONS_INTERNAL_H

#include "config/host_selector.h"
#include "util/types.h"

#include "cJSON.h"

#include <stddef.h>

/* One section where it stands. holder is the table it changes and place names that table for a
   reader; instance is the toolchain instance it is inside, or NULL. holder, table and instance
   are borrowed from the document. */
typedef struct {
    cJSON *holder;
    cJSON *table;
    char *place;
    const char *instance;
} fr_section;

typedef struct {
    fr_section *items;
    size_t count;
    /* Tables under a key that may have been meant as a section, which nothing merges. */
    fr_section *suspects;
    size_t suspect_count;
} fr_section_list;

/* Room for the right spelling of any key that can be told to be a section. */
#define FR_SELECTOR_SPELLING_SIZE 128

/* Finds every section in the order they stand, an outer table's before an inner one's, and
   refuses one whose key, place or shape is wrong whatever the host. */
int fr_sections_collect(cJSON *document, const char *origin, fr_section_list *out, fr_error *err);
void fr_section_list_free(fr_section_list *sections);

/* Takes the sections out of the document and merges the ones that apply on host. */
int fr_sections_merge(const fr_section_list *sections, const fr_host *host, const char *origin,
                      fr_error *err);

/* Fills applying with the sections that apply on host in the order they are merged, fewer facts
   first, and answers how many. applying has room for every section. */
size_t fr_sections_applying(const fr_section_list *sections, const fr_host *host,
                            const fr_section **applying);

/* Records what the sections are before a merge takes them out of the document. */
int fr_sections_describe(const fr_section_list *sections, const cJSON *document,
                         const fr_host *host, fr_section_report *out);

/* "parent.key", or key alone at the root. The caller frees it; NULL when out of memory. */
char *fr_section_place_below(const char *parent, const char *key);

#endif
