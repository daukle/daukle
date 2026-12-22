#include "greatest.h"

#include "cache/cache.h"
#include "config/config_lua.h"
#include "config/host_selector.h"
#include "lua/lua_verbs.h"
#include "lua/luax.h"
#include "net/http.h"
#include "plugin/registry.h"
#include "project/derived.h"
#include "project/region.h"
#include "provision/provision.h"
#include "support.h"
#include "exec/tool.h"
#include "exec/toolreport.h"
#include "project/sync.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

static char *test_verb_dup(const char *text) {
    size_t size = strlen(text) + 1;
    char *copy = malloc(size);
    if (copy != NULL) memcpy(copy, text, size);
    return copy;
}

/* daukle.exec and daukle.provision run only inside a task or publish dispatch,
   so a verb test that means to reach them opens that window around its chunk. */
static int run_in_task(lua_State *state, const char *code, const char *name, int env,
                       fr_error *err) {
    fr_lua_enter_task_dispatch();
    int status = fr_lua_run_in_env(state, code, name, env, err);
    fr_lua_leave_task_dispatch();
    return status;
}

TEST a_declared_verb_is_present(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "env" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state, "ok = type(daukle.env) == 'function'", "=t", env, &err));
    lua_getfield(state, env, "ok");
    ASSERT(lua_toboolean(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST an_undeclared_verb_raises_naming_itself(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "env" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state, "return daukle.fetch('x')", "=t", env, &err));
    ASSERT(strstr(err.message, "fetch") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST registration_functions_are_always_present(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, NULL, 0, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "ok = type(daukle.source) == 'function' and type(daukle.toolchain) == 'function'",
        "=t", env, &err));
    lua_getfield(state, env, "ok");
    ASSERT(lua_toboolean(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST publish_is_accepted_in_uses_but_not_implemented(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    ASSERT_EQ(1, fr_lua_verbs_is_known("publish"));
    ASSERT_EQ(1, fr_lua_verbs_is_reserved("publish"));

    const char *verbs[] = { "publish" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state, "daukle.publish('git')", "=t", env, &err));
    ASSERT(strstr(err.message, "not implemented") != NULL);
    ASSERT(strstr(err.message, "was not declared") == NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST tool_resolves_and_exec_runs_what_it_resolved(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, run_in_task(state,
        "local t = daukle.tool('test_lua_verbs')\n"
        "result = daukle.exec(t, { '--exec-child', '0', 'hi' }, { capture = true })",
        "=t", env, &err));

    lua_getfield(state, env, "result");
    lua_getfield(state, -1, "code");
    ASSERT_EQ(0, (int) lua_tointeger(state, -1));
    lua_pop(state, 1);
    lua_getfield(state, -1, "stdout");
    ASSERT(strstr(lua_tostring(state, -1), "[hi]") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST exec_raises_on_a_nonzero_exit_by_default(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, run_in_task(state,
        "local t = daukle.tool('test_lua_verbs')\n"
        "daukle.exec(t, { '--exec-child', '4' })",
        "=t", env, &err));
    ASSERT(strstr(err.message, "exited with code 4") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST exec_returns_the_code_when_check_is_false(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, run_in_task(state,
        "local t = daukle.tool('test_lua_verbs')\n"
        "code = daukle.exec(t, { '--exec-child', '4' }, { check = false }).code",
        "=t", env, &err));
    lua_getfield(state, env, "code");
    ASSERT_EQ(4, (int) lua_tointeger(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* The plugin-facing half of D-17: a plugin can now hand a child a credential
   it did not have to ask the user to export. */
TEST exec_passes_an_env_addition_to_the_child(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    int status = run_in_task(state,
        "local t = daukle.tool('test_lua_verbs')\n"
        "out = daukle.exec(t, { '--exec-env', 'DAUKLE_PLUGIN_TOKEN' },"
        " { capture = true, env = { DAUKLE_PLUGIN_TOKEN = 'from-the-plugin' } }).stdout",
        "=t", env, &err);
    char seen[256] = "";
    if (status == FR_OK) {
        lua_getfield(state, env, "out");
        snprintf(seen, sizeof seen, "%s", lua_tostring(state, -1) ? lua_tostring(state, -1) : "");
    }
    static char message[512];
    snprintf(message, sizeof message, "status=%d out=[%s] err=%s", status, seen,
             status == FR_OK ? "" : err.message);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT_EQm(message, FR_OK, status);
    ASSERTm(message, strstr(seen, "DAUKLE_PLUGIN_TOKEN=from-the-plugin") != NULL);
    PASS();
}

/* The third half of D-17, and the only one whose regression leaks a credential.
   DAUKLE_PLUGIN_TOKEN is named in argv so the child can echo it back and prove
   the environment really arrived; DAUKLE_HIDDEN_NAME is named nowhere else, so
   its presence in the trace could only have come from the environment table.
   The trace is asserted present before it is asserted clean, because a capture
   that stayed empty reads exactly like one that leaked nothing. */
TEST verbose_exec_traces_the_command_without_its_environment(void) {
    char trace_path[1024];
    snprintf(trace_path, sizeof trace_path, "%s/daukle-verbose-trace-%d.txt",
             fr_test_temp_base(), fr_test_process_id());

    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    int captured = fr_test_capture_stderr_begin(trace_path);
    int status = FR_ERR;
    if (captured == 0) {
        fr_lua_verbs_set_verbose(1);
        status = run_in_task(state,
            "local t = daukle.tool('test_lua_verbs')\n"
            "out = daukle.exec(t, { '--exec-env', 'DAUKLE_PLUGIN_TOKEN' },"
            " { capture = true, env = { DAUKLE_PLUGIN_TOKEN = 'a-real-looking-secret',"
            " DAUKLE_HIDDEN_NAME = 'another-secret' } }).stdout",
            "=t", env, &err);
        fr_lua_verbs_set_verbose(0);
        fr_test_capture_stderr_end();
    }

    static char child_output[512];
    child_output[0] = '\0';
    if (status == FR_OK) {
        lua_getfield(state, env, "out");
        snprintf(child_output, sizeof child_output, "%s",
                 lua_tostring(state, -1) ? lua_tostring(state, -1) : "");
    }

    /* The trace is kept on its own, never joined to the child's output: the
       child echoes the secret by design, so a combined buffer would fail the
       absence assertions on its own contents. */
    char *read = NULL;
    fr_error read_err;
    static char trace[2048];
    snprintf(trace, sizeof trace, "(unread)");
    if (captured == 0 && fr_file_read_text(trace_path, &read, &read_err) == FR_OK) {
        snprintf(trace, sizeof trace, "%s", read);
    }
    static char seen[512];
    snprintf(seen, sizeof seen, "status=%d err=%s", status,
             status == FR_OK ? "" : err.message);

    free(read);
    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    remove(trace_path);

    ASSERT_EQ(0, captured);
    ASSERT_EQm(seen, FR_OK, status);
    ASSERTm(child_output, strstr(child_output, "DAUKLE_PLUGIN_TOKEN=a-real-looking-secret") != NULL);
    ASSERTm(trace, strstr(trace, "exec test_lua_verbs") != NULL);
    ASSERTm(trace, strstr(trace, "--exec-env") != NULL);
    ASSERTm(trace, strstr(trace, "a-real-looking-secret") == NULL);
    ASSERTm(trace, strstr(trace, "DAUKLE_HIDDEN_NAME") == NULL);
    ASSERTm(trace, strstr(trace, "another-secret") == NULL);
    PASS();
}

/* The other half, and the one that makes the first safe to rely on: a
   misspelled option must not be discarded in silence. */
TEST exec_refuses_an_option_key_it_does_not_know(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    int status = run_in_task(state,
        "local t = daukle.tool('test_lua_verbs')\n"
        "daukle.exec(t, { '--exec-child', '0' }, { environment = { A = 'b' } })",
        "=t", env, &err);
    static char message[512];
    snprintf(message, sizeof message, "%s", status == FR_OK ? "(accepted)" : err.message);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT_EQm(message, FR_ERR, status);
    ASSERTm(message, strstr(message, "\"environment\" is not a daukle.exec option") != NULL);
    PASS();
}

TEST exec_refuses_anything_that_is_not_a_tool_handle(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, run_in_task(state,
        "daukle.exec('/bin/sh', { '-c', 'echo no' })", "=t", env, &err));
    ASSERT(strstr(err.message, "must be a tool handle") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST exec_outside_a_task_or_publish_callback_is_refused(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.exec(daukle.tool('test_lua_verbs'), { '--exec-child', '0' })",
        "=t", env, &err));
    ASSERTm(err.message, strstr(err.message,
        "daukle.exec is available only inside a task, publish or migrator callback") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST provision_outside_a_task_or_publish_callback_is_refused(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "provision" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state, "daukle.provision{}", "=t", env, &err));
    ASSERTm(err.message, strstr(err.message,
        "daukle.provision is available only inside a task, publish or migrator callback") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST setmetatable_refuses_a_finalizer(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, NULL, 0, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "setmetatable({}, { __gc = function() end })", "=t", env, &err));
    ASSERTm(err.message, strstr(err.message,
        "t:1: a daukle configuration may not set a __gc finalizer; it would run outside any"
        " callback") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST setmetatable_without_a_finalizer_still_works(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, NULL, 0, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "local t = setmetatable({}, { __index = function() return 1 end })\n"
        "indexed = t.anything\n"
        "local u = setmetatable(setmetatable({}, {}), nil)\n"
        "cleared = getmetatable(u) == nil\n"
        "returned = setmetatable(u, {}) == u",
        "=t", env, &err));
    lua_getfield(state, env, "indexed");
    ASSERT_EQ(1, (int) lua_tointeger(state, -1));
    lua_getfield(state, env, "cleared");
    ASSERT(lua_toboolean(state, -1));
    lua_getfield(state, env, "returned");
    ASSERT(lua_toboolean(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST setmetatable_still_raises_on_a_protected_metatable_and_a_bad_argument(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, NULL, 0, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "local t = setmetatable({}, { __metatable = 'locked' })\n"
        "setmetatable(t, {})", "=t", env, &err));
    ASSERTm(err.message, strstr(err.message, "t:2: cannot change a protected metatable") != NULL);
    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state, "setmetatable({}, 5)", "=t", env, &err));
    ASSERTm(err.message, strstr(err.message, "t:1: bad argument #2") != NULL);
    ASSERTm(err.message, strstr(err.message, "nil or table") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* setmetatable admits __close because a to-be-closed variable runs it
   synchronously at scope exit, inside whatever window the scope is in, unlike
   a finalizer. This pins both halves of that claim. D-139. */
TEST a_close_handler_runs_inside_the_window_its_scope_is_in(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    const char *closing_scope =
        "local closing = setmetatable({}, { __close = function()\n"
        "  closed = daukle.exec(daukle.tool('test_lua_verbs'),\n"
        "                       { '--exec-child', '0', 'closing' }, { capture = true }).stdout\n"
        "end })\n"
        "do local guard <close> = closing end";
    ASSERT_EQ(FR_OK, run_in_task(state, closing_scope, "=t", env, &err));
    lua_getfield(state, env, "closed");
    ASSERT(lua_tostring(state, -1) != NULL && strstr(lua_tostring(state, -1), "[closing]") != NULL);
    lua_pop(state, 1);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state, closing_scope, "=t", env, &err));
    ASSERTm(err.message, strstr(err.message,
        "daukle.exec is available only inside a task, publish or migrator callback") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* The positive control: a garbage table whose __gc was present when the C API
   set its metatable, which the sandbox cannot refuse, so it must run. */
static void push_table_finalized_from_c(lua_State *state, int env) {
    lua_newtable(state);
    lua_newtable(state);
    lua_getfield(state, env, "control");
    lua_setfield(state, -2, "__gc");
    lua_setmetatable(state, -2);
    lua_pop(state, 1);
}

/* Lua 5.4 marks an object for finalization only when its metatable carries
   __gc at setmetatable time (manual 2.5.3), so a __gc added afterwards must
   never run; this pins that rather than trusting the manual. */
TEST a_finalizer_added_after_setmetatable_never_runs(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, NULL, 0, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "local t = setmetatable({}, {})\n"
        "getmetatable(t).__gc = function() finalized = true end\n"
        "t = nil\n"
        "control = function() control_finalized = true end", "=t", env, &err));
    push_table_finalized_from_c(state, env);
    lua_gc(state, LUA_GCCOLLECT);
    lua_gc(state, LUA_GCCOLLECT);
    lua_getfield(state, env, "control_finalized");
    ASSERTm("the control finalizer never ran, so these collections prove nothing",
            lua_toboolean(state, -1));
    lua_getfield(state, env, "finalized");
    ASSERT(lua_isnil(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* Two plugins share one lua_State, so a library table they could both write
   would let one plugin's function run inside the other's task, under that
   task's grant. D-137. */
TEST a_plugin_replacing_a_library_function_does_not_reach_another_plugin(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, NULL, 0, &err));
    int first = lua_gettop(state);
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, NULL, 0, &err));
    int second = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "string.format = function() return 'replaced' end\n"
        "table.concat = function() return 'replaced' end\n"
        "math.floor = function() return 'replaced' end",
        "=first", first, &err));
    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "formatted = string.format('%d', 7)\n"
        "joined = table.concat({ 'a', 'b' })\n"
        "floored = math.floor(2.5)",
        "=second", second, &err));

    lua_getfield(state, second, "formatted");
    ASSERT_STR_EQ("7", lua_tostring(state, -1));
    lua_getfield(state, second, "joined");
    ASSERT_STR_EQ("ab", lua_tostring(state, -1));
    lua_getfield(state, second, "floored");
    ASSERT_EQ(2, (int) lua_tointeger(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST a_library_environment_gets_its_own_library_tables(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_library_env(state, "dependent", "member", &err));
    int library = lua_gettop(state);
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, NULL, 0, &err));
    int plugin = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "string.rep = function() return 'replaced' end", "=library", library, &err));
    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state, "repeated = string.rep('a', 3)", "=plugin",
                                       plugin, &err));
    lua_getfield(state, plugin, "repeated");
    ASSERT_STR_EQ("aaa", lua_tostring(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* A string's methods come from the one string metatable every environment
   shares, so it must be out of reach while method calls keep working. */
TEST the_string_metatable_is_locked_and_methods_still_work(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, NULL, 0, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "locked = getmetatable('') == false\n"
        "formatted = ('%d-%s'):format(3, 'x')\n"
        "upper = ('abc'):upper()",
        "=t", env, &err));
    lua_getfield(state, env, "locked");
    ASSERT(lua_toboolean(state, -1));
    lua_getfield(state, env, "formatted");
    ASSERT_STR_EQ("3-x", lua_tostring(state, -1));
    lua_getfield(state, env, "upper");
    ASSERT_STR_EQ("ABC", lua_tostring(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST tool_names_what_it_could_not_find(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.tool('daukle-no-such-tool')", "=t", env, &err));
    ASSERT(strstr(err.message, "is not installed") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST tool_refuses_a_name_that_climbs_out(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.tool('../thing')", "=t", env, &err));
    ASSERT(strstr(err.message, "named, not pathed") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST tool_refuses_an_absolute_looking_name(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.tool('/etc/passwd')", "=t", env, &err));
    ASSERT(strstr(err.message, "named, not pathed") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST tool_refuses_a_name_with_an_interior_separator(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.tool('sub/tool')", "=t", env, &err));
    ASSERT(strstr(err.message, "named, not pathed") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* Contains no '/' or '\\' at all, so only the reused fr_lua_sandbox_climbs_out
   rule can catch this; strpbrk alone would wave it through. */
TEST tool_refuses_a_bare_climb(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.tool('..')", "=t", env, &err));
    ASSERT(strstr(err.message, "named, not pathed") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* Also separator-free: only fr_lua_sandbox_climbs_out's drive-letter clause
   catches this one, pinning that clause as load bearing for daukle.tool too. */
TEST tool_refuses_a_drive_letter_prefix(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.tool('c:cmd')", "=t", env, &err));
    ASSERT(strstr(err.message, "named, not pathed") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* The spec's own example is daukle.tool("gcc", ">=13"). Ignoring it would hand
   back an unversioned handle to an author who believes a constraint holds.
   The refusal is permanent (spec section 5.2): core will never match a
   version constraint, so the message must not promise a future it does not
   have. */
TEST tool_refuses_a_bare_string_second_argument_permanently(void) {
    static char message[512];
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    int refused = run_in_task(state,
        "daukle.tool('test_lua_verbs', '>=13')", "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "not implemented yet") == NULL);
    ASSERTm(message, strstr(message, "does not match version constraints") != NULL);
    PASS();
}

/* daukle.tool's second argument is otherwise an options table: "as" is read
   raw (never lua_getfield, for the reason config_lua.c's raw_getfield
   documents), validated the same way daukle.provision's own "as" field is,
   and handed to the tool report so an installed tool's line can carry a
   plugin-chosen label instead of only its bare name. */
TEST tool_takes_an_options_table_with_a_label(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    fr_toolreport_reset();
    int loaded = fr_lua_run_in_env(state,
        "daukle.tool('test_lua_verbs', { as = 'system child 1.0' })", "=t", env, &err) == FR_OK;
    size_t rows = fr_toolreport_row_count();
    char label[128];
    snprintf(label, sizeof label, "%s", rows > 0 ? fr_toolreport_row_at(0)->label : "");

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(loaded);
    ASSERT_EQ(1u, rows);
    ASSERT_STR_EQ("system child 1.0", label);
    PASS();
}

/* A truncated name would name a different tool than the one resolved, so the
   handle refuses to be built rather than quietly holding a shortened one. */
TEST tool_refuses_a_name_too_long_for_a_handle(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.tool(string.rep('t', 200))", "=t", env, &err));
    ASSERT(strstr(err.message, "too long") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* getmetatable is a base global and the handle metatable is shared by every
   plugin, so handing it out would be a table one plugin could rewrite for all. */
TEST the_tool_handle_metatable_cannot_be_reached_from_a_plugin(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "local t = daukle.tool('test_lua_verbs')\n"
        "hidden = getmetatable(t) == false",
        "=t", env, &err));
    lua_getfield(state, env, "hidden");
    ASSERT(lua_toboolean(state, -1));
    lua_pop(state, 1);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "local t = daukle.tool('test_lua_verbs')\n"
        "getmetatable(t).__index = 'mine'",
        "=t", env, &err));
    ASSERT(strstr(err.message, "attempt to index a boolean") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* Proves two things at once: cwd is honoured, and the resolved program is
   absolute, since a relative one would no longer be found from the new cwd. */
TEST exec_runs_in_a_cwd_inside_the_project_directory(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, run_in_task(state,
        "local t = daukle.tool('test_lua_verbs')\n"
        "result = daukle.exec(t, { '--exec-child', '0', 'in-test' }, "
        "{ capture = true, cwd = 'test' })",
        "=t", env, &err));

    lua_getfield(state, env, "result");
    lua_getfield(state, -1, "stdout");
    ASSERT(strstr(lua_tostring(state, -1), "[in-test]") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST exec_refuses_a_cwd_outside_the_project_directory(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, run_in_task(state,
        "local t = daukle.tool('test_lua_verbs')\n"
        "daukle.exec(t, { '--exec-child', '0' }, { cwd = '../..' })",
        "=t", env, &err));
    ASSERT(strstr(err.message, "outside the project directory") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* Regression for the missing lua_checkstack this file's own json_set_array
   already knew to call: an argv past LUA_MINSTACK (20) must not silently
   overrun the Lua stack, so this pushes comfortably past it and checks the
   whole vector, not just the exit code, arrived intact. */
TEST exec_accepts_an_argv_well_past_the_guaranteed_lua_stack(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "tool", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, run_in_task(state,
        "local t = daukle.tool('test_lua_verbs')\n"
        "local argv = { '--exec-child', '0' }\n"
        "for i = 1, 254 do argv[#argv + 1] = 'a' .. i end\n"
        "result = daukle.exec(t, argv, { capture = true })",
        "=t", env, &err));

    lua_getfield(state, env, "result");
    lua_getfield(state, -1, "code");
    ASSERT_EQ(0, (int) lua_tointeger(state, -1));
    lua_pop(state, 1);
    lua_getfield(state, -1, "stdout");
    const char *stdout_text = lua_tostring(state, -1);
    ASSERT(strstr(stdout_text, "[a1]") != NULL);
    ASSERT(strstr(stdout_text, "[a254]") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST env_reads_a_variable_and_nil_for_an_absent_one(void) {
    fr_error err;
    fr_test_set_env("DAUKLE_TEST_VERB", "present");
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "env" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "found = daukle.env('DAUKLE_TEST_VERB'); missing = daukle.env('DAUKLE_TEST_ABSENT')",
        "=t", env, &err));

    lua_getfield(state, env, "found");
    ASSERT_STR_EQ("present", lua_tostring(state, -1));
    lua_getfield(state, env, "missing");
    ASSERT(lua_isnil(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST read_refuses_a_path_outside_the_base_directory(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin("test/fixtures", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "read" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state, "daukle.read('../../CMakeLists.txt')", "=t", env, &err));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST read_returns_the_text_of_a_file_inside_the_base_directory(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin("test/fixtures/lua-plugin", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "read" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state, "text = daukle.read('daukle.toml')", "=t", env, &err));
    lua_getfield(state, env, "text");
    ASSERT(strstr(lua_tostring(state, -1), "forebay/plugin") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

static void list_scratch(char *out, size_t out_size, const char *name) {
    snprintf(out, out_size, "%s/daukle_test_list_%s_%d", fr_test_temp_base(), name,
             fr_test_process_id());
    fr_test_remove_tree(out);
    fr_test_make_directory(out);
}

static void list_write(const char *base, const char *relative) {
    char path[900];
    snprintf(path, sizeof path, "%s/%s", base, relative);
    fr_error err;
    fr_file_write_text(path, "x\n", &err);
}

static const char *LIST_RENDER =
    "local entries, why = daukle.list(target)\n"
    "if entries == nil then out = 'nil:' .. tostring(why) return end\n"
    "local parts = {}\n"
    "for _, entry in ipairs(entries) do parts[#parts + 1] = entry.name .. '=' .. entry.kind end\n"
    "out = 'list:' .. table.concat(parts, ',')\n";

static int list_run(const char *base, const char *target, char *out, size_t out_size) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    if (fr_lua_runtime_begin(base, registry, &err) != FR_OK) {
        fr_registry_destroy(registry);
        return FR_ERR;
    }
    lua_State *state = fr_lua_runtime_state();
    const char *verbs[] = { "list" };
    int status = fr_lua_verbs_push_env(state, verbs, 1, &err);
    int env = lua_gettop(state);
    if (status == FR_OK) {
        lua_pushstring(state, target);
        lua_setfield(state, env, "target");
        status = fr_lua_run_in_env(state, LIST_RENDER, "=t", env, &err);
    }
    if (status == FR_OK) {
        lua_getfield(state, env, "out");
        snprintf(out, out_size, "%s", lua_tostring(state, -1) != NULL ? lua_tostring(state, -1) : "");
    } else {
        snprintf(out, out_size, "error:%s", err.message);
    }
    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    return status;
}

static int digest_run(const char *base, const char *target, char *out, size_t out_size) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    if (fr_lua_runtime_begin(base, registry, &err) != FR_OK) {
        snprintf(out, out_size, "%s", err.message);
        fr_registry_destroy(registry);
        return FR_ERR;
    }
    lua_State *state = fr_lua_runtime_state();
    const char *verbs[] = { "digest" };
    int status = fr_lua_verbs_push_env(state, verbs, 1, &err);
    int env = lua_gettop(state);
    if (status == FR_OK) {
        lua_pushstring(state, target);
        lua_setfield(state, env, "target");
        status = fr_lua_run_in_env(state, "out = daukle.digest(target)", "=t", env, &err);
    }
    if (status == FR_OK) {
        lua_getfield(state, env, "out");
        snprintf(out, out_size, "%s", lua_tostring(state, -1));
    } else {
        snprintf(out, out_size, "%s", err.message);
    }
    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    return status;
}

static int digest_write(const char *base, const char *name, const void *bytes, size_t length) {
    char path[900];
    snprintf(path, sizeof path, "%s/%s", base, name);
    FILE *file = fopen(path, "wb");
    if (file == NULL) return 0;
    size_t written = fwrite(bytes, 1, length, file);
    return fclose(file) == 0 && written == length;
}

TEST digest_hashes_the_bytes_of_a_file_and_not_its_text(void) {
    char base[700];
    list_scratch(base, sizeof base, "digest-bytes");
    static const char bytes[] = "a\0b\r\n\xff";
    ASSERT(digest_write(base, "program", bytes, sizeof bytes - 1));
    char expected[65];
    fr_sha256_hex(bytes, sizeof bytes - 1, expected);

    static char out[512];
    int status = digest_run(base, "program", out, sizeof out);
    fr_test_remove_tree(base);
    ASSERT_EQm(out, FR_OK, status);
    ASSERT_STR_EQ(expected, out);
    PASS();
}

TEST digest_hashes_an_empty_file(void) {
    char base[700];
    list_scratch(base, sizeof base, "digest-empty");
    ASSERT(digest_write(base, "empty", "", 0));

    static char out[512];
    int status = digest_run(base, "empty", out, sizeof out);
    fr_test_remove_tree(base);
    ASSERT_EQm(out, FR_OK, status);
    ASSERT_STR_EQ("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", out);
    PASS();
}

TEST digest_hashes_a_file_larger_than_one_read(void) {
    enum { LARGE = 200001 };
    char base[700];
    list_scratch(base, sizeof base, "digest-large");
    char *bytes = malloc(LARGE);
    ASSERT(bytes != NULL);
    for (size_t index = 0; index < LARGE; index++) bytes[index] = (char) (index * 31 % 251);
    char expected[65];
    fr_sha256_hex(bytes, LARGE, expected);
    int written = digest_write(base, "large", bytes, LARGE);
    free(bytes);
    ASSERT(written);

    static char out[512];
    int status = digest_run(base, "large", out, sizeof out);
    fr_test_remove_tree(base);
    ASSERT_EQm(out, FR_OK, status);
    ASSERT_STR_EQ(expected, out);
    PASS();
}

TEST digest_raises_for_a_missing_file(void) {
    char base[700];
    list_scratch(base, sizeof base, "digest-missing");

    static char out[512];
    int status = digest_run(base, "absent", out, sizeof out);
    fr_test_remove_tree(base);
    ASSERT_EQ(FR_ERR, status);
    ASSERTm(out, strstr(out, "absent") != NULL);
    PASS();
}

TEST digest_raises_for_a_directory(void) {
    char base[700];
    list_scratch(base, sizeof base, "digest-directory");
    char directory[800];
    snprintf(directory, sizeof directory, "%s/hollow", base);
    fr_test_make_directory(directory);

    static char out[512];
    int status = digest_run(base, "hollow", out, sizeof out);
    fr_test_remove_tree(base);
    ASSERT_EQ(FR_ERR, status);
    ASSERTm(out, strstr(out, "hollow") != NULL);
    PASS();
}

TEST digest_refuses_a_path_outside_the_base_directory(void) {
    char base[700];
    list_scratch(base, sizeof base, "digest-outside");

    static char out[512];
    int status = digest_run(base, "../anything", out, sizeof out);
    fr_test_remove_tree(base);
    ASSERT_EQ(FR_ERR, status);
    ASSERTm(out, strstr(out, "outside the project directory") != NULL);
    PASS();
}

TEST list_returns_sorted_entries_with_their_kinds(void) {
    char base[700];
    list_scratch(base, sizeof base, "sorted");
    list_write(base, "b");
    list_write(base, "a");
    char directory[800];
    snprintf(directory, sizeof directory, "%s/d", base);
    fr_test_make_directory(directory);

    char out[512];
    ASSERT_EQ(FR_OK, list_run(base, ".", out, sizeof out));
    ASSERT_STR_EQ("list:a=file,b=file,d=directory", out);
    fr_test_remove_tree(base);
    PASS();
}

TEST list_returns_an_empty_table_for_an_empty_directory(void) {
    char base[700];
    list_scratch(base, sizeof base, "empty");
    char directory[800];
    snprintf(directory, sizeof directory, "%s/hollow", base);
    fr_test_make_directory(directory);

    char out[512];
    ASSERT_EQ(FR_OK, list_run(base, "hollow", out, sizeof out));
    ASSERT_STR_EQ("list:", out);
    fr_test_remove_tree(base);
    PASS();
}

TEST list_returns_nil_for_a_missing_path(void) {
    char base[700];
    list_scratch(base, sizeof base, "missing");

    char out[512];
    ASSERT_EQ(FR_OK, list_run(base, "absent", out, sizeof out));
    ASSERT_STR_EQ("nil:nil", out);
    fr_test_remove_tree(base);
    PASS();
}

TEST list_returns_nil_and_a_reason_for_a_file(void) {
    char base[700];
    list_scratch(base, sizeof base, "file");
    list_write(base, "plain.txt");

    char out[512];
    ASSERT_EQ(FR_OK, list_run(base, "plain.txt", out, sizeof out));
    ASSERT(strstr(out, "nil:") == out);
    ASSERT(strstr(out, "plain.txt is not a directory") != NULL);
    fr_test_remove_tree(base);
    PASS();
}

TEST list_refuses_a_path_outside_the_base_directory(void) {
    char base[700];
    list_scratch(base, sizeof base, "outside");

    char out[512];
    ASSERT_EQ(FR_ERR, list_run(base, "..", out, sizeof out));
    ASSERT(strstr(out, "outside the project directory") != NULL);
    fr_test_remove_tree(base);
    PASS();
}

TEST list_lists_a_directory_whose_name_holds_two_dots(void) {
    char base[700];
    list_scratch(base, sizeof base, "dots");
    char directory[800];
    snprintf(directory, sizeof directory, "%s/a..b", base);
    fr_test_make_directory(directory);
    list_write(base, "a..b/inner");

    char out[512];
    ASSERT_EQ(FR_OK, list_run(base, "a..b", out, sizeof out));
    ASSERT_STR_EQ("list:inner=file", out);
    fr_test_remove_tree(base);
    PASS();
}

TEST list_refuses_a_parent_segment_inside_a_path(void) {
    char base[700];
    list_scratch(base, sizeof base, "segment");
    char directory[800];
    snprintf(directory, sizeof directory, "%s/sub", base);
    fr_test_make_directory(directory);

    char out[512];
    ASSERT_EQ(FR_ERR, list_run(base, "sub/../..", out, sizeof out));
    ASSERT(strstr(out, "outside the project directory") != NULL);
    fr_test_remove_tree(base);
    PASS();
}

TEST list_returns_nil_and_only_a_reason_for_an_unreadable_directory(void) {
#ifdef _WIN32
    SKIPm("an unprivileged process cannot make a directory it owns unlistable on Windows");
#else
    char base[700];
    list_scratch(base, sizeof base, "unreadable");
    char directory[800];
    snprintf(directory, sizeof directory, "%s/locked", base);
    fr_test_make_directory(directory);
    chmod(directory, 0);
    char out[512];
    int status = list_run(base, "locked", out, sizeof out);
    chmod(directory, 0700);
    fr_test_remove_tree(base);
    if (status == FR_OK && strcmp(out, "list:") == 0) {
        SKIPm("this process can list a mode 000 directory (running as root); the assertion did not run");
    }
    ASSERT_EQ(FR_OK, status);
    ASSERT(strstr(out, "nil:") == out);
    ASSERT(strstr(out, base) == NULL);
    ASSERT(strstr(out, "locked") == NULL);
    PASS();
#endif
}

/* @implNote a junction on Windows, because an unprivileged process there can only make a
   directory link as one, which is how a directory link usually arrives there. */
TEST list_reports_a_link_without_following_it(void) {
    char base[700];
    list_scratch(base, sizeof base, "link");
    char target[800];
    snprintf(target, sizeof target, "%s/real", base);
    fr_test_make_directory(target);
    list_write(base, "real/marker.txt");
    char link_path[800];
    snprintf(link_path, sizeof link_path, "%s/linked", base);
#ifdef _WIN32
    char command[2048];
    snprintf(command, sizeof command, "cmd /c mklink /J \"%s\" \"%s\" >nul 2>&1", link_path, target);
    system(command);
#else
    int created = symlink(target, link_path);
    (void) created;
#endif
    char probe[900];
    snprintf(probe, sizeof probe, "%s/marker.txt", link_path);
    fr_error err;
    char *text = NULL;
    int linked = fr_file_read_text(probe, &text, &err) == FR_OK;
    free(text);
    if (!linked) {
        fr_test_remove_tree(base);
        SKIPm("could not create a junction or symlink on this machine; the link assertion did not run");
    }

    char out[512];
    int status = list_run(base, ".", out, sizeof out);
#ifdef _WIN32
    RemoveDirectoryA(link_path);
#else
    unlink(link_path);
#endif
    fr_test_remove_tree(base);
    ASSERT_EQ(FR_OK, status);
    ASSERT_STR_EQ("list:linked=link,real=directory", out);
    PASS();
}

static int stub_http_get(const char *url, const fr_http_header *headers, size_t header_count,
                         char **out_body, size_t *out_length, fr_error *err) {
    (void) err;
    for (size_t index = 0; index < header_count; index++) {
        if (strcmp(headers[index].name, "Authorization") == 0) {
            *out_body = test_verb_dup("authorized");
            *out_length = strlen(*out_body);
            return FR_OK;
        }
    }
    *out_body = test_verb_dup(url);
    *out_length = strlen(*out_body);
    return FR_OK;
}

TEST fetch_returns_the_body_and_passes_headers(void) {
    fr_error err;
    fr_http_fn previous = fr_http_set_backend(stub_http_get);

    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "fetch" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "plain = daukle.fetch('https://example.test/a')\n"
        "authed = daukle.fetch('https://example.test/a', { Authorization = 'Bearer x' })",
        "=t", env, &err));

    lua_getfield(state, env, "plain");
    ASSERT_STR_EQ("https://example.test/a", lua_tostring(state, -1));
    lua_getfield(state, env, "authed");
    ASSERT_STR_EQ("authorized", lua_tostring(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_http_set_backend(previous);
    PASS();
}

/* A previous run's cache entry must never satisfy this test, so the project
   id carries the process id and each run gets a fresh cache key. */
static void cache_test_project(char *out, size_t out_size) {
    snprintf(out, out_size, "daukle-test/verb-cache-%d", fr_test_process_id());
}

static void remove_cache_entry(const char *project, const char *version, const char *artifact) {
    char *path = NULL;
    fr_error err;
    if (fr_cache_path(project, version, artifact, &path, &err) != FR_OK) return;

    char *slash = strrchr(path, '/');
    if (slash != NULL) *slash = '\0';
    fr_test_remove_tree(path);
    free(path);
}

TEST cache_calls_the_producer_once(void) {
    fr_error err;
    fr_cache_set_enabled(1);

    char project[128];
    cache_test_project(project, sizeof project);
    const char *version = "1.0.0";
    const char *artifact = "art";

    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "cache" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    char script[256];
    snprintf(script, sizeof script,
        "calls = 0\n"
        "local function make() calls = calls + 1; return 'body' end\n"
        "first = daukle.cache('%s', '%s', '%s', make)\n"
        "second = daukle.cache('%s', '%s', '%s', make)",
        project, version, artifact, project, version, artifact);
    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state, script, "=t", env, &err));

    lua_getfield(state, env, "first");
    ASSERT_STR_EQ("body", lua_tostring(state, -1));
    lua_getfield(state, env, "second");
    ASSERT_STR_EQ("body", lua_tostring(state, -1));
    lua_getfield(state, env, "calls");
    ASSERT_EQ(1, (int) lua_tointeger(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    remove_cache_entry(project, version, artifact);
    PASS();
}

TEST cache_propagates_a_read_failure_rather_than_refetching(void) {
    fr_error err;
    fr_cache_set_enabled(1);

    char project[128];
    cache_test_project(project, sizeof project);

    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "cache" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    char script[256];
    snprintf(script, sizeof script,
        "calls = 0\n"
        "local function make() calls = calls + 1; return 'body' end\n"
        "daukle.cache('%s', '..', 'art', make)",
        project);
    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state, script, "=t", env, &err));
    ASSERT(strstr(err.message, "not a safe cache path component") != NULL);

    lua_getfield(state, env, "calls");
    ASSERT_EQ(0, (int) lua_tointeger(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST region_replaces_only_between_the_markers(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "region" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "out = daukle.region('keep\\n# b\\nold\\n# e\\ntail\\n', '# b', '# e', 'new\\n')",
        "=t", env, &err));

    lua_getfield(state, env, "out");
    const char *out = lua_tostring(state, -1);
    ASSERT(strstr(out, "keep") != NULL);
    ASSERT(strstr(out, "tail") != NULL);
    ASSERT(strstr(out, "new") != NULL);
    ASSERT(strstr(out, "old") == NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST json_set_preserves_the_rest_of_the_document(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "json_set" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "out = daukle.json_set('{\"name\":\"app\",\"dependencies\":{\"a\":\"1.0.0\"}}',"
        " 'dependencies', 'a', '2.0.0')",
        "=t", env, &err));

    lua_getfield(state, env, "out");
    const char *out = lua_tostring(state, -1);
    ASSERT(strstr(out, "\"name\":\"app\"") != NULL);
    ASSERT(strstr(out, "2.0.0") != NULL);
    ASSERT(strstr(out, "1.0.0") == NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST json_set_writes_a_key_containing_a_dot(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "json_set" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "out = daukle.json_set('{\"dependencies\":{}}', 'dependencies',"
        " 'lodash.merge', '^4.6.2')",
        "=t", env, &err));

    lua_getfield(state, env, "out");
    const char *out = lua_tostring(state, -1);
    ASSERT(out != NULL);
    ASSERT(strstr(out, "lodash.merge") != NULL);
    ASSERT(strstr(out, "^4.6.2") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST json_set_removes_a_key_when_the_value_is_nil(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "json_set" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "out = daukle.json_set('{\"dependencies\":{\"left-pad\":\"^1.0.0\"}}',"
        " 'dependencies', 'left-pad', nil)",
        "=t", env, &err));

    lua_getfield(state, env, "out");
    const char *out = lua_tostring(state, -1);
    ASSERT(out != NULL);
    ASSERT(strstr(out, "left-pad") == NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST json_set_writes_a_string_array_when_the_value_is_a_table(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "json_set" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "out = daukle.json_set('{}', 'daukle.managed', 'dependencies', { 'a', 'b' })",
        "=t", env, &err));

    lua_getfield(state, env, "out");
    const char *out = lua_tostring(state, -1);
    ASSERT(out != NULL);
    ASSERT(strstr(out, "\"a\"") != NULL);
    ASSERT(strstr(out, "\"b\"") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST json_set_refuses_a_non_string_in_an_array_naming_its_position(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "json_set" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.json_set('{}', '', 'k', { 'a', 7 })",
        "=t", env, &err));
    ASSERT(strstr(err.message, "2") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST json_parse_reads_a_plugins_own_data_file(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "json_parse" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "local ledger = daukle.json_parse('{\"name\":\"app\",\"daukle\":{\"managed\":"
        "{\"dependencies\":[\"left-pad\",\"lodash\"]}}}')\n"
        "name = ledger.name\n"
        "owned = ledger.daukle.managed.dependencies\n"
        "first = owned[1]\n"
        "count = #owned",
        "=t", env, &err));

    lua_getfield(state, env, "name");
    ASSERT_STR_EQ("app", lua_tostring(state, -1));
    lua_getfield(state, env, "first");
    ASSERT_STR_EQ("left-pad", lua_tostring(state, -1));
    lua_getfield(state, env, "count");
    ASSERT_EQ(2, (int) lua_tointeger(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST json_parse_names_where_the_json_stops(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "json_parse" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.json_parse('{\"dependencies\": }')", "=t", env, &err));
    ASSERT(strstr(err.message, "json_parse") != NULL);
    ASSERT(strstr(err.message, "byte") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* json_parse exists because a plugin's own data file is not a daukle manifest:
   no config format reads json any more, so daukle.parse must refuse the very
   text json_parse accepts. */
TEST json_parse_reads_what_parse_now_refuses(void) {
    fr_error err;
    fr_registry *registry = NULL;
    ASSERT_EQ(FR_OK, fr_build_registry(&registry, &err));
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "parse", "json_parse" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.parse('{\"name\":\"app\"}', 'package.json')", "=t", env, &err));
    ASSERT(strstr(err.message, "json") != NULL);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "name = daukle.json_parse('{\"name\":\"app\"}').name", "=t", env, &err));
    lua_getfield(state, env, "name");
    ASSERT_STR_EQ("app", lua_tostring(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

#define SECTIONED "[toolchains.stub]\\nmode = \"base\"\\n\"on linux\".mode = \"linux\"\\n"

/* The chunk's global answer, or its error, with every host question answered as linux. */
static const char *answer_on_linux(const char *chunk) {
    static char answer[512];
    fr_host linux_host = { "linux", "x86_64" };
    fr_error err;
    fr_registry *registry = NULL;
    snprintf(answer, sizeof answer, "no runtime");
    fr_host_set_current(&linux_host);
    if (fr_build_registry(&registry, &err) == FR_OK &&
        fr_lua_runtime_begin(".", registry, &err) == FR_OK) {
        lua_State *state = fr_lua_runtime_state();
        const char *verbs[] = { "parse", "cache" };
        if (fr_lua_verbs_push_env(state, verbs, 2, &err) == FR_OK) {
            int env = lua_gettop(state);
            int status = fr_lua_run_in_env(state, chunk, "=t", env, &err);
            lua_getfield(state, env, "answer");
            const char *text = status == FR_OK ? lua_tostring(state, -1) : err.message;
            snprintf(answer, sizeof answer, "%s", text == NULL ? "nil" : text);
        }
        lua_settop(state, 0);
    }
    fr_host_set_current(NULL);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    return answer;
}

TEST parse_merges_a_manifest_and_leaves_any_other_toml_as_written(void) {
    ASSERT_STR_EQ("linux", answer_on_linux(
        "answer = daukle.parse('" SECTIONED "', 'vendor/dep/daukle.toml').toolchains.stub.mode"));
    ASSERT_STR_EQ("nil", answer_on_linux(
        "answer = daukle.parse('" SECTIONED "', 'daukle.toml').toolchains.stub['on linux']"));
    ASSERT_STR_EQ("1.0", answer_on_linux(
        "answer = daukle.parse('[versions]\\n\"on x\" = \"1.0\"\\n', 'libs.versions.toml')"
        ".versions['on x']"));
    PASS();
}

TEST parse_refuses_a_wrong_section_of_a_manifest(void) {
    static char message[512];
    snprintf(message, sizeof message, "%s", answer_on_linux(
        "daukle.parse('[toolchains.stub]\\n\"on windos\".mode = 1\\n', 'daukle.toml')"));
    ASSERTm(message, strstr(message, "\"windos\"") != NULL);
    PASS();
}

TEST a_cached_manifest_keeps_its_sections(void) {
    char project[128];
    char chunk[512];
    fr_error err;
    fr_cache_set_enabled(1);
    cache_test_project(project, sizeof project);
    snprintf(chunk, sizeof chunk,
             "local text = daukle.cache('%s', '1.0.0', 'daukle.toml', function()\n"
             "  return '" SECTIONED "'\nend)\n"
             "answer = daukle.parse(text, 'daukle.toml').toolchains.stub.mode", project);
    static char answer[64];
    snprintf(answer, sizeof answer, "%s", answer_on_linux(chunk));
    char *cached = NULL;
    int status = fr_cache_read(project, "1.0.0", "daukle.toml", &cached, &err);
    int kept = cached != NULL && strstr(cached, "\"on linux\".mode") != NULL;
    free(cached);
    remove_cache_entry(project, "1.0.0", "daukle.toml");
    ASSERT_STR_EQ("linux", answer);
    ASSERT_EQ(FR_OK, status);
    ASSERT(kept);
    PASS();
}

TEST parse_reads_toml_through_the_config_table(void) {
    fr_error err;
    fr_registry *registry = NULL;
    ASSERT_EQ(FR_OK, fr_build_registry(&registry, &err));
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "parse" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_OK, fr_lua_run_in_env(state,
        "local t = daukle.parse('schema = 1\\nproject = \"p/q\"\\nversion = \"1.0.0\"\\n',"
        " 'daukle.toml')\n"
        "name = t.project",
        "=t", env, &err));

    lua_getfield(state, env, "name");
    ASSERT_STR_EQ("p/q", lua_tostring(state, -1));

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

TEST parse_refuses_an_executable_config_format(void) {
    fr_error err;
    fr_registry *registry = NULL;
    ASSERT_EQ(FR_OK, fr_build_registry(&registry, &err));
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();

    const char *verbs[] = { "parse" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(FR_ERR, fr_lua_run_in_env(state,
        "daukle.parse('error(\"executed\")', 'daukle.lua')", "=t", env, &err));
    ASSERT(strstr(err.message, "executable") != NULL);
    ASSERT(strstr(err.message, "executed") == NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

/* Runs source in the library environment and reports what came back: 0 on
   success with the returned string in out_text, 1 on a lua error with the
   message there instead. */
static int run_in_library_env(const char *source, char *out_text, size_t size) {
    lua_State *state = fr_lua_runtime_state();
    int top = lua_gettop(state);
    fr_error err;
    out_text[0] = '\0';

    if (fr_lua_verbs_push_library_env(state, "gradle", "lib/jdk", &err) != FR_OK) {
        snprintf(out_text, size, "%s", err.message);
        lua_settop(state, top);
        return 1;
    }
    int env = lua_gettop(state);
    int status = fr_lua_run_in_env(state, source, "@test", env, &err);
    snprintf(out_text, size, "%s", status == FR_OK ? "ok" : err.message);
    lua_settop(state, top);
    return status == FR_OK ? 0 : 1;
}

TEST the_library_environment_has_no_registration_functions(void) {
    static char message[512];
    fr_error err;
    fr_registry *registry = NULL;
    int began = fr_build_registry(&registry, &err) == FR_OK
              && fr_lua_runtime_begin(".", registry, &err) == FR_OK;
    int failed = began
        ? run_in_library_env("daukle.toolchain{ name = \"x\" }", message, sizeof message)
        : -1;
    if (!began) snprintf(message, sizeof message, "%s", err.message);
    fr_lua_runtime_shutdown();
    fr_registry_destroy(registry);

    ASSERT(began);
    ASSERT_EQm(message, 1, failed);
    ASSERTm(message, strstr(message, "across a plugin boundary") != NULL);
    PASS();
}

TEST the_library_environment_has_no_verbs(void) {
    static char message[512];
    fr_error err;
    fr_registry *registry = NULL;
    int began = fr_build_registry(&registry, &err) == FR_OK
              && fr_lua_runtime_begin(".", registry, &err) == FR_OK;
    int failed = began ? run_in_library_env("daukle.exec{}", message, sizeof message) : -1;
    if (!began) snprintf(message, sizeof message, "%s", err.message);
    fr_lua_runtime_shutdown();
    fr_registry_destroy(registry);

    ASSERT(began);
    ASSERT_EQm(message, 1, failed);
    ASSERTm(message, strstr(message, "daukle.exec is not available") != NULL);
    ASSERTm(message, strstr(message, "\"lib/jdk\"") != NULL);
    ASSERTm(message, strstr(message, "\"gradle\"") != NULL);
    PASS();
}

TEST the_library_environment_keeps_the_base_globals(void) {
    static char message[512];
    fr_error err;
    fr_registry *registry = NULL;
    int began = fr_build_registry(&registry, &err) == FR_OK
              && fr_lua_runtime_begin(".", registry, &err) == FR_OK;
    int ran = began
        ? run_in_library_env("assert(string.rep(\"a\", 2) == \"aa\")", message, sizeof message)
        : -1;
    if (!began) snprintf(message, sizeof message, "%s", err.message);
    fr_lua_runtime_shutdown();
    fr_registry_destroy(registry);

    ASSERT(began);
    ASSERT_EQm(message, 0, ran);
    PASS();
}

/* Regression for a shared-statics defect: an older library environment's
   __index must keep naming its own dependent and member after a newer one is
   built while the older is still live, since daukle.require can nest one
   library environment inside another. */
TEST an_older_library_environments_raiser_survives_a_newer_one_being_built(void) {
    static char message[512];
    fr_error err;
    fr_registry *registry = NULL;
    lua_State *state = NULL;
    int began = fr_build_registry(&registry, &err) == FR_OK
              && fr_lua_runtime_begin(".", registry, &err) == FR_OK;
    if (began) state = fr_lua_runtime_state();

    int built_first = began
        && fr_lua_verbs_push_library_env(state, "alpha", "a/one", &err) == FR_OK;
    int env1 = built_first ? lua_gettop(state) : 0;
    int built_second = built_first
        && fr_lua_verbs_push_library_env(state, "beta", "b/two", &err) == FR_OK;

    int status = FR_ERR;
    if (built_second) {
        status = fr_lua_run_in_env(state, "daukle.toolchain{ name = \"x\" }", "@test", env1, &err);
    }
    snprintf(message, sizeof message, "%s",
            built_second ? (status == FR_OK ? "ok" : err.message) : err.message);

    if (began) lua_settop(state, 0);
    fr_lua_runtime_shutdown();
    fr_registry_destroy(registry);

    ASSERT(began);
    ASSERT(built_second);
    ASSERT_EQm(message, FR_ERR, status);
    ASSERTm(message, strstr(message, "\"a/one\"") != NULL);
    ASSERTm(message, strstr(message, "\"alpha\"") != NULL);
    ASSERTm(message, strstr(message, "\"b/two\"") == NULL);
    ASSERTm(message, strstr(message, "\"beta\"") == NULL);
    PASS();
}

#define PROVISION_PIN "1111111111111111111111111111111111111111111111111111111111111111"
#define PROVISION_URL "http://127.0.0.1:1/toolchain.tar"
#define ARTIFACT_PIN "2222222222222222222222222222222222222222222222222222222222222222"
#define ARTIFACT_URL "http://127.0.0.1:1/greeting.jar"

static void use_cache_directory(const char *directory, char *saved, size_t saved_size) {
    const char *previous = getenv("DAUKLE_CACHE_DIR");
    snprintf(saved, saved_size, "%s", previous != NULL ? previous : "");
    fr_test_remove_tree(directory);
    fr_test_make_directory(directory);
    fr_test_set_env("DAUKLE_CACHE_DIR", directory);
}

/* An empty saved value means there was none, and unsetting is what restores
   that: leaving one set would make whichever test runs next share this cache. */
static void restore_cache_directory(const char *saved) {
    fr_test_set_env("DAUKLE_CACHE_DIR", saved[0] != '\0' ? saved : NULL);
}

static void use_private_provision_cache(const char *name, char *out, size_t size, char *saved,
                                        size_t saved_size) {
    snprintf(out, size, "%s/verbs-provision-%s-%d", fr_test_temp_base(), name,
             fr_test_process_id());
    use_cache_directory(out, saved, saved_size);
}

static int write_stub_program(const char *path) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) return 0;
    fputs("stub", file);
    fclose(file);
#ifndef _WIN32
    chmod(path, 0755);
#endif
    return 1;
}

/* A member no plugin could ever run, which is the whole reason root:path
   exists. It is left non-executable on POSIX deliberately; on Windows
   fr_tool_is_executable_file admits any readable file, so the two platforms
   disagree about root:tool here and agree about root:path. */
static int write_data_member(const char *path) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) return 0;
    fputs("console.log('cli')\n", file);
    fclose(file);
#ifndef _WIN32
    chmod(path, 0644);
#endif
    return 1;
}

/* Lays the tree PROVISION_PIN names down by hand, so daukle.provision finds it
   already cached and no test of the root handle's own rules needs a server. */
static int prepare_provisioned_root(char *root, size_t size) {
    fr_error err;
    if (fr_provision_root_path(PROVISION_PIN, root, size, &err) != FR_OK) return 0;
    fr_cache_make_directories(root);

    char directory[1024];
    snprintf(directory, sizeof directory, "%s/bin", root);
    fr_test_make_directory(directory);

    char member[1024];
    snprintf(member, sizeof member, "%s/bin/java.exe", root);
    if (!write_stub_program(member)) return 0;
    snprintf(member, sizeof member, "%s/bin/thing.bat", root);
    if (!write_stub_program(member)) return 0;

    snprintf(directory, sizeof directory, "%s/lib", root);
    fr_test_make_directory(directory);
    snprintf(member, sizeof member, "%s/lib/cli.js", root);
    return write_data_member(member);
}

/* Lays the file ARTIFACT_PIN names down by hand, for the same reason
   prepare_provisioned_root does: a cache hit is decided by the file, so the
   unreachable url proves the hit rather than merely passing beside it. */
static int prepare_artifact_file(char *path, size_t size) {
    fr_error err;
    char artifacts[1024];
    if (fr_cache_artifacts_root(artifacts, sizeof artifacts, &err) != FR_OK) return 0;

    char directory[1024];
    snprintf(directory, sizeof directory, "%s/%s", artifacts, ARTIFACT_PIN);
    fr_cache_make_directories(directory);

    snprintf(path, size, "%s/greeting.jar", directory);
    return write_data_member(path);
}

static lua_State *begin_artifact_env(fr_registry *registry, int *out_env) {
    fr_error err;
    if (fr_lua_runtime_begin(".", registry, &err) != FR_OK) return NULL;
    lua_State *state = fr_lua_runtime_state();
    const char *verbs[] = { "artifact" };
    if (fr_lua_verbs_push_env(state, verbs, 1, &err) != FR_OK) return NULL;
    *out_env = lua_gettop(state);
    return state;
}

static lua_State *begin_write_env(fr_registry *registry, int *out_env) {
    fr_error err;
    if (fr_lua_runtime_begin(".", registry, &err) != FR_OK) return NULL;
    lua_State *state = fr_lua_runtime_state();
    const char *verbs[] = { "write" };
    if (fr_lua_verbs_push_env(state, verbs, 1, &err) != FR_OK) return NULL;
    *out_env = lua_gettop(state);
    return state;
}

/* Every write test runs the same shape: declare the verb, point the task cwd
   at a scratch directory, run one chunk, and report whether it raised. */
static int run_write_chunk(const char *chunk, const char *directory, char *message, size_t size) {
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_write_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    fr_lua_set_task_cwd(directory);
    int status = state != NULL ? fr_lua_run_in_env(state, chunk, "=t", env, &err) : FR_ERR;
    fr_lua_set_task_cwd(NULL);
    if (message != NULL) snprintf(message, size, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    return status;
}

TEST write_puts_a_file_in_the_derived_directory(void) {
    char directory[] = "build-test-write";
    fr_cache_make_directories(directory);

    int wrote = run_write_chunk("daukle.write{ path = 'sources.args', text = 'one\\ntwo\\n' }",
                                directory, NULL, 0) == FR_OK;

    char path[1024];
    snprintf(path, sizeof path, "%s/sources.args", directory);
    char *text = NULL;
    fr_error err;
    int read_back = fr_file_read_text(path, &text, &err) == FR_OK;
    int matched = read_back && strcmp(text, "one\ntwo\n") == 0;
    free(text);
    fr_test_remove_tree(directory);

    ASSERT(wrote);
    ASSERT(read_back);
    ASSERT(matched);
    PASS();
}

/* The returned path is the whole point: a caller composes "@" .. it and hands
   that to a tool, so a verb that wrote the file and returned nothing would be
   useless for the thing it exists for. */
TEST write_returns_the_path_it_wrote(void) {
    char directory[] = "build-test-write-return";
    fr_cache_make_directories(directory);

    int ok = run_write_chunk(
        "local at = daukle.write{ path = 'a.args', text = 'x' }\n"
        "if type(at) ~= 'string' then error('not a string', 0) end\n"
        "if string.sub(at, -7) ~= '/a.args' then error('bad tail: ' .. at, 0) end",
        directory, NULL, 0) == FR_OK;

    fr_test_remove_tree(directory);
    ASSERT(ok);
    PASS();
}

TEST write_creates_a_subdirectory_for_a_nested_path(void) {
    char directory[] = "build-test-write-nested";
    fr_cache_make_directories(directory);

    int wrote = run_write_chunk("daukle.write{ path = 'alpha/build.gradle', text = 'plugins' }",
                                directory, NULL, 0) == FR_OK;

    char path[1024];
    snprintf(path, sizeof path, "%s/alpha/build.gradle", directory);
    char *text = NULL;
    fr_error err;
    int read_back = fr_file_read_text(path, &text, &err) == FR_OK;
    int matched = read_back && strcmp(text, "plugins") == 0;
    free(text);
    fr_test_remove_tree(directory);

    ASSERT(wrote);
    ASSERT(read_back);
    ASSERT(matched);
    PASS();
}

TEST write_refuses_a_path_that_climbs_out(void) {
    static char message[512];
    char directory[] = "build-test-write-climb";
    fr_cache_make_directories(directory);

    static char bare_message[512];
    int refused = run_write_chunk("daukle.write{ path = '../escape.txt', text = 'x' }",
                                  directory, message, sizeof message) == FR_ERR;
    int bare_refused = run_write_chunk("daukle.write{ path = '..', text = 'x' }",
                                       directory, bare_message, sizeof bare_message) == FR_ERR;

    fr_test_remove_tree(directory);
    ASSERT(refused);
    ASSERT(bare_refused);
    ASSERTm(message, strstr(message, "must stay inside the derived directory") != NULL);
    ASSERTm(bare_message, strstr(bare_message, "must stay inside the derived directory") != NULL);
    PASS();
}

TEST write_refuses_a_path_with_a_backslash(void) {
    static char message[512];
    char directory[] = "build-test-write-backslash";
    fr_cache_make_directories(directory);

    int refused = run_write_chunk("daukle.write{ path = 'sub\\\\escape.txt', text = 'x' }",
                                  directory, message, sizeof message) == FR_ERR;

    fr_test_remove_tree(directory);
    ASSERT(refused);
    /* Without this the case passes on a Lua escape error rather than on the
       refusal, which is a green case that tests nothing. */
    ASSERTm(message, strstr(message, "separates directories") != NULL);
    PASS();
}

TEST write_refuses_a_path_with_a_control_character(void) {
    static char message[512];
    char directory[] = "build-test-write-control";
    fr_cache_make_directories(directory);

    int refused = run_write_chunk("daukle.write{ path = 'a\\nb.txt', text = 'x' }",
                                  directory, message, sizeof message) == FR_ERR;

    fr_test_remove_tree(directory);
    ASSERT(refused);
    ASSERTm(message, strstr(message, "control character") != NULL);
    PASS();
}

TEST write_refuses_a_bare_dot_path(void) {
    static char message[512];
    char directory[] = "build-test-write-dot";
    fr_cache_make_directories(directory);

    int refused = run_write_chunk("daukle.write{ path = '.', text = 'x' }",
                                  directory, message, sizeof message) == FR_ERR;

    fr_test_remove_tree(directory);
    ASSERT(refused);
    ASSERTm(message, strstr(message, "must name a file, not a directory") != NULL);
    PASS();
}

TEST write_refuses_a_path_ending_in_a_separator_and_creates_nothing(void) {
    static char message[512];
    char directory[] = "build-test-write-trailing";
    fr_cache_make_directories(directory);

    int refused = run_write_chunk("daukle.write{ path = 'a/', text = 'x' }",
                                  directory, message, sizeof message) == FR_ERR;

    char stray[1024];
    snprintf(stray, sizeof stray, "%s/a", directory);
    int left_behind = fr_test_file_mtime(stray) != 0;
    fr_test_remove_tree(directory);

    ASSERT(refused);
    ASSERTm(message, strstr(message, "must name a file, not a directory") != NULL);
    ASSERT(!left_behind);
    PASS();
}

TEST write_refuses_a_missing_path_or_text(void) {
    char directory[] = "build-test-write-missing";
    fr_cache_make_directories(directory);

    int no_path = run_write_chunk("daukle.write{ text = 'x' }", directory, NULL, 0) == FR_ERR;
    int no_text = run_write_chunk("daukle.write{ path = 'a.args' }", directory, NULL, 0) == FR_ERR;
    int empty = run_write_chunk("daukle.write{ path = '', text = 'x' }",
                                directory, NULL, 0) == FR_ERR;
    int dotdot = run_write_chunk("daukle.write{ path = '..', text = 'x' }",
                                 directory, NULL, 0) == FR_ERR;

    fr_test_remove_tree(directory);
    ASSERT(no_path);
    ASSERT(no_text);
    ASSERT(empty);
    ASSERT(dotdot);
    PASS();
}

TEST write_is_not_installed_without_being_declared(void) {
    fr_registry *registry = fr_registry_create();
    fr_error err;
    int began = fr_lua_runtime_begin(".", registry, &err) == FR_OK;
    lua_State *state = began ? fr_lua_runtime_state() : NULL;
    const char *verbs[] = { "read" };
    int pushed = state != NULL && fr_lua_verbs_push_env(state, verbs, 1, &err) == FR_OK;
    int env = pushed ? lua_gettop(state) : 0;

    err.message[0] = '\0';
    int refused = pushed
        && fr_lua_run_in_env(state, "daukle.write{ path = 'a', text = 'b' }", "=t", env, &err)
           == FR_ERR;

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(began);
    ASSERT(pushed);
    ASSERT(refused);
    PASS();
}

static lua_State *begin_provision_env(fr_registry *registry, int *out_env) {
    fr_error err;
    if (fr_lua_runtime_begin(".", registry, &err) != FR_OK) return NULL;
    lua_State *state = fr_lua_runtime_state();
    const char *verbs[] = { "provision" };
    if (fr_lua_verbs_push_env(state, verbs, 1, &err) != FR_OK) return NULL;
    *out_env = lua_gettop(state);
    return state;
}

TEST provision_refuses_an_unknown_key_by_name(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int refused = state != NULL
        && run_in_task(state,
               "daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "',"
               " version = '21' }", "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "\"version\"") != NULL);
    PASS();
}

TEST provision_refuses_a_missing_sha256(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int refused = state != NULL
        && run_in_task(state, "daukle.provision{ url = '" PROVISION_URL "' }", "=t", env,
                             &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "no unpinned form") != NULL);
    PASS();
}

/* A literal is the one shape the design exists to forbid: it would make a
   plugin, and the manifest pinning it, places a secret ends up, and both are
   committed. D-32. */
TEST provision_refuses_a_literal_header_value(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = 0;
    int refused = state != NULL
        && run_in_task(state,
               "daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "',"
               " headers = { Authorization = 'Bearer hunter2' } }", "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "not a value") != NULL);
    /* The refusal must not quote what it refused, or the diagnostic becomes the
       leak the rule prevents. */
    ASSERTm(message, strstr(message, "hunter2") == NULL);
    PASS();
}

/* One allowlist governs reading and fetching. Without this the fetch path would
   be a second way to spend a credential the plugin may not read. */
TEST provision_refuses_a_header_naming_an_undeclared_variable(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = 0;
    int refused = state != NULL
        && run_in_task(state,
               "daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "',"
               " headers = { Authorization = { env = 'DAUKLE_TOKEN' } } }", "=t", env, &err)
           == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "did not declare") != NULL);
    ASSERTm(message, strstr(message, "DAUKLE_TOKEN") != NULL);
    PASS();
}

/* A format is one %s and nothing else, so the template cannot grow into a
   format string a plugin controls. */
TEST provision_refuses_a_header_format_with_two_specifiers(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = 0;
    int refused = state != NULL
        && run_in_task(state,
               "daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "',"
               " headers = { X = { env = 'DAUKLE_TEST_ORDINARY', format = '%s %s' } } }",
               "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "exactly one") != NULL);
    PASS();
}

TEST provision_reads_its_fields_raw(void) {
    static char message[512];
    static const char *const chunk =
        "consulted = 0\n"
        "local hidden = setmetatable({ url = '" PROVISION_URL "' }, {\n"
        "  __index = function(_, key) consulted = consulted + 1; return '" PROVISION_PIN "' end\n"
        "})\n"
        "daukle.provision(hidden)\n";

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int refused = state != NULL
        && run_in_task(state, chunk, "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    int consulted = -1;
    if (state != NULL) {
        lua_getfield(state, env, "consulted");
        consulted = (int) lua_tointeger(state, -1);
        lua_settop(state, 0);
    }
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERT_EQm("a field was read through __index", 0, consulted);
    ASSERTm(message, strstr(message, "sha256") != NULL);
    PASS();
}

TEST a_root_handle_refuses_a_member_that_climbs_out(void) {
    static char climb_message[512];
    static char drive_message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("climb", cache, sizeof cache, saved_cache, sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int climb_refused = rooted
        && run_in_task(state, "root:tool('../../../windows/system32/cmd')", "=t", env,
                             &err) == FR_ERR;
    snprintf(climb_message, sizeof climb_message, "%s", err.message);

    int drive_refused = rooted
        && run_in_task(state, "root:tool('c:/x')", "=t", env, &err) == FR_ERR;
    snprintf(drive_message, sizeof drive_message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERT(climb_refused);
    ASSERTm(climb_message, strstr(climb_message, "climbs out") != NULL);
    ASSERT(drive_refused);
    ASSERTm(drive_message, strstr(drive_message, "climbs out") != NULL);
    PASS();
}

TEST a_root_handle_refuses_a_batch_file(void) {
    static char message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("batch", cache, sizeof cache, saved_cache, sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int refused = rooted
        && run_in_task(state, "root:tool('bin/thing.bat')", "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERT(refused);
    ASSERTm(message, strstr(message, "cannot run a batch file") != NULL);
    PASS();
}

TEST a_root_handle_does_not_guess_an_extension(void) {
    static char message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("extension", cache, sizeof cache, saved_cache, sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int named_exactly = rooted
        && run_in_task(state, "exact = root:tool('bin/java.exe')", "=t", env, &err) == FR_OK;
    int guessed = named_exactly
        && run_in_task(state, "root:tool('bin/java')", "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERT(named_exactly);
    ASSERT(guessed);
    ASSERTm(message, strstr(message, "bin/java") != NULL);
    PASS();
}

TEST a_root_handle_refuses_a_member_spelled_with_a_backslash(void) {
    static char message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("backslash", cache, sizeof cache, saved_cache, sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    /* The member names the file that really is there, so only its spelling can
       be what the refusal is about. */
    int refused = rooted
        && run_in_task(state, "root:tool('bin\\\\java.exe')", "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERT(refused);
    ASSERTm(message, strstr(message, "backslash") != NULL);
    PASS();
}

/* A relative DAUKLE_CACHE_DIR is legitimate and ordinary in CI, and the root a
   provision returns inherits it verbatim. The handle must still hold an
   absolute path, or the two exec backends disagree about what it names: POSIX
   chdir()s into the task's cwd before execv, where Windows resolves against
   daukle's own directory. The proof is behavioural: exec names the program it
   could not start, so the message carries the path the handle actually holds. */
TEST a_root_handle_is_absolute_from_a_relative_cache_directory(void) {
    static char message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    char working_directory[1024];
    snprintf(cache, sizeof cache, "build/verbs-provision-relative-%d", fr_test_process_id());
    use_cache_directory(cache, saved_cache, sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);
    int have_working_directory =
        fr_test_get_working_directory(working_directory, sizeof working_directory);

    fr_registry *registry = fr_registry_create();
    fr_error err;
    err.message[0] = '\0';
    int began = fr_lua_runtime_begin(".", registry, &err) == FR_OK;
    lua_State *state = began ? fr_lua_runtime_state() : NULL;
    const char *verbs[] = { "provision", "exec" };
    int pushed = began && fr_lua_verbs_push_env(state, verbs, 2, &err) == FR_OK;
    int env = pushed ? lua_gettop(state) : 0;

    int rooted = pushed && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    /* bin/java.exe holds four bytes of text, so starting it always fails. On a
       Windows session with no desktop it also used to hang: see start_process. */
    int failed_to_start = rooted
        && run_in_task(state, "daukle.exec(root:tool('bin/java.exe'), {})", "=t", env,
                             &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERT(have_working_directory);
    ASSERT(failed_to_start);
    ASSERTm(message, strstr(message, "bin") != NULL);
    ASSERTm(message, strstr(message, working_directory) != NULL);
    PASS();
}

/* The headline case for daukle.artifact. A dependency has to stay the file it
   was published as, because an exploded jar is not a jar: a multi-release one
   serves its base classes from a directory and its versioned classes from a
   file, with no diagnostic either way. D-52. */
TEST an_artifact_names_a_pinned_file_it_did_not_unpack(void) {
    static char message[1024];
    char cache[1024];
    char saved_cache[1024];
    char expected[1024];
    use_private_provision_cache("artifact-named", cache, sizeof cache, saved_cache,
                                sizeof saved_cache);
    int prepared = prepare_artifact_file(expected, sizeof expected);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_artifact_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int named = state != NULL && prepared
        && run_in_task(state,
               "named = daukle.artifact{ url = '" ARTIFACT_URL "', sha256 = '" ARTIFACT_PIN "' }\n"
               "kind = type(named)\n", "=t", env, &err) == FR_OK;
    snprintf(message, sizeof message, "%s", err.message);

    char named_value[1024];
    char named_kind[64];
    named_value[0] = '\0';
    named_kind[0] = '\0';
    if (named) {
        lua_getfield(state, env, "named");
        const char *text = lua_tostring(state, -1);
        snprintf(named_value, sizeof named_value, "%s", text != NULL ? text : "");
        lua_pop(state, 1);
        lua_getfield(state, env, "kind");
        const char *kind = lua_tostring(state, -1);
        snprintf(named_kind, sizeof named_kind, "%s", kind != NULL ? kind : "");
        lua_pop(state, 1);
    }

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    static char named_report[1280];
    snprintf(named_report, sizeof named_report, "kind=%s value=%s", named_kind, named_value);

    ASSERT(prepared);
    ASSERTm(message, named);
    ASSERT_STR_EQm(named_report, "string", named_kind);
    /* The url's last segment is kept so a classpath line reads as the artifact
       a user declared, and the digest above it is what actually keys the file. */
    ASSERTm(named_report, strstr(named_value, "greeting.jar") != NULL);
    ASSERTm(named_report, strstr(named_value, ARTIFACT_PIN) != NULL);
    PASS();
}

/* The pin is mandatory on the same grounds as daukle.provision's, and the
   message has to say there is no flag that relaxes one: a user who reads
   "needs a sha256" otherwise goes looking for the flag. */
TEST artifact_refuses_a_missing_sha256(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_artifact_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int refused = state != NULL
        && fr_lua_run_in_env(state, "daukle.artifact{ url = '" ARTIFACT_URL "' }", "=t", env,
                             &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "sha256") != NULL);
    ASSERTm(message, strstr(message, "unpinned") != NULL);
    PASS();
}

/* A key daukle does not know is a key daukle must refuse, and the message names
   the verb that refused rather than its sibling: the two share one field list
   precisely so they cannot drift, which is what makes naming it worth pinning. */
TEST artifact_refuses_an_unknown_key_by_name(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_artifact_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int refused = state != NULL
        && fr_lua_run_in_env(state,
               "daukle.artifact{ url = '" ARTIFACT_URL "', sha256 = '" ARTIFACT_PIN "',"
               " version = '21' }", "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "daukle.artifact") != NULL);
    ASSERTm(message, strstr(message, "version") != NULL);
    PASS();
}

/* A plugin that did not declare the capability does not get it, which is the
   property that makes declaring it mean anything. */
TEST artifact_is_not_installed_without_being_declared(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int refused = state != NULL
        && fr_lua_run_in_env(state,
               "daukle.artifact{ url = '" ARTIFACT_URL "', sha256 = '" ARTIFACT_PIN "' }",
               "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "artifact") != NULL);
    PASS();
}


/* The committed write is the one way a plugin may put a file where git will
   see it, so the gate matters as much as daukle.pin's and is the same gate. */
TEST a_committed_write_is_refused_outside_a_resolve_run(void) {
    static char message[512];
    char directory[] = "build-test-write-committed";
    fr_cache_make_directories(directory);

    fr_lua_verbs_set_resolving(0);
    int refused = run_write_chunk("daukle.write{ path = 'pins.lua', text = 'x',"
                                  " committed = true }", directory, message, sizeof message)
                  == FR_ERR;
    fr_test_remove_tree(directory);

    ASSERT(refused);
    ASSERTm(message, strstr(message, "--resolve") != NULL);
    PASS();
}

/* An ordinary write keeps working with the gate shut, which is the pair: the
   refusal must be about the committed flag and not about the verb. */
TEST an_ordinary_write_is_unaffected_by_the_resolve_gate(void) {
    static char message[512];
    char directory[] = "build-test-write-ordinary";
    fr_cache_make_directories(directory);

    fr_lua_verbs_set_resolving(0);
    int wrote = run_write_chunk("daukle.write{ path = 'plain.txt', text = 'x' }", directory,
                                message, sizeof message) == FR_OK;
    fr_test_remove_tree(directory);

    ASSERTm(message, wrote);
    PASS();
}

static lua_State *begin_pin_env(fr_registry *registry, int *out_env) {
    fr_error err;
    if (fr_lua_runtime_begin(".", registry, &err) != FR_OK) return NULL;
    lua_State *state = fr_lua_runtime_state();
    const char *verbs[] = { "pin" };
    if (fr_lua_verbs_push_env(state, verbs, 1, &err) != FR_OK) return NULL;
    *out_env = lua_gettop(state);
    return state;
}

/* The gate IS the feature. Everything daukle acquires is pinned, and this is
   the one verb that fetches bytes nothing has a pin for, so it must be
   unreachable unless the command line asked for it. The url is unreachable on
   purpose: a refusal that only fires after a request is a refusal that has
   already done the thing. D-77. */
TEST pin_is_refused_outside_a_resolve_run(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_pin_env(registry, &env);

    fr_lua_verbs_set_resolving(0);
    fr_error err;
    err.message[0] = '\0';
    int refused = state != NULL
        && fr_lua_run_in_env(state, "daukle.pin{ url = '" ARTIFACT_URL "' }", "=t", env, &err)
           == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    /* The message names the flag, because a user who reads "not available"
       alone has nowhere to go. */
    ASSERTm(message, strstr(message, "--resolve") != NULL);
    PASS();
}

/* Offering a sha256 to the verb whose whole job is to compute one is a
   misunderstanding rather than a typo, so the message corrects it and names
   the verb to use instead. */
TEST pin_refuses_a_sha256_and_says_where_to_take_it(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_pin_env(registry, &env);

    fr_lua_verbs_set_resolving(1);
    fr_error err;
    err.message[0] = '\0';
    int refused = state != NULL
        && fr_lua_run_in_env(state,
               "daukle.pin{ url = '" ARTIFACT_URL "', sha256 = '" ARTIFACT_PIN "' }",
               "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);
    fr_lua_verbs_set_resolving(0);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "sha256") != NULL);
    ASSERTm(message, strstr(message, "daukle.artifact") != NULL);
    PASS();
}

/* A plugin that did not declare the capability does not get it. This matters
   more for pin than for its siblings: uses is where a reader sees that a
   plugin may fetch something unpinned at all, which is the argument for the
   resolver being its own plugin rather than a library daukle/java requires. */
TEST pin_is_not_installed_without_being_declared(void) {
    static char message[512];
    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_artifact_env(registry, &env);

    fr_lua_verbs_set_resolving(1);
    fr_error err;
    err.message[0] = '\0';
    int refused = state != NULL
        && fr_lua_run_in_env(state, "daukle.pin{ url = '" ARTIFACT_URL "' }", "=t", env, &err)
           == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);
    fr_lua_verbs_set_resolving(0);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(refused);
    ASSERTm(message, strstr(message, "pin") != NULL);
    PASS();
}

/* root:dir names a directory, which nothing could before: the only route to a
   classpath entry was to name a file inside the tree and strip the member off
   the returned string, which is separator dependent. */
TEST a_root_dir_names_a_directory(void) {
    static char message[1024];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("dir-member", cache, sizeof cache, saved_cache,
                                sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int named = rooted
        && run_in_task(state, "named = root:dir('lib')\nbare = root:dir()\n", "=t", env,
                             &err) == FR_OK;
    snprintf(message, sizeof message, "%s", err.message);

    char named_value[1024];
    char bare_value[1024];
    named_value[0] = '\0';
    bare_value[0] = '\0';
    if (named) {
        lua_getfield(state, env, "named");
        const char *text = lua_tostring(state, -1);
        snprintf(named_value, sizeof named_value, "%s", text != NULL ? text : "");
        lua_pop(state, 1);
        lua_getfield(state, env, "bare");
        const char *bare = lua_tostring(state, -1);
        snprintf(bare_value, sizeof bare_value, "%s", bare != NULL ? bare : "");
        lua_pop(state, 1);
    }

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    static char named_report[2304];
    snprintf(named_report, sizeof named_report, "named=%s bare=%s", named_value, bare_value);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERTm(message, named);
    ASSERTm(named_report, strstr(named_value, "lib") != NULL);
    ASSERTm(named_report, strstr(named_value, PROVISION_PIN) != NULL);
    /* With no argument it answers the root, which is the whole point: that is
       the classpath entry for a tree that was unpacked from one jar. */
    ASSERTm(named_report, strstr(bare_value, PROVISION_PIN) != NULL);
    ASSERTm(named_report, strstr(bare_value, "lib") == NULL);
    PASS();
}

/* The two verbs stay separate so each refuses the other's shape, which is what
   makes a mistyped name fail loudly rather than resolve to something plausible. */
TEST a_root_dir_and_a_root_path_refuse_each_others_shape(void) {
    static char dir_message[512];
    static char path_message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("dir-vs-path", cache, sizeof cache, saved_cache,
                                sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int dir_refused_a_file = rooted
        && run_in_task(state, "root:dir('lib/cli.js')", "=t", env, &err) == FR_ERR;
    snprintf(dir_message, sizeof dir_message, "%s", err.message);

    int path_refused_a_directory = rooted
        && run_in_task(state, "root:path('lib')", "=t", env, &err) == FR_ERR;
    snprintf(path_message, sizeof path_message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERTm(dir_message, dir_refused_a_file);
    ASSERTm(dir_message, strstr(dir_message, "directory") != NULL);
    ASSERTm(path_message, path_refused_a_directory);
    PASS();
}

/* root:dir shares root:path's containment rules rather than carrying a second
   copy of them, and a rule with one implementation is a rule that cannot drift. */
TEST a_root_dir_refuses_a_member_that_climbs_out(void) {
    static char message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("dir-climb", cache, sizeof cache, saved_cache, sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int climbed = rooted
        && run_in_task(state, "root:dir('../../..')", "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    int backslashed = rooted
        && run_in_task(state, "root:dir('lib\\\\nested')", "=t", env, &err) == FR_ERR;

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERTm(message, climbed);
    ASSERTm(message, strstr(message, "climbs out") != NULL);
    ASSERT(backslashed);
    PASS();
}

/* The headline case for root:path. lib/cli.js is a script, not a program, and
   naming it is the only way a plugin can run a provisioned interpreter over a
   provisioned script: npm and the Gradle launcher are both this shape. */
TEST a_root_path_names_a_member_no_plugin_could_run(void) {
    static char message[1024];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("path-member", cache, sizeof cache, saved_cache,
                                sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int named = rooted
        && run_in_task(state,
               "named = root:path('lib/cli.js')\n"
               "kind = type(named)\n", "=t", env, &err) == FR_OK;
    snprintf(message, sizeof message, "%s", err.message);

    char named_value[1024];
    char named_kind[64];
    named_value[0] = '\0';
    named_kind[0] = '\0';
    if (named) {
        lua_getfield(state, env, "named");
        const char *text = lua_tostring(state, -1);
        snprintf(named_value, sizeof named_value, "%s", text != NULL ? text : "");
        lua_pop(state, 1);
        lua_getfield(state, env, "kind");
        const char *kind = lua_tostring(state, -1);
        snprintf(named_kind, sizeof named_kind, "%s", kind != NULL ? kind : "");
        lua_pop(state, 1);
    }

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    static char named_report[1280];
    snprintf(named_report, sizeof named_report, "kind=%s value=%s", named_kind, named_value);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERTm(message, named);
    ASSERT_STR_EQm(named_report, "string", named_kind);
    /* The separator is the platform's, so the member is matched by its base
       name and the root by the pin that names it. */
    ASSERTm(named_report, strstr(named_value, "cli.js") != NULL);
    ASSERTm(named_report, strstr(named_value, PROVISION_PIN) != NULL);
    PASS();
}

/* root:path widens what a plugin may NAME and not what it may RUN. exec takes
   a handle, so the string this returns is only ever an argument, and the exec
   spec's section 3 property survives the addition. */
TEST a_named_path_is_a_string_that_exec_still_refuses(void) {
    static char message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("path-not-a-tool", cache, sizeof cache, saved_cache,
                                sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    fr_error err;
    err.message[0] = '\0';
    int began = fr_lua_runtime_begin(".", registry, &err) == FR_OK;
    lua_State *state = began ? fr_lua_runtime_state() : NULL;
    const char *verbs[] = { "provision", "exec" };
    int pushed = began && fr_lua_verbs_push_env(state, verbs, 2, &err) == FR_OK;
    int env = pushed ? lua_gettop(state) : 0;

    int rooted = pushed && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int refused = rooted
        && run_in_task(state, "daukle.exec(root:path('lib/cli.js'), {})", "=t", env,
                             &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERTm(message, refused);
    /* On the clause and not merely on the refusal: before root:path existed
       this same case passed because the method was nil, which is a refusal
       that proves nothing about what exec accepts. */
    ASSERTm(message, strstr(message, "must be a tool handle") != NULL);
    PASS();
}

/* One test with two platform arms, because the platforms genuinely disagree and
   a test per platform would let the unrun one rot. On POSIX a script is not
   executable and root:tool refuses it, which is the case root:path exists for.
   On Windows fr_tool_is_executable_file admits any readable file, so root:tool
   hands back a handle that CreateProcessA could never start: the refusal moves
   from naming time to exec time, and root:path is what both platforms need. */
TEST a_root_tool_and_a_root_path_disagree_about_a_script(void) {
    static char message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("path-vs-tool", cache, sizeof cache, saved_cache,
                                sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int tool_result = rooted
        ? run_in_task(state, "tooled = root:tool('lib/cli.js')", "=t", env, &err)
        : FR_OK;
    snprintf(message, sizeof message, "%s", err.message);

    int path_named = rooted
        && run_in_task(state, "named = root:path('lib/cli.js')", "=t", env, &err) == FR_OK;

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERTm(message, path_named);
#ifdef _WIN32
    ASSERT_EQm(message, FR_OK, tool_result);
#else
    ASSERT_EQm(message, FR_ERR, tool_result);
    ASSERTm(message, strstr(message, "no executable") != NULL);
#endif
    PASS();
}

TEST a_root_path_refuses_what_a_root_tool_refuses(void) {
    static char climb_message[512];
    static char backslash_message[512];
    static char empty_message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("path-refusals", cache, sizeof cache, saved_cache,
                                sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int climb_refused = rooted
        && run_in_task(state, "root:path('../../../windows/system32/cmd')", "=t", env,
                             &err) == FR_ERR;
    snprintf(climb_message, sizeof climb_message, "%s", err.message);

    int backslash_refused = rooted
        && run_in_task(state, "root:path('lib\\\\cli.js')", "=t", env, &err) == FR_ERR;
    snprintf(backslash_message, sizeof backslash_message, "%s", err.message);

    int empty_refused = rooted
        && run_in_task(state, "root:path('')", "=t", env, &err) == FR_ERR;
    snprintf(empty_message, sizeof empty_message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERT(climb_refused);
    ASSERTm(climb_message, strstr(climb_message, "climbs out") != NULL);
    ASSERT(backslash_refused);
    ASSERTm(backslash_message, strstr(backslash_message, "backslash") != NULL);
    ASSERT(empty_refused);
    ASSERTm(empty_message, strstr(empty_message, "needs a name") != NULL);
    PASS();
}

/* A provisioned root is fixed content, so a member that is not there is always
   a mistake in the plugin and never a path it means to create. */
TEST a_root_path_refuses_a_member_that_is_not_there(void) {
    static char message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("path-absent", cache, sizeof cache, saved_cache,
                                sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int refused = rooted
        && run_in_task(state, "root:path('lib/absent.js')", "=t", env, &err) == FR_ERR;
    snprintf(message, sizeof message, "%s", err.message);

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERT(refused);
    ASSERTm(message, strstr(message, "lib/absent.js") != NULL);
    PASS();
}

/* root:path does not care whether a member is executable, which is the one
   rule it drops. A .bat is the sharpest case: root:tool refuses it outright
   because CreateProcessA cannot start one, and naming it is still harmless. */
TEST a_root_path_names_a_batch_file_that_a_root_tool_refuses(void) {
    static char tool_message[512];
    char cache[1024];
    char saved_cache[1024];
    char root[1024];
    use_private_provision_cache("path-batch", cache, sizeof cache, saved_cache,
                                sizeof saved_cache);
    int prepared = prepare_provisioned_root(root, sizeof root);

    fr_registry *registry = fr_registry_create();
    int env = 0;
    lua_State *state = begin_provision_env(registry, &env);

    fr_error err;
    err.message[0] = '\0';
    int rooted = state != NULL && prepared
        && run_in_task(state,
               "root = daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }",
               "=t", env, &err) == FR_OK;

    int tool_refused = rooted
        && run_in_task(state, "root:tool('bin/thing.bat')", "=t", env, &err) == FR_ERR;
    snprintf(tool_message, sizeof tool_message, "%s", err.message);

    int path_named = rooted
        && run_in_task(state, "named = root:path('bin/thing.bat')", "=t", env, &err) == FR_OK;

    if (state != NULL) lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(cache);
    restore_cache_directory(saved_cache);

    ASSERT(prepared);
    ASSERT(rooted);
    ASSERT(tool_refused);
    ASSERTm(tool_message, strstr(tool_message, ".bat") != NULL
                       || strstr(tool_message, "batch") != NULL);
    ASSERT(path_named);
    PASS();
}

TEST provision_is_refused_while_generating(void) {
    static char message[512];
    static const char *const chunk =
        "daukle.toolchain{ name = 'stub', generate = function()\n"
        "  daukle.provision{ url = '" PROVISION_URL "', sha256 = '" PROVISION_PIN "' }\n"
        "  return {}\n"
        "end }\n";

    fr_registry *registry = fr_registry_create();
    fr_error err;
    err.message[0] = '\0';
    const char *verbs[] = { "provision" };
    int loaded = fr_lua_runtime_begin(".", registry, &err) == FR_OK
              && fr_lua_plugin_load(chunk, strlen(chunk), "stub.lua", verbs, 1, NULL, NULL,
                                    &err) == FR_OK;
    const fr_toolchain_plugin *plugin =
        loaded ? fr_registry_toolchain(registry, "daukle.toolchain/stub") : NULL;

    fr_toolchain toolchain;
    memset(&toolchain, 0, sizeof toolchain);
    toolchain.name = (char *) "stub";

    fr_generated_file *files = NULL;
    size_t file_count = 0;
    int generated = FR_OK;
    message[0] = '\0';
    if (plugin != NULL) {
        fr_error generate_err;
        generate_err.message[0] = '\0';
        generated = plugin->generate(plugin->state, &toolchain, "acme/app", "1.0.0",
                                     "derived/stub", NULL, 0, NULL, 0, &files, &file_count, &generate_err);
        snprintf(message, sizeof message, "%s", generate_err.message);
    }

    fr_derived_free_files(files, file_count);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(loaded);
    ASSERT(plugin != NULL);
    ASSERT_EQm(message, FR_ERR, generated);
    ASSERTm(message, strstr(message, "is not available while generating") != NULL);
    PASS();
}

#define BUILT_DIRECTORY "build-test-built"
#ifdef _WIN32
#define BUILT_CHILD "bin/child.exe"
#else
#define BUILT_CHILD "bin/child"
#endif

static int copy_file_bytes(const char *from, const char *to) {
    FILE *source = fopen(from, "rb");
    if (source == NULL) return 0;
    FILE *target = fopen(to, "wb");
    if (target == NULL) {
        fclose(source);
        return 0;
    }
    char buffer[65536];
    size_t count;
    int ok = 1;
    while ((count = fread(buffer, 1, sizeof buffer, source)) > 0) {
        if (fwrite(buffer, 1, count, target) != count) { ok = 0; break; }
    }
    fclose(source);
    if (fclose(target) != 0) ok = 0;
    return ok;
}

/* Stands in for a build: this test binary, copied to where a toolchain would
   have linked its program, is a runnable file that no PATH lookup finds. */
static int place_built_child(void) {
    fr_test_remove_tree(BUILT_DIRECTORY);
    char bin[] = BUILT_DIRECTORY "/bin";
    fr_cache_make_directories(bin);
    char *self = NULL;
    fr_error err;
    if (fr_tool_resolve("test_lua_verbs", &self, &err) != FR_OK) return 0;
    int copied = copy_file_bytes(self, BUILT_DIRECTORY "/" BUILT_CHILD);
    free(self);
#ifndef _WIN32
    if (copied && chmod(BUILT_DIRECTORY "/" BUILT_CHILD, 0755) != 0) copied = 0;
#endif
    return copied;
}

/* Runs one chunk with "built" and "exec" declared and BUILT_DIRECTORY as the
   task's derived directory, inside a task dispatch unless in_task is zero. */
static int run_built_chunk(const char *chunk, int in_task, char *message, size_t size) {
    fr_registry *registry = fr_registry_create();
    fr_error err;
    err.message[0] = '\0';
    int status = FR_ERR;
    if (fr_lua_runtime_begin(".", registry, &err) == FR_OK) {
        lua_State *state = fr_lua_runtime_state();
        const char *verbs[] = { "built", "exec" };
        if (fr_lua_verbs_push_env(state, verbs, 2, &err) == FR_OK) {
            int env = lua_gettop(state);
            fr_lua_set_task_cwd(BUILT_DIRECTORY);
            status = in_task ? run_in_task(state, chunk, "=t", env, &err)
                             : fr_lua_run_in_env(state, chunk, "=t", env, &err);
            fr_lua_set_task_cwd(NULL);
        }
        lua_settop(state, 0);
    }
    if (message != NULL) snprintf(message, size, "%s", err.message);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    return status;
}

TEST built_runs_what_the_build_produced_with_its_argv_intact(void) {
    ASSERT(place_built_child());

    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();
    const char *verbs[] = { "built", "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 2, &err));
    int env = lua_gettop(state);

    fr_lua_set_task_cwd(BUILT_DIRECTORY);
    int status = run_in_task(state,
        "local child = daukle.built('" BUILT_CHILD "')\n"
        "result = daukle.exec(child, { '--exec-child', '3', 'two words', '$HOME', 'a;b',"
        " '\"quoted\"', \"it's\", '' }, { capture = true, check = false })",
        "=t", env, &err);
    fr_lua_set_task_cwd(NULL);
    ASSERT_EQm(err.message, FR_OK, status);

    lua_getfield(state, env, "result");
    lua_getfield(state, -1, "code");
    ASSERT_EQ(3, (int) lua_tointeger(state, -1));
    lua_pop(state, 1);
    lua_getfield(state, -1, "stdout");
    const char *stdout_text = lua_tostring(state, -1);
    ASSERTm(stdout_text, strstr(stdout_text,
        "[two words]\n[$HOME]\n[a;b]\n[\"quoted\"]\n[it's]\n[]\n") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    fr_test_remove_tree(BUILT_DIRECTORY);
    PASS();
}

TEST built_names_its_program_when_check_raises(void) {
    ASSERT(place_built_child());
    static char message[512];
    int status = run_built_chunk(
        "daukle.exec(daukle.built('" BUILT_CHILD "'), { '--exec-child', '5' })",
        1, message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERT_EQ(FR_ERR, status);
    ASSERTm(message, strstr(message, "exited with code 5") != NULL);
    ASSERTm(message, strstr(message, "child") != NULL);
    PASS();
}

static int built_refuses(const char *chunk, const char *expected, char *message, size_t size) {
    int status = run_built_chunk(chunk, 1, message, size);
    return status == FR_ERR && strstr(message, expected) != NULL;
}

TEST built_refuses_a_path_that_climbs_out(void) {
    ASSERT(place_built_child());
    static char message[512];
    int nested = built_refuses("daukle.built('bin/../" BUILT_CHILD "')",
                               "must stay inside the derived directory", message, sizeof message);
    int bare = built_refuses("daukle.built('..')", "must stay inside the derived directory",
                             message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERTm(message, nested);
    ASSERTm(message, bare);
    PASS();
}

TEST built_refuses_an_absolute_path(void) {
    ASSERT(place_built_child());
    static char message[512];
    int rooted = built_refuses("daukle.built('/" BUILT_CHILD "')",
                               "is relative to the derived directory", message, sizeof message);
    int drive = built_refuses("daukle.built('C:/" BUILT_CHILD "')",
                              "is relative to the derived directory", message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERTm(message, rooted);
    ASSERTm(message, drive);
    PASS();
}

TEST built_refuses_a_backslash(void) {
    ASSERT(place_built_child());
    static char message[512];
    int refused = built_refuses("daukle.built('bin\\\\child')", "separates directories with",
                                message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERTm(message, refused);
    PASS();
}

TEST built_refuses_an_empty_or_dot_segment(void) {
    ASSERT(place_built_child());
    static char message[512];
    int doubled = built_refuses("daukle.built('bin//child')", "an empty or \".\" segment",
                                message, sizeof message);
    int dotted = built_refuses("daukle.built('./" BUILT_CHILD "')", "an empty or \".\" segment",
                               message, sizeof message);
    int trailing = built_refuses("daukle.built('bin/')", "an empty or \".\" segment",
                                 message, sizeof message);
    int empty = built_refuses("daukle.built('')", "an empty or \".\" segment",
                              message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERTm(message, doubled);
    ASSERTm(message, dotted);
    ASSERTm(message, trailing);
    ASSERTm(message, empty);
    PASS();
}

TEST built_refuses_a_control_character(void) {
    ASSERT(place_built_child());
    static char message[512];
    int refused = built_refuses("daukle.built('bin/a\\nb')", "holds a control character",
                                message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERTm(message, refused);
    PASS();
}

TEST built_names_a_missing_file(void) {
    ASSERT(place_built_child());
    static char message[512];
    int refused = built_refuses("daukle.built('bin/absent')", "holds no file \"bin/absent\"",
                                message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERTm(message, refused);
    PASS();
}

TEST built_refuses_a_batch_file(void) {
    ASSERT(place_built_child());
    fr_error err;
    ASSERT_EQ(FR_OK, fr_file_write_text(BUILT_DIRECTORY "/bin/run.cmd", "@echo off\r\n", &err));
    static char message[512];
    int refused = built_refuses("daukle.built('bin/run.cmd')", "daukle cannot run a batch file,"
                                " and \"bin/run.cmd\" resolved to", message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERTm(message, refused);
    PASS();
}

TEST built_refuses_a_directory(void) {
    ASSERT(place_built_child());
    static char message[512];
    int refused = built_refuses("daukle.built('bin')", "\"bin\" is a directory, not a program",
                                message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERTm(message, refused);
    PASS();
}

#ifndef _WIN32
/* The target is inside the project, so only the derived directory's own
   containment can refuse it, not the project's. */
TEST built_refuses_a_link_that_leads_out_of_the_derived_directory(void) {
    ASSERT(place_built_child());
    fr_error err;
    ASSERT_EQ(FR_OK, fr_file_write_text("build-test-built-outside", "x", &err));
    ASSERT_EQ(0, symlink("../../build-test-built-outside", BUILT_DIRECTORY "/bin/escape"));
    static char message[512];
    int refused = built_refuses("daukle.built('bin/escape')",
                                "\"bin/escape\" resolves outside the derived directory",
                                message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    remove("build-test-built-outside");
    ASSERTm(message, refused);
    PASS();
}
#endif

TEST built_outside_a_task_or_publish_callback_is_refused(void) {
    ASSERT(place_built_child());
    static char message[512];
    int status = run_built_chunk("daukle.built('" BUILT_CHILD "')", 0, message, sizeof message);
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERT_EQ(FR_ERR, status);
    ASSERTm(message, strstr(message,
        "daukle.built is available only inside a task, publish or migrator callback") != NULL);
    PASS();
}

TEST built_is_refused_in_a_process_free_callback(void) {
    ASSERT(place_built_child());
    static char message[512];
    fr_lua_enter_process_free_callback("a source loads");
    int status = run_built_chunk("daukle.built('" BUILT_CHILD "')", 1, message, sizeof message);
    fr_lua_leave_process_free_callback();
    fr_test_remove_tree(BUILT_DIRECTORY);
    ASSERT_EQ(FR_ERR, status);
    ASSERTm(message, strstr(message, "daukle.built is not available while a source loads")
                     != NULL);
    PASS();
}

TEST built_is_refused_while_a_chunk_loads(void) {
    static const char *const chunk = "daukle.built('" BUILT_CHILD "')\n";
    fr_registry *registry = fr_registry_create();
    fr_error err;
    err.message[0] = '\0';
    const char *verbs[] = { "built" };
    int began = fr_lua_runtime_begin(".", registry, &err) == FR_OK;
    int loaded = began && fr_lua_plugin_load(chunk, strlen(chunk), "early.lua", verbs, 1, NULL,
                                             NULL, &err) == FR_OK;
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(began);
    ASSERT_FALSE(loaded);
    ASSERTm(err.message, strstr(err.message,
        "daukle.built is not available while a plugin chunk is loading") != NULL);
    PASS();
}

TEST built_is_refused_while_generating(void) {
    static char message[512];
    static const char *const chunk =
        "daukle.toolchain{ name = 'stub', generate = function()\n"
        "  daukle.built('" BUILT_CHILD "')\n"
        "  return {}\n"
        "end }\n";

    fr_registry *registry = fr_registry_create();
    fr_error err;
    err.message[0] = '\0';
    const char *verbs[] = { "built" };
    int loaded = fr_lua_runtime_begin(".", registry, &err) == FR_OK
              && fr_lua_plugin_load(chunk, strlen(chunk), "stub.lua", verbs, 1, NULL, NULL,
                                    &err) == FR_OK;
    const fr_toolchain_plugin *plugin =
        loaded ? fr_registry_toolchain(registry, "daukle.toolchain/stub") : NULL;

    fr_toolchain toolchain;
    memset(&toolchain, 0, sizeof toolchain);
    toolchain.name = (char *) "stub";

    fr_generated_file *files = NULL;
    size_t file_count = 0;
    int generated = FR_OK;
    message[0] = '\0';
    if (plugin != NULL) {
        fr_error generate_err;
        generate_err.message[0] = '\0';
        generated = plugin->generate(plugin->state, &toolchain, "acme/app", "1.0.0",
                                     "derived/stub", NULL, 0, NULL, 0, &files, &file_count,
                                     &generate_err);
        snprintf(message, sizeof message, "%s", generate_err.message);
    }

    fr_derived_free_files(files, file_count);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();

    ASSERT(loaded);
    ASSERT(plugin != NULL);
    ASSERT_EQm(message, FR_ERR, generated);
    ASSERTm(message, strstr(message, "daukle.built is not available while generating") != NULL);
    PASS();
}

TEST built_is_not_installed_without_being_declared(void) {
    fr_error err;
    fr_registry *registry = fr_registry_create();
    ASSERT_EQ(FR_OK, fr_lua_runtime_begin(".", registry, &err));
    lua_State *state = fr_lua_runtime_state();
    const char *verbs[] = { "exec" };
    ASSERT_EQ(FR_OK, fr_lua_verbs_push_env(state, verbs, 1, &err));
    int env = lua_gettop(state);

    ASSERT_EQ(1, fr_lua_verbs_is_known("built"));
    ASSERT_EQ(FR_ERR, run_in_task(state, "daukle.built('" BUILT_CHILD "')", "=t", env, &err));
    ASSERTm(err.message, strstr(err.message, "daukle.built was not declared in uses") != NULL);

    lua_settop(state, 0);
    fr_registry_destroy(registry);
    fr_lua_runtime_shutdown();
    PASS();
}

GREATEST_MAIN_DEFS();

static void mark_test_entry(void *udata) {
    (void) udata;
    fr_test_mark("enter %s", greatest_info.name_buf);
}

static void mark_test_exit(void *udata) {
    (void) udata;
    fr_test_mark("leave %s", greatest_info.name_buf);
}

int main(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "--exec-child") == 0) {
#ifdef _WIN32
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        int code = atoi(argv[2]);
        for (int index = 3; index < argc; index++) printf("[%s]\n", argv[index]);
        fflush(stdout);
        return code;
    }
    if (argc >= 3 && strcmp(argv[1], "--exec-env") == 0) {
#ifdef _WIN32
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        for (int index = 2; index < argc; index++) {
            const char *value = getenv(argv[index]);
            printf("%s=%s\n", argv[index], value == NULL ? "<unset>" : value);
        }
        fflush(stdout);
        return 0;
    }
    fr_test_prepend_to_path_dir_of(argv[0]);

    GREATEST_MAIN_BEGIN();
    GREATEST_SET_SETUP_CB(mark_test_entry, NULL);
    GREATEST_SET_TEARDOWN_CB(mark_test_exit, NULL);
    RUN_TEST(a_declared_verb_is_present);
    RUN_TEST(an_undeclared_verb_raises_naming_itself);
    RUN_TEST(registration_functions_are_always_present);
    RUN_TEST(publish_is_accepted_in_uses_but_not_implemented);
    RUN_TEST(tool_resolves_and_exec_runs_what_it_resolved);
    RUN_TEST(exec_raises_on_a_nonzero_exit_by_default);
    RUN_TEST(exec_returns_the_code_when_check_is_false);
    RUN_TEST(exec_passes_an_env_addition_to_the_child);
    RUN_TEST(verbose_exec_traces_the_command_without_its_environment);
    RUN_TEST(exec_refuses_an_option_key_it_does_not_know);
    RUN_TEST(exec_refuses_anything_that_is_not_a_tool_handle);
    RUN_TEST(exec_outside_a_task_or_publish_callback_is_refused);
    RUN_TEST(provision_outside_a_task_or_publish_callback_is_refused);
    RUN_TEST(setmetatable_refuses_a_finalizer);
    RUN_TEST(setmetatable_without_a_finalizer_still_works);
    RUN_TEST(setmetatable_still_raises_on_a_protected_metatable_and_a_bad_argument);
    RUN_TEST(a_finalizer_added_after_setmetatable_never_runs);
    RUN_TEST(a_close_handler_runs_inside_the_window_its_scope_is_in);
    RUN_TEST(a_plugin_replacing_a_library_function_does_not_reach_another_plugin);
    RUN_TEST(a_library_environment_gets_its_own_library_tables);
    RUN_TEST(the_string_metatable_is_locked_and_methods_still_work);
    RUN_TEST(tool_names_what_it_could_not_find);
    RUN_TEST(tool_refuses_a_name_that_climbs_out);
    RUN_TEST(tool_refuses_an_absolute_looking_name);
    RUN_TEST(tool_refuses_a_name_with_an_interior_separator);
    RUN_TEST(tool_refuses_a_bare_climb);
    RUN_TEST(tool_refuses_a_drive_letter_prefix);
    RUN_TEST(tool_refuses_a_bare_string_second_argument_permanently);
    RUN_TEST(tool_takes_an_options_table_with_a_label);
    RUN_TEST(tool_refuses_a_name_too_long_for_a_handle);
    RUN_TEST(the_tool_handle_metatable_cannot_be_reached_from_a_plugin);
    RUN_TEST(exec_runs_in_a_cwd_inside_the_project_directory);
    RUN_TEST(exec_refuses_a_cwd_outside_the_project_directory);
    RUN_TEST(exec_accepts_an_argv_well_past_the_guaranteed_lua_stack);
    RUN_TEST(env_reads_a_variable_and_nil_for_an_absent_one);
    RUN_TEST(read_refuses_a_path_outside_the_base_directory);
    RUN_TEST(read_returns_the_text_of_a_file_inside_the_base_directory);
    RUN_TEST(digest_hashes_the_bytes_of_a_file_and_not_its_text);
    RUN_TEST(digest_hashes_an_empty_file);
    RUN_TEST(digest_hashes_a_file_larger_than_one_read);
    RUN_TEST(digest_raises_for_a_missing_file);
    RUN_TEST(digest_raises_for_a_directory);
    RUN_TEST(digest_refuses_a_path_outside_the_base_directory);
    RUN_TEST(list_returns_sorted_entries_with_their_kinds);
    RUN_TEST(list_returns_an_empty_table_for_an_empty_directory);
    RUN_TEST(list_returns_nil_for_a_missing_path);
    RUN_TEST(list_returns_nil_and_a_reason_for_a_file);
    RUN_TEST(list_refuses_a_path_outside_the_base_directory);
    RUN_TEST(list_reports_a_link_without_following_it);
    RUN_TEST(list_lists_a_directory_whose_name_holds_two_dots);
    RUN_TEST(list_refuses_a_parent_segment_inside_a_path);
    RUN_TEST(list_returns_nil_and_only_a_reason_for_an_unreadable_directory);
    RUN_TEST(fetch_returns_the_body_and_passes_headers);
    RUN_TEST(cache_calls_the_producer_once);
    RUN_TEST(cache_propagates_a_read_failure_rather_than_refetching);
    RUN_TEST(region_replaces_only_between_the_markers);
    RUN_TEST(json_set_preserves_the_rest_of_the_document);
    RUN_TEST(json_set_writes_a_key_containing_a_dot);
    RUN_TEST(json_set_removes_a_key_when_the_value_is_nil);
    RUN_TEST(json_set_writes_a_string_array_when_the_value_is_a_table);
    RUN_TEST(json_set_refuses_a_non_string_in_an_array_naming_its_position);
    RUN_TEST(json_parse_reads_a_plugins_own_data_file);
    RUN_TEST(json_parse_names_where_the_json_stops);
    RUN_TEST(json_parse_reads_what_parse_now_refuses);
    RUN_TEST(parse_reads_toml_through_the_config_table);
    RUN_TEST(parse_merges_a_manifest_and_leaves_any_other_toml_as_written);
    RUN_TEST(parse_refuses_a_wrong_section_of_a_manifest);
    RUN_TEST(a_cached_manifest_keeps_its_sections);
    RUN_TEST(parse_refuses_an_executable_config_format);
    RUN_TEST(the_library_environment_has_no_registration_functions);
    RUN_TEST(the_library_environment_has_no_verbs);
    RUN_TEST(the_library_environment_keeps_the_base_globals);
    RUN_TEST(an_older_library_environments_raiser_survives_a_newer_one_being_built);
    RUN_TEST(provision_refuses_an_unknown_key_by_name);
    RUN_TEST(provision_refuses_a_missing_sha256);
    RUN_TEST(provision_refuses_a_literal_header_value);
    RUN_TEST(provision_refuses_a_header_naming_an_undeclared_variable);
    RUN_TEST(provision_refuses_a_header_format_with_two_specifiers);
    RUN_TEST(provision_reads_its_fields_raw);
    RUN_TEST(a_root_handle_refuses_a_member_that_climbs_out);
    RUN_TEST(a_root_handle_refuses_a_batch_file);
    RUN_TEST(a_root_handle_does_not_guess_an_extension);
    RUN_TEST(a_root_handle_refuses_a_member_spelled_with_a_backslash);
    RUN_TEST(a_root_handle_is_absolute_from_a_relative_cache_directory);
    RUN_TEST(a_root_path_names_a_member_no_plugin_could_run);
    RUN_TEST(a_named_path_is_a_string_that_exec_still_refuses);
    RUN_TEST(a_root_tool_and_a_root_path_disagree_about_a_script);
    RUN_TEST(a_root_path_refuses_what_a_root_tool_refuses);
    RUN_TEST(a_root_path_refuses_a_member_that_is_not_there);
    RUN_TEST(a_root_path_names_a_batch_file_that_a_root_tool_refuses);
    RUN_TEST(provision_is_refused_while_generating);
    RUN_TEST(an_artifact_names_a_pinned_file_it_did_not_unpack);
    RUN_TEST(artifact_refuses_a_missing_sha256);
    RUN_TEST(a_committed_write_is_refused_outside_a_resolve_run);
    RUN_TEST(an_ordinary_write_is_unaffected_by_the_resolve_gate);
    RUN_TEST(pin_is_refused_outside_a_resolve_run);
    RUN_TEST(pin_refuses_a_sha256_and_says_where_to_take_it);
    RUN_TEST(pin_is_not_installed_without_being_declared);
    RUN_TEST(artifact_refuses_an_unknown_key_by_name);
    RUN_TEST(artifact_is_not_installed_without_being_declared);
    RUN_TEST(a_root_dir_names_a_directory);
    RUN_TEST(a_root_dir_and_a_root_path_refuse_each_others_shape);
    RUN_TEST(a_root_dir_refuses_a_member_that_climbs_out);
    RUN_TEST(write_puts_a_file_in_the_derived_directory);
    RUN_TEST(write_returns_the_path_it_wrote);
    RUN_TEST(write_creates_a_subdirectory_for_a_nested_path);
    RUN_TEST(write_refuses_a_path_that_climbs_out);
    RUN_TEST(write_refuses_a_path_with_a_backslash);
    RUN_TEST(write_refuses_a_path_with_a_control_character);
    RUN_TEST(write_refuses_a_bare_dot_path);
    RUN_TEST(write_refuses_a_path_ending_in_a_separator_and_creates_nothing);
    RUN_TEST(write_refuses_a_missing_path_or_text);
    RUN_TEST(write_is_not_installed_without_being_declared);
    RUN_TEST(built_runs_what_the_build_produced_with_its_argv_intact);
    RUN_TEST(built_names_its_program_when_check_raises);
    RUN_TEST(built_refuses_a_path_that_climbs_out);
    RUN_TEST(built_refuses_an_absolute_path);
    RUN_TEST(built_refuses_a_backslash);
    RUN_TEST(built_refuses_an_empty_or_dot_segment);
    RUN_TEST(built_refuses_a_control_character);
    RUN_TEST(built_names_a_missing_file);
    RUN_TEST(built_refuses_a_batch_file);
    RUN_TEST(built_refuses_a_directory);
#ifndef _WIN32
    RUN_TEST(built_refuses_a_link_that_leads_out_of_the_derived_directory);
#endif
    RUN_TEST(built_outside_a_task_or_publish_callback_is_refused);
    RUN_TEST(built_is_refused_in_a_process_free_callback);
    RUN_TEST(built_is_refused_while_a_chunk_loads);
    RUN_TEST(built_is_refused_while_generating);
    RUN_TEST(built_is_not_installed_without_being_declared);
    GREATEST_MAIN_END();
}
