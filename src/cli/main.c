#include "cli/cli_internal.h"

#include "cli/cli.h"
#include "config/config.h"
#include "config/config_lua.h"
#include "config/sections.h"
#include "lua/lua_verbs.h"
#include "lua/luax.h"
#include "plugin/plugins.h"
#include "plugin/registry.h"
#include "plugin/resolvers.h"
#include "project/derived.h"
#include "project/region.h"
#include "project/sync.h"
#include "util/error.h"
#include "util/version.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_lua_log(const char *message) {
    fprintf(stderr, "daukle: %s\n", message);
}

static void print_notice(const char *message) {
    fprintf(stderr, "daukle: %s\n", message);
}

void fr_cli_report_error(const fr_error *err, int verbose) {
    fprintf(stderr, "daukle: %s\n", err->message);
    size_t memory_limit = fr_lua_memory_limit_reached();
    if (memory_limit != 0) {
        fprintf(stderr, "daukle: the Lua memory limit of %zu bytes was reached; raise it with"
                        " --lua-memory-limit <bytes>\n", memory_limit);
    }
    if (verbose) {
        const char *traceback = fr_lua_last_traceback();
        if (traceback != NULL) fprintf(stderr, "%s\n", traceback);
    }
}

/* sync.c keeps its own copy of this same small split rather than exposing one. */
char *fr_cli_manifest_directory(const char *manifest_path) {
    const char *last_slash = strrchr(manifest_path, '/');
    const char *last_backslash = strrchr(manifest_path, '\\');
    const char *last = last_slash;
    if (last_backslash != NULL && (last == NULL || last_backslash > last)) last = last_backslash;

    size_t length = last != NULL ? (size_t) (last - manifest_path) : 0;
    char *dir = malloc(length + 1);
    if (dir != NULL) {
        memcpy(dir, manifest_path, length);
        dir[length] = '\0';
    }
    return dir;
}

/* A NULL manifest_path means "search the current directory"; a registry is
   built only for that search and torn down again before returning, per the
   rule that every registry a path builds is destroyed and shut down there. */
int fr_cli_resolve_manifest_path(const char *manifest_path, char **out_path, fr_error *err) {
    if (manifest_path != NULL) {
        *out_path = fr_dup_string(manifest_path);
        if (*out_path == NULL) {
            fr_error_set(err, "out of memory copying the manifest path");
            return FR_ERR;
        }
        return FR_OK;
    }

    fr_registry *registry = NULL;
    if (fr_build_registry(&registry, err) != FR_OK) return FR_ERR;
    int status = fr_config_find(".", registry, out_path, err);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_plugins_report_clear();
    fr_resolvers_clear();
    return status;
}

int fr_cli_run(const char *manifest_path, int write, int use_cache, int verbose) {
    fr_error err;
    fr_sync_report report;
    int status = 0;
    if (fr_sync(manifest_path, write, use_cache, &report, &err) != FR_OK) {
        fr_cli_report_error(&err, verbose);
        if (write && report.count > 0) {
            fprintf(stderr, "daukle: %zu file%s updated before the failure\n",
                    report.count, report.count == 1 ? "" : "s");
        }
        status = 1;
    } else if (write) {
        printf("daukle: %s\n", report.count > 0 ? "updated" : "already in sync");
    } else if (report.count > 0) {
        for (size_t index = 0; index < report.count; index++) {
            fprintf(stderr, "daukle: %s is out of date\n", report.files[index]);
        }
        fprintf(stderr, "daukle: run \"daukle sync\"\n");
        status = 1;
    } else {
        printf("daukle: in sync\n");
    }
    fr_sync_report_free(&report);
    return status;
}

static int run_with_resolved_manifest(const char *manifest_path, int write, int use_cache, int verbose) {
    fr_error err;
    char *resolved = NULL;
    if (fr_cli_resolve_manifest_path(manifest_path, &resolved, &err) != FR_OK) {
        fr_cli_report_error(&err, verbose);
        return 1;
    }
    int status = fr_cli_run(resolved, write, use_cache, verbose);
    free(resolved);
    return status;
}

static int clean_derived(const char *manifest_path, int verbose) {
    fr_error err;
    char *resolved = NULL;
    if (fr_cli_resolve_manifest_path(manifest_path, &resolved, &err) != FR_OK) {
        fr_cli_report_error(&err, verbose);
        return 1;
    }

    char *directory = fr_cli_manifest_directory(resolved);
    free(resolved);
    if (directory == NULL) {
        fprintf(stderr, "daukle: out of memory finding the manifest directory\n");
        return 1;
    }

    int status = fr_derived_clean(directory, &err);
    free(directory);
    if (status != FR_OK) {
        fr_cli_report_error(&err, verbose);
        return 1;
    }

    printf("daukle: cleaned\n");
    return 0;
}

int main(int argc, char **argv) {
    fr_cli_options options;
    fr_cli_parse(argc, argv, &options);
    fr_lua_set_log_sink(print_lua_log);
    fr_derived_set_notice_sink(print_notice);
    fr_sections_set_notice_sink(print_notice);
    fr_lua_set_limits(options.instruction_limit, options.memory_limit);
    fr_lua_verbs_set_verbose(options.verbose);
    fr_lua_verbs_set_resolving(options.resolving);

    const char *misused = fr_cli_migrate_option_misused(&options);
    if (misused != NULL) {
        fprintf(stderr, "daukle: %s is an option of \"migrate\" alone\n", misused);
        return 2;
    }
    misused = fr_cli_compare_option_misused(&options);
    if (misused != NULL) {
        fprintf(stderr, "daukle: %s is an option of \"compare\" alone\n", misused);
        return 2;
    }
    misused = fr_cli_config_option_misused(&options);
    if (misused != NULL) {
        fprintf(stderr, "daukle: %s is an option of \"config print\" alone\n", misused);
        return 2;
    }

    switch (options.command) {
        case FR_CLI_VERSION:
            printf("daukle %s\n", fr_self_version());
            return 0;
        case FR_CLI_SYNC:
            return run_with_resolved_manifest(options.manifest_path, 1, options.use_cache, options.verbose);
        case FR_CLI_CHECK:
            return run_with_resolved_manifest(options.manifest_path, 0, options.use_cache, options.verbose);
        case FR_CLI_CONFIG_PRINT:
            return fr_cli_print_config(options.manifest_path, options.on_host, options.use_cache,
                                       options.verbose);
        case FR_CLI_PLUGIN_UPDATE:
            return fr_cli_plugin_update(options.plugin_label, options.verbose);
        case FR_CLI_CLEAN:
            return clean_derived(options.manifest_path, options.verbose);
        case FR_CLI_TASK:
            return fr_cli_run_task(options.task_name, options.use_cache, options.verbose);
        case FR_CLI_TASKS:
            return fr_cli_list_tasks(options.use_cache, options.verbose);
        case FR_CLI_PUBLISH:
            return fr_cli_run_publish(options.publish_name, options.use_cache, options.verbose);
        case FR_CLI_INIT:
            return fr_cli_init(options.init_name, options.verbose);
        case FR_CLI_MIGRATE:
            return fr_cli_migrate(&options);
        case FR_CLI_COMPARE:
            return fr_cli_compare(&options);
        case FR_CLI_HELP:
            if (options.help_topic != NULL) {
                fr_cli_print_help(stdout, options.help_topic);
            } else {
                fr_cli_print_usage(stdout);
            }
            return 0;
        case FR_CLI_USAGE:
            break;
    }

    if (options.plugin_unknown_subcommand != NULL) {
        fprintf(stderr, "daukle: unknown plugin subcommand \"%s\"\n", options.plugin_unknown_subcommand);
        return 2;
    }

    if (options.plugin_update_rejected_option != NULL) {
        fprintf(stderr, "daukle: \"plugin update\" cannot take %s: the command is itself a cache"
                        " refresh, so the flag would suppress the one write it exists to make\n",
                options.plugin_update_rejected_option);
        return 2;
    }

    if (options.help_unknown_topic != NULL) {
        fprintf(stderr, "daukle: no command is called \"%s\"\n", options.help_unknown_topic);
        return 2;
    }

    fr_cli_print_usage(stderr);
    return 2;
}
