#
# Copyright (C) 2026 Intel Corporation
#
# SPDX-License-Identifier: MIT
#

set(L0_SYSMAN_API_INCLUDE_FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/level_zero/zes_intel_gpu_sysman.h
    ${CMAKE_CURRENT_SOURCE_DIR}/level_zero/zes_stypes.h
)

target_sources(${L0_STATIC_LIB_NAME}
               PRIVATE
               ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
               ${L0_SYSMAN_API_INCLUDE_FILES}
)

if(UNIX)
  install(FILES
          ${L0_SYSMAN_API_INCLUDE_FILES}
          DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/level_zero
          PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
  )
endif()
