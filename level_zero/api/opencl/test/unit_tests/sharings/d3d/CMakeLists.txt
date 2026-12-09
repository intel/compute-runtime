#
# Copyright (C) 2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

if(WIN32)
  set_property(GLOBAL APPEND PROPERTY LEO_TEST_SOURCES
               ${CMAKE_CURRENT_SOURCE_DIR}/d3d_sharing_fixture.h
               ${CMAKE_CURRENT_SOURCE_DIR}/test_leo_d3d_create_errors.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_leo_d3d_sharing.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_leo_d3d_texture.cpp
  )
endif()
