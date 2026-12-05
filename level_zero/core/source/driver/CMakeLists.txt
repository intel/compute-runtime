#
# Copyright (C) 2020-2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

target_sources(${L0_STATIC_LIB_NAME}
               PRIVATE
               ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
               ${CMAKE_CURRENT_SOURCE_DIR}/base_driver.h
               ${CMAKE_CURRENT_SOURCE_DIR}/definitions${BRANCH_DIR_SUFFIX}additional_experimental_structures.inl
               ${CMAKE_CURRENT_SOURCE_DIR}/definitions${BRANCH_DIR_SUFFIX}additional_extension_function_address.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/definitions${BRANCH_DIR_SUFFIX}additional_extensions_support.h
               ${CMAKE_CURRENT_SOURCE_DIR}/definitions${BRANCH_DIR_SUFFIX}additional_extensions_support.inl
               ${CMAKE_CURRENT_SOURCE_DIR}/definitions${BRANCH_DIR_SUFFIX}extension_injector.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/driver_handle.h
               ${CMAKE_CURRENT_SOURCE_DIR}/driver_handle.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/driver_handle_helper.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}${BRANCH_DIR_SUFFIX}driver_handle_p2p_helper.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/driver.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/driver.h
               ${CMAKE_CURRENT_SOURCE_DIR}/experimental_extensions.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/experimental_extensions.h
               ${CMAKE_CURRENT_SOURCE_DIR}/extension_function_address.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/extension_function_address.h
               ${CMAKE_CURRENT_SOURCE_DIR}/extension_injector.h
               ${CMAKE_CURRENT_SOURCE_DIR}/host_pointer_manager.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/host_pointer_manager.h
               ${CMAKE_CURRENT_SOURCE_DIR}/kernel_dispatch_stats_reporter.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/kernel_dispatch_stats_reporter.h
)

if(UNIX)
  target_sources(${L0_STATIC_LIB_NAME}
                 PRIVATE
                 ${CMAKE_CURRENT_SOURCE_DIR}/linux/driver_handle_linux.cpp
  )
else()
  target_sources(${L0_STATIC_LIB_NAME}
                 PRIVATE
                 ${CMAKE_CURRENT_SOURCE_DIR}/windows/driver_handle_windows.cpp
  )
endif()
