#
# Copyright (C) 2019-2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

set(NEO_CORE_GMM_HELPER
    ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
    ${CMAKE_CURRENT_SOURCE_DIR}/adapter_bdf.h
    ${CMAKE_CURRENT_SOURCE_DIR}/cache_settings_helper.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cache_settings_helper.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_callbacks.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_callbacks.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_callbacks_base.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/${DRIVER_MODEL}/gmm_callbacks.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_format.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_format_helper.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_format_helper.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_formats.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_helper.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_helper.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_interface.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_lib.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_resource_create_desc.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_resource_create_desc_helper.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_resource_create_desc_helper.h
    ${CMAKE_CURRENT_SOURCE_DIR}/definitions${BRANCH_DIR_SUFFIX}gmm_resource_create_desc_extension.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_resource_usage_helper.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_resource_usage_helper.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_resource_usage_type.h
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_resource_usages_base.inl
    ${CMAKE_CURRENT_SOURCE_DIR}/definitions${BRANCH_DIR_SUFFIX}gmm_resource_usages.inl
    ${CMAKE_CURRENT_SOURCE_DIR}${BRANCH_DIR_SUFFIX}gmm_utils.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/gmm_wrappers.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/page_table_mngr.h
    ${CMAKE_CURRENT_SOURCE_DIR}${BRANCH_DIR_SUFFIX}page_table_mngr_impl.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/resource_info.h
    ${CMAKE_CURRENT_SOURCE_DIR}${BRANCH_DIR_SUFFIX}resource_info_impl.cpp
)

if(NOT ${DRIVER_MODEL} STREQUAL "drm")
  list(APPEND NEO_CORE_GMM_HELPER ${CMAKE_CURRENT_SOURCE_DIR}/windows/gmm_configure_device_address_space_${DRIVER_MODEL}.cpp)
endif()

set_property(GLOBAL PROPERTY NEO_CORE_GMM_HELPER ${NEO_CORE_GMM_HELPER})
add_subdirectories()
