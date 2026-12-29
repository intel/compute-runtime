#
# Copyright (C) 2019-2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

target_sources(neo_shared_tests PRIVATE
               ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
               ${CMAKE_CURRENT_SOURCE_DIR}/buffer_pool_allocator_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/const_stringref_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/containers_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/containers_tests_helpers.h
               ${CMAKE_CURRENT_SOURCE_DIR}/cpuinfo_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/cpuintrinsics_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/debug_file_reader_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/debug_settings_reader_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/directory_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/heap_allocator_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/host_clock_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/host_wait_timer_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/kernel_dispatch_stats_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/logger_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/mem_lifetime_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/numeric_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/reference_tracked_object_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/shared_pool_allocation_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/software_tags_manager_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/sorted_vector_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/tag_allocator_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/timer_util_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/timestamp_pool_allocator_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/vec_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/wait_util_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/isa_pool_allocator_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/generic_view_pool_allocator_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/staging_buffer_manager_tests.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/thread_data_map_tests.cpp
)

add_subdirectories()
