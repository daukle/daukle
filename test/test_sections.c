#include "greatest.h"

#include "config/config_toml.h"
#include "config/host_selector.h"
#include "config/sections.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const fr_host WINDOWS = { "windows", "x86_64" };
static const fr_host LINUX = { "linux", "x86_64" };
static const fr_host LINUX_ARM = { "linux", "aarch64" };
static const fr_host MACOS_ARM = { "macos", "aarch64" };

static cJSON *read_toml(const char *text) {
    fr_error err;
    cJSON *document = NULL;
    if (FR_CONFIG_TOML.load(FR_CONFIG_TOML.state, text, "daukle.toml", NULL, NULL, NULL,
                            &document, &err) != FR_OK) {
        printf("%s\n", err.message);
        return NULL;
    }
    return document;
}

/* The merged document as compact json, or the refusal, so one string comparison shows either. */
static const char *merged_for(const char *text, const fr_host *host) {
    static char answer[4096];
    cJSON *document = read_toml(text);
    if (document == NULL) return "not toml";
    fr_error err;
    if (fr_sections_apply(document, host, "daukle.toml", NULL, &err) != FR_OK) {
        snprintf(answer, sizeof answer, "%s", err.message);
    } else {
        char *printed = cJSON_PrintUnformatted(document);
        snprintf(answer, sizeof answer, "%s", printed == NULL ? "out of memory" : printed);
        free(printed);
    }
    cJSON_Delete(document);
    return answer;
}

static const char *refusal_of(const char *text) {
    static char answer[1024];
    cJSON *document = read_toml(text);
    if (document == NULL) return "not toml";
    fr_error err;
    err.message[0] = '\0';
    int status = fr_sections_check(document, "daukle.toml", &err);
    cJSON_Delete(document);
    snprintf(answer, sizeof answer, "%s", status == FR_OK ? "accepted" : err.message);
    return answer;
}

static enum greatest_test_res refuses(const char *text, const char *first, const char *second) {
    static char message[1024];
    snprintf(message, sizeof message, "%s", refusal_of(text));
    ASSERTm(message, strcmp(message, "accepted") != 0);
    ASSERTm(message, strstr(message, first) != NULL);
    ASSERTm(message, strstr(message, second) != NULL);
    PASS();
}

static const char *selector_refusal(const char *key) {
    static fr_error err;
    err.message[0] = '\0';
    return fr_host_selector_check(key, &err) == FR_OK ? "accepted" : err.message;
}

TEST the_dotted_and_the_headed_spelling_read_alike(void) {
    cJSON *dotted = read_toml("[[toolchains.cmake.targets]]\n"
                              "name = \"echo\"\n"
                              "\"on windows\".compileOptions = [\"/W4\"]\n"
                              "\"on linux, macos\".compileOptions = [\"-Wall\"]\n");
    cJSON *headed = read_toml("[[toolchains.cmake.targets]]\n"
                              "name = \"echo\"\n"
                              "[toolchains.cmake.targets.\"on windows\"]\n"
                              "compileOptions = [\"/W4\"]\n"
                              "[toolchains.cmake.targets.\"on linux, macos\"]\n"
                              "compileOptions = [\"-Wall\"]\n");
    ASSERT(dotted != NULL);
    ASSERT(headed != NULL);
    char *left = cJSON_PrintUnformatted(dotted);
    char *right = cJSON_PrintUnformatted(headed);
    ASSERT_STR_EQ(left, right);
    ASSERT(strstr(left, "\"on windows\":{\"compileOptions\":[\"/W4\"]}") != NULL);
    free(left);
    free(right);
    cJSON_Delete(dotted);
    cJSON_Delete(headed);
    PASS();
}

TEST a_selector_applies_where_any_of_its_hosts_does(void) {
    ASSERT_EQ(1, fr_host_selector_facts("on windows", &WINDOWS));
    ASSERT_EQ(0, fr_host_selector_facts("on windows", &LINUX));
    ASSERT_EQ(1, fr_host_selector_facts("on aarch64", &MACOS_ARM));
    ASSERT_EQ(2, fr_host_selector_facts("on linux aarch64", &LINUX_ARM));
    ASSERT_EQ(0, fr_host_selector_facts("on linux aarch64", &LINUX));
    ASSERT_EQ(2, fr_host_selector_facts("on windows, macos aarch64", &MACOS_ARM));
    ASSERT_EQ(1, fr_host_selector_facts("on windows, macos aarch64", &WINDOWS));
    ASSERT_EQ(0, fr_host_selector_facts("on windows, macos aarch64", &LINUX_ARM));
    ASSERT_EQm("the most exact of two that apply counts", 2,
               fr_host_selector_facts("on linux aarch64, linux", &LINUX_ARM));
    ASSERT_EQ(1, fr_host_selector_facts("on linux aarch64, linux", &LINUX));
    PASS();
}

TEST the_grammar_reads_every_host_it_can_name(void) {
    ASSERT_EQ((size_t) 9, fr_host_known_count());
    for (size_t index = 0; index < fr_host_known_count(); index++) {
        fr_host host = fr_host_known(index);
        char key[64];
        snprintf(key, sizeof key, "on %s %s", host.system, host.architecture);
        ASSERT_STR_EQ("accepted", selector_refusal(key));
        ASSERT_EQ(2, fr_host_selector_facts(key, &host));
    }
    ASSERT_STR_EQ("accepted", selector_refusal("on x86"));
    ASSERT_STR_EQ("accepted", selector_refusal("on windows, linux aarch64, macos"));
    PASS();
}

TEST a_key_is_reserved_by_its_first_word(void) {
    ASSERT(fr_host_key_is_selector("on windows"));
    ASSERT(fr_host_key_is_selector("on windos"));
    ASSERT(fr_host_key_is_selector("on "));
    ASSERT_FALSE(fr_host_key_is_selector("on"));
    ASSERT_FALSE(fr_host_key_is_selector("only"));
    ASSERT_FALSE(fr_host_key_is_selector("windows"));
    PASS();
}

TEST a_selector_the_grammar_does_not_read_is_refused_by_name(void) {
    ASSERT(strstr(selector_refusal("on windos"), "\"windos\"") != NULL);
    ASSERT(strstr(selector_refusal("on windos"), "windows, linux, macos") != NULL);
    ASSERT(strstr(selector_refusal("on windos"), "x86_64, aarch64, x86") != NULL);
    ASSERT(strstr(selector_refusal("on msvc"), "compiler") != NULL);
    ASSERT(strstr(selector_refusal("on aarch64 linux"), "a system then an architecture") != NULL);
    ASSERT(strstr(selector_refusal("on linux windows"), "a system then an architecture") != NULL);
    ASSERT(strstr(selector_refusal("on not linux"), "\"not\"") != NULL);
    ASSERT(strstr(selector_refusal("on linux musl"), "not served yet") != NULL);
    ASSERT(strstr(selector_refusal("on linux x86_64 gnu"), "not served yet") != NULL);
    ASSERT(strstr(selector_refusal("on windows gnu"), "only after linux") != NULL);
    ASSERT(strstr(selector_refusal("on "), "separated") != NULL);
    ASSERT(strstr(selector_refusal("on linux,macos"), "separated") != NULL);
    ASSERT(strstr(selector_refusal("on linux, "), "separated") != NULL);
    ASSERT(strstr(selector_refusal("on  linux"), "separated") != NULL);
    PASS();
}

static const char *nearest(const char *word) {
    const char *name = fr_host_nearest_name(word, strlen(word));
    return name == NULL ? "none" : name;
}

TEST a_word_close_to_a_name_is_answered_with_the_name(void) {
    ASSERT_STR_EQ("windows", nearest("windos"));
    ASSERT_STR_EQ("windows", nearest("Windows"));
    ASSERT_STR_EQ("windows", nearest("win32"));
    ASSERT_STR_EQ("macos", nearest("darwin"));
    ASSERT_STR_EQ("macos", nearest("macOS"));
    ASSERT_STR_EQ("linux", nearest("Linux"));
    ASSERT_STR_EQ("x86_64", nearest("amd64"));
    ASSERT_STR_EQ("x86_64", nearest("x86-64"));
    ASSERT_STR_EQ("aarch64", nearest("arm64"));
    static const char *const unrelated[] = { "start", "msvc", "gcc", "clang", "mingw", "and", "unix", "" };
    for (size_t index = 0; index < sizeof unrelated / sizeof *unrelated; index++) {
        ASSERT_STR_EQ("none", nearest(unrelated[index]));
    }
    PASS();
}

TEST a_refusal_says_first_what_a_newcomer_needs(void) {
    const char *near_miss = selector_refusal("on windos");
    ASSERTm(near_miss, strstr(near_miss, "did you mean \"windows\"?") != NULL);
    ASSERTm(near_miss, strstr(near_miss, "compiler") == NULL);
    const char *own_key = selector_refusal("on start");
    const char *reserved = "a key that starts with \"on \" belongs to daukle";
    ASSERTm(own_key, strncmp(own_key, reserved, strlen(reserved)) == 0);
    ASSERTm(own_key, strstr(own_key, "\"start\"") != NULL);
    const char *known = selector_refusal("on linux musl");
    ASSERTm(known, strstr(known, "belongs to daukle") == NULL);
    fr_error err;
    fr_host host;
    ASSERT_EQ(FR_ERR, fr_host_read("start", &host, &err));
    ASSERT(strstr(err.message, "belongs to daukle") == NULL);
    PASS();
}

TEST a_key_that_was_meant_as_a_section_is_known(void) {
    char spelling[64];
    ASSERT_EQ(FR_HOST_KEY_MISSPELLED, fr_host_key_meant("On windows", spelling, sizeof spelling));
    ASSERT_STR_EQ("on windows", spelling);
    ASSERT_EQ(FR_HOST_KEY_MISSPELLED,
              fr_host_key_meant("ON Linux, macOS AARCH64", spelling, sizeof spelling));
    ASSERT_STR_EQ("on linux, macos aarch64", spelling);
    ASSERT_EQ(FR_HOST_KEY_SUSPECT, fr_host_key_meant("on-windows", spelling, sizeof spelling));
    ASSERT_STR_EQ("on windows", spelling);
    ASSERT_EQ(FR_HOST_KEY_SUSPECT, fr_host_key_meant("on_linux_x86_64", spelling, sizeof spelling));
    ASSERT_STR_EQ("on linux x86_64", spelling);
    ASSERT_EQ(FR_HOST_KEY_PLAIN, fr_host_key_meant("on-start", spelling, sizeof spelling));
    ASSERT_EQ(FR_HOST_KEY_PLAIN, fr_host_key_meant("On start", spelling, sizeof spelling));
    ASSERT_EQ(FR_HOST_KEY_PLAIN, fr_host_key_meant("only", spelling, sizeof spelling));
    ASSERT_EQ(FR_HOST_KEY_PLAIN, fr_host_key_meant("on", spelling, sizeof spelling));
    PASS();
}

TEST one_host_is_read_with_what_it_leaves_out_taken_from_this_machine(void) {
    fr_error err;
    fr_host host;
    fr_host_set_current(&MACOS_ARM);
    int read_system = fr_host_read("windows", &host, &err) == FR_OK;
    fr_host from_system = host;
    int read_architecture = fr_host_read("x86", &host, &err) == FR_OK;
    fr_host from_architecture = host;
    int read_both = fr_host_read("linux x86_64", &host, &err) == FR_OK;
    int refused_two = fr_host_read("linux, macos", &host, &err) == FR_ERR;
    fr_host_set_current(NULL);

    ASSERT(read_system);
    ASSERT_STR_EQ("windows", from_system.system);
    ASSERT_STR_EQ("aarch64", from_system.architecture);
    ASSERT(read_architecture);
    ASSERT_STR_EQ("macos", from_architecture.system);
    ASSERT_STR_EQ("x86", from_architecture.architecture);
    ASSERT(read_both);
    ASSERT(refused_two);
    PASS();
}

TEST a_section_is_merged_into_the_table_that_holds_it(void) {
    const char *text = "[toolchains.stub]\n"
                       "flags = [\"-a\"]\n"
                       "level = 1\n"
                       "[toolchains.stub.environment]\n"
                       "KEEP = \"1\"\n"
                       "MODE = \"plain\"\n"
                       "[toolchains.stub.\"on linux\"]\n"
                       "flags = [\"-l\"]\n"
                       "level = 2\n"
                       "extra = true\n"
                       "environment = { MODE = \"linux\", MORE = \"2\" }\n"
                       "fresh = { deep = { value = 3 } }\n";
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{\"level\":2,\"flags\":[\"-a\",\"-l\"],"
                  "\"environment\":{\"KEEP\":\"1\",\"MODE\":\"linux\",\"MORE\":\"2\"},"
                  "\"extra\":true,\"fresh\":{\"deep\":{\"value\":3}}}}}",
                  merged_for(text, &LINUX));
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{\"level\":1,\"flags\":[\"-a\"],"
                  "\"environment\":{\"KEEP\":\"1\",\"MODE\":\"plain\"}}}}",
                  merged_for(text, &WINDOWS));
    PASS();
}

TEST a_section_may_hold_a_list_or_a_whole_instance_the_base_lacks(void) {
    const char *text = "[toolchains.\"on windows\".signer]\n"
                       "dir = \"signer\"\n"
                       "[[toolchains.stub.\"on linux, macos\".findPackages]]\n"
                       "name = \"Threads\"\n"
                       "[tasks.\"on linux\".pack]\n"
                       "partOf = \"build\"\n"
                       "[modules.api]\n"
                       "\"on macos\".archive = \"mac.zip\"\n"
                       "[publish.\"on linux\".store]\n"
                       "from = \"stub\"\n";
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{},\"signer\":{\"dir\":\"signer\"}},"
                  "\"tasks\":{},\"modules\":{\"api\":{}},\"publish\":{}}",
                  merged_for(text, &WINDOWS));
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{\"findPackages\":[{\"name\":\"Threads\"}]}},"
                  "\"tasks\":{\"pack\":{\"partOf\":\"build\"}},\"modules\":{\"api\":{}},"
                  "\"publish\":{\"store\":{\"from\":\"stub\"}}}",
                  merged_for(text, &LINUX));
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{\"findPackages\":[{\"name\":\"Threads\"}]}},"
                  "\"tasks\":{},\"modules\":{\"api\":{\"archive\":\"mac.zip\"}},\"publish\":{}}",
                  merged_for(text, &MACOS_ARM));
    PASS();
}

TEST fewer_facts_come_first_and_then_the_order_of_the_file(void) {
    const char *text = "[toolchains.stub]\n"
                       "flags = [\"base\"]\n"
                       "\"on linux aarch64\".flags = [\"exact\"]\n"
                       "\"on linux, macos\".flags = [\"first\"]\n"
                       "\"on aarch64\".flags = [\"second\"]\n";
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{"
                  "\"flags\":[\"base\",\"first\",\"second\",\"exact\"]}}}",
                  merged_for(text, &LINUX_ARM));
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{\"flags\":[\"base\",\"first\",\"second\"]}}}",
                  merged_for(text, &MACOS_ARM));
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{\"mode\":\"exact\"}}}",
                  merged_for("[toolchains.stub]\n"
                             "\"on linux aarch64\".mode = \"exact\"\n"
                             "\"on linux\".mode = \"wide\"\n", &LINUX_ARM));
    PASS();
}

/* A section of an outer table reaches into an inner one that has sections of its own. */
TEST facts_order_sections_that_stand_at_different_tables(void) {
    const char *text = "[toolchains.stub.\"on linux aarch64\".flags]\n"
                       "mode = \"exact\"\n"
                       "[toolchains.stub.flags]\n"
                       "mode = \"base\"\n"
                       "\"on linux\".mode = \"wide\"\n";
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{\"flags\":{\"mode\":\"exact\"}}}}",
                  merged_for(text, &LINUX_ARM));
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{\"flags\":{\"mode\":\"wide\"}}}}",
                  merged_for(text, &LINUX));
    PASS();
}

TEST an_outer_tables_section_comes_first_wherever_it_stands(void) {
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{\"l\":[\"outer\",\"inner\"]}}}",
                  merged_for("[toolchains.stub.\"on linux\"]\nl = [\"inner\"]\n"
                             "[toolchains.\"on linux\".stub]\nl = [\"outer\"]\n", &LINUX));
    PASS();
}

TEST a_second_apply_changes_nothing(void) {
    cJSON *document = read_toml("[toolchains.stub]\n"
                                "flags = [\"a\"]\n"
                                "\"on linux\".flags = [\"b\"]\n");
    fr_error err;
    ASSERT_EQ(FR_OK, fr_sections_apply(document, &LINUX, "daukle.toml", NULL, &err));
    char *once = cJSON_PrintUnformatted(document);
    ASSERT_EQ(FR_OK, fr_sections_apply(document, &LINUX, "daukle.toml", NULL, &err));
    char *twice = cJSON_PrintUnformatted(document);
    ASSERT_STR_EQ("{\"toolchains\":{\"stub\":{\"flags\":[\"a\",\"b\"]}}}", once);
    ASSERT_STR_EQ(once, twice);
    free(once);
    free(twice);
    cJSON_Delete(document);
    PASS();
}

TEST a_document_without_a_section_is_left_as_it_was(void) {
    const char *text = "schema = 1\n"
                       "[plugins]\n"
                       "on = \"./on.lua\"\n"
                       "[toolchains.stub]\n"
                       "only = []\n"
                       "windows = {}\n";
    cJSON *document = read_toml(text);
    char *before = cJSON_PrintUnformatted(document);
    ASSERT_STR_EQ(before, merged_for(text, &WINDOWS));
    free(before);
    cJSON_Delete(document);
    PASS();
}

TEST a_document_that_is_no_table_holds_no_section(void) {
    cJSON *document = cJSON_Parse("[{\"on windows\":{\"a\":1}}]");
    fr_error err;
    ASSERT_EQ(FR_OK, fr_sections_apply(document, &WINDOWS, "daukle.toml", NULL, &err));
    cJSON_Delete(document);
    PASS();
}

TEST equal_facts_setting_one_value_differently_are_refused_on_any_host(void) {
    CHECK_CALL(refuses("[toolchains.stub]\n"
                       "\"on linux\".mode = \"l\"\n"
                       "\"on aarch64\".mode = \"a\"\n",
                       "\"on linux\"", "\"on aarch64\""));
    CHECK_CALL(refuses("[toolchains.stub.flags]\n"
                       "\"on linux\".mode = \"l\"\n"
                       "[toolchains.stub.\"on x86\".flags]\n"
                       "mode = \"a\"\n",
                       "\"on linux\" in toolchains.stub.flags", "\"on x86\" in toolchains.stub"));
    ASSERT_STR_EQ("accepted", refusal_of("[toolchains.stub]\n"
                                         "\"on linux\".mode = \"same\"\n"
                                         "\"on aarch64\".mode = \"same\"\n"));
    ASSERT_STR_EQ("accepted", refusal_of("[toolchains.stub]\n"
                                         "\"on linux\".mode = \"l\"\n"
                                         "\"on macos\".mode = \"m\"\n"));
    PASS();
}

TEST a_section_agreeing_with_the_table_still_contradicts_another(void) {
    CHECK_CALL(refuses("[toolchains.stub]\nv = 1\n\"on linux\".v = 1\n\"on x86_64\".v = 2\n",
                       "\"on linux\"", "\"on x86_64\""));
    CHECK_CALL(refuses("[toolchains.stub]\nv = 1\n\"on x86_64\".v = 2\n\"on linux\".v = 1\n",
                       "\"on linux\"", "\"on x86_64\""));
    CHECK_CALL(refuses("[toolchains.stub]\n\"on linux\".v = 1\n\"on linux x86_64\".v = 1\n"
                       "\"on macos, linux x86_64\".v = 2\n",
                       "\"on linux x86_64\"", "\"on macos, linux x86_64\""));
    PASS();
}

TEST a_mistake_in_any_hosts_section_is_refused_on_every_host(void) {
    CHECK_CALL(refuses("[toolchains.stub]\n\"on windos\".mode = 1\n",
                       "toolchains.stub", "\"windos\""));
    CHECK_CALL(refuses("[toolchains.stub]\nflags = [\"a\"]\n\"on windows\".flags = \"b\"\n",
                       "\"on windows\" in toolchains.stub", "\"flags\""));
    CHECK_CALL(refuses("[toolchains.stub]\nflags = 1\n\"on windows\".flags = { a = 1 }\n",
                       "\"on windows\" in toolchains.stub", "a table"));
    CHECK_CALL(refuses("[toolchains.stub.\"on windows\"]\n\"on x86\".flags = 1\n",
                       "\"on windows\"", "\"on x86\""));
    CHECK_CALL(refuses("[toolchains.stub]\n\"on windows\" = \"/W4\"\n",
                       "\"on windows\" in toolchains.stub", "must be a table"));
    CHECK_CALL(refuses("[[toolchains.stub.\"on windows\"]]\nflags = 1\n",
                       "\"on windows\" in toolchains.stub", "must be a table"));
    PASS();
}

TEST a_misspelled_section_is_refused_with_the_right_spelling(void) {
    CHECK_CALL(refuses("[toolchains.stub]\n\"On windows\".l = [1]\n",
                       "\"On windows\" in toolchains.stub", "write \"on windows\""));
    CHECK_CALL(refuses("[toolchains.stub]\non.windows.l = [1]\n",
                       "on.windows in toolchains.stub", "write \"on windows\""));
    CHECK_CALL(refuses("[toolchains.on.\"linux, macos\".stub]\nl = [1]\n",
                       "in toolchains", "write \"on linux, macos\""));
    PASS();
}

TEST a_setting_that_only_looks_like_a_section_is_kept(void) {
    const char *text = "[tasks.on-windows]\npartOf = \"build\"\n"
                       "[toolchains.stub]\n\"on-linux\" = \"run\"\n\"On linux\" = \"label\"\n"
                       "on = { windows = true, start = { a = 1 } }\n";
    ASSERT_STR_EQ("accepted", refusal_of(text));
    PASS();
}

static char last_notice[1024];
static int notice_count;

static void record_notice(const char *message) {
    snprintf(last_notice, sizeof last_notice, "%s", message);
    notice_count++;
}

static int notices_of(const char *text) {
    fr_error err;
    fr_section_report report;
    cJSON *document = read_toml(text);
    notice_count = 0;
    fr_sections_set_notice_sink(record_notice);
    if (fr_sections_apply(document, &LINUX, "daukle.toml", &report, &err) == FR_OK) {
        fr_section_report_free(&report);
    }
    fr_sections_set_notice_sink(NULL);
    cJSON_Delete(document);
    return notice_count;
}

TEST a_dashed_key_holding_settings_is_kept_and_told_of(void) {
    ASSERT_EQ(1, notices_of("[toolchains.stub]\n\"on-windows\".l = [1]\n"));
    ASSERTm(last_notice, strstr(last_notice, "\"on-windows\" in toolchains.stub") != NULL);
    ASSERTm(last_notice, strstr(last_notice, "\"on windows\"") != NULL);
    ASSERT_EQ(0, notices_of("[tasks.on-windows]\npartOf = \"build\"\n"
                            "[toolchains.on-linux]\nl = 1\n"));
    ASSERT_EQ(0, notices_of("[toolchains.stub.scripts]\n\"on-windows\" = \"run\"\n"));
    PASS();
}

TEST a_section_stands_only_where_a_difference_can_be_built(void) {
    CHECK_CALL(refuses("\"on windows\".project = \"other\"\n", "\"on windows\"", "identity"));
    CHECK_CALL(refuses("[plugins]\n\"on windows\".stub = \"./stub.lua\"\n",
                       "\"on windows\" in plugins", "toolchains, publish, tasks and modules"));
    CHECK_CALL(refuses("[resolvers.forge]\n\"on windows\".url = \"x\"\n",
                       "\"on windows\" in resolvers.forge", "toolchains, publish, tasks"));
    CHECK_CALL(refuses("[sources.\"a/b\"]\n\"on windows\".path = \"x\"\n",
                       "\"on windows\" in sources.a/b", "toolchains, publish, tasks"));
    PASS();
}

TEST an_instance_keeps_its_plugin_and_its_directory_on_every_host(void) {
    CHECK_CALL(refuses("[toolchains.web]\n\"on windows\".dir = \"w\"\n",
                       "\"on windows\" in toolchains.web", "\"dir\""));
    CHECK_CALL(refuses("[toolchains.web]\n\"on windows\".toolchain = \"node\"\n",
                       "\"on windows\" in toolchains.web", "\"toolchain\""));
    CHECK_CALL(refuses("[toolchains.web]\n[toolchains.\"on windows\".web]\ndir = \"w\"\n",
                       "toolchains.web", "\"dir\""));
    CHECK_CALL(refuses("[toolchains.\"on windows\".web]\ntoolchain = \"node\"\n"
                       "[toolchains.\"on linux\".web]\ntoolchain = \"npm\"\n",
                       "toolchains.web", "\"toolchain\""));
    ASSERT_STR_EQ("accepted", refusal_of("[toolchains.\"on windows\".web]\ndir = \"w\"\n"
                                         "[toolchains.\"on linux\".web]\ndir = \"w\"\n"));
    PASS();
}

TEST the_report_names_each_table_with_what_applied_and_what_did_not(void) {
    fr_error err;
    fr_section_report report;
    cJSON *document = read_toml("[toolchains.cmake]\n"
                                "\"on windows\".generator = \"x\"\n"
                                "[[toolchains.cmake.targets]]\n"
                                "name = \"echo\"\n"
                                "\"on linux x86_64\".a = 1\n"
                                "\"on windows\".a = 2\n"
                                "\"on linux, macos\".b = 3\n"
                                "\"on linux\".c = 4\n"
                                "\"on macos\".a = 5\n");
    ASSERT_EQ(FR_OK, fr_sections_apply(document, &LINUX, "daukle.toml", &report, &err));
    ASSERT_EQ((size_t) 2, report.place_count);
    ASSERT_STR_EQ("toolchains.cmake", report.places[0].place);
    ASSERT_STR_EQ("", report.places[0].applied);
    ASSERT_STR_EQ("on windows", report.places[0].skipped);
    ASSERT_STR_EQ("toolchains.cmake.targets \"echo\"", report.places[1].place);
    ASSERT_STR_EQ("on linux, macos; on linux; on linux x86_64", report.places[1].applied);
    ASSERT_STR_EQ("on windows; on macos", report.places[1].skipped);
    fr_section_report_free(&report);
    cJSON_Delete(document);
    PASS();
}

TEST a_named_list_entry_is_named_in_the_refusal(void) {
    CHECK_CALL(refuses("[[toolchains.stub.targets]]\nname = \"echo\"\n\"on windos\".a = 1\n",
                       "toolchains.stub.targets \"echo\"", "\"windos\""));
    CHECK_CALL(refuses("[[toolchains.stub.targets]]\nkind = \"x\"\n"
                       "[[toolchains.stub.targets]]\n\"on windos\".a = 1\n",
                       "toolchains.stub.targets[1]", "\"windos\""));
    PASS();
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
    GREATEST_MAIN_BEGIN();
    RUN_TEST(the_dotted_and_the_headed_spelling_read_alike);
    RUN_TEST(a_selector_applies_where_any_of_its_hosts_does);
    RUN_TEST(the_grammar_reads_every_host_it_can_name);
    RUN_TEST(a_key_is_reserved_by_its_first_word);
    RUN_TEST(a_selector_the_grammar_does_not_read_is_refused_by_name);
    RUN_TEST(a_word_close_to_a_name_is_answered_with_the_name);
    RUN_TEST(a_refusal_says_first_what_a_newcomer_needs);
    RUN_TEST(a_key_that_was_meant_as_a_section_is_known);
    RUN_TEST(one_host_is_read_with_what_it_leaves_out_taken_from_this_machine);
    RUN_TEST(a_section_is_merged_into_the_table_that_holds_it);
    RUN_TEST(a_section_may_hold_a_list_or_a_whole_instance_the_base_lacks);
    RUN_TEST(fewer_facts_come_first_and_then_the_order_of_the_file);
    RUN_TEST(facts_order_sections_that_stand_at_different_tables);
    RUN_TEST(an_outer_tables_section_comes_first_wherever_it_stands);
    RUN_TEST(a_second_apply_changes_nothing);
    RUN_TEST(a_document_without_a_section_is_left_as_it_was);
    RUN_TEST(a_document_that_is_no_table_holds_no_section);
    RUN_TEST(equal_facts_setting_one_value_differently_are_refused_on_any_host);
    RUN_TEST(a_section_agreeing_with_the_table_still_contradicts_another);
    RUN_TEST(a_mistake_in_any_hosts_section_is_refused_on_every_host);
    RUN_TEST(a_misspelled_section_is_refused_with_the_right_spelling);
    RUN_TEST(a_setting_that_only_looks_like_a_section_is_kept);
    RUN_TEST(a_dashed_key_holding_settings_is_kept_and_told_of);
    RUN_TEST(a_section_stands_only_where_a_difference_can_be_built);
    RUN_TEST(an_instance_keeps_its_plugin_and_its_directory_on_every_host);
    RUN_TEST(the_report_names_each_table_with_what_applied_and_what_did_not);
    RUN_TEST(a_named_list_entry_is_named_in_the_refusal);
    GREATEST_MAIN_END();
}
