# SPDX-License-Identifier: MIT
#
# The sp16plugins conformance kit: the strict plug-in, the sp16plugins-check host, and their self-tests.

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  set(SP16PLUGINS_WARNINGS -Wall -Wextra -Wno-unused-parameter)
endif()

add_library(sp16plugins_conformance_api INTERFACE)
target_include_directories(sp16plugins_conformance_api INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(sp16plugins_conformance_api INTERFACE sp16plugins_headers sp16plugins_clap_headers)

find_package(Threads REQUIRED)

# ---- The strict plug-in and its deliberately broken variants ----------------------------------------------------
#
# sp16plugins_conformance_plugin(<target> <file name> <CONF_BROKEN value> <export list>)
function(sp16plugins_conformance_plugin target output broken exports)
  add_library(${target} MODULE plugin/conformance_plugin.cpp)
  target_link_libraries(${target} PRIVATE sp16plugins_conformance_api Threads::Threads)
  target_compile_definitions(${target} PRIVATE CONF_BROKEN=${broken})
  target_compile_options(${target} PRIVATE ${SP16PLUGINS_WARNINGS})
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

sp16plugins_conformance_plugin(sp16plugins_conformance sp16plugins-conformance CONF_BROKEN_NONE exports)

# Each variant breaks one rule (or, CONF_GOOD_*, does what the SPEC allows but few plug-ins do). Its CTest expects
# exactly the failing sections, at least the sections with warnings, the extra sp16plugins-check arguments (commas for
# spaces), and an output pattern that must not appear.
set(SP16PLUGINS_BROKEN_VARIANTS
    "block-size|CONF_BROKEN_BLOCK_SIZE|3.2"
    "state|CONF_BROKEN_STATE|7.1||--only,state"
    "random-state|CONF_BROKEN_RANDOM_STATE|7.1||--only,state"
    "flush-ignored|CONF_BROKEN_FLUSH_IGNORED||6.6|--only,state|sounds the same: bit-identical"
    "dirty|CONF_BROKEN_DIRTY|9.1||--only,screen"
    "dirty-outside|CONF_BROKEN_DIRTY_OUTSIDE|9.1||--only,screen"
    "dirty-full|CONF_BROKEN_DIRTY_FULL|9.1||--only,screen"
    "flush-out|CONF_BROKEN_FLUSH_OUT|6.7|6.7|--only,screen"
    "page-state|CONF_BROKEN_PAGE_STATE||7.6|--only,screen|reported no parameter"
    "page-silent|CONF_BROKEN_PAGE_SILENT||7.6|--only,screen|saves only marked states"
    "page-close|CONF_BROKEN_PAGE_CLOSE||7.6|--only,screen|first: a drag at [0-9,]+[)]"
    "page-save|CONF_BROKEN_PAGE_SAVE|7.1|7.6|--only,screen"
    "page-runs|CONF_GOOD_PAGE_RUNS|||--only,screen|[SN] +7[.]6"
    "id-release|CONF_BROKEN_ID_RELEASE|4.4"
    "roll-release|CONF_BROKEN_ROLL_RELEASE|4.4||--only,notes"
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
    "audio-input|CONF_GOOD_AUDIO_INPUT|"
    "audio-input-size|CONF_BROKEN_AUDIO_INPUT|3.9||--only,basics"
    "track-input|CONF_GOOD_TRACK_INPUT||||the test scenario is silent"
    "track-input-size|CONF_BROKEN_TRACK_INPUT|3.10||--only,basics"
    "track-input-range|CONF_BROKEN_TRACK_INPUT_RANGE|3.10||--only,basics"
    "transpose|CONF_GOOD_TRANSPOSE|"
    "transpose-size|CONF_BROKEN_TRANSPOSE|4.10||--only,basics"
    "transpose-ignored|CONF_BROKEN_TRANSPOSE_IGNORED|4.10||--only,notes"
    "transpose-zero|CONF_BROKEN_TRANSPOSE_ZERO|4.10||--only,notes"
    "transpose-held|CONF_BROKEN_TRANSPOSE_HELD||4.10|--only,notes"
    "transpose-off|CONF_BROKEN_TRANSPOSE_OFF|4.10||--only,notes"
    "transpose-cut|CONF_BROKEN_TRANSPOSE_CUT|4.10||--only,notes"
    "transpose-state|CONF_BROKEN_TRANSPOSE_STATE|4.10|4.10|--only,notes"
    "transpose-range|CONF_GOOD_TRANSPOSE_RANGE|||--only,notes"
    "transpose-block-gain|CONF_GOOD_TRANSPOSE_BLOCK_GAIN|||--only,notes|WARN +4[.]10"
    "transpose-block-gain-ignored|CONF_BROKEN_TRANSPOSE_BLOCK_GAIN|4.10||--only,notes"
    "transpose-noise|CONF_GOOD_TRANSPOSE_NOISE||4.10|--only,notes"
    "transpose-pads|CONF_GOOD_TRANSPOSE_PADS|||--only,notes|SKIP +4[.][14]"
    "transpose-pads-state|CONF_BROKEN_TRANSPOSE_PADS_STATE|4.10||--only,notes"
    "transpose-pads-ignored|CONF_BROKEN_TRANSPOSE_PADS_IGNORED|4.10||--only,notes"
    "transpose-silent-state|CONF_BROKEN_TRANSPOSE_SILENT_STATE|4.10||--only,notes"
    "transpose-chord-ignored|CONF_BROKEN_TRANSPOSE_CHORD|4.10||--only,notes"
    "retrigger|CONF_BROKEN_RETRIGGER||4.4|--only,notes"
    "sample-menu|CONF_GOOD_SAMPLE_MENU|||--only,basics"
    "sample-menu-size|CONF_BROKEN_SAMPLE_MENU|9.10||--only,basics"
    "steps|CONF_GOOD_STEPS|||--only,basics"
    "steps-size|CONF_BROKEN_STEPS|9.11||--only,basics"
    "steps-keeps|CONF_BROKEN_STEPS_KEEPS|9.11||--only,basics"
    "host-paths|CONF_GOOD_HOST_PATHS|")
foreach(variant IN LISTS SP16PLUGINS_BROKEN_VARIANTS)
  string(REPLACE "|" ";" fields "${variant}")
  list(GET fields 0 name)
  list(GET fields 1 define)
  string(REPLACE "-" "_" cname "${name}")
  sp16plugins_conformance_plugin(sp16plugins_conformance_broken_${cname} sp16plugins-conformance-broken-${name} ${define} exports)
endforeach()

# ---- The host core and sp16plugins-check ---------------------------------------------------------------------------
add_library(sp16plugins_kit_host STATIC host/kit_host.cpp)
target_include_directories(sp16plugins_kit_host PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/host)
target_link_libraries(sp16plugins_kit_host PUBLIC sp16plugins_conformance_api Threads::Threads ${CMAKE_DL_LIBS})
target_compile_options(sp16plugins_kit_host PRIVATE ${SP16PLUGINS_WARNINGS})

add_executable(sp16plugins-check check/main.cpp check/render.cpp check/groups.cpp check/elf_check.cpp check/zip_check.cpp)
target_link_libraries(sp16plugins-check PRIVATE sp16plugins_kit_host)
target_compile_options(sp16plugins-check PRIVATE ${SP16PLUGINS_WARNINGS})

# ---- Self-tests --------------------------------------------------------------------------------------------------
add_executable(sp16plugins-bad-host tests/bad_host.cpp)
target_link_libraries(sp16plugins-bad-host PRIVATE sp16plugins_kit_host)
target_compile_options(sp16plugins-bad-host PRIVATE ${SP16PLUGINS_WARNINGS})

add_executable(sp16plugins-kit-unit-tests tests/unit_tests.cpp check/elf_check.cpp check/zip_check.cpp)
target_link_libraries(sp16plugins-kit-unit-tests PRIVATE sp16plugins_kit_host)
target_compile_options(sp16plugins-kit-unit-tests PRIVATE ${SP16PLUGINS_WARNINGS})

set(SP16PLUGINS_CHECK_JOBS 3 CACHE STRING "Check processes sp16plugins-check runs at once in the self-tests")
set(SP16PLUGINS_CHECK_ARGS -j ${SP16PLUGINS_CHECK_JOBS})
set(SP16PLUGINS_HANG_TIMEOUT 5) # seconds for the check that hangs on purpose
if(CMAKE_CROSSCOMPILING)
  list(APPEND SP16PLUGINS_CHECK_ARGS --unit --timeout 1800)
  set(SP16PLUGINS_HANG_TIMEOUT 60)
endif()

add_test(NAME kit-unit-tests COMMAND sp16plugins-kit-unit-tests)
# The checker passes the strict plug-in, and the plug-in reports no host violations by the checker.
add_test(NAME check-strict-plugin COMMAND sp16plugins-check ${SP16PLUGINS_CHECK_ARGS} --expect-fail ""
         $<TARGET_FILE:sp16plugins_conformance>)
add_test(NAME check-strict-plugin-no-fork COMMAND sp16plugins-check --no-fork --expect-fail ""
         $<TARGET_FILE:sp16plugins_conformance>)
# Each variant fails exactly its sections.
foreach(variant IN LISTS SP16PLUGINS_BROKEN_VARIANTS)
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
  add_test(NAME check-broken-${name} COMMAND sp16plugins-check ${SP16PLUGINS_CHECK_ARGS} ${args} --expect-fail "${sections}"
           --expect-warn "${warnings}" $<TARGET_FILE:sp16plugins_conformance_broken_${cname}>)
  if(pattern)
    set_tests_properties(check-broken-${name} PROPERTIES FAIL_REGULAR_EXPRESSION "${pattern}")
  endif()
endforeach()
# A plug-in that hangs fails the section being checked; one that crashes in clap_entry.deinit fails 10.1.
add_test(NAME check-broken-exit-hang COMMAND sp16plugins-check ${SP16PLUGINS_CHECK_ARGS} --only screen --timeout
         ${SP16PLUGINS_HANG_TIMEOUT} --expect-fail 9.1,10.1 $<TARGET_FILE:sp16plugins_conformance_broken_exit>)
# --plugin: a requested id the file lacks fails; --zip: a missing ZIP fails 2.5; --elf-only: only the binary rules.
add_test(NAME check-plugin-option COMMAND sp16plugins-check ${SP16PLUGINS_CHECK_ARGS} --only sleep --plugin
         org.sp16plugins.conformance.mono-fx --plugin org.sp16plugins.conformance.missing --expect-fail 1.1
         $<TARGET_FILE:sp16plugins_conformance>)
add_test(NAME check-zip-option COMMAND sp16plugins-check --zip no-such-release.zip --expect-fail 2.5)
if(CMAKE_CROSSCOMPILING)
  set(elf_only_fails "")
else()
  set(elf_only_fails 1.3) # a desktop build is no ARM ELF
endif()
add_test(NAME check-elf-only COMMAND sp16plugins-check --elf-only --expect-fail "${elf_only_fails}"
         $<TARGET_FILE:sp16plugins_conformance>)
if(CMAKE_CROSSCOMPILING)
  # Only the unit's binary checks see these: one export too many (SPEC 1.2), code built for VFPv4 (SPEC 1.3),
  # code built for ARMv7VE integer divide (SPEC 1.3), and no clap_entry with a symbol that has no version (1.2, 1.3).
  sp16plugins_conformance_plugin(sp16plugins_conformance_broken_export sp16plugins-conformance-broken-export CONF_BROKEN_EXPORT
                             exports-broken)
  add_test(NAME check-broken-export COMMAND sp16plugins-check ${SP16PLUGINS_CHECK_ARGS} --expect-fail 1.2
           $<TARGET_FILE:sp16plugins_conformance_broken_export>)
  sp16plugins_conformance_plugin(sp16plugins_conformance_broken_vfpv4 sp16plugins-conformance-broken-vfpv4 CONF_BROKEN_NONE exports)
  target_compile_options(sp16plugins_conformance_broken_vfpv4 PRIVATE -mfpu=neon-vfpv4)
  add_test(NAME check-broken-vfpv4 COMMAND sp16plugins-check ${SP16PLUGINS_CHECK_ARGS} --expect-fail 1.3
           $<TARGET_FILE:sp16plugins_conformance_broken_vfpv4>)
  sp16plugins_conformance_plugin(sp16plugins_conformance_broken_div sp16plugins-conformance-broken-div CONF_BROKEN_NONE exports)
  target_compile_options(sp16plugins_conformance_broken_div PRIVATE -march=armv7ve -mfpu=neon)
  add_test(NAME check-broken-div COMMAND sp16plugins-check --elf-only --expect-fail 1.3
           $<TARGET_FILE:sp16plugins_conformance_broken_div>)
  sp16plugins_conformance_plugin(sp16plugins_conformance_broken_elf sp16plugins-conformance-broken-elf CONF_BROKEN_ELF none)
  add_test(NAME check-broken-elf COMMAND sp16plugins-check --elf-only --expect-fail 1.2,1.3
           $<TARGET_FILE:sp16plugins_conformance_broken_elf>)
  set_tests_properties(check-broken-elf PROPERTIES FAIL_REGULAR_EXPRESSION "PASS +1[.]2 +exports exactly one symbol")
endif()
# Each broken host mode shows up in the strict plug-in's report; "good" and the allowed modes show nothing.
set(SP16PLUGINS_BAD_HOST_MODES good init-twice deinit-live no-deinit process-main activate-audio no-start
    deactivate-processing held-note reset-after-stop activate-args big-block unsorted midi-to-clap clap-to-midi
    no-transport transport-event-only transport-no-header transport-flags steady-time-backwards wildcard-partial
    off-key-wildcard latency-not-read restart-ignored param-cookie-missing param-mod-unmodulatable gesture flush-main-active
    render-after-close render-unrequested canvas-not-preferred canvas-size v1-with-v2 input-after-close destroy-open
    unnamed-preset touch-outside foreign-preset input-not-silent velocity note-id-reused off-unknown-id
    no-host-extensions)
foreach(mode IN LISTS SP16PLUGINS_BAD_HOST_MODES)
  add_test(NAME bad-host-${mode} COMMAND sp16plugins-bad-host $<TARGET_FILE:sp16plugins_conformance> ${mode})
endforeach()
# org.sixteen.track-input/1 (SPEC 3.10) is optional: only its variant offers it.
foreach(mode tracks-good tracks-not-told tracks-active tracks-main-input tracks-wanted-main)
  add_test(NAME bad-host-${mode} COMMAND sp16plugins-bad-host $<TARGET_FILE:sp16plugins_conformance_broken_track_input> ${mode})
endforeach()
# org.sixteen.transpose/1 (SPEC 4.10) is optional: only its variant offers it.
foreach(mode transpose-good transpose-main-active transpose-not-sent transpose-one-thread transpose-one-thread-no-check
        transpose-main-no-check transpose-main-reset transpose-main-later)
  add_test(NAME bad-host-${mode} COMMAND sp16plugins-bad-host $<TARGET_FILE:sp16plugins_conformance_broken_transpose> ${mode})
endforeach()
