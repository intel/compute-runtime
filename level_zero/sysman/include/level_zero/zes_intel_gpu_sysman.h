/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#ifndef _ZES_INTEL_GPU_SYSMAN_H
#define _ZES_INTEL_GPU_SYSMAN_H

#include "level_zero/zes_stypes.h"
#include <level_zero/zes_api.h>

#if defined(__cplusplus)
#pragma once
extern "C" {
#endif

#include <stdint.h>

#define ZES_INTEL_GPU_SYSMAN_VERSION_MAJOR 0
#define ZES_INTEL_GPU_SYSMAN_VERSION_MINOR 1

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_STATE_NAME
/// @brief PCI link speed downgrade state extension name
#define ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_STATE_NAME "ZES_intel_experimental_pci_link_speed_downgrade_state"
#endif // ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_STATE_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Query pcie downgrade status extension Version(s)
typedef enum _zes_intel_pci_link_speed_downgrade_exp_state_version_t {
    ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_STATE_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_STATE_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_STATE_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_pci_link_speed_downgrade_exp_state_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Query pcie downgrade status.
/// This structure can be passed in the 'pNext' of zes_pci_state_t
typedef struct _zes_intel_pci_link_speed_downgrade_exp_state_t {
    zes_structure_type_ext_t stype;        ///< [in] type of this structure
    void *pNext;                           ///< [in][optional] must be null or a pointer to an extension-specific
                                           ///< structure (i.e. contains stype and pNext).
    ze_bool_t pciLinkSpeedDowngradeStatus; ///< [out] Returns the current PCIe downgrade status .
} zes_intel_pci_link_speed_downgrade_exp_state_t;

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTY_NAME
/// @brief PCI link speed downgrade property extension name
#define ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTY_NAME "ZES_intel_experimental_pci_link_speed_downgrade_property"
#endif // ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTY_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Query pcie downgrade capability extension Version(s)
typedef enum _zes_intel_pci_link_speed_downgrade_exp_properties_version_t {
    ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTIES_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTIES_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_PCI_LINK_SPEED_DOWNGRADE_EXP_PROPERTIES_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_pci_link_speed_downgrade_exp_properties_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Query pcie downgrade capability.
/// This structure can be passed in the 'pNext' of zes_pci_properties_t
typedef struct _zes_intel_pci_link_speed_downgrade_exp_properties_t {
    zes_structure_type_ext_t stype;      ///< [in] type of this structure
    void *pNext;                         ///< [in][optional] must be null or a pointer to an extension-specific
                                         ///< structure (i.e. contains stype and pNext).
    ze_bool_t pciLinkSpeedUpdateCapable; ///< [out] Returns if PCIe downgrade capability is available.
    int32_t maxPciGenSupported;          ///< [out] Returns the max supported PCIe generation of the device. -1 indicated the information is not available
} zes_intel_pci_link_speed_downgrade_exp_properties_t;

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_PCI_CONFIG_EXP_STATE_NAME
/// @brief PCI configuration state extension name
#define ZES_INTEL_PCI_CONFIG_EXP_STATE_NAME "ZES_intel_experimental_pci_config_state"
#endif // ZES_INTEL_PCI_CONFIG_EXP_STATE_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Query pci configuration state extension Version(s)
typedef enum _zes_intel_pci_config_exp_state_version_t {
    ZES_INTEL_PCI_CONFIG_EXP_STATE_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_PCI_CONFIG_EXP_STATE_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_PCI_CONFIG_EXP_STATE_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_pci_config_exp_state_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Query PCIe parity error counters and current link state.
/// This structure can be passed in the 'pNext' of zes_pci_state_t
typedef struct _zes_intel_pci_config_exp_state_t {
    zes_structure_type_ext_t stype; ///< [in] type of this structure. Must be ZES_INTEL_STRUCTURE_TYPE_PCI_CONFIG_EXP_STATE
    void *pNext;                    ///< [in][optional] must be null or a pointer to an extension-specific
                                    ///< structure (i.e. contains stype and pNext).
    uint32_t dsCommandParityErrors; ///< [out] Returns the downstream command parity error count.
    uint32_t dsDataParityErrors;    ///< [out] Returns the downstream data parity error count.
    uint32_t usCommandParityErrors; ///< [out] Returns the upstream command parity error count.
    uint32_t usDataParityErrors;    ///< [out] Returns the upstream data parity error count.
    uint32_t linkPresentState;      ///< [out] Returns the current LTSSM state of the link.
} zes_intel_pci_config_exp_state_t;

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_PCI_LINK_SPEED_UPDATE_EXP_NAME
/// @brief PCI link speed update extension name
#define ZES_INTEL_PCI_LINK_SPEED_UPDATE_EXP_NAME "ZES_intel_experimental_pci_link_speed_update"
#endif // ZES_INTEL_PCI_LINK_SPEED_UPDATE_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief PCI link speed update extension Version(s)
typedef enum _zes_intel_pci_link_speed_update_exp_version_t {
    ZES_INTEL_PCI_LINK_SPEED_UPDATE_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_PCI_LINK_SPEED_UPDATE_EXP_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_PCI_LINK_SPEED_UPDATE_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_pci_link_speed_update_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Update PCIe Link Speed
///
/// @details
///     - This function allows updating the PCIe link speed by downgrading or upgrading.
///
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_DEVICE_LOST
///     - ::ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY
///     - ::ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY
///     - ::ZE_RESULT_ERROR_INVALID_ARGUMENT
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///     - ::ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE
///     - ::ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS
///     - ::ZE_RESULT_ERROR_NOT_AVAILABLE
///     - ::ZE_RESULT_ERROR_DEVICE_REQUIRES_RESET
///     - ::ZE_RESULT_ERROR_DEVICE_IN_LOW_POWER_STATE
///     - ::ZE_RESULT_ERROR_UNKNOWN
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hDevice`
///     - ::ZE_RESULT_ERROR_INVALID_NULL_POINTER
///         + `nullptr == pendingAction`
ze_result_t ZE_APICALL zesIntelDevicePciLinkSpeedUpdateExp(
    zes_device_handle_t hDevice,       ///< [in] handle of the device
    ze_bool_t downgradeUpgrade,        ///< [in] boolean value to decide whether to perform PCIe downgrade(true) or upgrade(false)
    zes_device_action_t *pendingAction ///< [out] Pending action
);

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_DRIVER_RESCAN_DEVICES_EXP_NAME
/// @brief Driver device rescan extension name
#define ZES_INTEL_DRIVER_RESCAN_DEVICES_EXP_NAME "ZES_intel_experimental_driver_rescan_devices"
#endif // ZES_INTEL_DRIVER_RESCAN_DEVICES_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Driver device rescan extension Version(s)
typedef enum _zes_intel_driver_rescan_devices_exp_version_t {
    ZES_INTEL_DRIVER_RESCAN_DEVICES_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                               ///< version 1.0
    ZES_INTEL_DRIVER_RESCAN_DEVICES_EXP_VERSION_1_1 = ZE_MAKE_VERSION(1, 1),                               ///< version 1.1, adds ::zesIntelDriverRescanDevicesExp2 and ::zes_intel_device_rescan_mode_exp_t
    ZES_INTEL_DRIVER_RESCAN_DEVICES_EXP_VERSION_CURRENT = ZES_INTEL_DRIVER_RESCAN_DEVICES_EXP_VERSION_1_1, ///< latest known version
    ZES_INTEL_DRIVER_RESCAN_DEVICES_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_driver_rescan_devices_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Supported device rescan modes
typedef enum _zes_intel_device_rescan_mode_exp_t {
    ZES_INTEL_DEVICE_RESCAN_MODE_EXP_EXISTING_DEVICES = 0, ///< Only refresh the devices already known to the sysman driver instance.
    ZES_INTEL_DEVICE_RESCAN_MODE_EXP_ALL_DEVICES = 1,      ///< Refresh the known devices and also discover the devices that have
                                                           ///< appeared since the previous discovery.
    ZES_INTEL_DEVICE_RESCAN_MODE_EXP_FORCE_UINT32 = 0x7fffffff
} zes_intel_device_rescan_mode_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Rescan the sysman devices within a sysman driver
///
/// @details
///     - This function refreshes the devices of a sysman driver instance. Call it after an
///       external event that can change the set of devices, or the PCI address of a device,
///       such as a device reset, a hot-plug, a hot-unplug etc.
///     - This function is equivalent to ::zesIntelDriverRescanDevicesExp2 with
///       ::ZES_INTEL_DEVICE_RESCAN_MODE_EXP_EXISTING_DEVICES mode.
///     - The count reported by this function is the number of devices present in the system.
///       It can differ from the count returned by a previous call to ::zesDeviceGet.
///     - A device that is still present keeps its handle, and the handles of its components,
///       valid. A device that is no longer present is not returned by this function or by any
///       subsequent call to ::zesDeviceGet, and its handle and the handles of its components
///       become invalid and must not be used by the application.
///     - The handles returned are those of the devices managed by this sysman driver instance
///       after the rescan. Subsequent calls to ::zesDeviceGet return the same handles, in the
///       same order, until the next call to this function.
///     - This function blocks until the rescan has completed. The application must not call it
///       from simultaneous threads with the same sysman driver handle, and while it is
///       executing must not call any other sysman function with that driver handle or with any
///       device or component handle retrieved from it. Any concurrent call may return stale or
///       incorrect data.
///
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_UNKNOWN
///         + There were problems discovering the devices present in the system.
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///         + The sysman driver instance does not support rescanning devices.
///     - ::ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hDriver`
///     - ::ZE_RESULT_ERROR_INVALID_NULL_POINTER
///         + `nullptr == pCount`
ze_result_t ZE_APICALL zesIntelDriverRescanDevicesExp(
    zes_driver_handle_t hDriver,   ///< [in] handle of the sysman driver instance
    uint32_t *pCount,              ///< [in,out] pointer to the number of sysman devices.
                                   ///< if count is zero, then the driver shall update the value with the
                                   ///< total number of sysman devices available.
                                   ///< if count is greater than the number of sysman devices available, then
                                   ///< the driver shall update the value with the correct number of sysman
                                   ///< devices available.
    zes_device_handle_t *phDevices ///< [in,out][optional][range(0, *pCount)] array of handle of sysman devices.
                                   ///< if count is less than the number of sysman devices available, then
                                   ///< driver shall only retrieve that number of sysman devices.
);

///////////////////////////////////////////////////////////////////////////////
/// @brief Rescan the sysman devices within a sysman driver, version 2
///
/// @details
///     - This function refreshes the devices of a sysman driver instance based on the rescan
///       mode. Call it after an external event that can change the set of devices, or the PCI
///       address of a device, such as a device reset, a hot-plug, a hot-unplug etc.
///     - The count reported by this function is the number of devices found by the rescan.
///       It can differ from the count returned by a previous call to ::zesDeviceGet.
///     - In ::ZES_INTEL_DEVICE_RESCAN_MODE_EXP_EXISTING_DEVICES mode, a device that has appeared
///       since the previous discovery is neither discovered nor returned.
///     - A device that is still present keeps its handle, and the handles of its components,
///       valid. A device that is no longer present is not returned by this function or by any
///       subsequent call to ::zesDeviceGet, and its handle and the handles of its components
///       become invalid and must not be used by the application.
///     - The handles returned are those of the devices managed by this sysman driver instance
///       after the rescan. Subsequent calls to ::zesDeviceGet return the same handles, in the
///       same order, until the next call to this function.
///     - This function blocks until the rescan has completed. The application must not call it
///       from simultaneous threads with the same sysman driver handle, and while it is
///       executing must not call any other sysman function with that driver handle or with any
///       device or component handle retrieved from it. Any concurrent call may return stale or
///       incorrect data.
///
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_UNKNOWN
///         + There were problems discovering the devices present in the system.
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///         + The sysman driver instance does not support rescanning devices.
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION
///         + The sysman driver instance does not support the requested rescan mode.
///     - ::ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hDriver`
///     - ::ZE_RESULT_ERROR_INVALID_ENUMERATION
///         + `::ZES_INTEL_DEVICE_RESCAN_MODE_EXP_ALL_DEVICES < mode`
///     - ::ZE_RESULT_ERROR_INVALID_NULL_POINTER
///         + `nullptr == pCount`
ze_result_t ZE_APICALL zesIntelDriverRescanDevicesExp2(
    zes_driver_handle_t hDriver,             ///< [in] handle of the sysman driver instance
    zes_intel_device_rescan_mode_exp_t mode, ///< [in] rescan mode
    uint32_t *pCount,                        ///< [in,out] pointer to the number of sysman devices.
                                             ///< if count is zero, then the driver shall update the value with the
                                             ///< total number of sysman devices available.
                                             ///< if count is greater than the number of sysman devices available, then
                                             ///< the driver shall update the value with the correct number of sysman
                                             ///< devices available.
    zes_device_handle_t *phDevices           ///< [in,out][optional][range(0, *pCount)] array of handle of sysman devices.
                                             ///< if count is less than the number of sysman devices available, then
                                             ///< driver shall only retrieve that number of sysman devices.
);

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_DRIVER_NAME_EXP_PROPERTY_NAME
/// @brief Driver name property extension name
#define ZES_INTEL_DRIVER_NAME_EXP_PROPERTY_NAME "ZES_intel_experimental_driver_name_property"
#endif // ZES_INTEL_DRIVER_NAME_EXP_PROPERTY_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Query driver name extension Version(s)
typedef enum _zes_intel_driver_name_exp_properties_version_t {
    ZES_INTEL_DRIVER_NAME_EXP_PROPERTIES_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_DRIVER_NAME_EXP_PROPERTIES_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_DRIVER_NAME_EXP_PROPERTIES_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_driver_name_exp_properties_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Query driver name.
/// This structure can be passed in the 'pNext' of zes_device_properties_t
typedef struct _zes_intel_driver_name_exp_properties_t {
    zes_structure_type_ext_t stype;            ///< [in] type of this structure
    void *pNext;                               ///< [in][optional] must be null or a pointer to an extension-specific
                                               ///< structure (i.e. contains stype and pNext).
    char driverName[ZES_STRING_PROPERTY_SIZE]; ///< [out] Installed driver name (NULL terminated string value). Will be
                                               ///< set to the string "unknown" if this cannot be determined for the
                                               ///< device.
} zes_intel_driver_name_exp_properties_t;

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_FREQ_THROTTLE_REASON_EXP_NAME
/// @brief Frequency throttle reason extension name
#define ZES_INTEL_FREQ_THROTTLE_REASON_EXP_NAME "ZES_intel_experimental_frequency_throttle_reason"
#endif // ZES_INTEL_FREQ_THROTTLE_REASON_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Frequency throttle reason extension Version(s)
typedef enum _zes_intel_freq_throttle_reason_exp_version_t {
    ZES_INTEL_FREQ_THROTTLE_REASON_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_FREQ_THROTTLE_REASON_EXP_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_FREQ_THROTTLE_REASON_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_freq_throttle_reason_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Frequency Detailed Throttle Reasons Extension Version(s)
typedef enum _zes_intel_freq_throttle_detailed_reason_exp_version_t {
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_freq_throttle_detailed_reason_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Frequency Detailed Throttle Reasons
typedef uint64_t zes_intel_freq_throttle_detailed_reason_exp_flags_t;
typedef enum _zes_intel_freq_throttle_detailed_reason_exp_flag_t {
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_POWER_CARD_PL1 = ZE_BIT(0),    ///< frequency throttled due to CARD PL1 power
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_POWER_CARD_PL2 = ZE_BIT(1),    ///< frequency throttled due to CARD PL2 power
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_POWER_CARD_PL4 = ZE_BIT(2),    ///< frequency throttled due to CARD PL4 power
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_POWER_PACKAGE_PL1 = ZE_BIT(3), ///< frequency throttled due to PACKAGE PL1 power
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_POWER_PACKAGE_PL2 = ZE_BIT(4), ///< frequency throttled due to PACKAGE PL2 power
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_POWER_PACKAGE_PL4 = ZE_BIT(5), ///< frequency throttled due to PACKAGE PL4 power
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_POWER_ICCMAX = ZE_BIT(6),      ///< frequency throttled due to ICC max power
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_POWER_FAST_VMODE = ZE_BIT(7),  ///< frequency throttled due to fast Vmode power
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_THERMAL_MEMORY = ZE_BIT(8),    ///< frequency throttled due to memory thermal
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_THERMAL_PROCHOT = ZE_BIT(9),   ///< frequency throttled due to Prochot thermal
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_THERMAL_SOC = ZE_BIT(10),      ///< frequency throttled due to SoC thermal
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_THERMAL_SOC_AVG = ZE_BIT(11),  ///< frequency throttled due to SoC average thermal
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_THERMAL_VR = ZE_BIT(12),       ///< frequency throttled due to VR thermal
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_VOLTAGE_P0_FREQ = ZE_BIT(13),  ///< frequency throttled due to P0 frequency
    ZES_INTEL_FREQ_THROTTLE_DETAILED_REASON_EXP_FLAG_FORCE_UINT32 = 0x7fffffff      ///< Value marking end of ZES_INTEL_FREQ_THROTTLE_REASON_DETAILED_FLAG_* ENUMs
} zes_intel_freq_throttle_detailed_reason_exp_flag_t;

#define ZES_INTEL_FREQ_THROTTLE_REASON_EXP_FLAG_UTILIZATION_LIMITED ZE_BIT(10) // Frequency utilization limit reason flag used when no specific detailed reason is available

///////////////////////////////////////////////////////////////////////////////
/// @brief Detailed Frequency Throttle Reasons.
/// This structure can be passed in the 'pNext' of zes_intel_freq_state_t
typedef struct _zes_intel_freq_throttle_detailed_reason_exp_t {
    zes_structure_type_ext_t stype;                                      ///< [in] type of this structure
    void *pNext;                                                         ///< [in][optional] must be null or a pointer to an extension-specific
                                                                         ///< structure (i.e. contains stype and pNext).
    zes_intel_freq_throttle_detailed_reason_exp_flags_t detailedReasons; ///< [out] Returns the detailed frequency throttle reasons.
} zes_intel_freq_throttle_detailed_reason_exp_t;

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_MEMORY_PAGE_OFFLINE_EXP_NAME
/// @brief  Memory offline extension name
#define ZES_INTEL_MEMORY_PAGE_OFFLINE_EXP_NAME "ZES_intel_memory_page_offline"
#endif // ZES_INTEL_MEMORY_PAGE_OFFLINE_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory offline extension Version(s)
typedef enum _zes_intel_memory_page_offline_exp_version_t {
    ZES_INTEL_MEMORY_PAGE_OFFLINE_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                             ///< version 1.0
    ZES_INTEL_MEMORY_PAGE_OFFLINE_EXP_VERSION_1_1 = ZE_MAKE_VERSION(1, 1),                             ///< version 1.1, adds ::zesIntelDeviceMemoryGetPageOfflineStateExp2,
                                                                                                       ///< ::zes_intel_mem_page_info_exp2_t, ::zes_intel_mem_page_offline_cause_exp_t,
                                                                                                       ///< ::ZES_INTEL_MEM_PAGE_STATUS_EXP_UNKNOWN and
                                                                                                       ///< ::ZES_INTEL_MEM_PAGE_STATUS_EXP_ERROR_OFFLINE
    ZES_INTEL_MEMORY_PAGE_OFFLINE_EXP_VERSION_CURRENT = ZES_INTEL_MEMORY_PAGE_OFFLINE_EXP_VERSION_1_1, ///< latest known version
    ZES_INTEL_MEMORY_PAGE_OFFLINE_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_memory_page_offline_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory Page status
typedef enum _zes_intel_mem_page_status_exp_t {
    ZES_INTEL_MEM_PAGE_STATUS_EXP_UNKNOWN = 0, ///< The status of the page is unknown. Reported only by
                                               ///< ::zesIntelDeviceMemoryGetPageOfflineStateExp2.
    ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE = 1,
    ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE = 2,
    ZES_INTEL_MEM_PAGE_STATUS_EXP_ERROR_OFFLINE = 3, ///< The page could not be offlined, so it may still be in use.
                                                     ///< Reported only by ::zesIntelDeviceMemoryGetPageOfflineStateExp2.
    ZES_INTEL_MEM_PAGE_STATUS_EXP_FORCE_UINT32 = 0x7fffffff
} zes_intel_mem_page_status_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory Page offline cause
typedef enum _zes_intel_mem_page_offline_cause_exp_t {
    ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_UNKNOWN = 0,              ///< The cause for which the page was offlined could not be determined
    ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_SINGLE_BIT_ECC_ERROR = 1, ///< Page offlined due to single-bit ECC error
    ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_DOUBLE_BIT_ECC_ERROR = 2, ///< Page offlined due to double-bit ECC error
    ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_FORCE_UINT32 = 0x7fffffff
} zes_intel_mem_page_offline_cause_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory Page information structure
typedef struct _zes_intel_mem_page_info_exp_t {
    zes_structure_type_ext_t stype; ///< [in] type of this structure
    void *pNext;                    ///< [in,out][optional] pointer to extension-specific  structure
    uint64_t pageAddress;           ///< [out] Physical address of the memory page
    uint32_t pageSize;              ///< [out] Size of the page in bytes
} zes_intel_mem_page_info_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Get Memory Page Offline
///
/// @details
///     - This function returns the memory page offline state.
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_DEVICE_LOST
///     - ::ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY
///     - ::ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY
///     - ::ZE_RESULT_ERROR_INVALID_ARGUMENT
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///     - ::ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE
///     - ::ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS
///     - ::ZE_RESULT_ERROR_NOT_AVAILABLE
///     - ::ZE_RESULT_ERROR_DEVICE_REQUIRES_RESET
///     - ::ZE_RESULT_ERROR_DEVICE_IN_LOW_POWER_STATE
///     - ::ZE_RESULT_ERROR_UNKNOWN
///     - ::ZE_RESULT_ERROR_SURVIVABILITY_MODE_DETECTED
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hDevice`
ze_result_t ZE_APICALL zesIntelDeviceMemoryGetPageOfflineStateExp(
    zes_device_handle_t hDevice,                    ///< [in] handle of the device
    zes_intel_mem_page_status_exp_t pageStatus,     ///< [in] Status of the Memory Pages to be queried
    uint32_t *pCount,                               ///< [in,out] pointer to the number of memory pages which are already offlined or pending to be offlined.
                                                    ///< if count is zero, then the driver shall update the value with the
                                                    ///< total number of memory pages in the given status.
                                                    ///< if count is non-zero, then driver shall only retrieve that number
                                                    ///< of memory pages in the given status.
    zes_intel_mem_page_info_exp_t *pPageOfflineInfo ///< [in,out][optional] array of memory page information structure.
                                                    ///< if count is less than the number of memory pages in the given status, then
                                                    ///< driver shall only retrieve that number of memory pages in the given status.
);

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory Page information structure, version 2
///
/// @details
///     - An array of these structures is returned by
///       ::zesIntelDeviceMemoryGetPageOfflineStateExp2, one element per memory page.
typedef struct _zes_intel_mem_page_info_exp2_t {
    zes_structure_type_ext_t stype;                          ///< [in] type of this structure
    void *pNext;                                             ///< [in,out][optional] pointer to extension-specific structure
    uint64_t pageAddress;                                    ///< [out] Device physical address of the memory page in bytes
    uint64_t pageSize;                                       ///< [out] Size of the page in bytes
    zes_intel_mem_page_status_exp_t pageStatus;              ///< [out] Offline status of the memory page
    zes_intel_mem_page_offline_cause_exp_t pageOfflineCause; ///< [out] Cause for which the memory page was offlined.
                                                             ///< ::ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_UNKNOWN indicates
                                                             ///< that the cause could not be determined.
} zes_intel_mem_page_info_exp2_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Get memory page offline state, version 2
///
/// @details
///     - This function retrieves information about the memory pages that are offline,
///       pending offline, or could not be offlined.
///     - The offline status of each page is reported in `pageStatus`, and the cause for
///       which it was offlined in `pageOfflineCause`, of the corresponding
///       ::zes_intel_mem_page_info_exp2_t element. The application filters the returned
///       pages on those members.
///     - The caller must have the privileges required to query the retired memory pages of
///       the device, otherwise ::ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS is returned.
///     - `zes_intel_mem_page_info_exp2_t.pageAddress` is a device physical address in
///       **bytes**, not a page frame number.
///     - Each call reads the pages of the device anew, so the number of pages can change
///       between the call which queries it and the call which fills the array.
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_DEVICE_LOST
///     - ::ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY
///     - ::ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY
///     - ::ZE_RESULT_ERROR_INVALID_ARGUMENT
///         + `nullptr != pPageOfflineInfo[i].pNext` for an element which is filled
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///     - ::ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE
///     - ::ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS
///     - ::ZE_RESULT_ERROR_NOT_AVAILABLE
///     - ::ZE_RESULT_ERROR_DEVICE_REQUIRES_RESET
///     - ::ZE_RESULT_ERROR_DEVICE_IN_LOW_POWER_STATE
///     - ::ZE_RESULT_ERROR_UNKNOWN
///     - ::ZE_RESULT_ERROR_SURVIVABILITY_MODE_DETECTED
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hDevice`
///     - ::ZE_RESULT_NOT_READY
///         + the memory page offline state cannot be read at this time; the application may retry
ze_result_t ZE_APICALL zesIntelDeviceMemoryGetPageOfflineStateExp2(
    zes_device_handle_t hDevice,                     ///< [in] handle of the device
    uint32_t *pCount,                                ///< [in,out] pointer to the number of memory pages.
                                                     ///< if *pCount is zero, then the driver shall update the value with the
                                                     ///< total number of memory pages.
                                                     ///< if *pCount is non-zero, then driver shall only retrieve that number
                                                     ///< of memory pages.
                                                     ///< if *pCount is greater than the number of memory pages, then the driver
                                                     ///< shall update *pCount with the total number of memory pages.
    zes_intel_mem_page_info_exp2_t *pPageOfflineInfo ///< [in,out][optional][range(0, *pCount)] array of memory page information
                                                     ///< structures.
                                                     ///< if *pCount is less than the number of memory pages, then driver shall
                                                     ///< only retrieve that number of memory pages.
                                                     ///< Caller must initialize stype for each element in the array.
);
#ifndef ZES_INTEL_DEVICE_STATE_PENDING_ACTION_EXP_NAME
/// @brief Device state extension name
#define ZES_INTEL_DEVICE_STATE_PENDING_ACTION_EXP_NAME "ZES_intel_device_state_pending_action_exp"
#endif // ZES_INTEL_DEVICE_STATE_PENDING_ACTION_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Device state extension Version(s)
typedef enum _zes_intel_device_state_pending_action_exp_version_t {
    ZES_INTEL_DEVICE_STATE_PENDING_ACTION_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_DEVICE_STATE_PENDING_ACTION_EXP_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_DEVICE_STATE_PENDING_ACTION_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_device_state_pending_action_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Extension to provide wedged device recovery action
///
/// @details
///     - This structure can be passed in the 'pNext' of zes_device_state_t
///     - Provides information about pending actions required for device recovery
typedef struct _zes_intel_device_state_pending_action_exp_t {
    zes_structure_type_ext_t stype;     ///< [in] type of this structure
    const void *pNext;                  ///< [in][optional] must be null or a pointer to an extension-specific
                                        ///< structure (i.e. contains stype and pNext).
    zes_pending_action_t pendingAction; ///< [out] Indicates the pending action required for device recovery.
                                        ///< When device is wedged, will be set to ZES_PENDING_ACTION_PENDING_COLD_RESET
                                        ///< For example, When device is wedged this will be set to ZES_PENDING_ACTION_PENDING_COLD_RESET
} zes_intel_device_state_pending_action_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Intel experimental extension to the standard ::zes_device_state_ext_flag_t
///
/// @details
///     - These flags extend the standard device state flags (bits 0-3 defined by
///       ::zes_device_state_ext_flag_t)
#define ZES_INTEL_DEVICE_STATE_EXP_FLAG_GPU_LOST ZE_BIT(4)          ///< The GPU is lost: the device PCI path is inaccessible
#define ZES_INTEL_DEVICE_STATE_EXP_FLAG_DRIVER_NOT_LOADED ZE_BIT(5) ///< No kernel driver is bound to the device
#define ZES_INTEL_DEVICE_STATE_EXP_FLAG_POWER_OFF_PENDING ZE_BIT(6) ///< The device is about to be powered off. Use
                                                                    ///< ::zesIntelDeviceGetPowerOffReasonExp() to read the reason.
#define ZES_INTEL_DEVICE_STATE_EXP_FLAG_LOW_POWER ZE_BIT(7)         ///< The device is idle and in its lowest power state. Reported
                                                                    ///< together with ::ZES_DEVICE_STATE_EXT_FLAG_NORMAL.

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_NAME
/// @brief Device power off reason extension name
#define ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_NAME "ZES_intel_experimental_device_power_off_reason"
#endif // ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Device power off reason extension Version(s)
typedef enum _zes_intel_device_power_off_reason_exp_version_t {
    ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_device_power_off_reason_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Device power off reason flags
///
/// @details
///     - These flags describe why the device is about to be powered off when
///       ::ZES_INTEL_DEVICE_STATE_EXP_FLAG_POWER_OFF_PENDING is set in
///       ::zes_device_ext_state_t.flags
///     - More than one flag may be set if the device is being powered off for
///       multiple concurrent reasons
typedef uint32_t zes_intel_device_power_off_reason_exp_flags_t;
typedef enum _zes_intel_device_power_off_reason_exp_flag_t {
    ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_NONE = 0,                       ///< No power off is pending for the device
    ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_FIRMWARE_DOWNLOAD = ZE_BIT(0),  ///< The device is being powered off for firmware download
    ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_THERMAL_TRIP = ZE_BIT(1),       ///< The device is being powered off due to a thermal trip
    ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_OOB_ALERT = ZE_BIT(2),          ///< The device is being powered off due to an out-of-band alert
    ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_OOB_RESET = ZE_BIT(3),          ///< The device is being powered off due to an out-of-band reset
    ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_CATASTROPHIC_ERROR = ZE_BIT(4), ///< The device is being powered off due to a catastrophic error
    ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_FORCE_UINT32 = 0x7fffffff
} zes_intel_device_power_off_reason_exp_flag_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Device power off reason
///
/// @details
///     - This structure is returned from ::zesIntelDeviceGetPowerOffReasonExp()
typedef struct _zes_intel_device_power_off_reason_exp_t {
    zes_structure_type_ext_t stype;                        ///< [in] type of this structure
    const void *pNext;                                     ///< [in][optional] must be null or a pointer to an extension-specific
                                                           ///< structure (i.e. contains stype and pNext).
    zes_intel_device_power_off_reason_exp_flags_t reasons; ///< [out] Reasons the device is being powered off, as a combination of
                                                           ///< ::zes_intel_device_power_off_reason_exp_flags_t.
} zes_intel_device_power_off_reason_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Get the reason(s) the device is about to be powered off
///
/// @details
///     - This function is intended to be called when
///       ::ZES_INTEL_DEVICE_STATE_EXP_FLAG_POWER_OFF_PENDING is set in
///       ::zes_device_ext_state_t.flags.
///     - An error is returned, and `pReason->reasons` is left unmodified, when no
///       power off is pending or the platform cannot attribute a cause.
///     - The application may call this function from simultaneous threads.
///     - The implementation of this function should be lock-free.
///
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_DEVICE_LOST
///     - ::ZE_RESULT_ERROR_NOT_AVAILABLE
///         + The platform is not reporting an alert reason.
///     - ::ZE_RESULT_ERROR_UNKNOWN
///         + The platform reported no reason, or a reason that is not recognized.
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///         + The platform does not support reporting the reason a device is being powered off.
///     - ::ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS
///         + User does not have permissions to query the reason the device is being powered off.
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hDevice`
///     - ::ZE_RESULT_ERROR_INVALID_NULL_POINTER
///         + `nullptr == pReason`
ze_result_t ZE_APICALL zesIntelDeviceGetPowerOffReasonExp(
    zes_device_handle_t hDevice,                     ///< [in] Sysman handle of the device.
    zes_intel_device_power_off_reason_exp_t *pReason ///< [in,out] Will contain the reason(s) the device is being powered off.
);

///////////////////////////////////////////////////////////////////////////////
/// @brief Intel experimental extension to the standard ::zes_event_type_flag_t
///
/// @details
///     - This flag extends the standard event flags (bits 0-15 defined by
///       ::zes_event_type_flag_t). It is a device scoped event, so it is
///       registered with ::zesDeviceEventRegister and reported in the `pEvents`
///       argument of the listen calls, like any standard event flag.
///     - Bit 16 is taken by the driver scoped
///       ::ZES_EVENT_TYPE_FLAG_INFO_LOG_CPER_DATA_AVAILABLE_EXT event, hence bit 17
///       is used here.
#define ZES_INTEL_EVENT_TYPE_EXP_FLAG_DEVICE_POWER_OFF_PENDING ZE_BIT(17) ///< Event is triggered when the device is about to be powered off (use
                                                                          ///< ::zesIntelDeviceGetPowerOffReasonExp() to determine the reason).

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_MEMORY_PAGE_OFFLINE_PROPERTY_EXP_NAME
/// @brief  Memory Page Offline Property extension name
#define ZES_INTEL_MEMORY_PAGE_OFFLINE_PROPERTY_EXP_NAME "ZES_intel_memory_page_offline_property"
#endif // ZES_INTEL_MEMORY_PAGE_OFFLINE_PROPERTY_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory Page Offline Property extension Version(s)
typedef enum _zes_intel_mem_page_offline_properties_exp_version_t {
    ZES_INTEL_MEM_PAGE_OFFLINE_PROPERTIES_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                                     ///< version 1.0
    ZES_INTEL_MEM_PAGE_OFFLINE_PROPERTIES_EXP_VERSION_1_1 = ZE_MAKE_VERSION(1, 1),                                     ///< version 1.1, adds ::zes_intel_mem_page_offline_properties_exp2_t
    ZES_INTEL_MEM_PAGE_OFFLINE_PROPERTIES_EXP_VERSION_CURRENT = ZES_INTEL_MEM_PAGE_OFFLINE_PROPERTIES_EXP_VERSION_1_1, ///< latest known version
    ZES_INTEL_MEM_PAGE_OFFLINE_PROPERTIES_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_mem_page_offline_properties_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory Page Offline Properties structure
typedef struct _zes_intel_mem_page_offline_properties_exp_t {
    zes_structure_type_ext_t stype; ///< [in] type of this structure
    void *pNext;                    ///< [in,out][optional] must be null or a pointer to an extension-specific
    uint32_t maxOfflinePages;       ///< [out] Maximum number of pages that can be offlined.
                                    ///< Returns 0 if page offline is not supported.
} zes_intel_mem_page_offline_properties_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory Page Offline Properties structure, version 2
///
/// @details
///     - This structure can be passed in the 'pNext' of ::zes_device_properties_t
///     - The maximum applies to the pages reported by
///       ::zesIntelDeviceMemoryGetPageOfflineStateExp2.
typedef struct _zes_intel_mem_page_offline_properties_exp2_t {
    zes_structure_type_ext_t stype; ///< [in] type of this structure
    void *pNext;                    ///< [in,out][optional] must be null or a pointer to an extension-specific
                                    ///< structure (i.e. contains stype and pNext).
    uint64_t maxOfflinePages;       ///< [out] Maximum number of pages that can be offlined.
                                    ///< Returns 0 if page offline is not supported, or if the
                                    ///< maximum could not be read.
} zes_intel_mem_page_offline_properties_exp2_t;

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_TEMP_CRITICAL_EXP_PROPERTIES_NAME
/// @brief Temperature critical properties extension name
#define ZES_INTEL_TEMP_CRITICAL_EXP_PROPERTIES_NAME "ZES_intel_experimental_temperature_critical_properties"
#endif // ZES_INTEL_TEMP_CRITICAL_EXP_PROPERTIES_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Temperature critical properties extension Version(s)
typedef enum _zes_intel_temp_critical_exp_properties_version_t {
    ZES_INTEL_TEMP_CRITICAL_EXP_PROPERTIES_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_TEMP_CRITICAL_EXP_PROPERTIES_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_TEMP_CRITICAL_EXP_PROPERTIES_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_temp_critical_exp_properties_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Temperature critical properties
///
/// @details
///     - This structure can be passed in the 'pNext' of ::zes_temp_properties_t
///     - The critical temperature is reported for ::ZES_TEMP_SENSORS_GPU and
///       ::ZES_TEMP_SENSORS_MEMORY sensors.
typedef struct _zes_intel_temp_critical_exp_properties_t {
    zes_structure_type_ext_t stype; ///< [in] type of this structure. Must be ZES_INTEL_STRUCTURE_TYPE_TEMP_CRITICAL_EXP_PROPERTIES
    void *pNext;                    ///< [in,out][optional] must be null or a pointer to an extension-specific
                                    ///< structure (i.e. contains stype and pNext).
    double criticalTemperature;     ///< [out] Severe overheating threshold in degrees Celsius of the domain
                                    ///< measured by the sensor. At or above it the hardware engages aggressive
                                    ///< protection, such as severe frequency clamping or fan overrides,
                                    ///< because standard throttling is no longer sufficient.
                                    ///< Returns 0 if the critical temperature is not available or cannot be retrieved.
} zes_intel_temp_critical_exp_properties_t;

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_ENGINE_ACTIVITY_COLLECTION_EXP_NAME
/// @brief Engine activity collection extension name
#define ZES_INTEL_ENGINE_ACTIVITY_COLLECTION_EXP_NAME "ZES_intel_experimental_engine_activity_collection"
#endif // ZES_INTEL_ENGINE_ACTIVITY_COLLECTION_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Engine activity collection extension Version(s)
typedef enum _zes_intel_engine_activity_collection_exp_version_t {
    ZES_INTEL_ENGINE_ACTIVITY_COLLECTION_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),     ///< version 1.0
    ZES_INTEL_ENGINE_ACTIVITY_COLLECTION_EXP_VERSION_CURRENT = ZE_MAKE_VERSION(1, 0), ///< latest known version
    ZES_INTEL_ENGINE_ACTIVITY_COLLECTION_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_engine_activity_collection_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Start the activity collection of an engine
///
/// @details
///     - This function allocates the resources, for example the performance counter file
///       descriptors, which ::zesEngineGetActivity reads the activity of the engine from.
///     - Activity collection is also started by the first ::zesEngineGetActivity call of an
///       engine handle, so calling this function is only needed to pay the cost of the
///       allocation up front, or to resume the collection of an engine which was stopped with
///       ::zesIntelEngineStopActivityCollectionExp.
///     - Calling this function for an engine which is already collecting does nothing and
///       returns ::ZE_RESULT_SUCCESS.
///     - The counters of an engine restart from zero every time its collection is started, so
///       the activity reported by the first ::zesEngineGetActivity call after this one must not
///       be compared with a sample taken before the collection was stopped.
///     - The application must not call this function from simultaneous threads with the same
///       engine handle.
///
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///         + The platform does not collect the engine activity from driver owned resources.
///     - ::ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS
///     - ::ZE_RESULT_ERROR_NOT_AVAILABLE
///     - ::ZE_RESULT_ERROR_UNKNOWN
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hEngine`
ze_result_t ZE_APICALL zesIntelEngineStartActivityCollectionExp(
    zes_engine_handle_t hEngine ///< [in] handle of the engine
);

///////////////////////////////////////////////////////////////////////////////
/// @brief Stop the activity collection of an engine
///
/// @details
///     - This function releases the resources, for example the performance counter file
///       descriptors, which ::zesEngineGetActivity reads the activity of the engine from. The
///       engine handle itself remains valid.
///     - This is meant for an application which keeps engine handles it does not query, as the
///       resources of an engine are held until its handle is destroyed otherwise.
///     - Calling this function for an engine which is not collecting does nothing and returns
///       ::ZE_RESULT_SUCCESS.
///     - A subsequent ::zesEngineGetActivity or ::zesIntelEngineStartActivityCollectionExp call
///       starts the collection again, with the counters of the engine restarting from zero.
///     - The application must not call this function from simultaneous threads with the same
///       engine handle, and must not call it while another function is using that handle.
///
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///         + The platform does not collect the engine activity from driver owned resources.
///     - ::ZE_RESULT_ERROR_UNKNOWN
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hEngine`
ze_result_t ZE_APICALL zesIntelEngineStopActivityCollectionExp(
    zes_engine_handle_t hEngine ///< [in] handle of the engine
);

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_DEVICE_RAS_CPER_ON_QUERY_EXP_NAME
/// @brief RAS CPER log generation on counter query extension name
#define ZES_INTEL_DEVICE_RAS_CPER_ON_QUERY_EXP_NAME "ZES_intel_experimental_device_ras_cper_on_query"
#endif // ZES_INTEL_DEVICE_RAS_CPER_ON_QUERY_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief RAS CPER log generation on counter query extension Version(s)
typedef enum _zes_intel_device_ras_cper_on_query_exp_version_t {
    ZES_INTEL_DEVICE_RAS_CPER_ON_QUERY_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                                  ///< version 1.0
    ZES_INTEL_DEVICE_RAS_CPER_ON_QUERY_EXP_VERSION_CURRENT = ZES_INTEL_DEVICE_RAS_CPER_ON_QUERY_EXP_VERSION_1_0, ///< latest known version
    ZES_INTEL_DEVICE_RAS_CPER_ON_QUERY_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_device_ras_cper_on_query_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Get whether a CPER log record is generated when a RAS error counter is queried
///
/// @details
///     - A RAS error counter query is any call which reads the error counters of the device,
///       for example ::zesRasGetState or ::zesRasGetStateExp2.
///     - This setting is device scoped. It applies to every RAS error set of the device,
///       and cannot be configured per sub-device.
///     - This setting does not affect the records which the device generates when it reports
///       an error. Those are always generated, whatever this setting is.
///     - The setting is owned by the kernel driver and is shared by every consumer of the
///       device on the system, so a value set by one process is observed by all of them and
///       persists after the process which set it exits.
///     - The application may call this function from simultaneous threads.
///
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///         + The product does not support generating CPER log records on a counter query.
///     - ::ZE_RESULT_ERROR_NOT_AVAILABLE
///         + The kernel driver of the device does not expose the setting.
///     - ::ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS
///         + User does not have permissions to read the setting.
///     - ::ZE_RESULT_ERROR_SURVIVABILITY_MODE_DETECTED
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hDevice`
///     - ::ZE_RESULT_ERROR_INVALID_NULL_POINTER
///         + `nullptr == pEnabled`
ze_result_t ZE_APICALL zesIntelDeviceRasGetCperOnQueryExp(
    zes_device_handle_t hDevice, ///< [in] Sysman handle of the device.
    ze_bool_t *pEnabled          ///< [out] true when a CPER log record is generated on a RAS
                                 ///< error counter query, false when it is not.
);

///////////////////////////////////////////////////////////////////////////////
/// @brief Start or stop the generation of a CPER log record when a RAS error counter is
///        queried
///
/// @details
///     - See ::zesIntelDeviceRasGetCperOnQueryExp for the scope and the lifetime of this
///       setting. It is device scoped and shared by every consumer of the device on the
///       system, so an application which changes it changes it for all of them.
///     - Setting this does not affect the records which the device generates when it reports
///       an error. Those are always generated, whatever this setting is.
///     - Calling this function with the value which is already set leaves the setting
///       unchanged. The call still needs the permissions to change the setting.
///     - The application must not call this function from simultaneous threads with the same
///       device handle.
///
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///         + The product does not support generating CPER log records on a counter query.
///     - ::ZE_RESULT_ERROR_NOT_AVAILABLE
///         + The kernel driver of the device does not expose the setting.
///     - ::ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS
///         + User does not have permissions to change the setting.
///     - ::ZE_RESULT_ERROR_SURVIVABILITY_MODE_DETECTED
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hDevice`
ze_result_t ZE_APICALL zesIntelDeviceRasSetCperOnQueryExp(
    zes_device_handle_t hDevice, ///< [in] Sysman handle of the device.
    ze_bool_t enable             ///< [in] true starts, false stops the generation of a CPER
                                 ///< log record on a RAS error counter query.
);

///////////////////////////////////////////////////////////////////////////////
#ifndef ZES_INTEL_MEMORY_CPU_VISIBLE_EXP_STATE_NAME
/// @brief Memory CPU visible state extension name
#define ZES_INTEL_MEMORY_CPU_VISIBLE_EXP_STATE_NAME "ZES_intel_experimental_memory_cpu_visible_state"
#endif // ZES_INTEL_MEMORY_CPU_VISIBLE_EXP_STATE_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory CPU visible state extension Version(s)
typedef enum _zes_intel_mem_cpu_visible_exp_state_version_t {
    ZES_INTEL_MEMORY_CPU_VISIBLE_EXP_STATE_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                                  ///< version 1.0
    ZES_INTEL_MEMORY_CPU_VISIBLE_EXP_STATE_VERSION_CURRENT = ZES_INTEL_MEMORY_CPU_VISIBLE_EXP_STATE_VERSION_1_0, ///< latest known version
    ZES_INTEL_MEMORY_CPU_VISIBLE_EXP_STATE_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_mem_cpu_visible_exp_state_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Query the CPU visible (host accessible through the PCI BAR) portion of
///        a device local memory (VRAM) module.
/// This structure can be passed in the 'pNext' of zes_mem_state_t
///
/// @details
///     - On full BAR systems cpuVisibleSize is equal to the size of the memory
///       region. On small BAR systems it is smaller than the region size.
///     - Both values are 0 for memory modules that are not device local memory,
///       or when the kernel driver does not report them.
///     - cpuVisibleUsed is currently reported only for devices that use the Xe
///       kernel driver on Linux. On other devices it is 0.
typedef struct _zes_intel_mem_cpu_visible_exp_state_t {
    zes_structure_type_ext_t stype; ///< [in] type of this structure. Must be ZES_INTEL_STRUCTURE_TYPE_MEMORY_CPU_VISIBLE_EXP_STATE
    void *pNext;                    ///< [in][optional] must be null or a pointer to an extension-specific
                                    ///< structure (i.e. contains stype and pNext).
    uint64_t cpuVisibleSize;        ///< [out] Size in bytes of the CPU visible portion of the memory module.
    uint64_t cpuVisibleUsed;        ///< [out] Estimate in bytes of the CPU visible memory currently used.
} zes_intel_mem_cpu_visible_exp_state_t;
#ifndef ZES_INTEL_MEMORY_BANDWIDTH_SAMPLE_EXP_NAME
/// @brief Memory bandwidth sample extension name
#define ZES_INTEL_MEMORY_BANDWIDTH_SAMPLE_EXP_NAME "ZES_intel_experimental_memory_bandwidth_sample"
#endif // ZES_INTEL_MEMORY_BANDWIDTH_SAMPLE_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory bandwidth sample extension Version(s)
typedef enum _zes_intel_memory_bandwidth_sample_exp_version_t {
    ZES_INTEL_MEMORY_BANDWIDTH_SAMPLE_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                                 ///< version 1.0
    ZES_INTEL_MEMORY_BANDWIDTH_SAMPLE_EXP_VERSION_CURRENT = ZES_INTEL_MEMORY_BANDWIDTH_SAMPLE_EXP_VERSION_1_0, ///< latest known version
    ZES_INTEL_MEMORY_BANDWIDTH_SAMPLE_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zes_intel_memory_bandwidth_sample_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Properties of the memory bandwidth samples of a memory module
///
/// @details
///     - This structure may be returned from ::zesMemoryGetProperties via the `pNext` member
///       of ::zes_mem_properties_t.
///     - The application allocates the buffers which ::zesIntelMemoryBandwidthSampleGetExp fills,
///       using sampleSize.
///     - If the memory module does not support memory bandwidth samples, ::zesMemoryGetProperties
///       returns ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE when this structure is chained.
typedef struct _zes_intel_mem_bandwidth_sample_properties_exp_t {
    zes_structure_type_ext_t stype; ///< [in] type of this structure
    void *pNext;                    ///< [in,out][optional] must be null or a pointer to an extension-specific
                                    ///< structure (i.e. contains stype and pNext).
    size_t sampleSize;              ///< [out] size in bytes of the buffer that the application must allocate
                                    ///< for each sample passed to ::zesIntelMemoryBandwidthSampleGetExp.
    double maxSampleInterval;       ///< [out] maximum time in seconds between the two samples passed to
                                    ///< ::zesIntelMemoryBandwidthSampleCalculateExp for which the result is
                                    ///< valid. The bandwidth counters of the device wrap around, and a longer
                                    ///< interval can hide a wrap around and give a wrong result.
} zes_intel_mem_bandwidth_sample_properties_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Memory bandwidth computed from two memory bandwidth samples
///
/// @details
///     - This structure is returned from ::zesIntelMemoryBandwidthSampleCalculateExp
typedef struct _zes_intel_mem_bandwidth_exp_t {
    zes_structure_type_ext_t stype; ///< [in] type of this structure
    void *pNext;                    ///< [in,out][optional] must be null or a pointer to an extension-specific
                                    ///< structure (i.e. contains stype and pNext).
    uint64_t readBandwidth;         ///< [out] read bandwidth between the two samples, in bytes per second.
    uint64_t writeBandwidth;        ///< [out] write bandwidth between the two samples, in bytes per second.
    uint64_t intervalUs;            ///< [out] time in microseconds between the two samples.
} zes_intel_mem_bandwidth_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Take a memory bandwidth sample of a memory module
///
/// @details
///     - The sample holds the raw bandwidth counters of the memory module and the time at which
///       they were read. Its content is opaque to the application.
///     - Pass two samples to ::zesIntelMemoryBandwidthSampleCalculateExp to get the bandwidth
///       between them.
///
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///         + The product does not support memory bandwidth samples.
///     - ::ZE_RESULT_ERROR_NOT_AVAILABLE
///         + The bandwidth counters could not be read.
///     - ::ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hMemory`
///     - ::ZE_RESULT_ERROR_INVALID_NULL_POINTER
///         + `nullptr == pSample`
///     - ::ZE_RESULT_ERROR_INVALID_SIZE
///         + sampleSize is smaller than the sampleSize of
///           ::zes_intel_mem_bandwidth_sample_properties_exp_t
ze_result_t ZE_APICALL zesIntelMemoryBandwidthSampleGetExp(
    zes_mem_handle_t hMemory, ///< [in] handle of the memory module
    size_t sampleSize,        ///< [in] size in bytes of the buffer pointed to by pSample
    void *pSample             ///< [in,out] buffer which will contain the sample
);

///////////////////////////////////////////////////////////////////////////////
/// @brief Compute the memory bandwidth between two memory bandwidth samples
///
/// @details
///     - Both samples must be taken with ::zesIntelMemoryBandwidthSampleGetExp from the same
///       memory module, pSampleStart before pSampleEnd.
///     - The samples must be taken no more than maxSampleInterval apart, see
///       ::zes_intel_mem_bandwidth_sample_properties_exp_t.
///
/// @returns
///     - ::ZE_RESULT_SUCCESS
///     - ::ZE_RESULT_ERROR_UNINITIALIZED
///     - ::ZE_RESULT_ERROR_UNSUPPORTED_FEATURE
///         + The product does not support memory bandwidth samples.
///     - ::ZE_RESULT_ERROR_INVALID_ARGUMENT
///         + A sample was not taken with ::zesIntelMemoryBandwidthSampleGetExp for this memory
///           module, or pSampleEnd was not taken after pSampleStart.
///         + The samples were taken more than maxSampleInterval apart.
///     - ::ZE_RESULT_ERROR_INVALID_NULL_HANDLE
///         + `nullptr == hMemory`
///     - ::ZE_RESULT_ERROR_INVALID_NULL_POINTER
///         + `nullptr == pSampleStart`
///         + `nullptr == pSampleEnd`
///         + `nullptr == pBandwidth`
///     - ::ZE_RESULT_ERROR_INVALID_SIZE
///         + sampleSize is smaller than the sampleSize of
///           ::zes_intel_mem_bandwidth_sample_properties_exp_t
ze_result_t ZE_APICALL zesIntelMemoryBandwidthSampleCalculateExp(
    zes_mem_handle_t hMemory,                 ///< [in] handle of the memory module
    size_t sampleSize,                        ///< [in] size in bytes of each of the two samples
    const void *pSampleStart,                 ///< [in] sample taken at the start of the interval
    const void *pSampleEnd,                   ///< [in] sample taken at the end of the interval
    zes_intel_mem_bandwidth_exp_t *pBandwidth ///< [in,out] will contain the bandwidth between the samples
);

#if defined(__cplusplus)
} // extern "C"
#endif

#endif // _ZES_INTEL_GPU_SYSMAN_H
