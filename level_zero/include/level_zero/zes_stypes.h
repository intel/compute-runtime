/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#if defined(__cplusplus)
#pragma once
#endif

#ifndef _ZES_STYPES_H
#define _ZES_STYPES_H

#include <level_zero/zes_api.h>

#include <cstdint>
using zes_structure_type_ext_t = uint32_t;

#define ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_STATE static_cast<zes_structure_type_ext_t>(0x00040001)
#define ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTIES static_cast<zes_structure_type_ext_t>(0x00040002)
#define ZES_INTEL_DRIVER_NAME_EXP_PROPERTIES static_cast<zes_structure_type_ext_t>(0x00040003)
#define ZES_INTEL_STRUCTURE_TYPE_FREQUENCY_THROTTLE_DETAILED_REASON_EXP static_cast<zes_structure_type_ext_t>(0x00040004)
#define ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP static_cast<zes_structure_type_ext_t>(0x00040007)
#define ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_OFFLINE_PROPERTIES_EXP static_cast<zes_structure_type_ext_t>(0x00040008)
#define ZES_INTEL_STRUCTURE_TYPE_DEVICE_STATE_PENDING_ACTION_EXP static_cast<zes_structure_type_ext_t>(0x00040009)
#define ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP static_cast<zes_structure_type_ext_t>(0x00040013)
#define ZES_INTEL_STRUCTURE_TYPE_PCI_CONFIG_EXP_STATE static_cast<zes_structure_type_ext_t>(0x0004001B)
#define ZES_INTEL_STRUCTURE_TYPE_MEMORY_CPU_VISIBLE_EXP_STATE static_cast<zes_structure_type_ext_t>(0x0004001D)
#define ZES_INTEL_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_PROPERTIES_EXP static_cast<zes_structure_type_ext_t>(0x0004001E)
#define ZES_INTEL_STRUCTURE_TYPE_MEM_BANDWIDTH_EXP static_cast<zes_structure_type_ext_t>(0x0004001F)
#define ZES_INTEL_STRUCTURE_TYPE_TEMP_CRITICAL_EXP_PROPERTIES static_cast<zes_structure_type_ext_t>(0x00040020)

#endif
