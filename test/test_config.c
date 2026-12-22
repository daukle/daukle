#include "greatest.h"
#include "config/config.h"
#include "config/config_lua.h"
#include "config/config_toml.h"
#include "config/host_selector.h"
#include "config/manifest.h"
#include "lua/lua_verbs.h"
#include "plugin/registry.h"
#include "project/region.h"
#include "project/sync.h"
#include "project/tasks.h"
#include "support.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int never_loads(void *state, const char *text, const char *origin, const char *base_dir,
                        fr_registry *registry, const struct cJSON *document,
                        struct cJSON **out, fr_error *err) {
    (void) state; (void) text; (void) origin; (void) base_dir;
    (void) registry; (void) document; (void) out; (void) err;
    return FR_ERR;
}

TEST loads_a_toml_manifest_through_the_seam(void) {
    fr_error err;
    fr_registry *registry = NULL;
    ASSERT_EQ(FR_OK, fr_build_registry(&registry, &err));
    fr_manifest manifest;
    ASSERT_EQ(FR_OK, fr_config_load_file("test/fixtures/deps/daukle.toml", registry, &manifest, &err));
    ASSERT_STR_EQ("forebay/stub-translator", manifest.self.project);
    fr_manifest_free(&manifest);
    fr_registry_destroy(registry);
    PASS();
}

TEST rejects_a_file_no_format_claims(void) {
    fr_error err;
    fr_registry *registry = NULL;
    fr_build_registry(&registry, &err);
    fr_manifest manifest;
    ASSERT_EQ(FR_ERR, fr_config_load_file("test/fixtures/deps/daukle.xyz", registry, &manifest, &err));
    ASSERT(strstr(err.message, "reads \"xyz\"") != NULL);
    ASSERT(strstr(err.message, "daukle.toml") != NULL);
    fr_registry_destroy(registry);
    PASS();
}

/* The refusal has to land before the file is opened, so a user upgrading from a
   daukle that read json meets the format, not a missing-file error. */
TEST rejects_a_json_manifest_naming_the_formats_it_reads(void) {
    fr_error err;
    fr_registry *registry = NULL;
    fr_build_registry(&registry, &err);
    fr_manifest manifest;
    ASSERT_EQ(FR_ERR, fr_config_load_file("test/fixtures/deps/daukle.json", registry, &manifest, &err));
    ASSERT(strstr(err.message, "reads \"json\"") != NULL);
    ASSERT(strstr(err.message, "daukle.toml") != NULL);
    ASSERT(strstr(err.message, "daukle.lua") != NULL);
    fr_registry_destroy(registry);
    PASS();
}

TEST finds_the_only_manifest_in_a_directory(void) {
    fr_error err;
    fr_registry *registry = NULL;
    fr_build_registry(&registry, &err);
    char *found = NULL;
    ASSERT_EQ(FR_OK, fr_config_find("test/fixtures/search/toml-only", registry, &found, &err));
    ASSERT(strstr(found, "daukle.toml") != NULL);
    free(found);
    fr_registry_destroy(registry);
    PASS();
}

/* Once json is gone the built registry holds exactly one primary format (toml)
   and one overlay (lua), so two primaries can never collide there. The error
   this proves still needs a live path, so this test builds its own registry
   with a second, throwaway primary instead of relying on fr_build_registry. */
TEST refuses_two_manifests_in_one_directory(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_registry_add_config(registry, &FR_CONFIG_TOML, &err));
    static const fr_config_plugin second_primary = {
        "test.config/second-primary", "daukle.second", 0, never_loads, NULL
    };
    ASSERT_EQ(FR_OK, fr_registry_add_config(registry, &second_primary, &err));

    char *found = NULL;
    ASSERT_EQ(FR_ERR, fr_config_find("test/fixtures/search/both", registry, &found, &err));
    ASSERT(strstr(err.message, "daukle.toml") != NULL);
    ASSERT(strstr(err.message, "daukle.second") != NULL);
    fr_registry_destroy(registry);
    PASS();
}

TEST reports_a_directory_with_no_manifest(void) {
    fr_error err;
    fr_registry *registry = NULL;
    fr_build_registry(&registry, &err);
    char *found = NULL;
    ASSERT_EQ(FR_ERR, fr_config_find("test/fixtures/search/empty", registry, &found, &err));
    ASSERT(strstr(err.message, "daukle.toml") != NULL);
    ASSERT(strstr(err.message, "daukle.lua") != NULL);
    ASSERT(strstr(err.message, "daukle.json") == NULL);
    fr_registry_destroy(registry);
    PASS();
}

TEST names_where_a_toml_manifest_stops_parsing(void) {
    fr_error err;
    fr_registry *registry = NULL;
    fr_build_registry(&registry, &err);
    fr_manifest manifest;
    ASSERT_EQ(FR_ERR, fr_config_load_file("test/fixtures/toml-broken/daukle.toml",
                                          registry, &manifest, &err));
    ASSERT(strstr(err.message, "toml-broken/daukle.toml") != NULL);
    ASSERT(strstr(err.message, "line 3") != NULL);
    fr_registry_destroy(registry);
    PASS();
}

static const fr_host WINDOWS = { "windows", "x86_64" };
static const fr_host LINUX = { "linux", "x86_64" };

/* Every task the project has on host, each followed by a space, or why it did not load. */
static const char *tasks_on(const char *manifest_path, const fr_host *host) {
    static char answer[1024];
    answer[0] = '\0';
    fr_error err;
    fr_session session;
    fr_task_set set;
    fr_lua_runtime_shutdown();
    fr_host_set_current(host);
    if (fr_session_open(manifest_path, 1, &session, &err) != FR_OK) {
        snprintf(answer, sizeof answer, "%s", err.message);
    } else {
        if (fr_tasks_collect(session.registry, &session.manifest, &set, &err) == FR_OK) {
            for (size_t index = 0; index < set.count; index++) {
                strcat(strcat(answer, set.nodes[index].name), " ");
            }
            fr_tasks_set_free(&set);
        }
        fr_session_close(&session);
    }
    fr_host_set_current(NULL);
    return answer;
}

TEST a_plugin_reading_the_manifest_while_loading_sees_this_hosts_sections(void) {
    const char *path = "test/fixtures/plugin-host-sections/daukle.toml";
    ASSERT_STR_EQ("probe:build probe:sign ", tasks_on(path, &WINDOWS));
    ASSERT_STR_EQ("probe:build probe:strip ", tasks_on(path, &LINUX));
    PASS();
}

TEST a_manifest_of_another_name_is_merged_for_a_plugin_too(void) {
    const char *path = "test/fixtures/plugin-host-sections-renamed/other.toml";
    ASSERT_STR_EQ("probe:build probe:sign ", tasks_on(path, &WINDOWS));
    ASSERT_STR_EQ("probe:build probe:strip ", tasks_on(path, &LINUX));
    PASS();
}

TEST an_overlay_sees_the_merged_manifest_and_overrides_it(void) {
    static char printed[512];
    fr_error err;
    fr_session session;
    fr_host_set_current(&WINDOWS);
    int opened = fr_session_open("test/fixtures/plugin-host-sections/daukle.toml", 1, &session, &err);
    fr_host_set_current(NULL);
    ASSERT_EQ(FR_OK, opened);
    const cJSON *toolchains = cJSON_GetObjectItemCaseSensitive(session.manifest.document, "toolchains");
    const cJSON *probe = cJSON_GetObjectItemCaseSensitive(toolchains, "probe");
    char *text = cJSON_PrintUnformatted(probe);
    snprintf(printed, sizeof printed, "%s", text);
    free(text);
    fr_session_close(&session);
    ASSERTm(printed, strstr(printed, "\"seen\":\"windows\"") != NULL);
    ASSERTm(printed, strstr(printed, "\"mode\":\"overlay\"") != NULL);
    ASSERTm(printed, strstr(printed, "on windows") == NULL);
    PASS();
}

static char project_dir[512];

static void write_project_file(const char *name, const char *text) {
    char path[600];
    fr_error err;
    snprintf(path, sizeof path, "%s/%s", project_dir, name);
    if (fr_file_write_text(path, text, &err) != FR_OK) printf("%s\n", err.message);
}

static const char *make_project(const char *label, const char *toolchains) {
    static char manifest_path[600];
    static char manifest[2048];
    snprintf(project_dir, sizeof project_dir, "%s/daukle_test_config_%s_%d", fr_test_temp_base(),
             label, fr_test_process_id());
    fr_test_remove_tree(project_dir);
    fr_test_make_directory(project_dir);
    snprintf(manifest, sizeof manifest,
             "schema = 1\nproject = \"me/app\"\nversion = \"1.0.0\"\n[modules]\n"
             "[plugins]\nstub = \"./stub.lua\"\n%s", toolchains);
    write_project_file("daukle.toml", manifest);
    write_project_file("stub.lua",
                       "daukle.plugin{ api = 1, uses = { \"write\" } }\n"
                       "daukle.toolchain{ name = \"stub\", generate = function() return {} end }\n"
                       "daukle.task{ name = \"stub:pin\", run = function()\n"
                       "  daukle.write{ path = \"pins.txt\", text = \"pinned\", committed = true }\n"
                       "end }\n");
    snprintf(manifest_path, sizeof manifest_path, "%s/daukle.toml", project_dir);
    return manifest_path;
}

/* "written", or why the task that resolves the instance failed. */
static const char *resolve_instance(const char *manifest_path, const char *instance,
                                    const fr_host *host) {
    static char answer[512];
    fr_error err;
    fr_session session;
    fr_task_set set;
    fr_task_plan plan;
    char goal[64];
    char pins[600];
    int status = FR_ERR;
    snprintf(goal, sizeof goal, "%s:pin", instance);
    snprintf(pins, sizeof pins, "%s/daukle/%s/pins.txt", project_dir, instance);

    fr_host_set_current(host);
    fr_lua_verbs_set_resolving(1);
    if (fr_session_open(manifest_path, 1, &session, &err) == FR_OK) {
        if (fr_tasks_collect(session.registry, &session.manifest, &set, &err) == FR_OK) {
            if (fr_tasks_plan(&set, goal, &plan, &err) == FR_OK) {
                status = fr_tasks_run(&set, &plan, &session, &err);
                fr_tasks_plan_free(&plan);
            }
            fr_tasks_set_free(&set);
        }
        fr_session_close(&session);
    }
    fr_lua_verbs_set_resolving(0);
    fr_host_set_current(NULL);

    char *text = NULL;
    fr_error unread;
    int written = fr_file_read_text(pins, &text, &unread) == FR_OK;
    free(text);
    snprintf(answer, sizeof answer, "%s%s", written ? "written" : "",
             status == FR_OK ? "" : err.message);
    return answer;
}

/* daukle/<instance>/ holds one answer for every host, so the last host to resolve would
   overwrite the others where the instance reads differently on each. */
TEST a_committed_file_is_refused_for_an_instance_that_differs_by_host(void) {
    static char message[512];
    const char *path = make_project("resolve",
        "[toolchains.npm]\ntoolchain = \"stub\"\n\"on linux\".flags = [\"x\"]\n"
        "[toolchains.deep]\ntoolchain = \"stub\"\n[[toolchains.deep.targets]]\nname = \"echo\"\n"
        "\"on linux\".flags = [\"x\"]\n"
        "[toolchains.plain]\ntoolchain = \"stub\"\n"
        "[toolchains.outer]\ntoolchain = \"stub\"\n"
        "[toolchains.\"on linux\".outer]\nflags = [\"x\"]\n"
        "[toolchains.\"on windows\".signer]\ntoolchain = \"stub\"\n");

    snprintf(message, sizeof message, "%s", resolve_instance(path, "npm", &WINDOWS));
    ASSERTm(message, strstr(message, "\"on linux\" in toolchains.npm") != NULL);
    ASSERTm(message, strstr(message, "written") == NULL);
    snprintf(message, sizeof message, "%s", resolve_instance(path, "deep", &WINDOWS));
    ASSERTm(message, strstr(message, "\"on linux\" in toolchains.deep.targets \"echo\"") != NULL);
    snprintf(message, sizeof message, "%s", resolve_instance(path, "outer", &WINDOWS));
    ASSERTm(message, strstr(message, "\"on linux\" in toolchains") != NULL);
    ASSERT_STR_EQ("written", resolve_instance(path, "plain", &WINDOWS));
    ASSERT_STR_EQ("written", resolve_instance(path, "signer", &WINDOWS));
    fr_test_remove_tree(project_dir);
    PASS();
}

TEST a_section_an_overlay_writes_is_refused_by_name(void) {
    const char *path = make_project("overlay", "[toolchains.stub]\n");
    static char message[1024];
    write_project_file("daukle.lua",
                       "daukle.config.toolchains.stub[\"on windows\"] = { mode = \"x\" }\n");
    snprintf(message, sizeof message, "%s", tasks_on(path, &WINDOWS));
    fr_test_remove_tree(project_dir);
    ASSERTm(message, strstr(message, "daukle.lua\": \"on windows\" in toolchains.stub") != NULL);
    ASSERTm(message, strstr(message, "daukle.host") != NULL);
    PASS();
}

TEST a_section_a_pin_file_writes_is_refused_naming_that_file(void) {
    const char *path = make_project("pinned", "[toolchains.stub]\n");
    static char message[1024];
    char directory[600];
    snprintf(directory, sizeof directory, "%s/daukle", project_dir);
    fr_test_make_directory(directory);
    snprintf(directory, sizeof directory, "%s/daukle/stub", project_dir);
    fr_test_make_directory(directory);
    write_project_file("daukle/stub/pins.lua",
                       "daukle.config.toolchains.stub[\"on start\"] = { mode = \"x\" }\n");
    snprintf(message, sizeof message, "%s", tasks_on(path, &WINDOWS));
    fr_test_remove_tree(project_dir);
    ASSERTm(message, strstr(message, "pins.lua\": \"on start\" in toolchains.stub") != NULL);
    PASS();
}

TEST a_wrong_section_stops_the_load_naming_the_manifest(void) {
    const char *path = make_project("wrong", "[toolchains.stub]\n\"on windos\".mode = \"x\"\n");
    static char message[1024];
    snprintf(message, sizeof message, "%s", tasks_on(path, &LINUX));
    fr_test_remove_tree(project_dir);
    ASSERTm(message, strstr(message, "daukle.toml") != NULL);
    ASSERTm(message, strstr(message, "\"windos\"") != NULL);
    PASS();
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
    GREATEST_MAIN_BEGIN();
    RUN_TEST(loads_a_toml_manifest_through_the_seam);
    RUN_TEST(rejects_a_file_no_format_claims);
    RUN_TEST(rejects_a_json_manifest_naming_the_formats_it_reads);
    RUN_TEST(finds_the_only_manifest_in_a_directory);
    RUN_TEST(refuses_two_manifests_in_one_directory);
    RUN_TEST(reports_a_directory_with_no_manifest);
    RUN_TEST(names_where_a_toml_manifest_stops_parsing);
    RUN_TEST(a_plugin_reading_the_manifest_while_loading_sees_this_hosts_sections);
    RUN_TEST(a_manifest_of_another_name_is_merged_for_a_plugin_too);
    RUN_TEST(an_overlay_sees_the_merged_manifest_and_overrides_it);
    RUN_TEST(a_committed_file_is_refused_for_an_instance_that_differs_by_host);
    RUN_TEST(a_section_an_overlay_writes_is_refused_by_name);
    RUN_TEST(a_section_a_pin_file_writes_is_refused_naming_that_file);
    RUN_TEST(a_wrong_section_stops_the_load_naming_the_manifest);
    GREATEST_MAIN_END();
}
