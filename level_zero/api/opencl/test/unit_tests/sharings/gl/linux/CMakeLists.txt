#
# Copyright (C) 2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

if(UNIX)
  set_property(GLOBAL APPEND PROPERTY LEO_TEST_SOURCES
               ${CMAKE_CURRENT_SOURCE_DIR}/gl_sharing_linux_fixture.h
               ${CMAKE_CURRENT_SOURCE_DIR}/test_leo_gl_buffer_linux.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/test_leo_gl_texture_linux.cpp
  )
endif()
