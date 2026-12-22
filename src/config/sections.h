#ifndef DAUKLE_SECTIONS_H
#define DAUKLE_SECTIONS_H

#include "config/host_selector.h"
#include "util/types.h"

struct cJSON;

/* Merges every "on <host>" section that applies on host into the table holding it and removes
   them all, so no later reader knows sections exist. Everything fr_sections_check refuses is
   refused first. A document this failed on is only good for deleting. report may be NULL;
   otherwise it is empty after a failure and the caller frees it after a success. */
int fr_sections_apply(struct cJSON *document, const fr_host *host, const char *origin,
                      fr_section_report *report, fr_error *err);

/* NULL, the default, discards what fr_sections_apply has to say of a key that may have been meant
   as a section. It speaks only when it is asked for a report, so once for each manifest loaded. */
void fr_sections_set_notice_sink(void (*sink)(const char *message));

/* Refuses a document whose sections are wrong on any host, whichever host this is. */
int fr_sections_check(const struct cJSON *document, const char *origin, fr_error *err);

/* Refuses a section in a document that has been a lua table: its keys have no order left, and
   the order of the file decides how sections merge. */
int fr_sections_refuse_late(const struct cJSON *document, const char *origin, fr_error *err);

/* The section that makes the toolchain instance name differ by host, or NULL when it reads
   alike on all of them. */
const char *fr_section_of_instance(const fr_section_report *report, const char *name);
void fr_section_report_free(fr_section_report *report);

#endif
