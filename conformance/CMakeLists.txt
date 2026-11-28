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
  else()
    target_link_options(${target} PRIVATE "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/plugin/${exports}.map"
                        "LINKER:--exclude-libs,ALL" "LINKER:--no-undefined")
  endif()
endfunction()

sixteen_conformance_plugin(sixteen_conformance sixteen-conformance CONF_BROKEN_NONE exports)

# Each variant breaks one rule; its CTest expects exactly these SPEC sections to fail, and warnings in the fourth
# field (SPEC 3.2: a block-size dependence is a warning).
set(SIXTEEN_BROKEN_VARIANTS
    "block-size|CONF_BROKEN_BLOCK_SIZE||3.2"
    "state|CONF_BROKEN_STATE|7.1"
    "dirty|CONF_BROKEN_DIRTY|9.1"
    "id-release|CONF_BROKEN_ID_RELEASE|4.4"
    "wildcard|CONF_BROKEN_WILDCARD|4.5"
    "transport|CONF_BROKEN_TRANSPORT|5"
    "sleep|CONF_BROKEN_SLEEP|11.1"
    "remote|CONF_BROKEN_REMOTE|6.2"
    "get-value|CONF_BROKEN_GET_VALUE|7.2"
    "preset|CONF_BROKEN_PRESET|8.1"
    "knobs|CONF_BROKEN_KNOBS|6.3"
    "choke|CONF_BROKEN_CHOKE|4.4,4.5"
    "choke-release|CONF_BROKEN_CHOKE_RELEASE|4.4,4.5"
    "echo|CONF_GOOD_ECHO|"
    "v1-paint|CONF_BROKEN_V1_PAINT|9.2")
set(SIXTEEN_BROKEN_TARGETS "")
foreach(variant IN LISTS SIXTEEN_BROKEN_VARIANTS)
  string(REPLACE "|" ";" fields "${variant}")
  list(GET fields 0 name)
  list(GET fields 1 define)
  string(REPLACE "-" "_" cname "${name}")
  sixteen_conformance_plugin(sixteen_conformance_broken_${cname} sixteen-conformance-broken-${name} ${define} exports)
  list(APPEND SIXTEEN_BROKEN_TARGETS sixteen_conformance_broken_${cname})
endforeach()
# Breaks SPEC 1.2 (one exported symbol): only sixteen-check --unit sees it.
sixteen_conformance_plugin(sixteen_conformance_broken_export sixteen-conformance-broken-export CONF_BROKEN_EXPORT
                           exports-broken)

# ---- The host core and sixteen-check ---------------------------------------------------------------------------
add_library(sixteen_kit_host STATIC host/kit_host.cpp)
target_include_directories(sixteen_kit_host PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/host)
target_link_libraries(sixteen_kit_host PUBLIC sixteen_conformance_api Threads::Threads ${CMAKE_DL_LIBS})
target_compile_options(sixteen_kit_host PRIVATE ${SIXTEEN_WARNINGS})

add_executable(sixteen-check check/main.cpp check/render.cpp check/groups.cpp check/elf_check.cpp)
target_link_libraries(sixteen-check PRIVATE sixteen_kit_host)
target_compile_options(sixteen-check PRIVATE ${SIXTEEN_WARNINGS})

# ---- Self-tests --------------------------------------------------------------------------------------------------
add_executable(sixteen-bad-host tests/bad_host.cpp)
target_link_libraries(sixteen-bad-host PRIVATE sixteen_kit_host)
target_compile_options(sixteen-bad-host PRIVATE ${SIXTEEN_WARNINGS})

add_executable(sixteen-kit-unit-tests tests/unit_tests.cpp check/elf_check.cpp)
target_link_libraries(sixteen-kit-unit-tests PRIVATE sixteen_kit_host)
target_compile_options(sixteen-kit-unit-tests PRIVATE ${SIXTEEN_WARNINGS})

set(SIXTEEN_CHECK_JOBS 3 CACHE STRING "Check processes sixteen-check runs at once in the self-tests")
set(SIXTEEN_CHECK_ARGS -j ${SIXTEEN_CHECK_JOBS})
if(CMAKE_CROSSCOMPILING)
  list(APPEND SIXTEEN_CHECK_ARGS --unit --timeout 1800)
endif()

add_test(NAME kit-unit-tests COMMAND sixteen-kit-unit-tests)
# The checker passes the strict plug-in, and the plug-in reports no host violations by the checker.
add_test(NAME check-strict-plugin COMMAND sixteen-check ${SIXTEEN_CHECK_ARGS} --expect-fail ""
         $<TARGET_FILE:sixteen_conformance>)
add_test(NAME check-strict-plugin-no-fork COMMAND sixteen-check --no-fork --expect-fail ""
         $<TARGET_FILE:sixteen_conformance>)
# Each broken plug-in fails exactly its sections.
foreach(variant IN LISTS SIXTEEN_BROKEN_VARIANTS)
  string(REPLACE "|" ";" fields "${variant}")
  list(GET fields 0 name)
  list(GET fields 2 sections)
  list(LENGTH fields count)
  set(warnings "")
  if(count GREATER 3)
    list(GET fields 3 warnings)
  endif()
  string(REPLACE "-" "_" cname "${name}")
  add_test(NAME check-broken-${name} COMMAND sixteen-check ${SIXTEEN_CHECK_ARGS} --expect-fail "${sections}"
           --expect-warn "${warnings}" $<TARGET_FILE:sixteen_conformance_broken_${cname}>)
endforeach()
if(CMAKE_CROSSCOMPILING)
  # Only the unit's binary checks see these: one export too many (SPEC 1.2), and code built for VFPv4 (SPEC 1.3).
  add_test(NAME check-broken-export COMMAND sixteen-check ${SIXTEEN_CHECK_ARGS} --expect-fail 1.2
           $<TARGET_FILE:sixteen_conformance_broken_export>)
  sixteen_conformance_plugin(sixteen_conformance_broken_vfpv4 sixteen-conformance-broken-vfpv4 CONF_BROKEN_NONE exports)
  target_compile_options(sixteen_conformance_broken_vfpv4 PRIVATE -mfpu=neon-vfpv4)
  add_test(NAME check-broken-vfpv4 COMMAND sixteen-check ${SIXTEEN_CHECK_ARGS} --expect-fail 1.3
           $<TARGET_FILE:sixteen_conformance_broken_vfpv4>)
endif()
# Each broken host mode shows up in the strict plug-in's report; "good" shows nothing.
set(SIXTEEN_BAD_HOST_MODES good init-twice deinit-live no-deinit process-main activate-audio no-start
    deactivate-processing held-note activate-args big-block unsorted midi-to-clap clap-to-midi no-transport
    transport-event-only transport-flags steady-time-backwards wildcard-partial latency-not-read restart-ignored
    param-mod-unmodulatable gesture flush-main-active render-after-close render-unrequested canvas-size v1-with-v2
    input-after-close destroy-open unnamed-preset touch-outside foreign-preset input-not-silent velocity note-id-reused
    off-unknown-id no-host-extensions)
foreach(mode IN LISTS SIXTEEN_BAD_HOST_MODES)
  add_test(NAME bad-host-${mode} COMMAND sixteen-bad-host $<TARGET_FILE:sixteen_conformance> ${mode})
endforeach()
