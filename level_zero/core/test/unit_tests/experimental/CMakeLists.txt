#
# Copyright (C) 2025-2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

target_sources(${TARGET_NAME} PRIVATE
               ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
               ${CMAKE_CURRENT_SOURCE_DIR}/test_cmdlist_exp.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph.h
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph_2.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph_fixture.h
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph_executable_update.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph_export.h
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph_export.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph_ir.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph_ir_conversion.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph_ir_topology.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_graph_node_update.cpp
)

if(TESTS_XEHP_AND_LATER)
  target_sources(${TARGET_NAME} PRIVATE
                 ${CMAKE_CURRENT_SOURCE_DIR}/test_graph_node_update_instantiation.cpp
  )
endif()

add_subdirectories()
