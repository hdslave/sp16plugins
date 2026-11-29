# SPDX-License-Identifier: MIT
#
# The SIXTEEN conformance kit: the strict plug-in, the sixteen-check host, and their self-tests.

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  set(SIXTEEN_WARNINGS -Wall -Wextra -Wno-unused-parameter)
endif()

add_library(sixteen_conformance_api INTERFACE)
target_include_directories(sixteen_conformance_api INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(sixteen_conformance_api INTERFACE sixteen_headers sixteen_clap_headers)

find_package(Threads REQUIRED)

# ---- The strict plug-in and its deliberately broken variants ----------------------------------------------------
#
# sixteen_conformance_plugin(<target> <file name> <CONF_BROKEN value> <export list>)
function(sixteen_conformance_plugin target output broken exports)
  add_library(${target} MODULE plugin/conformance_plugin.cpp)
  target_link_libraries(${target} PRIVATE sixteen_conformance_api Threads::Threads)
  target_compile_definitions(${target} PRIVATE CONF_BROKEN=${broken})
  target_compile_options(${target} PRIVATE ${SIXTEEN_WARNINGS})
  set_target_properties(${target} PROPERTIES PREFIX "" SUFFIX ".clap" OUTPUT_NAME ${output}
                        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  if(APPLE)
    target_link_options(${target} PRIVATE "LINKER:-exported_symbols_list,${CMAKE_CURRENT_SOURCE_DIR}/plugin/${exports}.exp")
  elseif(exports STREQUAL "none")
    # Exports nothing, and links with a symbol no library defines (CONF_BROKEN_ELF).
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/exports-none.map "{ local: *; };\n")
    target_link_options(${target} PRIVATE "LINKER:--version-script=${CMAKE_CURRENT_BINARY_DIR}/exports-none.map")
  else()
    target_link_options(${target} PRIVATE "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/plugin/${exports}.map"
                        "LINKER:--exclude-libs,ALL" "LINKER:--no-undefined" "LINKER:--as-needed")
  endif()
endfunction()

sixteen_conformance_plugin(sixteen_conformance sixteen-conformance CONF_BROKEN_NONE exports)

# Each variant breaks one rule (or, CONF_GOOD_*, does what the SPEC allows but few plug-ins do). Its CTest expects
# exactly the failing sections, at least the sections with warnings, the extra sixteen-check arguments (commas for
# spaces), and an output pattern that must not appear.
set(SIXTEEN_BROKEN_VARIANTS
    "block-size|CONF_BROKEN_BLOCK_SIZE|3.2"
    "state|CONF_BROKEN_STATE|7.1||--only,state"
    "random-state|CONF_BROKEN_RANDOM_STATE|7.1||--only,state"
    "flush-ignored|CONF_BROKEN_FLUSH_IGNORED||6.6|--only,state|sounds the same: bit-identical"
    "dirty|CONF_BROKEN_DIRTY|9.1||--only,screen"
    "dirty-outside|CONF_BROKEN_DIRTY_OUTSIDE|9.1||--only,screen"
    "dirty-full|CONF_BROKEN_DIRTY_FULL|9.1||--only,screen"
    "flush-out|CONF_BROKEN_FLUSH_OUT|6.7|6.7|--only,screen"
    "id-release|CONF_BROKEN_ID_RELEASE|4.4"
    "wildcard|CONF_BROKEN_WILDCARD|4.5"
    "ignore-off|CONF_BROKEN_IGNORE_OFF|4.4,4.5|4.3|--only,notes"
    "choke|CONF_BROKEN_CHOKE|4.4,4.5"
    "choke-release|CONF_BROKEN_CHOKE_RELEASE|4.4,4.5"
    "echo|CONF_GOOD_ECHO|"
    "transport|CONF_BROKEN_TRANSPORT|5"
    "sleep|CONF_BROKEN_SLEEP|11.6"
    "wake|CONF_BROKEN_WAKE|11.6|11.6|--only,sleep"
    "remote|CONF_BROKEN_REMOTE|6.2"
    "get-value|CONF_BROKEN_GET_VALUE|7.2"
    "preset|CONF_BROKEN_PRESET|8.1"
    "preset-error|CONF_BROKEN_PRESET_ERROR|8.1||--only,presets"
    "knobs|CONF_BROKEN_KNOBS|6.3"
    "v1-paint|CONF_BROKEN_V1_PAINT|9.2"
    "shared|CONF_BROKEN_SHARED|3.7||--only,basics"
    "host-null|CONF_BROKEN_HOST_NULL|14.2||--only,basics"
    "exit|CONF_BROKEN_EXIT|8.1,10.1||--only,presets"
    "allowed|CONF_GOOD_ALLOWED||9.4"
    "host-paths|CONF_GOOD_HOST_PATHS|")
foreach(variant IN LISTS SIXTEEN_BROKEN_VARIANTS)
  string(REPLACE "|" ";" fields "${variant}")
  list(GET fields 0 name)
  list(GET fields 1 define)
  string(REPLACE "-" "_" cname "${name}")
  sixteen_conformance_plugin(sixteen_conformance_broken_${cname} sixteen-conformance-broken-${name} ${define} exports)
endforeach()

# ---- The host core and sixteen-check ---------------------------------------------------------------------------
add_library(sixteen_kit_host STATIC host/kit_host.cpp)
target_include_directories(sixteen_kit_host PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/host)
target_link_libraries(sixteen_kit_host PUBLIC sixteen_conformance_api Threads::Threads ${CMAKE_DL_LIBS})
target_compile_options(sixteen_kit_host PRIVATE ${SIXTEEN_WARNINGS})

add_executable(sixteen-check check/main.cpp check/render.cpp check/groups.cpp check/elf_check.cpp check/zip_check.cpp)
target_link_libraries(sixteen-check PRIVATE sixteen_kit_host)
target_compile_options(sixteen-check PRIVATE ${SIXTEEN_WARNINGS})

# ---- Self-tests --------------------------------------------------------------------------------------------------
add_executable(sixteen-bad-host tests/bad_host.cpp)
target_link_libraries(sixteen-bad-host PRIVATE sixteen_kit_host)
target_compile_options(sixteen-bad-host PRIVATE ${SIXTEEN_WARNINGS})

add_executable(sixteen-kit-unit-tests tests/unit_tests.cpp check/elf_check.cpp check/zip_check.cpp)
target_link_libraries(sixteen-kit-unit-tests PRIVATE sixteen_kit_host)
target_compile_options(sixteen-kit-unit-tests PRIVATE ${SIXTEEN_WARNINGS})

set(SIXTEEN_CHECK_JOBS 3 CACHE STRING "Check processes sixteen-check runs at once in the self-tests")
set(SIXTEEN_CHECK_ARGS -j ${SIXTEEN_CHECK_JOBS})
set(SIXTEEN_HANG_TIMEOUT 5) # seconds for the check that hangs on purpose
if(CMAKE_CROSSCOMPILING)
  list(APPEND SIXTEEN_CHECK_ARGS --unit --timeout 1800)
  set(SIXTEEN_HANG_TIMEOUT 60)
endif()

add_test(NAME kit-unit-tests COMMAND sixteen-kit-unit-tests)
# The checker passes the strict plug-in, and the plug-in reports no host violations by the checker.
add_test(NAME check-strict-plugin COMMAND sixteen-check ${SIXTEEN_CHECK_ARGS} --expect-fail ""
         $<TARGET_FILE:sixteen_conformance>)
add_test(NAME check-strict-plugin-no-fork COMMAND sixteen-check --no-fork --expect-fail ""
         $<TARGET_FILE:sixteen_conformance>)
# Each variant fails exactly its sections.
foreach(variant IN LISTS SIXTEEN_BROKEN_VARIANTS)
  string(REPLACE "|" ";" fields "${variant}")
  list(LENGTH fields count)
  list(GET fields 0 name)
  list(GET fields 2 sections)
  set(warnings "")
  set(args "")
  set(pattern "")
  if(count GREATER 3)
    list(GET fields 3 warnings)
  endif()
  if(count GREATER 4)
    list(GET fields 4 args)
    string(REPLACE "," ";" args "${args}")
  endif()
  if(count GREATER 5)
    list(GET fields 5 pattern)
  endif()
  string(REPLACE "-" "_" cname "${name}")
  add_test(NAME check-broken-${name} COMMAND sixteen-check ${SIXTEEN_CHECK_ARGS} ${args} --expect-fail "${sections}"
           --expect-warn "${warnings}" $<TARGET_FILE:sixteen_conformance_broken_${cname}>)
  if(pattern)
    set_tests_properties(check-broken-${name} PROPERTIES FAIL_REGULAR_EXPRESSION "${pattern}")
  endif()
endforeach()
# A plug-in that hangs fails the section being checked; one that crashes in clap_entry.deinit fails 10.1.
add_test(NAME check-broken-exit-hang COMMAND sixteen-check ${SIXTEEN_CHECK_ARGS} --only screen --timeout
         ${SIXTEEN_HANG_TIMEOUT} --expect-fail 9.1,10.1 $<TARGET_FILE:sixteen_conformance_broken_exit>)
# --plugin: a requested id the file lacks fails; --zip: a missing ZIP fails 2.5; --elf-only: only the binary rules.
add_test(NAME check-plugin-option COMMAND sixteen-check ${SIXTEEN_CHECK_ARGS} --only sleep --plugin
         org.sixteen.conformance.mono-fx --plugin org.sixteen.conformance.missing --expect-fail 1.1
         $<TARGET_FILE:sixteen_conformance>)
add_test(NAME check-zip-option COMMAND sixteen-check --zip no-such-release.zip --expect-fail 2.5)
if(CMAKE_CROSSCOMPILING)
  set(elf_only_fails "")
else()
  set(elf_only_fails 1.3) # a desktop build is no ARM ELF
endif()
add_test(NAME check-elf-only COMMAND sixteen-check --elf-only --expect-fail "${elf_only_fails}"
         $<TARGET_FILE:sixteen_conformance>)
if(CMAKE_CROSSCOMPILING)
  # Only the unit's binary checks see these: one export too many (SPEC 1.2), code built for VFPv4 (SPEC 1.3), and no
  # clap_entry with a symbol that has no version (1.2, 1.3).
  sixteen_conformance_plugin(sixteen_conformance_broken_export sixteen-conformance-broken-export CONF_BROKEN_EXPORT
                             exports-broken)
  add_test(NAME check-broken-export COMMAND sixteen-check ${SIXTEEN_CHECK_ARGS} --expect-fail 1.2
           $<TARGET_FILE:sixteen_conformance_broken_export>)
  sixteen_conformance_plugin(sixteen_conformance_broken_vfpv4 sixteen-conformance-broken-vfpv4 CONF_BROKEN_NONE exports)
  target_compile_options(sixteen_conformance_broken_vfpv4 PRIVATE -mfpu=neon-vfpv4)
  add_test(NAME check-broken-vfpv4 COMMAND sixteen-check ${SIXTEEN_CHECK_ARGS} --expect-fail 1.3
           $<TARGET_FILE:sixteen_conformance_broken_vfpv4>)
  sixteen_conformance_plugin(sixteen_conformance_broken_elf sixteen-conformance-broken-elf CONF_BROKEN_ELF none)
  add_test(NAME check-broken-elf COMMAND sixteen-check --elf-only --expect-fail 1.2,1.3
           $<TARGET_FILE:sixteen_conformance_broken_elf>)
  set_tests_properties(check-broken-elf PROPERTIES FAIL_REGULAR_EXPRESSION "PASS +1[.]2 +exports exactly one symbol")
endif()
# Each broken host mode shows up in the strict plug-in's report; "good" and the allowed modes show nothing.
set(SIXTEEN_BAD_HOST_MODES good init-twice deinit-live no-deinit process-main activate-audio no-start
    deactivate-processing held-note reset-after-stop activate-args big-block unsorted midi-to-clap clap-to-midi
    no-transport transport-event-only transport-no-header transport-flags steady-time-backwards wildcard-partial
    off-key-wildcard latency-not-read restart-ignored param-mod-unmodulatable gesture flush-main-active
    render-after-close render-unrequested canvas-not-preferred canvas-size v1-with-v2 input-after-close destroy-open
    unnamed-preset touch-outside foreign-preset input-not-silent velocity note-id-reused off-unknown-id
    no-host-extensions)
foreach(mode IN LISTS SIXTEEN_BAD_HOST_MODES)
  add_test(NAME bad-host-${mode} COMMAND sixteen-bad-host $<TARGET_FILE:sixteen_conformance> ${mode})
endforeach()
