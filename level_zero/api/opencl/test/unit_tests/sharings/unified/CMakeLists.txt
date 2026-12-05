#
# Copyright (C) 2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

set_property(GLOBAL APPEND PROPERTY LEO_TEST_SOURCES
             ${CMAKE_CURRENT_SOURCE_DIR}/test_leo_unified_buffer.cpp
             ${CMAKE_CURRENT_SOURCE_DIR}/test_leo_unified_image.cpp
             ${CMAKE_CURRENT_SOURCE_DIR}/unified_sharing_fixture.h
)
