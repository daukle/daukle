#ifndef DAUKLE_SECTIONS_H
#define DAUKLE_SECTIONS_H

#include "config/host_selector.h"
#include "util/types.h"

struct cJSON;

/* Merges every "on <host>" section that applies on host into the table holding it and removes
   them all, so no later reader knows sections exist. Everything fr_sections_check refuses is
   refused first. A document this failed on is only good for deleting. */
int fr_sections_apply(struct cJSON *document, const fr_host *host, const char *origin,
                      fr_error *err);

/* Refuses a document whose sections are wrong on any host, whichever host this is. */
int fr_sections_check(const struct cJSON *document, const char *origin, fr_error *err);

#endif
