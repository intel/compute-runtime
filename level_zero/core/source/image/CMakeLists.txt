#
# Copyright (C) 2023-2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

target_sources(${L0_STATIC_LIB_NAME}
               PRIVATE
               ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
               ${CMAKE_CURRENT_SOURCE_DIR}/image.h
               ${CMAKE_CURRENT_SOURCE_DIR}/image_allocation_cache.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/image_allocation_cache.h
               ${CMAKE_CURRENT_SOURCE_DIR}/image_allocation_cache_types.h
               ${CMAKE_CURRENT_SOURCE_DIR}/image_format_desc_helper.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/image_format_desc_helper.h
               ${CMAKE_CURRENT_SOURCE_DIR}/image_formats.h
               ${CMAKE_CURRENT_SOURCE_DIR}/image_hw.h
               ${CMAKE_CURRENT_SOURCE_DIR}/image_hw.inl
               ${CMAKE_CURRENT_SOURCE_DIR}/image_imp.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/image_imp.h
               ${CMAKE_CURRENT_SOURCE_DIR}/image_implicit_args.h
               ${CMAKE_CURRENT_SOURCE_DIR}/internal_core_image_ext.h
)
