#ifndef DAUKLE_CONFIG_H
#define DAUKLE_CONFIG_H

#include "plugin/registry.h"
#include "util/types.h"

/* Dispatches on the file's extension alone, so the set of formats is whatever
   is registered and this module never names one. */
int fr_config_load_file(const char *file_path, fr_registry *registry, fr_manifest *out, fr_error *err);

/* The manifest as its own file says it, merged for this host, with no plugin loaded and no
   overlay applied. The caller frees *out and report after a success. */
int fr_config_read_document(const fr_config_plugin *plugin, const char *file_path,
                            const char *directory, fr_registry *registry, struct cJSON **out,
                            fr_section_report *report, fr_error *err);
/* Whether file_name names a manifest: the format's own, or the one last loaded by
   fr_config_load_file. Any other file of the format is a plugin's own data. */
int fr_config_names_a_manifest(const fr_config_plugin *plugin, const char *file_name);
int fr_config_find(const char *directory, const fr_registry *registry, char **out_path, fr_error *err);

/* The registered format that owns file_path's extension, or NULL with err set
   naming the extension. Exposed so a caller reading a manifest for itself,
   rather than through fr_config_load_file, dispatches through the registry
   instead of keeping a second extension-to-format table of its own. The
   registry stores plugins by value, so the returned pointer is owned by
   registry and is invalid after fr_registry_destroy. */
const fr_config_plugin *fr_config_plugin_for(const fr_registry *registry, const char *file_path,
                                             fr_error *err);

#endif
