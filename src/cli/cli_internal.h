#ifndef DAUKLE_CLI_INTERNAL_H
#define DAUKLE_CLI_INTERNAL_H

#include "cli/cli.h"
#include "util/types.h"

void fr_cli_report_error(const fr_error *err, int verbose);
int fr_cli_resolve_manifest_path(const char *manifest_path, char **out_path, fr_error *err);
/* on_host is what --on named, or NULL for this machine. */
int fr_cli_print_config(const char *manifest_path, const char *on_host, int use_cache, int verbose);


char *fr_cli_manifest_directory(const char *manifest_path);
int fr_cli_plugin_update(const char *label, int verbose);

int fr_cli_run(const char *manifest_path, int write, int use_cache, int verbose);
int fr_cli_run_task(const char *task_name, int use_cache, int verbose);
int fr_cli_run_publish(const char *only, int use_cache, int verbose);
int fr_cli_list_tasks(int use_cache, int verbose);

int fr_cli_migrate(const fr_cli_options *options);

/* Exits 0 when the two outputs are the same, 3 when they differ, 2 on a usage error, 1 when
   either cannot be read. */
int fr_cli_compare(const fr_cli_options *options);

/* Exits 0 when it wrote anything, 2 when every file was already there, 3 when the wrapper was due
   and no pin for this daukle was found, 1 on an error. */
int fr_cli_init(const char *name, int verbose);

#endif
