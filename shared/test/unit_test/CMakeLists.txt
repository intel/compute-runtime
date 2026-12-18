#
# Copyright (C) 2019-2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

function(ADD_SUPPORTED_TEST_PRODUCT_FAMILIES_DEFINITION)
  set(NEO_SUPPORTED_PRODUCT_FAMILIES ${ALL_TESTED_PRODUCT_FAMILY})
  string(REPLACE ";" "," NEO_SUPPORTED_PRODUCT_FAMILIES "${NEO_SUPPORTED_PRODUCT_FAMILIES}")
  add_definitions(-DSUPPORTED_TEST_PRODUCT_FAMILIES=${NEO_SUPPORTED_PRODUCT_FAMILIES})
endfunction()

ADD_SUPPORTED_TEST_PRODUCT_FAMILIES_DEFINITION()
link_libraries(${ASAN_LIBS} ${TSAN_LIBS})

include(${NEO_SOURCE_DIR}/cmake/setup_ult_global_flags.cmake)

add_executable(neo_shared_tests
               ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
               ${CMAKE_CURRENT_SOURCE_DIR}/api_specific_config_ult.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/ult_specific_config.cpp
               ${NEO_SHARED_TEST_DIRECTORY}/common/common_main.cpp
               ${NEO_SHARED_TEST_DIRECTORY}/common/helpers/mock_sip_listener.cpp
               ${NEO_SHARED_TEST_DIRECTORY}/common/helpers/virtual_file_system_listener.cpp
               ${NEO_SHARED_TEST_DIRECTORY}/common/tests_configuration.h
               $<TARGET_OBJECTS:mock_aubstream>
               $<TARGET_OBJECTS:mock_gmm>
               $<TARGET_OBJECTS:neo_libult_common>
               $<TARGET_OBJECTS:neo_libult_cs>
               $<TARGET_OBJECTS:neo_libult>
               $<TARGET_OBJECTS:neo_shared_mocks>
)

add_dependencies(neo_shared_tests test_dynamic_lib)

set_property(TARGET neo_shared_tests APPEND_STRING PROPERTY COMPILE_FLAGS ${ASAN_FLAGS})
set_target_properties(neo_shared_tests PROPERTIES FOLDER "${SHARED_TEST_PROJECTS_FOLDER}")
set_property(TARGET neo_shared_tests PROPERTY ENABLE_EXPORTS TRUE)

target_include_directories(neo_shared_tests PRIVATE
                           ${NEO_SHARED_TEST_DIRECTORY}/common/test_configuration/unit_tests
                           ${ENGINE_NODE_DIR}
                           ${NEO_SHARED_TEST_DIRECTORY}/common/test_macros/header${BRANCH_DIR_SUFFIX}
                           ${NEO_SHARED_TEST_DIRECTORY}/common/helpers/includes${BRANCH_DIR_SUFFIX}
)

if(UNIX AND NOT DISABLE_WDDM_LINUX)
  target_include_directories(neo_shared_tests PUBLIC ${WDK_INCLUDE_PATHS})
endif()

if(WIN32)
  target_link_libraries(neo_shared_tests dbghelp)
endif()

target_link_libraries(neo_shared_tests
                      neo_gtest
                      ${NEO_SHARED_MOCKABLE_LIB_NAME}
                      ${NEO_EXTRA_LIBS}
)

if(MSVC)
  set_target_properties(neo_shared_tests PROPERTIES
                        VS_DEBUGGER_COMMAND_ARGUMENTS "--gtest_filter=* --gtest_catch_exceptions=0 --enable_default_listener --disable_pagefaulting_tests"
                        VS_DEBUGGER_WORKING_DIRECTORY "$(OutDir)"
  )
endif()

if(COMPILER_SUPPORTS_SSE42)
  set_source_files_properties(helpers/uint16_sse4_tests.cpp PROPERTIES COMPILE_FLAGS -msse4.2)
endif()

add_subdirectory_unique(mocks)
add_subdirectories()

set(pack_test_dir "${CMAKE_CURRENT_BINARY_DIR}/built_ins")
set(shared_chunk "")
foreach(i RANGE 1 16)
  string(APPEND shared_chunk "0123456789abcdef")
endforeach()
file(GENERATE OUTPUT "${pack_test_dir}/first.bin" CONTENT "${shared_chunk}abc")
file(GENERATE OUTPUT "${pack_test_dir}/second.bin" CONTENT "${shared_chunk}${shared_chunk}de")

add_executable(generate_test_elf built_ins/generate_test_elf.cpp)
target_include_directories(generate_test_elf PRIVATE ${NEO_SOURCE_DIR})
set_target_properties(generate_test_elf PROPERTIES FOLDER "${SHARED_TEST_PROJECTS_FOLDER}")

string(CONCAT pack_test_inputs
       "1_0_0 ${pack_test_dir}/first.bin\n"
       "2_0_0 ${pack_test_dir}/second.bin\n"
)
set(pack_test_elf_files "${pack_test_dir}/secondElf.elf")
foreach(name firstElf shortHeader badMagic wrongClass badEntrySize badTableOffset badSectionCount badSectionOffset badSectionSize)
  list(APPEND pack_test_elf_files "${pack_test_dir}/${name}.elf")
  string(APPEND pack_test_inputs "1_0_0 ${pack_test_dir}/${name}.elf\n")
endforeach()
string(APPEND pack_test_inputs "2_0_0 ${pack_test_dir}/secondElf.elf\n")
file(GENERATE OUTPUT "${pack_test_dir}/pack.list" CONTENT "${pack_test_inputs}")
add_custom_command(
                   OUTPUT "${pack_test_dir}/test_pack.cpp"
                   BYPRODUCTS ${pack_test_elf_files}
                   WORKING_DIRECTORY "${pack_test_dir}"
                   COMMAND generate_test_elf
                   COMMAND cpp_generate_tool --pack --list "${pack_test_dir}/pack.list" --output "${pack_test_dir}/test_pack.cpp"
                   DEPENDS generate_test_elf cpp_generate_tool "${pack_test_dir}/pack.list" "${pack_test_dir}/first.bin" "${pack_test_dir}/second.bin"
                   VERBATIM
)

add_custom_target(generate_test_pack DEPENDS "${pack_test_dir}/test_pack.cpp")
add_dependencies(builtins generate_test_pack)
add_dependencies(neo_shared_tests generate_test_pack)

target_sources(neo_shared_tests PRIVATE
               "${pack_test_dir}/test_pack.cpp"
               $<TARGET_OBJECTS:neo_unit_tests_config>
               $<TARGET_OBJECTS:${BUILTINS_SOURCES_LIB_NAME}>
)
add_dependencies(unit_tests neo_shared_tests)

create_project_source_tree(neo_shared_tests)

if(MSVC AND NOT DISABLE_ULT_PCH_WIN)
  target_sources(neo_shared_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/neo_shared_tests_pch.h)
  target_precompile_headers(neo_shared_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/neo_shared_tests_pch.h)

  if(NOT DONT_CARE_OF_VIRTUALS)
    target_link_libraries(${NEO_SHARED_MOCKABLE_LIB_NAME} PRIVATE dxguid)
    target_sources(${NEO_SHARED_MOCKABLE_LIB_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/${NEO_SHARED_MOCKABLE_LIB_NAME}_pch.h)
    target_precompile_headers(${NEO_SHARED_MOCKABLE_LIB_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/${NEO_SHARED_MOCKABLE_LIB_NAME}_pch.h)
  endif()
endif()
