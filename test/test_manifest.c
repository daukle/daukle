#include "greatest.h"
#include "config/config_toml.h"
#include "config/host_selector.h"
#include "config/manifest.h"
#include "project/region.h"
#include "util/error.h"

#include "cJSON.h"

#include <stdlib.h>
#include <string.h>

/* The two seams fr_config_load_file composes, without its registry: the toml
   plugin turns a file into a document and the manifest layer validates it.
   A registry would also load the fixture's [plugins] table, which these tests
   are not about. */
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

TEST reads_a_producer(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_OK, read_fixture("test/fixtures/producer/daukle.toml", &manifest, &err));
    ASSERT_STR_EQ("forebay/basekit", manifest.self.project);
    ASSERT_EQ(5, manifest.self.version.major);
    ASSERT_EQ(3, (int) manifest.self.module_count);
    fr_manifest_free(&manifest);
    PASS();
}

TEST finds_a_module_and_its_requires(void) {
    fr_manifest manifest; fr_error err;
    read_fixture("test/fixtures/producer/daukle.toml", &manifest, &err);
    const fr_module *ir = fr_project_module(&manifest.self, "ir");
    ASSERT(ir != NULL);
    ASSERT_EQ(1, (int) ir->requires_count);
    ASSERT_STR_EQ("contracts", ir->requires[0]);
    const cJSON *gradle = cJSON_GetObjectItemCaseSensitive(ir->blocks, "gradle");
    ASSERT(cJSON_IsObject(gradle));
    const cJSON *coordinate = cJSON_GetObjectItemCaseSensitive(gradle, "coordinate");
    ASSERT_STR_EQ("forebay:basekit:5.0.0:ir", coordinate->valuestring);
    fr_manifest_free(&manifest);
    PASS();
}

TEST leaves_an_absent_plugin_block_null(void) {
    fr_manifest manifest; fr_error err;
    read_fixture("test/fixtures/producer/daukle.toml", &manifest, &err);
    const fr_module *loader = fr_project_module(&manifest.self, "loader");
    ASSERT(loader != NULL);
    ASSERT(cJSON_GetObjectItemCaseSensitive(loader->blocks, "gradle") == NULL);
    fr_manifest_free(&manifest);
    PASS();
}

TEST returns_null_for_an_unknown_module(void) {
    fr_manifest manifest; fr_error err;
    read_fixture("test/fixtures/producer/daukle.toml", &manifest, &err);
    ASSERT(fr_project_module(&manifest.self, "nope") == NULL);
    fr_manifest_free(&manifest);
    PASS();
}

TEST reads_the_dependencies_of_a_toolchain(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_OK, read_fixture("test/fixtures/deps/daukle.toml", &manifest, &err));
    ASSERT_EQ(1, (int) manifest.source_count);
    ASSERT_STR_EQ("forebay/basekit", manifest.sources[0].project);
    ASSERT_STR_EQ("path", manifest.sources[0].kind);
    const cJSON *path_field = cJSON_GetObjectItemCaseSensitive(manifest.sources[0].block, "path");
    ASSERT(cJSON_IsString(path_field));
    ASSERT_STR_EQ("./producer", path_field->valuestring);
    ASSERT_EQ(1, (int) manifest.toolchain_count);
    ASSERT_STR_EQ("gradle", manifest.toolchains[0].name);
    ASSERT_EQ(1, (int) manifest.toolchains[0].dependency_count);
    ASSERT_STR_EQ("forebay/basekit", manifest.toolchains[0].dependencies[0].project);
    ASSERT_EQ(FR_RANGE_CARET, manifest.toolchains[0].dependencies[0].range.kind);
    ASSERT_STR_EQ("ir", manifest.toolchains[0].dependencies[0].modules[0]);
    fr_manifest_free(&manifest);
    PASS();
}

TEST refuses_a_manifest_carrying_consumers_naming_toolchain_dependencies(void) {
    cJSON *root = cJSON_Parse(
        "{\"schema\":1,\"project\":\"forebay/x\",\"version\":\"1.0.0\","
        "\"modules\":{},\"consumers\":[{\"id\":\"stub\",\"language\":\"gradle\"}]}");
    ASSERT(root != NULL);
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_ERR, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));
    ASSERTm(err.message, strstr(err.message, "[[consumers]] was removed with adopted mode") != NULL);
    ASSERTm(err.message, strstr(err.message, "[toolchains.<name>.dependencies]") != NULL);
    PASS();
}

TEST keeps_a_source_block_of_any_kind(void) {
    fr_manifest manifest;
    fr_error err;
    ASSERT_EQ(FR_OK, read_fixture("test/fixtures/deps/daukle-unknown-source.toml", &manifest, &err));

    const fr_source *source = fr_manifest_source(&manifest, "forebay/basekit");
    ASSERT(source != NULL);
    ASSERT_STR_EQ("some-future-kind", source->kind);
    ASSERT(source->block != NULL);

    const cJSON *field = cJSON_GetObjectItemCaseSensitive(source->block, "whatever");
    ASSERT(cJSON_IsString(field));
    ASSERT_STR_EQ("value", field->valuestring);

    fr_manifest_free(&manifest);
    PASS();
}

TEST rejects_an_unknown_schema(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_ERR, read_fixture("test/fixtures/bad-schema/daukle.toml", &manifest, &err));
    ASSERT(strstr(err.message, "schema") != NULL);
    PASS();
}

TEST validates_a_document_built_in_memory(void) {
    cJSON *root = cJSON_Parse(
        "{\"schema\":1,\"project\":\"forebay/x\",\"version\":\"1.0.0\","
        "\"modules\":{},\"sources\":{}}");
    ASSERT(root != NULL);
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_OK, fr_manifest_from_document(root, "<memory>", &manifest, &err));
    ASSERT_STR_EQ("forebay/x", manifest.self.project);
    fr_manifest_free(&manifest);
    PASS();
}

TEST reports_the_origin_of_a_bad_document(void) {
    cJSON *root = cJSON_Parse("{\"schema\":99}");
    ASSERT(root != NULL);
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_ERR, fr_manifest_from_document(root, "<memory>", &manifest, &err));
    ASSERT(strstr(err.message, "<memory>") != NULL);
    PASS();
}

TEST a_toolchain_block_is_read_with_its_own_keys(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_OK, read_fixture("test/fixtures/toolchain/daukle.toml", &manifest, &err));
    ASSERT_EQ(2, (int) manifest.toolchain_count);

    const fr_toolchain *stub = NULL;
    for (size_t index = 0; index < manifest.toolchain_count; index++) {
        if (strcmp(manifest.toolchains[index].name, "stub") == 0) stub = &manifest.toolchains[index];
    }
    int found = stub != NULL;
    int version_is_read = found && strcmp(stub->version, "21") == 0;
    const cJSON *target = found ? cJSON_GetObjectItemCaseSensitive(stub->block, "target") : NULL;
    int target_is_kept = target != NULL && cJSON_IsString(target)
                         && strcmp(target->valuestring, "app") == 0;
    fr_manifest_free(&manifest);

    ASSERT(found);
    ASSERT(version_is_read);
    ASSERT(target_is_kept);
    PASS();
}

TEST a_toolchain_written_as_a_string_is_a_version_constraint(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_OK, read_fixture("test/fixtures/toolchain/daukle.toml", &manifest, &err));

    const fr_toolchain *shorthand = NULL;
    for (size_t index = 0; index < manifest.toolchain_count; index++) {
        if (strcmp(manifest.toolchains[index].name, "shorthand") == 0) {
            shorthand = &manifest.toolchains[index];
        }
    }
    int found = shorthand != NULL;
    int version_is_read = found && strcmp(shorthand->version, ">=3.20") == 0;
    fr_manifest_free(&manifest);

    ASSERT(found);
    ASSERT(version_is_read);
    PASS();
}

TEST a_toolchain_entry_that_is_neither_a_table_nor_a_string_is_rejected(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_ERR, read_fixture("test/fixtures/toolchain-bad-entry/daukle.toml", &manifest, &err));
    ASSERT(strstr(err.message, "must be a table or a version string") != NULL);
    PASS();
}

TEST a_toolchain_version_that_is_not_a_string_is_rejected(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_ERR, read_fixture("test/fixtures/toolchain-bad-version/daukle.toml", &manifest, &err));
    ASSERT(strstr(err.message, ".version must be a string") != NULL);
    PASS();
}

TEST a_toolchain_dependencies_that_is_not_a_table_is_rejected(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_ERR, read_fixture("test/fixtures/toolchain-bad-dependencies/daukle.toml",
                                   &manifest, &err));
    ASSERT(strstr(err.message, ".dependencies must be a table") != NULL);
    PASS();
}

TEST a_toolchains_table_that_is_not_a_table_is_rejected(void) {
    fr_manifest manifest; fr_error err;
    ASSERT_EQ(FR_ERR, read_fixture("test/fixtures/toolchain-not-a-table/daukle.toml", &manifest, &err));
    ASSERT(strstr(err.message, ".toolchains must be a table") != NULL);
    PASS();
}

TEST a_tasks_table_is_read(void) {
    const char *text =
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"tasks\":{\"release\":{\"dependsOn\":[\"build\",\"npm:publish\"]},"
        "\"cmake:build\":{\"partOf\":\"build\"}}}";
    fr_manifest manifest; fr_error err;
    cJSON *root = cJSON_Parse(text);
    ASSERT_EQ(FR_OK, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));

    ASSERT_EQ(2u, manifest.task_count);
    ASSERT_STR_EQ("release", manifest.tasks[0].name);
    ASSERT_EQ(2u, manifest.tasks[0].depends_on_count);
    ASSERT_STR_EQ("npm:publish", manifest.tasks[0].depends_on[1]);
    ASSERT(manifest.tasks[0].part_of == NULL);
    ASSERT_STR_EQ("build", manifest.tasks[1].part_of);
    fr_manifest_free(&manifest);
    PASS();
}

TEST a_task_block_refuses_a_key_it_does_not_define(void) {
    const char *text =
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"tasks\":{\"release\":{\"dependsOn\":[\"build\"],\"runs\":\"make\"}}}";
    fr_manifest manifest; fr_error err;
    cJSON *root = cJSON_Parse(text);
    ASSERT_EQ(FR_ERR, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));
    ASSERT(strstr(err.message, "\"runs\" is not a key a task block defines") != NULL);
    PASS();
}

TEST a_task_run_is_read_with_its_tool_args_and_cwd(void) {
    const char *text =
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"tasks\":{\"changelog\":{\"dependsOn\":[\"build\"],"
        "\"run\":{\"tool\":\"git\",\"args\":[\"log\",\"--oneline\"],\"cwd\":\"docs\"}},"
        "\"plain\":{\"partOf\":\"build\"}}}";
    fr_manifest manifest; fr_error err;
    cJSON *root = cJSON_Parse(text);
    ASSERT_EQ(FR_OK, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));

    ASSERT(manifest.tasks[0].run != NULL);
    ASSERT_STR_EQ("git", manifest.tasks[0].run->tool);
    ASSERT_EQ(2u, manifest.tasks[0].run->arg_count);
    ASSERT_STR_EQ("--oneline", manifest.tasks[0].run->args[1]);
    ASSERT_STR_EQ("docs", manifest.tasks[0].run->cwd);
    ASSERT(manifest.tasks[1].run == NULL);
    fr_manifest_free(&manifest);
    PASS();
}

/* Adding a key to the one block that validates is only safe while it keeps
   validating, so each of run's own keys is held to the same rule. */
TEST a_run_block_refuses_a_key_it_does_not_define(void) {
    const char *text =
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"tasks\":{\"changelog\":{\"run\":{\"tool\":\"git\",\"shell\":true}}}}";
    fr_manifest manifest; fr_error err;
    cJSON *root = cJSON_Parse(text);
    ASSERT_EQ(FR_ERR, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));
    ASSERT(strstr(err.message, "\"shell\" is not a key run defines") != NULL);
    PASS();
}

TEST a_run_without_a_tool_is_refused(void) {
    const char *text =
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"tasks\":{\"changelog\":{\"run\":{\"args\":[\"log\"]}}}}";
    fr_manifest manifest; fr_error err;
    cJSON *root = cJSON_Parse(text);
    ASSERT_EQ(FR_ERR, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));
    ASSERT(strstr(err.message, "run.tool must be a string") != NULL);
    PASS();
}

/* A pathed tool would let a manifest start a file out of the project, which
   is the one thing a bare name cannot do. */
TEST a_pathed_run_tool_is_refused(void) {
    /* The second is JSON for a single backslash, which is the separator a
       Windows-shaped manifest would reach for. */
    const char *names[] = { "./build.sh", "tools\\\\make", "..", "c:git" };
    for (size_t index = 0; index < sizeof names / sizeof names[0]; index++) {
        char text[320];
        snprintf(text, sizeof text,
                 "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
                 "\"tasks\":{\"changelog\":{\"run\":{\"tool\":\"%s\"}}}}", names[index]);
        fr_manifest manifest; fr_error err;
        cJSON *root = cJSON_Parse(text);
        ASSERT_EQ(FR_ERR, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));
        ASSERT(strstr(err.message, "is not a tool name") != NULL);
    }
    PASS();
}

TEST run_args_must_hold_strings(void) {
    const char *text =
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"tasks\":{\"changelog\":{\"run\":{\"tool\":\"git\",\"args\":[\"log\",7]}}}}";
    fr_manifest manifest; fr_error err;
    cJSON *root = cJSON_Parse(text);
    ASSERT_EQ(FR_ERR, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));
    ASSERT(strstr(err.message, "run.args must hold strings") != NULL);
    PASS();
}

/* A discarded key is a user believing they configured something, which is the
   whole of D-49: this manifest used to parse, sync clean, and do nothing. */
TEST an_unknown_root_key_is_refused_by_name(void) {
    const char *text =
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"description\":\"ignored\"}";
    fr_manifest manifest; fr_error err;
    cJSON *root = cJSON_Parse(text);
    ASSERT_EQ(FR_ERR, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));
    ASSERTm(err.message, strstr(err.message, "\"description\"") != NULL);
    ASSERTm(err.message, strstr(err.message, "toolchains") != NULL);
    PASS();
}

/* The mistake the defect was reported for, and the one the hint exists to
   answer: every section name is plural and the singular reads as correct. */
TEST a_misspelled_section_names_the_one_that_was_meant(void) {
    const char *text =
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"toolchain\":{\"java\":\"21\"}}";
    fr_manifest manifest; fr_error err;
    cJSON *root = cJSON_Parse(text);
    ASSERT_EQ(FR_ERR, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));
    ASSERTm(err.message, strstr(err.message, "did you mean \"toolchains\"") != NULL);
    PASS();
}

/* The other direction of the same rule, and the reason it is worth a case of
   its own: a refusal that fired on a name the vocabulary DOES define would
   break every manifest in the org, and the list is the only thing stopping it. */
TEST every_name_the_vocabulary_defines_is_still_accepted(void) {
    const char *text =
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"sources\":{},\"toolchains\":{\"java\":\"21\"},"
        "\"plugins\":{},\"resolvers\":{},\"publish\":{},\"tasks\":{}}";
    fr_manifest manifest; fr_error err;
    cJSON *root = cJSON_Parse(text);
    ASSERT_EQ(FR_OK, fr_manifest_from_document(root, "daukle.toml", &manifest, &err));
    fr_manifest_free(&manifest);
    PASS();
}

TEST a_publish_block_carries_its_from_and_its_block(void) {
    cJSON *root = cJSON_Parse(
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"toolchains\":{\"gradle\":\"8.10\"},"
        "\"publish\":{\"github\":{\"from\":\"gradle\",\"tokenEnv\":\"GITHUB_TOKEN\"}}}");
    fr_manifest manifest; fr_error err;
    int status = fr_manifest_from_document(root, "daukle.toml", &manifest, &err);

    int count_ok = status == FR_OK && manifest.publish_count == 1;
    int fields_ok = count_ok
        && strcmp(manifest.publishes[0].name, "github") == 0
        && strcmp(manifest.publishes[0].from, "gradle") == 0
        && manifest.publishes[0].block != NULL;
    if (status == FR_OK) fr_manifest_free(&manifest);

    ASSERT_EQ(FR_OK, status);
    ASSERT(count_ok);
    ASSERT(fields_ok);
    PASS();
}

TEST a_publish_block_without_from_is_refused(void) {
    cJSON *root = cJSON_Parse(
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"toolchains\":{\"gradle\":\"8.10\"},"
        "\"publish\":{\"github\":{\"tokenEnv\":\"GITHUB_TOKEN\"}}}");
    fr_manifest manifest; fr_error err;
    int status = fr_manifest_from_document(root, "daukle.toml", &manifest, &err);
    char message[256];
    snprintf(message, sizeof message, "%s", status == FR_OK ? "" : err.message);
    if (status == FR_OK) fr_manifest_free(&manifest);

    ASSERT_EQ(FR_ERR, status);
    ASSERT(strstr(message, "needs a \"from\"") != NULL);
    PASS();
}

TEST a_publish_from_naming_no_toolchain_is_refused(void) {
    cJSON *root = cJSON_Parse(
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"toolchains\":{\"gradle\":\"8.10\"},"
        "\"publish\":{\"github\":{\"from\":\"maven\"}}}");
    fr_manifest manifest; fr_error err;
    int status = fr_manifest_from_document(root, "daukle.toml", &manifest, &err);
    char message[256];
    snprintf(message, sizeof message, "%s", status == FR_OK ? "" : err.message);
    if (status == FR_OK) fr_manifest_free(&manifest);

    ASSERT_EQ(FR_ERR, status);
    ASSERT(strstr(message, "declares no toolchain \"maven\"") != NULL);
    PASS();
}

TEST a_toolchain_named_publish_is_refused(void) {
    cJSON *root = cJSON_Parse(
        "{\"schema\":1,\"project\":\"me/app\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"toolchains\":{\"publish\":\"1.0\"}}");
    fr_manifest manifest; fr_error err;
    int status = fr_manifest_from_document(root, "daukle.toml", &manifest, &err);
    char message[256];
    snprintf(message, sizeof message, "%s", status == FR_OK ? "" : err.message);
    if (status == FR_OK) fr_manifest_free(&manifest);

    ASSERT_EQ(FR_ERR, status);
    ASSERT(strstr(message, "toolchains.publish may not be named \"publish\"") != NULL);
    PASS();
}

static int read_manifest_json(const char *json, fr_manifest *out, fr_error *err) {
    cJSON *root = cJSON_Parse(json);
    if (root == NULL) {
        fr_error_set(err, "test JSON did not parse");
        return FR_ERR;
    }
    return fr_manifest_from_document(root, "daukle.toml", out, err);
}

TEST a_toolchain_without_the_key_is_its_own_plugin(void) {
    fr_manifest manifest;
    fr_error err;
    ASSERT_EQ(FR_OK, read_manifest_json(
        "{\"schema\":1,\"project\":\"p\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"toolchains\":{\"node\":{\"version\":\"20\"},\"short\":\"1.0\"}}", &manifest, &err));
    ASSERT_STR_EQ("node", manifest.toolchains[0].plugin);
    ASSERT_EQ(NULL, manifest.toolchains[0].dir);
    ASSERT_STR_EQ("short", manifest.toolchains[1].plugin);
    ASSERT_EQ(NULL, manifest.toolchains[1].dir);
    fr_manifest_free(&manifest);
    PASS();
}

TEST a_second_instance_names_its_plugin_and_dir(void) {
    fr_manifest manifest;
    fr_error err;
    ASSERT_EQ(FR_OK, read_manifest_json(
        "{\"schema\":1,\"project\":\"p\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"toolchains\":{\"node\":{},\"web\":{\"toolchain\":\"node\",\"dir\":\"apps/web\"}}}",
        &manifest, &err));
    ASSERT_STR_EQ("web", manifest.toolchains[1].name);
    ASSERT_STR_EQ("node", manifest.toolchains[1].plugin);
    ASSERT_STR_EQ("apps/web", manifest.toolchains[1].dir);
    fr_manifest_free(&manifest);
    PASS();
}

TEST a_dir_that_climbs_out_is_refused(void) {
    const char *bad[] = { "../x", "/abs", "a/../b", "a\\\\b", "", ".", "a/", "C:/x", "a//b", "a/./b" };
    for (size_t index = 0; index < sizeof bad / sizeof *bad; index++) {
        char json[256];
        snprintf(json, sizeof json,
                 "{\"schema\":1,\"project\":\"p\",\"version\":\"1.0.0\",\"modules\":{},"
                 "\"toolchains\":{\"web\":{\"toolchain\":\"node\",\"dir\":\"%s\"}}}", bad[index]);
        fr_manifest manifest;
        fr_error err;
        ASSERT_EQm(bad[index], FR_ERR, read_manifest_json(json, &manifest, &err));
        ASSERT(strstr(err.message, "toolchains.web.dir") != NULL);
    }
    PASS();
}

TEST the_shared_path_check_accepts_only_one_spelling(void) {
    ASSERT(fr_manifest_relative_path_is_safe("apps/web"));
    ASSERT(fr_manifest_relative_path_is_safe("a.b/c-d"));
    ASSERT(!fr_manifest_relative_path_is_safe("a\\b"));
    ASSERT(!fr_manifest_relative_path_is_safe("a/\x01/b"));
    ASSERT(!fr_manifest_relative_path_is_safe("a/b/"));
    PASS();
}

TEST a_toolchain_named_migrate_is_refused(void) {
    fr_manifest manifest;
    fr_error err;
    ASSERT_EQ(FR_ERR, read_manifest_json(
        "{\"schema\":1,\"project\":\"p\",\"version\":\"1.0.0\",\"modules\":{},"
        "\"toolchains\":{\"migrate\":{}}}", &manifest, &err));
    ASSERT(strstr(err.message, "toolchains.migrate may not be named \"migrate\"") != NULL);
    PASS();
}

TEST a_dependency_is_merged_for_the_host_that_consumes_it(void) {
    const char *text =
        "{\"schema\":1,\"project\":\"forebay/dep\",\"version\":\"1.0.0\",\"modules\":{\"api\":"
        "{\"requires\":[\"core\"],\"on windows\":{\"requires\":[\"registry\"]}},\"core\":{},"
        "\"registry\":{}}}";
    fr_host windows = { "windows", "x86_64" };
    fr_host linux_host = { "linux", "x86_64" };
    fr_error err;
    fr_project on_windows, on_linux;
    fr_host_set_current(&windows);
    int windows_status = fr_project_parse(text, "forebay/dep", &on_windows, &err);
    fr_host_set_current(&linux_host);
    int linux_status = fr_project_parse(text, "forebay/dep", &on_linux, &err);
    fr_host_set_current(NULL);
    ASSERT_EQ(FR_OK, windows_status);
    ASSERT_EQ(FR_OK, linux_status);
    size_t windows_requires = fr_project_module(&on_windows, "api")->requires_count;
    size_t linux_requires = fr_project_module(&on_linux, "api")->requires_count;
    fr_project_free(&on_windows);
    fr_project_free(&on_linux);
    ASSERT_EQ((size_t) 2, windows_requires);
    ASSERT_EQ((size_t) 1, linux_requires);
    PASS();
}

TEST a_wrong_section_of_a_dependency_names_the_dependency(void) {
    const char *text = "{\"schema\":1,\"project\":\"forebay/dep\",\"version\":\"1.0.0\","
                       "\"modules\":{\"api\":{\"on windos\":{}}}}";
    fr_error err;
    fr_project project;
    ASSERT_EQ(FR_ERR, fr_project_parse(text, "forebay/dep", &project, &err));
    ASSERT(strstr(err.message, "forebay/dep") != NULL);
    ASSERT(strstr(err.message, "\"windos\"") != NULL);
    PASS();
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
    GREATEST_MAIN_BEGIN();
    RUN_TEST(reads_a_producer);
    RUN_TEST(a_dependency_is_merged_for_the_host_that_consumes_it);
    RUN_TEST(a_wrong_section_of_a_dependency_names_the_dependency);
    RUN_TEST(finds_a_module_and_its_requires);
    RUN_TEST(leaves_an_absent_plugin_block_null);
    RUN_TEST(returns_null_for_an_unknown_module);
    RUN_TEST(reads_the_dependencies_of_a_toolchain);
    RUN_TEST(refuses_a_manifest_carrying_consumers_naming_toolchain_dependencies);
    RUN_TEST(keeps_a_source_block_of_any_kind);
    RUN_TEST(rejects_an_unknown_schema);
    RUN_TEST(validates_a_document_built_in_memory);
    RUN_TEST(reports_the_origin_of_a_bad_document);
    RUN_TEST(a_toolchain_block_is_read_with_its_own_keys);
    RUN_TEST(a_toolchain_written_as_a_string_is_a_version_constraint);
    RUN_TEST(a_toolchain_entry_that_is_neither_a_table_nor_a_string_is_rejected);
    RUN_TEST(a_toolchain_version_that_is_not_a_string_is_rejected);
    RUN_TEST(a_toolchain_dependencies_that_is_not_a_table_is_rejected);
    RUN_TEST(a_toolchains_table_that_is_not_a_table_is_rejected);
    RUN_TEST(a_tasks_table_is_read);
    RUN_TEST(a_task_block_refuses_a_key_it_does_not_define);
    RUN_TEST(a_task_run_is_read_with_its_tool_args_and_cwd);
    RUN_TEST(a_run_block_refuses_a_key_it_does_not_define);
    RUN_TEST(a_run_without_a_tool_is_refused);
    RUN_TEST(a_pathed_run_tool_is_refused);
    RUN_TEST(run_args_must_hold_strings);
    RUN_TEST(an_unknown_root_key_is_refused_by_name);
    RUN_TEST(a_misspelled_section_names_the_one_that_was_meant);
    RUN_TEST(every_name_the_vocabulary_defines_is_still_accepted);
    RUN_TEST(a_publish_block_carries_its_from_and_its_block);
    RUN_TEST(a_publish_block_without_from_is_refused);
    RUN_TEST(a_publish_from_naming_no_toolchain_is_refused);
    RUN_TEST(a_toolchain_named_publish_is_refused);    RUN_TEST(a_toolchain_without_the_key_is_its_own_plugin);
    RUN_TEST(a_second_instance_names_its_plugin_and_dir);
    RUN_TEST(a_dir_that_climbs_out_is_refused);
    RUN_TEST(the_shared_path_check_accepts_only_one_spelling);
    RUN_TEST(a_toolchain_named_migrate_is_refused);

    GREATEST_MAIN_END();
}
