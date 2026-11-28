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

# Each variant breaks one rule; its CTest expects exactly these SPEC sections to fail.
set(SIXTEEN_BROKEN_VARIANTS
    "block-size|CONF_BROKEN_BLOCK_SIZE|3.2"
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
