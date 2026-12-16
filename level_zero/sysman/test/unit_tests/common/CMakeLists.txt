#
# Copyright (C) 2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

target_sources(${TARGET_NAME} PRIVATE
               ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
               ${CMAKE_CURRENT_SOURCE_DIR}/sysman_platform_fixture.h
               ${CMAKE_CURRENT_SOURCE_DIR}/sysman_platform_param_fixture.h
               ${CMAKE_CURRENT_SOURCE_DIR}/sysman_test_hw_info.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/sysman_test_hw_info.h
               ${CMAKE_CURRENT_SOURCE_DIR}/sysman_ult_main.cpp
)
