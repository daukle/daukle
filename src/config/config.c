#include "config/config.h"

#include "config/config_lua.h"
#include "config/manifest.h"
#include "config/sections.h"
#include "lua/lua_sandbox.h"
#include "lua/lua_verbs.h"
#include "plugin/plugins.h"
#include "project/derived.h"
#include "project/region.h"
#include "util/error.h"
#include "util/tree.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *extension_of(const char *file_path) {
    const char *dot = strrchr(file_path, '.');
    return dot == NULL ? "" : dot + 1;
}

/* The part of a manifest path a chunk can pass back to daukle.read, which
   resolves against the manifest's DIRECTORY and not the working one. */
static const char *file_name_of(const char *file_path) {
    const char *slash = strrchr(file_path, '/');
    const char *backslash = strrchr(file_path, '\\');
    const char *last = slash > backslash ? slash : backslash;
    return last != NULL ? last + 1 : file_path;
}

static char *directory_of(const char *file_path) {
    const char *slash = strrchr(file_path, '/');
    const char *backslash = strrchr(file_path, '\\');
    const char *last;
    if (slash == NULL) {
        last = backslash;
    } else if (backslash == NULL) {
        last = slash;
    } else {
        last = slash > backslash ? slash : backslash;
    }
    if (last == NULL) {
        char *here = malloc(2);
        if (here != NULL) memcpy(here, ".", 2);
        return here;
    }
    size_t length = (size_t) (last - file_path);
    char *directory = malloc(length + 1);
    if (directory != NULL) {
        memcpy(directory, file_path, length);
        directory[length] = '\0';
    }
    return directory;
}

static char *join(const char *directory, const char *name) {
    size_t length = strlen(directory) + 1 + strlen(name) + 1;
    char *path = malloc(length);
    if (path != NULL) snprintf(path, length, "%s/%s", directory, name);
    return path;
}

static int file_exists(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return 0;
    fclose(file);
    return 1;
}

static void describe_formats(const fr_registry *registry, char *out, size_t out_size) {
    size_t written = 0;
    out[0] = '\0';
    for (size_t index = 0; index < fr_registry_config_count(registry); index++) {
        const fr_config_plugin *plugin = fr_registry_config_at(registry, index);
        int added = snprintf(out + written, out_size - written,
                             written == 0 ? "%s" : ", %s", plugin->file_name);
        if (added < 0 || (size_t) added >= out_size - written) break;
        written += (size_t) added;
    }
}

const fr_config_plugin *fr_config_plugin_for(const fr_registry *registry, const char *file_path,
                                             fr_error *err) {
    char capability[128];
    snprintf(capability, sizeof capability, "daukle.config/%s", extension_of(file_path));
    const fr_config_plugin *plugin = fr_registry_config(registry, capability);
    if (plugin == NULL) {
        char expected[256];
        describe_formats(registry, expected, sizeof expected);
        fr_error_set(err, "\"%s\": no config format reads \"%s\": daukle reads %s",
                     file_path, extension_of(file_path), expected);
    }
    return plugin;
}

/* Runs one script over *document, which becomes what the script made of it, or NULL with it freed
   after a failure. A section the script wrote is refused here, while its file is known. */
static int run_overlay(const fr_config_plugin *plugin, const char *path, const char *directory,
                       fr_registry *registry, cJSON **document, fr_error *err) {
    char *text = NULL;
    cJSON *next = NULL;
    int status = fr_file_read_text(path, &text, err);
    if (status == FR_OK) {
        status = plugin->load(plugin->state, text, path, directory, registry, *document, &next, err);
    }
    if (status == FR_OK && fr_sections_refuse_late(next, path, err) != FR_OK) {
        cJSON_Delete(next);
        status = FR_ERR;
    }
    free(text);
    cJSON_Delete(*document);
    *document = status == FR_OK ? next : NULL;
    return status;
}

static int apply_overlays(const char *directory, fr_registry *registry,
                          cJSON *document, cJSON **out, fr_error *err) {
    cJSON *current = document;
    for (size_t index = 0; index < fr_registry_config_count(registry); index++) {
        const fr_config_plugin *plugin = fr_registry_config_at(registry, index);
        if (!plugin->overlay) continue;

        char *path = join(directory, plugin->file_name);
        if (path == NULL) {
            fr_error_set(err, "out of memory joining \"%s\"", plugin->file_name);
            cJSON_Delete(current);
            return FR_ERR;
        }
        if (!file_exists(path)) {
            free(path);
            continue;
        }

        int status = run_overlay(plugin, path, directory, registry, &current, err);
        free(path);
        if (status != FR_OK) return FR_ERR;
    }
    *out = current;
    return FR_OK;
}

typedef struct {
    char **names;
    size_t count;
    int want_directories;
    int out_of_memory;
} name_list;

static void collect_name(const char *name, int is_directory, int is_link, void *context) {
    name_list *list = context;
    if (is_link || is_directory != list->want_directories || list->out_of_memory) return;
    char **grown = realloc(list->names, (list->count + 1) * sizeof *grown);
    char *copy = grown == NULL ? NULL : malloc(strlen(name) + 1);
    if (grown != NULL) list->names = grown;
    if (copy == NULL) {
        list->out_of_memory = 1;
        return;
    }
    strcpy(copy, name);
    list->names[list->count++] = copy;
}

static int compare_names(const void *left, const void *right) {
    return strcmp(*(char *const *) left, *(char *const *) right);
}

static void free_names(name_list *list) {
    for (size_t index = 0; index < list->count; index++) free(list->names[index]);
    free(list->names);
}

/* @implNote an unreadable directory lists as empty, the same as a missing one. */
static int sorted_names(const char *directory, int want_directories, name_list *out, fr_error *err) {
    memset(out, 0, sizeof *out);
    out->want_directories = want_directories;
    fr_list_directory(directory, collect_name, out);
    if (out->out_of_memory) {
        free_names(out);
        memset(out, 0, sizeof *out);
        fr_error_set(err, "out of memory listing \"%s\"", directory);
        return FR_ERR;
    }
    if (out->count > 1) qsort(out->names, out->count, sizeof *out->names, compare_names);
    return FR_OK;
}

static int apply_one_pin_file(const char *path, const char *directory, fr_registry *registry,
                              cJSON **current, fr_error *err) {
    fr_error not_a_format;
    const fr_config_plugin *plugin = fr_config_plugin_for(registry, path, &not_a_format);
    if (plugin == NULL || !plugin->overlay) return FR_OK;

    fr_lua_env_reads_accumulate(1);
    int status = run_overlay(plugin, path, directory, registry, current, err);
    fr_lua_env_reads_accumulate(0);
    return status;
}

static int apply_pin_directory(const char *pins_dir, const char *pins_dir_name,
                               const char *directory, fr_registry *registry, cJSON **current,
                               fr_error *err) {
    name_list files;
    if (sorted_names(pins_dir, 0, &files, err) != FR_OK) return FR_ERR;
    int status = FR_OK;
    for (size_t index = 0; index < files.count && status == FR_OK; index++) {
        if (fr_lua_sandbox_pin_was_included(pins_dir_name, files.names[index])) continue;
        char *path = join(pins_dir, files.names[index]);
        if (path == NULL) {
            fr_error_set(err, "out of memory joining \"%s\"", files.names[index]);
            status = FR_ERR;
            break;
        }
        status = apply_one_pin_file(path, directory, registry, current, err);
        free(path);
    }
    free_names(&files);
    return status;
}

/* Every file an overlay format reads directly inside daukle/<dir>/, applied
   last and in sorted order, so a resolver's committed output needs no include
   line and a deleted one is simply absent. D-201. */
static int apply_pin_files(const char *directory, fr_registry *registry, cJSON *document,
                           cJSON **out, fr_error *err) {
    cJSON *current = document;
    char *root = join(directory, fr_generated_root_name());
    if (root == NULL) {
        fr_error_set(err, "out of memory joining the committed directory");
        cJSON_Delete(current);
        return FR_ERR;
    }
    name_list directories;
    int status = sorted_names(root, 1, &directories, err);
    for (size_t index = 0; index < directories.count && status == FR_OK; index++) {
        char *pins_dir = join(root, directories.names[index]);
        if (pins_dir == NULL) {
            fr_error_set(err, "out of memory joining \"%s\"", directories.names[index]);
            status = FR_ERR;
            break;
        }
        status = apply_pin_directory(pins_dir, directories.names[index], directory, registry,
                                     &current, err);
        free(pins_dir);
    }
    free_names(&directories);
    free(root);
    fr_lua_sandbox_forget_included_pins();
    if (status != FR_OK) {
        cJSON_Delete(current);
        return FR_ERR;
    }
    *out = current;
    return FR_OK;
}

static char running_manifest[256];

int fr_config_names_a_manifest(const fr_config_plugin *plugin, const char *file_name) {
    const char *name = file_name_of(file_name);
    return strcmp(name, plugin->file_name) == 0 || strcmp(name, running_manifest) == 0;
}

int fr_config_read_document(const fr_config_plugin *plugin, const char *file_path,
                            const char *directory, fr_registry *registry, cJSON **out,
                            fr_section_report *report, fr_error *err) {
    memset(report, 0, sizeof *report);
    char *text = NULL;
    if (fr_file_read_text(file_path, &text, err) != FR_OK) return FR_ERR;
    int status = plugin->load(plugin->state, text, file_path, directory, registry, NULL, out, err);
    free(text);
    if (status != FR_OK) return FR_ERR;

    fr_host host = fr_host_current();
    status = plugin->overlay ? fr_sections_refuse_late(*out, file_path, err)
                             : fr_sections_apply(*out, &host, file_path, report, err);
    if (status == FR_OK) return FR_OK;
    cJSON_Delete(*out);
    *out = NULL;
    return FR_ERR;
}

static int load_plugins_of(const cJSON *document, const char *file_path, const char *directory,
                           fr_registry *registry, fr_error *err) {
    fr_lua_verbs_set_manifest_name(file_name_of(file_path));
    int status = fr_plugins_load(registry, document, directory, err);
    fr_lua_verbs_set_manifest_name(NULL);
    return status;
}

/* Takes ownership of document, whatever this returns. */
static int extend_document(const fr_config_plugin *plugin, const char *file_path,
                           const char *directory, fr_registry *registry, cJSON *document,
                           cJSON **out, fr_error *err) {
    /* Unconditional: the plugins table belongs to the root manifest, not to its format. */
    if (load_plugins_of(document, file_path, directory, registry, err) != FR_OK) {
        cJSON_Delete(document);
        return FR_ERR;
    }
    cJSON *overlaid = document;
    if (!plugin->overlay
        && apply_overlays(directory, registry, document, &overlaid, err) != FR_OK) {
        return FR_ERR;
    }
    return apply_pin_files(directory, registry, overlaid, out, err);
}

static int load_from_directory(const fr_config_plugin *plugin, const char *file_path,
                               const char *directory, fr_registry *registry, fr_manifest *out,
                               fr_error *err) {
    cJSON *document = NULL;
    fr_section_report sections;
    if (fr_config_read_document(plugin, file_path, directory, registry, &document, &sections, err)
        != FR_OK) {
        return FR_ERR;
    }
    cJSON *final = NULL;
    int status = extend_document(plugin, file_path, directory, registry, document, &final, err);
    if (status == FR_OK) status = fr_manifest_from_document(final, file_path, out, err);
    if (status == FR_OK) {
        out->sections = sections;
    } else {
        fr_section_report_free(&sections);
    }
    return status;
}

int fr_config_load_file(const char *file_path, fr_registry *registry, fr_manifest *out, fr_error *err) {
    memset(out, 0, sizeof *out);
    fr_lua_sandbox_forget_included_pins();
    snprintf(running_manifest, sizeof running_manifest, "%s", file_name_of(file_path));

    const fr_config_plugin *plugin = fr_config_plugin_for(registry, file_path, err);
    if (plugin == NULL) return FR_ERR;

    char *directory = directory_of(file_path);
    if (directory == NULL) {
        fr_error_set(err, "out of memory deriving the directory of \"%s\"", file_path);
        return FR_ERR;
    }
    int status = load_from_directory(plugin, file_path, directory, registry, out, err);
    free(directory);
    return status;
}

int fr_config_find(const char *directory, const fr_registry *registry, char **out_path, fr_error *err) {
    *out_path = NULL;
    char *primary = NULL;
    char *overlay = NULL;

    for (size_t index = 0; index < fr_registry_config_count(registry); index++) {
        const fr_config_plugin *plugin = fr_registry_config_at(registry, index);
        char *path = join(directory, plugin->file_name);
        if (path == NULL) {
            fr_error_set(err, "out of memory joining \"%s\"", plugin->file_name);
            free(primary);
            free(overlay);
            return FR_ERR;
        }
        if (!file_exists(path)) {
            free(path);
            continue;
        }
        if (plugin->overlay) {
            free(overlay);
            overlay = path;
        } else if (primary != NULL) {
            fr_error_set(err, "\"%s\" holds both \"%s\" and \"%s\": keep one",
                         directory, primary, path);
            free(primary);
            free(overlay);
            free(path);
            return FR_ERR;
        } else {
            primary = path;
        }
    }

    if (primary != NULL) {
        free(overlay);
        *out_path = primary;
        return FR_OK;
    }
    if (overlay != NULL) {
        *out_path = overlay;
        return FR_OK;
    }
    char expected[256];
    describe_formats(registry, expected, sizeof expected);
    fr_error_set(err, "\"%s\" holds no manifest: expected one of %s", directory, expected);
    return FR_ERR;
}
