#
# Copyright (C) 2020-2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

set(NEO_DEVICE_BINARY_FORMAT
    ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
    ${CMAKE_CURRENT_SOURCE_DIR}/ar/ar.h
    ${CMAKE_CURRENT_SOURCE_DIR}/ar/ar_decoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ar/ar_decoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/ar/ar_encoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ar/ar_encoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/device_binary_format.h
    ${CMAKE_CURRENT_SOURCE_DIR}/device_binary_format_ar.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/device_binary_format_ocl_elf.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/device_binary_format_zebin.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/device_binary_formats.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/device_binary_formats.h
    ${CMAKE_CURRENT_SOURCE_DIR}/elf/dwarf.h
    ${CMAKE_CURRENT_SOURCE_DIR}/elf/dwarf_decoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/elf/dwarf_decoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/elf/elf.h
    ${CMAKE_CURRENT_SOURCE_DIR}/elf/elf_decoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/elf/elf_decoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/elf/elf_encoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/elf/elf_encoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/elf/ocl_elf.h
    ${CMAKE_CURRENT_SOURCE_DIR}/yaml/yaml_parser.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/yaml/yaml_parser.h
    ${CMAKE_CURRENT_SOURCE_DIR}/zebin/debug_zebin.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/zebin/debug_zebin.h
    ${CMAKE_CURRENT_SOURCE_DIR}/zebin/zebin_decoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/zebin/zebin_decoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/zebin/zebin_elf.h
    ${CMAKE_CURRENT_SOURCE_DIR}/zebin/zeinfo.h
    ${CMAKE_CURRENT_SOURCE_DIR}/zebin/zeinfo_decoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/zebin/zeinfo_decoder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/zebin/zeinfo_enum_lookup.h
    ${CMAKE_CURRENT_SOURCE_DIR}/zebin/zeinfo_l1_cache_policy.h
)
set_property(GLOBAL PROPERTY NEO_DEVICE_BINARY_FORMAT ${NEO_DEVICE_BINARY_FORMAT})

add_subdirectories()
