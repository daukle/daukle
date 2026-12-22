#include "greatest.h"
#include "config/config_lua.h"
#include "config/config_toml.h"
#include "config/host_selector.h"
#include "config/manifest.h"
#include "plugin/plugins.h"
#include "plugin/registry.h"
#include "plugin/resolve.h"
#include "project/region.h"
#include "util/error.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The two seams fr_config_load_file composes, without its registry: the toml
   plugin turns a file into a document and the manifest layer validates it.
   The registry these tests build carries the source plugin under test, so
   letting fr_config_load_file load the fixture's [plugins] table as well would
   register a second one for the same capability. */
static int read_fixture(const char *file_path, fr_manifest *out, fr_error *err) {
    memset(out, 0, sizeof *out);
    char *text = NULL;
    if (fr_file_read_text(file_path, &text, err) != FR_OK) return FR_ERR;
    cJSON *document = NULL;
    int parsed = FR_CONFIG_TOML.load(FR_CONFIG_TOML.state, text, file_path, ".", NULL, NULL,
                                     &document, err);
    free(text);
    if (parsed != FR_OK) return FR_ERR;
    return fr_manifest_from_document(document, file_path, out, err);
}

/* The path source is a lua plugin, and the plugin's daukle.read is bounded by
   the directory the runtime opens on, so the fixture directory is both where
   the plugin copy lives and where its producer must sit. The toml format is
   registered because the plugin hands what it read to daukle.parse. */
static fr_registry *with_source_plugin(const char *fixture_dir, const char *plugin_file) {
    fr_registry *registry = fr_registry_create();
    cJSON *document = cJSON_CreateObject();
    cJSON_AddStringToObject(cJSON_AddObjectToObject(document, "plugins"), "path", plugin_file);
    fr_error err;
    int loaded = fr_registry_add_config(registry, &FR_CONFIG_TOML, &err) == FR_OK
                 && fr_lua_runtime_begin(fixture_dir, registry, &err) == FR_OK
                 && fr_plugins_load(registry, document, fixture_dir, &err) == FR_OK;
    cJSON_Delete(document);
    if (loaded) return registry;

    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    return NULL;
}

static fr_registry *with_path_source(const char *fixture_dir) {
    return with_source_plugin(fixture_dir, "./plugins/path.lua");
}

static void without_path_source(fr_registry *registry) {
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_plugins_report_clear();
}

static void *state_seen_by_the_source;

static int recording_load(void *state, const char *project, const cJSON *block,
                          const char *base_dir, fr_project *out, fr_error *err) {
    (void) project; (void) block; (void) base_dir;
    memset(out, 0, sizeof *out);
    state_seen_by_the_source = state;
    fr_error_set(err, "recorded");
    return FR_ERR;
}

TEST hands_the_source_plugin_its_own_state(void) {
    fr_manifest manifest; fr_error err;
    read_fixture("test/fixtures/deps/daukle.toml", &manifest, &err);
    fr_registry *registry = fr_registry_create();
    int own_state = 0;
    fr_source_plugin recorder = { "daukle.source/path", recording_load, &own_state };
    fr_registry_add_source(registry, &recorder, &err);
    state_seen_by_the_source = NULL;

    fr_resolved *items = NULL; size_t count = 0;
    ASSERT_EQ(FR_ERR, fr_resolve_toolchain(&manifest.toolchains[0], &manifest, "test/fixtures/deps",
                                          registry, &items, &count, &err));
    ASSERT(state_seen_by_the_source == &own_state);

    fr_registry_destroy(registry);
    fr_manifest_free(&manifest);
    PASS();
}

TEST pulls_in_transitive_requires(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_OK, read_fixture("test/fixtures/deps/daukle.toml", &manifest, &err));
    fr_registry *registry = with_path_source("test/fixtures/deps");
    ASSERT(registry != NULL);

    fr_resolved *items = NULL; size_t count = 0;
    ASSERT_EQ(FR_OK, fr_resolve_toolchain(&manifest.toolchains[0], &manifest,
                                         "test/fixtures/deps", registry, &items, &count, &err));
    ASSERT_EQ(2, (int) count);
    ASSERT_STR_EQ("contracts", items[0].module);
    ASSERT_STR_EQ("ir", items[1].module);
    const cJSON *coordinate = cJSON_GetObjectItemCaseSensitive(items[0].block, "coordinate");
    ASSERT_STR_EQ("forebay:basekit:5.0.0:contracts", coordinate->valuestring);

    fr_resolved_free(items, count);
    without_path_source(registry);
    fr_manifest_free(&manifest);
    PASS();
}

TEST reports_a_module_that_has_no_block_for_the_toolchain(void) {
    fr_manifest manifest;
    fr_error err;
    ASSERT_EQ(FR_OK, read_fixture("test/fixtures/deps/daukle-no-plugin-block.toml", &manifest, &err));

    fr_registry *registry = with_path_source("test/fixtures/deps");
    ASSERT(registry != NULL);

    fr_resolved *resolved = NULL;
    size_t count = 0;
    ASSERT_EQ(FR_ERR, fr_resolve_toolchain(&manifest.toolchains[0], &manifest, "test/fixtures/deps",
                                          registry, &resolved, &count, &err));
    ASSERT(strstr(err.message, "\"ir\"") != NULL);
    ASSERT(strstr(err.message, "\"npm\"") != NULL);

    without_path_source(registry);
    fr_manifest_free(&manifest);
    PASS();
}

/* The source is not named path.lua: agnostic_core holds every fixture copy of
   that name byte identical to the staged plugin. */
static int resolve_fails_naming(const char *fixture_dir, const char *plugin_file,
                                const char *expected) {
    char manifest_path[256];
    snprintf(manifest_path, sizeof manifest_path, "%s/daukle.toml", fixture_dir);
    fr_manifest manifest; fr_error err;
    read_fixture(manifest_path, &manifest, &err);
    fr_registry *registry = with_source_plugin(fixture_dir, plugin_file);
    if (registry == NULL) { fr_manifest_free(&manifest); return 0; }

    fr_resolved *items = NULL; size_t count = 0;
    int refused = fr_resolve_toolchain(&manifest.toolchains[0], &manifest, fixture_dir, registry,
                                      &items, &count, &err) == FR_ERR
                  && strstr(err.message, expected) != NULL;

    without_path_source(registry);
    fr_manifest_free(&manifest);
    return refused;
}

TEST a_source_load_may_not_exec(void) {
    ASSERT(resolve_fails_naming("test/fixtures/source-load-execs", "./plugins/execing-path.lua",
                                "daukle.exec is not available while a source loads"));
    PASS();
}

TEST a_source_load_may_not_provision(void) {
    ASSERT(resolve_fails_naming("test/fixtures/source-load-provisions",
                                "./plugins/provisioning-path.lua",
                                "daukle.provision is not available while a source loads"));
    PASS();
}

TEST a_source_may_not_set_a_finalizer(void) {
    ASSERT(resolve_fails_naming("test/fixtures/source-sets-gc", "./plugins/gc-path.lua",
                                "a daukle configuration may not set a __gc finalizer"));
    PASS();
}

TEST deduplicates_a_module_reached_twice(void) {
    fr_manifest manifest; fr_error err;
    read_fixture("test/fixtures/deps-dup/daukle.toml", &manifest, &err);
    fr_registry *registry = with_path_source("test/fixtures/deps-dup");
    ASSERT(registry != NULL);

    fr_resolved *items = NULL; size_t count = 0;
    ASSERT_EQ(FR_OK, fr_resolve_toolchain(&manifest.toolchains[0], &manifest,
                                         "test/fixtures/deps-dup", registry, &items, &count, &err));
    ASSERT_EQ(2, (int) count);

    fr_resolved_free(items, count);
    without_path_source(registry);
    fr_manifest_free(&manifest);
    PASS();
}

TEST rejects_a_version_outside_the_range(void) {
    fr_manifest manifest; fr_error err;
    read_fixture("test/fixtures/deps-badrange/daukle.toml", &manifest, &err);
    fr_registry *registry = with_path_source("test/fixtures/deps-badrange");
    ASSERT(registry != NULL);

    fr_resolved *items = NULL; size_t count = 0;
    ASSERT_EQ(FR_ERR, fr_resolve_toolchain(&manifest.toolchains[0], &manifest,
                                          "test/fixtures/deps-badrange", registry, &items, &count, &err));
    ASSERT(strstr(err.message, "forebay/basekit") != NULL);
    ASSERT(strstr(err.message, "5.0.0") != NULL);

    without_path_source(registry);
    fr_manifest_free(&manifest);
    PASS();
}

TEST reports_a_module_absent_from_the_toolchain(void) {
    fr_manifest manifest; fr_error err;
    read_fixture("test/fixtures/deps-noloader/daukle.toml", &manifest, &err);
    fr_registry *registry = with_path_source("test/fixtures/deps-noloader");
    ASSERT(registry != NULL);

    fr_resolved *items = NULL; size_t count = 0;
    ASSERT_EQ(FR_ERR, fr_resolve_toolchain(&manifest.toolchains[0], &manifest,
                                          "test/fixtures/deps-noloader", registry, &items, &count, &err));
    ASSERT(strstr(err.message, "loader") != NULL);
    ASSERT(strstr(err.message, "gradle") != NULL);

    without_path_source(registry);
    fr_manifest_free(&manifest);
    PASS();
}

TEST reports_an_unknown_module_by_name(void) {
    fr_manifest manifest; fr_error err;
    read_fixture("test/fixtures/deps-unknown/daukle.toml", &manifest, &err);
    fr_registry *registry = with_path_source("test/fixtures/deps-unknown");
    ASSERT(registry != NULL);

    fr_resolved *items = NULL; size_t count = 0;
    ASSERT_EQ(FR_ERR, fr_resolve_toolchain(&manifest.toolchains[0], &manifest,
                                          "test/fixtures/deps-unknown", registry, &items, &count, &err));
    ASSERT(strstr(err.message, "nope") != NULL);

    without_path_source(registry);
    fr_manifest_free(&manifest);
    PASS();
}

TEST rejects_a_project_that_does_not_match_its_source(void) {
    fr_manifest manifest; fr_error err;
    read_fixture("test/fixtures/deps-mismatch/daukle.toml", &manifest, &err);
    fr_registry *registry = with_path_source("test/fixtures/deps-mismatch");
    ASSERT(registry != NULL);

    fr_resolved *items = NULL; size_t count = 0;
    ASSERT_EQ(FR_ERR, fr_resolve_toolchain(&manifest.toolchains[0], &manifest,
                                          "test/fixtures/deps-mismatch", registry, &items, &count, &err));
    ASSERT(strstr(err.message, "forebay/basekit") != NULL);
    ASSERT(strstr(err.message, "forebay/not-basekit") != NULL);

    without_path_source(registry);
    fr_manifest_free(&manifest);
    PASS();
}

TEST resolves_no_modules_for_any_toolchain_without_looking_up_a_block(void) {
    fr_manifest manifest; fr_error err;
    read_fixture("test/fixtures/deps-other-plugin/daukle.toml", &manifest, &err);
    fr_registry *registry = with_path_source("test/fixtures/deps-other-plugin");
    ASSERT(registry != NULL);

    fr_resolved *items = NULL; size_t count = 0;
    ASSERT_EQ(FR_OK, fr_resolve_toolchain(&manifest.toolchains[0], &manifest,
                                         "test/fixtures/deps-other-plugin", registry, &items, &count, &err));
    ASSERT_EQ(0, (int) count);

    fr_resolved_free(items, count);
    without_path_source(registry);
    fr_manifest_free(&manifest);
    PASS();
}

/* A lua source plugin cannot return an empty array: an empty lua table converts
   to a json object, and unlike a daukle.toml there is no original document to
   repair it against. */
TEST accepts_an_empty_requires_from_a_source_plugin(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_OK, read_fixture("test/fixtures/deps-empty-requires/daukle.toml", &manifest, &err));
    fr_registry *registry = with_path_source("test/fixtures/deps-empty-requires");
    ASSERT(registry != NULL);

    fr_resolved *items = NULL; size_t count = 0;
    int status = fr_resolve_toolchain(&manifest.toolchains[0], &manifest,
                                     "test/fixtures/deps-empty-requires", registry,
                                     &items, &count, &err);
    char module[64] = "";
    if (status == FR_OK && count > 0) snprintf(module, sizeof module, "%s", items[0].module);
    char message[256];
    snprintf(message, sizeof message, "%s", status == FR_OK ? "" : err.message);

    fr_resolved_free(items, count);
    without_path_source(registry);
    fr_manifest_free(&manifest);

    ASSERT_STR_EQ("", message);
    ASSERT_EQ(FR_OK, status);
    ASSERT_EQ(1, (int) count);
    ASSERT_STR_EQ("ir", module);
    PASS();
}

TEST an_instance_reads_the_block_of_its_plugin(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_OK, read_fixture("test/fixtures/deps/daukle.toml", &manifest, &err));
    fr_registry *registry = with_path_source("test/fixtures/deps");
    ASSERT(registry != NULL);

    fr_toolchain instance;
    memset(&instance, 0, sizeof instance);
    instance.name = "app";
    instance.plugin = "gradle";
    instance.dependencies = manifest.toolchains[0].dependencies;
    instance.dependency_count = manifest.toolchains[0].dependency_count;

    fr_resolved *items = NULL; size_t count = 0;
    int status = fr_resolve_toolchain(&instance, &manifest, "test/fixtures/deps", registry,
                                      &items, &count, &err);
    char message[256];
    snprintf(message, sizeof message, "%s", status == FR_OK ? "" : err.message);
    char module[64] = "";
    if (status == FR_OK && count > 1) snprintf(module, sizeof module, "%s", items[1].module);

    fr_resolved_free(items, count);
    without_path_source(registry);
    fr_manifest_free(&manifest);

    ASSERT_STR_EQ("", message);
    ASSERT_EQ(2, (int) count);
    ASSERT_STR_EQ("ir", module);
    PASS();
}

/* The block of the one module the renamed producer publishes, as linux x86_64 reads it. */
static const char *renamed_block(void) {
    static char answer[512];
    const char *fixture = "test/fixtures/deps-renamed";
    fr_host linux_host = { "linux", "x86_64" };
    fr_manifest manifest;
    fr_error err;
    fr_resolved *items = NULL;
    size_t count = 0;
    if (read_fixture("test/fixtures/deps-renamed/daukle.toml", &manifest, &err) != FR_OK) {
        return "no manifest";
    }
    fr_registry *registry = with_source_plugin(fixture, "./plugins/renamed.lua");
    fr_host_set_current(&linux_host);
    if (fr_resolve_toolchain(&manifest.toolchains[0], &manifest, fixture, registry, &items, &count,
                             &err) == FR_OK) {
        const cJSON *flags = cJSON_GetObjectItemCaseSensitive(items[0].block, "flags");
        const cJSON *seen = cJSON_GetObjectItemCaseSensitive(items[0].block, "seen");
        char *text = cJSON_PrintUnformatted(flags);
        snprintf(answer, sizeof answer, "%s %s", text, cJSON_GetStringValue(seen));
        free(text);
        fr_resolved_free(items, count);
    } else {
        snprintf(answer, sizeof answer, "%s", err.message);
    }
    fr_host_set_current(NULL);
    without_path_source(registry);
    fr_manifest_free(&manifest);
    return answer;
}

/* Lua tables have no order, and each run hashes its keys anew, so one run proves nothing. */
TEST a_dependency_under_another_name_is_merged_in_the_order_of_its_file(void) {
    for (int run = 0; run < 20; run++) {
        ASSERT_STR_EQ("[\"base\",\"first\",\"second\",\"third\"] 1.0", renamed_block());
    }
    PASS();
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
    GREATEST_MAIN_BEGIN();
    RUN_TEST(hands_the_source_plugin_its_own_state);
    RUN_TEST(a_dependency_under_another_name_is_merged_in_the_order_of_its_file);
    RUN_TEST(pulls_in_transitive_requires);    RUN_TEST(an_instance_reads_the_block_of_its_plugin);

    RUN_TEST(accepts_an_empty_requires_from_a_source_plugin);
    RUN_TEST(reports_a_module_that_has_no_block_for_the_toolchain);
    RUN_TEST(deduplicates_a_module_reached_twice);
    RUN_TEST(a_source_load_may_not_exec);
    RUN_TEST(a_source_load_may_not_provision);
    RUN_TEST(a_source_may_not_set_a_finalizer);
    RUN_TEST(rejects_a_version_outside_the_range);
    RUN_TEST(reports_a_module_absent_from_the_toolchain);
    RUN_TEST(reports_an_unknown_module_by_name);
    RUN_TEST(rejects_a_project_that_does_not_match_its_source);
    RUN_TEST(resolves_no_modules_for_any_toolchain_without_looking_up_a_block);
    GREATEST_MAIN_END();
}
