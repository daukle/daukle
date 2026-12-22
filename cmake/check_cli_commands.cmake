# Runs the commands whose code lives only in the executable: since the cli
# command files stopped being part of daukle_core, no test_*.c can link them,
# and a mutation in any of them turned nothing red (D-125's residual).

if(NOT DEFINED DAUKLE OR NOT DEFINED SOURCE_DIR OR NOT DEFINED WORK_DIR)
    message(FATAL_ERROR
            "check_cli_commands: usage is -DDAUKLE=<daukle binary> -DSOURCE_DIR=<repository> "
            "-DWORK_DIR=<scratch directory> -P cmake/check_cli_commands.cmake")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(ENV{DAUKLE_CACHE_DIR} "${WORK_DIR}/cache")

function(run_daukle directory expected_status output_variable)
    execute_process(COMMAND "${DAUKLE}" ${ARGN}
                    WORKING_DIRECTORY "${directory}"
                    OUTPUT_VARIABLE printed
                    ERROR_VARIABLE printed_error
                    RESULT_VARIABLE status)
    if(NOT status EQUAL expected_status)
        message(FATAL_ERROR "check_cli_commands: daukle ${ARGN} exited ${status}, expected "
                            "${expected_status}\n${printed}${printed_error}")
    endif()
    set(${output_variable} "${printed}${printed_error}" PARENT_SCOPE)
endfunction()

function(expect_text haystack needle what)
    string(FIND "${haystack}" "${needle}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "check_cli_commands: ${what} does not carry \"${needle}\":\n${haystack}")
    endif()
endfunction()

set(project_dir "${WORK_DIR}/project")
file(COPY "${SOURCE_DIR}/test/fixtures/modules-reach-generate/" DESTINATION "${project_dir}")

run_daukle("${project_dir}" 0 printed tasks)
expect_text("${printed}" "daukle: 1 task" "daukle tasks")
expect_text("${printed}" "stub:list" "daukle tasks")

run_daukle("${project_dir}" 0 printed config print)
expect_text("${printed}" "\"forebay/modules\"" "daukle config print")
expect_text("${printed}" "\"flavor\"" "daukle config print")
expect_text("${printed}" "daukle: plugins" "daukle config print")
expect_text("${printed}" "uses write" "daukle config print")

run_daukle("${project_dir}" 0 printed plugin update)
expect_text("${printed}" "daukle: no plugin here has a cache to clear" "daukle plugin update")

# A published plugin is a tar, and a [plugins] path may name one, so this is
# the whole module path end to end: a real archive, one config print row per
# module, and plugin update taking the label that row shows (D-139).
set(tarred_dir "${WORK_DIR}/tarred")
set(tar_source "${WORK_DIR}/tarred-source")
file(COPY "${SOURCE_DIR}/test/fixtures/plugin-modules/plugins/plugin.lua" DESTINATION "${tar_source}")
file(COPY "${SOURCE_DIR}/test/fixtures/plugin-modules/plugins/modules/deps.lua"
     DESTINATION "${tar_source}/modules")
file(MAKE_DIRECTORY "${tarred_dir}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${tarred_dir}/modular.tar" --format=gnutar
                        plugin.lua modules/deps.lua
                WORKING_DIRECTORY "${tar_source}"
                RESULT_VARIABLE tar_status)
if(NOT tar_status EQUAL 0)
    message(FATAL_ERROR "check_cli_commands: could not build the plugin tar")
endif()

function(write_tarred_manifest modules)
    file(WRITE "${tarred_dir}/daukle.toml"
         "schema = 1\n"
         "project = \"forebay/tarred\"\n"
         "version = \"1.0.0\"\n"
         "\n"
         "[modules]\n"
         "\n"
         "[plugins]\n"
         "modular = { path = \"./modular.tar\", modules = ${modules} }\n")
endfunction()

write_tarred_manifest("[\"main\", \"deps\"]")
run_daukle("${tarred_dir}" 0 printed config print)
string(REGEX MATCH "  modular: [^\n]*" main_row "${printed}")
string(REGEX MATCH "  modular/deps: [^\n]*" deps_row "${printed}")
expect_text("${main_row}" "uses write" "config print's row for the main chunk")
expect_text("${deps_row}" "uses region" "config print's row for the deps module")

run_daukle("${tarred_dir}" 0 printed plugin update modular/deps)
expect_text("${printed}" "daukle: plugin \"modular/deps\" has no fetched artifact to clear"
            "daukle plugin update of a module row")
run_daukle("${tarred_dir}" 1 printed plugin update modular/absent)
expect_text("${printed}" "no plugin named \"modular/absent\"" "daukle plugin update of no module")

write_tarred_manifest("[\"nope\"]")
run_daukle("${tarred_dir}" 1 printed config print)
expect_text("${printed}" "plugin \"modular\": there is no module \"nope\": the plugin's modules are deps"
            "a missing module in a tar")

function(expect_no_text haystack needle what)
    string(FIND "${haystack}" "${needle}" found)
    if(NOT found EQUAL -1)
        message(FATAL_ERROR "check_cli_commands: ${what} carries \"${needle}\":\n${haystack}")
    endif()
endfunction()

run_daukle("${project_dir}" 0 printed config print)
expect_no_text("${printed}" "daukle: sections" "config print of a manifest without a section")

set(sections_dir "${WORK_DIR}/sections")
file(COPY "${SOURCE_DIR}/test/fixtures/plugin-host-sections/" DESTINATION "${sections_dir}")
run_daukle("${sections_dir}" 0 printed config print --on "windows x86_64")
expect_text("${printed}" "\"seen\":\t\"windows\"" "config print --on windows")
expect_text("${printed}" "\"host\":\t\"windows x86_64\"" "daukle.host under config print --on windows")
expect_text("${printed}" "daukle: sections, for windows x86_64\n  toolchains.probe: on windows\n"
            "config print --on windows")
expect_text("${printed}" "  toolchains.probe.scripts: on windows (not: on linux, macos)\n"
            "config print --on windows")
run_daukle("${sections_dir}" 0 printed config print --on "linux aarch64")
expect_text("${printed}" "\"seen\":\t\"shared\"" "config print --on linux")
expect_text("${printed}" "\"host\":\t\"linux aarch64\"" "daukle.host under config print --on linux")
expect_text("${printed}" "  toolchains.probe: nothing (not: on windows)\n" "config print --on linux")
expect_text("${printed}" "  toolchains.probe.scripts: on linux, macos (not: on windows)\n"
            "config print --on linux")
run_daukle("${sections_dir}" 2 printed config print --on windos)
expect_text("${printed}" "--on: \"windos\" is not a system" "config print --on a host that is none")
run_daukle("${sections_dir}" 2 printed tasks --on windows)
expect_text("${printed}" "--on is an option of \"config print\" alone" "--on given to tasks")

set(suspect_dir "${WORK_DIR}/suspect")
file(MAKE_DIRECTORY "${suspect_dir}")
file(WRITE "${suspect_dir}/daukle.toml"
     "schema = 1\nproject = \"forebay/suspect\"\nversion = \"1.0.0\"\n[modules]\n"
     "[toolchains.stub]\non-windows.flag = \"x\"\n")
run_daukle("${suspect_dir}" 0 printed config print)
string(REGEX MATCHALL "\"on-windows\" in toolchains.stub is kept as a key of that name" told "${printed}")
list(LENGTH told told_count)
if(NOT told_count EQUAL 1)
    message(FATAL_ERROR "check_cli_commands: a dashed section was told of ${told_count} times:\n${printed}")
endif()

set(sectioned_pin_dir "${WORK_DIR}/sectioned-pin")
file(MAKE_DIRECTORY "${sectioned_pin_dir}")
file(WRITE "${sectioned_pin_dir}/daukle.toml"
     "schema = 1\nproject = \"forebay/pin\"\nversion = \"1.0.0\"\n[modules]\n[plugins]\n"
     "\"on windows\".stub = \"./stub.lua\"\n")
run_daukle("${sectioned_pin_dir}" 1 printed plugin update)
expect_text("${printed}" "\"on windows\" in plugins: a section may stand only in" "plugin update")

set(migrate_dir "${WORK_DIR}/migrate")
file(MAKE_DIRECTORY "${migrate_dir}")
unset(ENV{DAUKLE_CATALOGS})
run_daukle("${migrate_dir}" 1 printed migrate)
expect_text("${printed}" "DAUKLE_CATALOGS" "daukle migrate with no catalog")
run_daukle("${migrate_dir}" 1 printed migrate --done)
expect_text("${printed}" "no unfinished migration" "daukle migrate --done with nothing to finish")
run_daukle("${project_dir}" 2 printed tasks --catalog x)
expect_text("${printed}" "--catalog" "a migrate option given to tasks")
run_daukle("${project_dir}" 2 printed tasks --report r.json)
expect_text("${printed}" "--report" "a migrate option given to tasks")

set(compare_dir "${WORK_DIR}/compare")
file(MAKE_DIRECTORY "${compare_dir}/one" "${compare_dir}/two")
file(WRITE "${compare_dir}/one/a.txt" "a\n")
file(WRITE "${compare_dir}/one/b.txt" "b\n")
file(WRITE "${compare_dir}/two/a.txt" "a\n")
file(WRITE "${compare_dir}/two/c.txt" "c\n")
foreach(side one two)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${compare_dir}/${side}.zip" --format=zip
                            a.txt
                    WORKING_DIRECTORY "${compare_dir}/${side}")
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${compare_dir}/other.zip" --format=zip
                        a.txt c.txt
                WORKING_DIRECTORY "${compare_dir}/two")

run_daukle("${compare_dir}" 0 printed compare one/a.txt two/a.txt)
run_daukle("${compare_dir}" 3 printed compare one/a.txt one/b.txt)
expect_text("${printed}" "bytes: the old sha256 is" "daukle compare of two different files")
run_daukle("${compare_dir}" 0 printed compare one.zip two.zip --as archive)
run_daukle("${compare_dir}" 3 printed compare one.zip other.zip --as archive --json)
expect_text("${printed}" "\"member\":\"c.txt\"" "daukle compare --json of two archives")
expect_text("${printed}" "\"kind\":\"only-new\"" "daukle compare --json of two archives")
run_daukle("${compare_dir}" 0 printed compare "${compare_dir}/one.zip" "${compare_dir}/two.zip" --as archive)
run_daukle("${compare_dir}" 1 printed compare one/a.txt absent.txt)
run_daukle("${compare_dir}" 1 printed compare one two)
expect_text("${printed}" "is not a file" "daukle compare of two directories")
run_daukle("${compare_dir}" 2 printed compare one/a.txt two/a.txt --as tree)
expect_text("${printed}" "\"tree\"" "daukle compare with an unknown --as")
run_daukle("${project_dir}" 2 printed tasks --json)
expect_text("${printed}" "--json" "a compare option given to tasks")

execute_process(COMMAND "${DAUKLE}" --version OUTPUT_VARIABLE version_line)
string(REGEX MATCH "[0-9][^\n\r ]*" self_version "${version_line}")
file(READ "${SOURCE_DIR}/wrapper/wrapper.template.toml" pin_source)
string(REGEX REPLACE "\nversion = \"[^\"]*\"" "\nversion = \"${self_version}\"" own_pin "${pin_source}")
string(REGEX REPLACE "\nversion = \"[^\"]*\"" "\nversion = \"0.0.1-other\"" other_pin "${pin_source}")
file(WRITE "${WORK_DIR}/own-pin.toml" "${own_pin}")
file(WRITE "${WORK_DIR}/other-pin.toml" "${other_pin}")

function(expect_same_bytes actual expected what)
    file(SHA256 "${actual}" actual_digest)
    file(SHA256 "${expected}" expected_digest)
    if(NOT actual_digest STREQUAL expected_digest)
        message(FATAL_ERROR "check_cli_commands: ${what} is not byte for byte ${expected}")
    endif()
endfunction()

function(expect_absent path what)
    if(EXISTS "${path}")
        message(FATAL_ERROR "check_cli_commands: ${what} wrote ${path}")
    endif()
endfunction()

set(WRAPPER_FILES daukle daukle.ps1 .daukle/wrapper.toml)
set(ENV{DAUKLE_WRAPPER_PIN} "${WORK_DIR}/own-pin.toml")

set(init_dir "${WORK_DIR}/init-empty")
file(MAKE_DIRECTORY "${init_dir}")
run_daukle("${init_dir}" 0 printed init)
expect_text("${printed}" "wrote daukle.toml" "init in an empty directory")
expect_text("${printed}" "wrote .daukle/wrapper.toml" "init in an empty directory")
expect_same_bytes("${init_dir}/daukle" "${SOURCE_DIR}/wrapper/daukle" "the POSIX script init wrote")
expect_same_bytes("${init_dir}/daukle.ps1" "${SOURCE_DIR}/wrapper/daukle.ps1" "the PowerShell script init wrote")
expect_same_bytes("${init_dir}/.daukle/wrapper.toml" "${WORK_DIR}/own-pin.toml" "the pin init wrote")
if(CMAKE_HOST_UNIX)
    execute_process(COMMAND test -x "${init_dir}/daukle" RESULT_VARIABLE not_executable)
    if(NOT not_executable EQUAL 0)
        message(FATAL_ERROR "check_cli_commands: init wrote ${init_dir}/daukle without its mode")
    endif()
endif()

set(init_dir "${WORK_DIR}/init-wrapper-present")
file(MAKE_DIRECTORY "${init_dir}/.daukle")
foreach(name ${WRAPPER_FILES})
    file(WRITE "${init_dir}/${name}" "kept ${name}\n")
endforeach()
run_daukle("${init_dir}" 0 printed init)
expect_text("${printed}" "wrote daukle.toml" "init beside a whole wrapper")
expect_text("${printed}" "wrapper update" "init beside a whole wrapper")
foreach(name ${WRAPPER_FILES})
    file(READ "${init_dir}/${name}" kept)
    if(NOT kept STREQUAL "kept ${name}\n")
        message(FATAL_ERROR "check_cli_commands: init rewrote ${name} beside a whole wrapper")
    endif()
endforeach()

set(init_dir "${WORK_DIR}/init-part-present")
file(MAKE_DIRECTORY "${init_dir}")
file(WRITE "${init_dir}/daukle.ps1" "kept\n")
run_daukle("${init_dir}" 0 printed init)
expect_text("${printed}" "part of the wrapper is already here" "init beside part of a wrapper")
expect_absent("${init_dir}/daukle" "init beside part of a wrapper")
expect_absent("${init_dir}/.daukle/wrapper.toml" "init beside part of a wrapper")

if(CMAKE_HOST_UNIX)
    set(init_dir "${WORK_DIR}/init-unreadable")
    file(MAKE_DIRECTORY "${init_dir}")
    file(WRITE "${init_dir}/daukle" "kept\n")
    execute_process(COMMAND chmod 000 "${init_dir}/daukle")
    run_daukle("${init_dir}" 0 printed init)
    expect_text("${printed}" "part of the wrapper is already here" "init beside an unreadable script")
    # Before the check: EXISTS asks whether the file is readable, not whether it is there.
    execute_process(COMMAND chmod 644 "${init_dir}/daukle")
    if(NOT EXISTS "${init_dir}/daukle")
        message(FATAL_ERROR "check_cli_commands: init removed an unreadable daukle it did not write")
    endif()
    file(READ "${init_dir}/daukle" kept)
    if(NOT kept STREQUAL "kept\n")
        message(FATAL_ERROR "check_cli_commands: init rewrote an unreadable daukle")
    endif()
endif()

set(init_dir "${WORK_DIR}/init-all-present")
file(MAKE_DIRECTORY "${init_dir}/.daukle")
foreach(name ${WRAPPER_FILES} daukle.toml)
    file(WRITE "${init_dir}/${name}" "kept\n")
endforeach()
run_daukle("${init_dir}" 2 printed init)
foreach(name ${WRAPPER_FILES} daukle.toml)
    file(READ "${init_dir}/${name}" kept)
    if(NOT kept STREQUAL "kept\n")
        message(FATAL_ERROR "check_cli_commands: init rewrote ${name} when everything was there")
    endif()
endforeach()

set(ENV{DAUKLE_WRAPPER_PIN} "${WORK_DIR}/other-pin.toml")
set(init_dir "${WORK_DIR}/init-other-version")
file(MAKE_DIRECTORY "${init_dir}")
run_daukle("${init_dir}" 3 printed init)
expect_text("${printed}" "pins daukle \"0.0.1-other\" but this is daukle ${self_version}"
            "init with another version's pin")
expect_text("${printed}" "other-pin.toml" "init with another version's pin")
foreach(name ${WRAPPER_FILES})
    expect_absent("${init_dir}/${name}" "init with another version's pin")
endforeach()

unset(ENV{DAUKLE_WRAPPER_PIN})
get_filename_component(daukle_directory "${DAUKLE}" DIRECTORY)
if(EXISTS "${daukle_directory}/wrapper.toml" OR EXISTS "${daukle_directory}/../share/daukle/wrapper.toml")
    message(FATAL_ERROR "check_cli_commands: a wrapper.toml sits where init looks beside "
                        "${DAUKLE}, so the no-pin case cannot be tested")
endif()
set(init_dir "${WORK_DIR}/init-no-pin")
file(MAKE_DIRECTORY "${init_dir}")
run_daukle("${init_dir}" 3 printed init)
expect_text("${printed}" "wrote daukle.toml" "init with no pin")
expect_text("${printed}" "share/daukle/wrapper.toml" "init with no pin")
foreach(name ${WRAPPER_FILES})
    expect_absent("${init_dir}/${name}" "init with no pin")
endforeach()

set(memory_dir "${WORK_DIR}/memory")
file(COPY "${SOURCE_DIR}/test/fixtures/lua-limit-memory/" DESTINATION "${memory_dir}")
run_daukle("${memory_dir}" 1 printed config print --lua-memory-limit 2000000)
expect_text("${printed}" "not enough memory" "a run past its Lua memory limit")
expect_text("${printed}" "the Lua memory limit of 2000000 bytes was reached; raise it with --lua-memory-limit"
            "a run past its Lua memory limit")

message(STATUS "check_cli_commands: tasks, config print, plugin update, migrate, init and the memory limit all ran")
