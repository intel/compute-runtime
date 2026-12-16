/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#ifndef _ZET_INTEL_GPU_METRIC_H
#define _ZET_INTEL_GPU_METRIC_H

#include "level_zero/ze_intel_results.h"
#include "level_zero/ze_stypes.h"
#include <level_zero/zet_api.h>

#if defined(__cplusplus)
#pragma once
extern "C" {
#endif

#include <stdint.h>

#define ZET_INTEL_GPU_METRIC_VERSION_MAJOR 0
#define ZET_INTEL_GPU_METRIC_VERSION_MINOR 2
#define ZET_INTEL_MAX_METRIC_GROUP_NAME_PREFIX_EXP 64u
#define ZET_INTEL_METRIC_PROGRAMMABLE_PARAM_TYPE_GENERIC_EXP (0x7ffffffe)

#ifndef ZET_INTEL_METRIC_SCOPES_EXP_NAME
/// @brief Extension name to query Intel Metric Scopes operations
#define ZET_INTEL_METRIC_SCOPES_EXP_NAME "ZET_intel_metric_scopes"
#endif // ZET_INTEL_METRIC_SCOPES_EXP_NAME
typedef enum _zet_intel_metric_scopes_exp_version_t {
    ZET_INTEL_METRIC_SCOPES_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                       ///< version 1.0
    ZET_INTEL_METRIC_SCOPES_EXP_VERSION_1_1 = ZE_MAKE_VERSION(1, 1),                       ///< version 1.1
    ZET_INTEL_METRIC_SCOPES_EXP_VERSION_CURRENT = ZET_INTEL_METRIC_SCOPES_EXP_VERSION_1_1, ///< latest known version
    ZET_INTEL_METRIC_SCOPES_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zet_intel_metric_scopes_exp_version_t;

/// @brief Handle of metric scope
struct _zet_intel_metric_scope_exp_handle_t {};
typedef struct _zet_intel_metric_scope_exp_handle_t *zet_intel_metric_scope_exp_handle_t;

#define ZET_INTEL_MAX_METRIC_SCOPE_NAME_EXP 64u
#define ZET_INTEL_MAX_METRIC_SCOPE_DESCRIPTION_EXP 128u

/// @brief Query an metric scope properties
typedef struct _zet_intel_metric_scope_properties_exp_t {
    zet_structure_type_ext_t stype;                               ///< [in] type of this structure
    void *pNext;                                                  ///< [in][optional] must be null or a pointer to an extension-specific
                                                                  ///< structure (i.e. contains stype and pNext).
    uint16_t iD;                                                  ///< [out ]ID will be equal to the index of the metric scope in the
                                                                  ///> array returned by zetIntelMetricScopesGetExp()
    char name[ZET_INTEL_MAX_METRIC_SCOPE_NAME_EXP];               ///< [out] name of the metric scope.
                                                                  ///< The name is expected to be a human readable string.
                                                                  ///< The name can be used to identify the metric scope in the UI.
    char description[ZET_INTEL_MAX_METRIC_SCOPE_DESCRIPTION_EXP]; ///< [out] description of the metric scope.
                                                                  ///< The description is expected to be a human readable string.
} zet_intel_metric_scope_properties_exp_t;

ze_result_t ZE_APICALL zetIntelMetricScopesGetExp(
    zet_context_handle_t hContext,                        ///< [in] handle of the context object
    zet_device_handle_t hDevice,                          ///< [in] handle of the device
    uint32_t *pMetricScopesCount,                         ///< [in,out] pointer to the number of metric scopes available for the device.
                                                          ///< If set to zero, then the driver shall update the value with the total
                                                          ///< number of metric scopes available for the device.
    zet_intel_metric_scope_exp_handle_t *phMetricScopes); ///< [out][optional] [range(0, *pMetricScopesCount)] array of metric scopes handles
                                                          ///< available for the device. If pMetricScopesCount is greater than zero but
                                                          ///< less than the total number of metric scopes available for the device,
                                                          ///< then driver shall only return that number of metric scopes.

ze_result_t ZE_APICALL zetIntelMetricScopeGetPropertiesExp(
    zet_intel_metric_scope_exp_handle_t hMetricScope,                 ///< [in] handle of the metric scope
    zet_intel_metric_scope_properties_exp_t *pMetricScopeProperties); ///< [out] pointer to the metric scope properties structure

ze_result_t ZE_APICALL zetIntelMetricSupportedScopesGetExp(
    zet_metric_handle_t hMetric,                    ///< [in] handle of the metric
    uint32_t *pCount,                               ///< [in,out] pointer to the number of metric scopes available for the metric.
                                                    ///< If set to zero, then the driver shall update the value with the total
                                                    ///< number of metric scopes available for the metric.
    zet_intel_metric_scope_exp_handle_t *phScopes); ///< [out][optional] [range(0, *pCount)] array of metric scopes handles
                                                    ///< available for the metric. If pCount is greater than zero but
                                                    ///< less than the total number of metric scopes available for the metric,
                                                    ///< then driver shall only return that number of metric scopes.

#ifndef ZET_INTEL_METRIC_CALCULATION_EXP_NAME
/// @brief Extension name to query Intel Metric Calculation operations
#define ZET_INTEL_METRIC_CALCULATION_EXP_NAME "ZET_intel_metric_calculation"
#endif // ZET_INTEL_METRIC_CALCULATION_EXP_NAME
///////////////////////////////////////////////////////////////////////////////
/// @brief Metric Calculation extension Version(s)
typedef enum _zet_intel_metric_calculation_exp_version_t {
    ZET_INTEL_METRIC_CALCULATION_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                            ///< version 1.0
    ZET_INTEL_METRIC_CALCULATION_EXP_VERSION_1_1 = ZE_MAKE_VERSION(1, 1),                            ///< version 1.1
    ZET_INTEL_METRIC_CALCULATION_EXP_VERSION_CURRENT = ZET_INTEL_METRIC_CALCULATION_EXP_VERSION_1_1, ///< latest known version
    ZET_INTEL_METRIC_CALCULATION_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zet_intel_metric_calculation_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Query metric group calculation properties
/// This structure can be passed in the 'pNext' of zet_metric_group_properties_t
typedef struct _zet_intel_metric_group_calculation_properties_exp_t {
    zet_structure_type_ext_t stype; ///< [in] type of this structure
    void *pNext;                    ///< [in][optional] must be null or a pointer to an extension-specific
                                    ///< structure (i.e. contains stype and pNext).
    bool isTimeFilterSupported;     ///< [out] Flag to indicate if the metric group supports time filtering for
                                    ///< metrics calculation.
} zet_intel_metric_group_calculation_properties_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Handle of metric calculation operation
struct _zet_intel_metric_calculation_operation_exp_handle_t {};
typedef struct _zet_intel_metric_calculation_operation_exp_handle_t *zet_intel_metric_calculation_operation_exp_handle_t;

typedef struct _zet_intel_metric_calculation_time_window_exp_t {
    uint64_t windowStart; ///< [in] starting time in nanoseconds of the raw data to where WindowSize
                          ///< is selected. If WindowStart + WindowSize is bigger than the total
                          ///< time of the raw data collected, only a fraction of the window will be used.
    uint64_t windowSize;  ///< [in] size in nanoseconds of the faction of the raw data used for calculation.
} zet_intel_metric_calculation_time_window_exp_t;

typedef struct _zet_intel_metric_calculation_exp_desc_t {
    zet_structure_type_ext_t stype;                                          ///< [in] type of this structure
    const void *pNext;                                                       ///< [in][optional] must be null or a pointer to an extension-specific
                                                                             ///< structure (i.e. contains stype and pNext).
    uint32_t metricGroupCount;                                               ///< [in] [in] count for metric group handles in metric hMetricGroups array.
                                                                             ///< If set to 0, then phMetricGroups must be null
    zet_metric_group_handle_t *phMetricGroups;                               ///< [in] [optional][range(0, metricGroupCount)] array of metric group
                                                                             ///< handles to filter metric groups to be calculated.
    uint32_t metricCount;                                                    ///< [in] number of metrics handles in the phMetrics array. If set to 0, then
                                                                             ///< phMetrics must be null.
    zet_metric_handle_t *phMetrics;                                          ///< [in][optional] [range(0, metricsCount)] array of metrics handles to filter
                                                                             ///< metrics to be calculated. phMetrics are additionally calculated even if repeated
                                                                             ///< in phMetricGroups.
    uint32_t timeWindowsCount;                                               ///< [in-out] number of time windows in pCalculationTimeWindows. Must be 0 if disabled.
                                                                             ///< If set to 0, then pCalculationTimeWindows must be null. On output, is set to the
                                                                             ///< number of time windows that the calculation operation will use
    zet_intel_metric_calculation_time_window_exp_t *pCalculationTimeWindows; ///< [in][optional][range(0,timeWindowsCount)] array containing the list of time windows
                                                                             ///< to filter metrics data
                                                                             ///< to be used for metrics calculation. Must be null if disabled.
    uint64_t timeAggregationWindow;                                          ///< [in-out] size in nanoseconds used to divide in time the raw data and calculate results.
                                                                             ///< The API will return one report per aggregation window. Must not be 0. When set to
                                                                             ///< uint64_t_MAX will include all rawdata in a single time window. If the timeAggregationWindow
                                                                             ///< is bigger than the total time of the raw data collected, will be same as uint64_t_MAX. This
                                                                             ///< may produce that when calling zetIntelMetricCalculateValuesExp()  setting lastCall= false,
                                                                             ///< the API returns zero results and cache partial results until called with lastCall=true. When
                                                                             ///< timeAggregationWindow is not a perfect divisor of the total time,  the last window may have two
                                                                             ///< behaviors (depending on the metric source) a) the window is expected to be smaller; b) zero
                                                                             ///< results are returned and partial results are cached (unless lastCall is set to true). When
                                                                             ///< CalculationTimeWindows are used, the API will limit the maximum timeAggregationWindow to
                                                                             ///< the size of each CalculationTimeWindow individually. When timeAggregationWindow is smaller
                                                                             ///< than a given CalculationTimeWindow, the CalculationTimeWindow will be divided into
                                                                             ///< timeAggregationWindow sections for aggregation, with the last fraction being smaller when
                                                                             ///< there is no perfect division. On output, is set to the size of  the aggregation window the
                                                                             ///< calculation operation will use.
    uint32_t metricScopesCount;                                              ///< [in] number of metric scopes in metric scopes handles. Must not be 0, otherwise error is returned.
    zet_intel_metric_scope_exp_handle_t *phMetricScopes;                     ///< [in][optional] [range (0, metricScopesCount)] array of metric scopes handles to use for calculation.
                                                                             ///< Duplicated entries will be removed. Metrics not supporting any of the scopes provided will be excluded
                                                                             ///< from the calculation operation. The calculation operation creation will fail if no metric supports
                                                                             ///< any of the provided scopes since it cannot be empty.
} zet_intel_metric_calculation_exp_desc_t;
typedef enum _zet_intel_metric_calculation_result_status_exp_t {
    ZET_INTEL_METRIC_CALCULATION_EXP_RESULT_VALID = 0,
    ZET_INTEL_METRIC_CALCULATION_EXP_RESULT_INVALID,
    ZET_INTEL_METRIC_CALCULATION_EXP_RESULT_FORCE_UINT32 = 0x7fffffff
} zet_intel_metric_calculation_result_status_exp_t;

typedef struct _zet_intel_metric_result_exp_t {
    zet_value_t value;                                             ///< [out] metric result calculated metric value
    zet_intel_metric_calculation_result_status_exp_t resultStatus; ///< [out] type of the result for the filters applied to the calculation.
} zet_intel_metric_result_exp_t;

ze_result_t ZE_APICALL
zetIntelMetricCalculationOperationCreateExp(
    zet_context_handle_t hContext,                                                ///< [in] handle of the context object
    zet_device_handle_t hDevice,                                                  ///< [in] handle of the device
    zet_intel_metric_calculation_exp_desc_t *pCalculationDesc,                    ///< [in] pointer to structure with filters and operations to perform
                                                                                  ///< at calculation time.
    zet_intel_metric_calculation_operation_exp_handle_t *phCalculationOperation); ///< [out] Calculation operation handle

ze_result_t ZE_APICALL
zetIntelMetricCalculationOperationDestroyExp(
    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation); ///< [in] Calculation operation handle

ze_result_t ZE_APICALL zetIntelMetricCalculationOperationGetReportFormatExp(
    zet_intel_metric_calculation_operation_exp_handle_t phCalculationOperation, ///< [in] Calculation operation handle
    uint32_t *pCount,                                                           ///< [in,out] pointer to the number of metrics in the output report from
                                                                                ///< calculation operations. If set to zero, then the driver shall update
                                                                                ///< the value with the total number of metrics to be included in the
                                                                                ///< calculation results report. If count is greater than the total number
                                                                                ///< of metrics to be included in the calculation results report, then the
                                                                                ///< driver shall update the value with the actual number.  If count is
                                                                                ///< smaller than the total number of metrics to be included in the
                                                                                ///< calculation results report, then ZE_RESULT_ERROR_INVALID_ARGUMENT
                                                                                ///< will be returned since this parameter is not intended for
                                                                                ///< filtering metrics.
    zet_metric_handle_t *phMetrics,                                             ///< [out][optional] [range(0, pCount)] array of metrics handles
                                                                                ///< with the order in which results will be found in output report of
                                                                                ///< calculation operations
    zet_intel_metric_scope_exp_handle_t *phMetricScopes);                       ///< [out] [range(0, *pCount)] array of metric scopes handles
                                                                                ///< corresponding to each metric in phMetrics

ze_result_t ZE_APICALL zetIntelMetricCalculationOperationGetExcludedMetricsExp(
    zet_intel_metric_calculation_operation_exp_handle_t phCalculationOperation, ///< [in] Calculation operation handle
    uint32_t *pCount,                                                           ///< [in,out] pointer to the number of metrics excluded from the output report.
                                                                                ///< If set to zero, then the driver shall update the value with the total number
                                                                                ///< of metrics excluded. If count is greater than the total number
                                                                                ///< of metrics excluded, then the driver shall update the value with the
                                                                                ///< actual number. If count is smaller than the total number of metrics
                                                                                ///< excluded then ZE_RESULT_ERROR_INVALID_ARGUMENT will be returned
                                                                                ///< since this parameter is not intended for filtering metrics.
    zet_metric_handle_t *phMetrics);                                            ///< [out][optional] [range(0, pMetricsCount)] array of metrics handles
                                                                                ///< excluded from the output report of calculation operations
ze_result_t ZE_APICALL
zetIntelMetricCalculateValuesExp(
    const size_t rawDataSize,                                                  ///< [in] size in bytes of raw data buffer.
    const uint8_t *pRawData,                                                   ///< [in,out][range(0, *rawDataSize)] buffer containing data in raw format
    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation, ///< [in] Calculation operation handle
    bool lastCall,                                                             ///< [in] flag to indicate the if the current is the last call call for the given data.
                                                                               ///< If false, the driver may cache data as needed for subsequent calls.
                                                                               ///< If true, the driver will finalize the calculations using available data and clear caches.
    size_t *usedDataSize,                                                      ///< [out] The number raw bytes processed. User is expected to advance pRawData
                                                                               ///< pointer by this amount if calling this function subsequently.
    uint32_t *pTotalMetricReportCount,                                         ///< [in,out] [optional] pointer to the total number of metric reports calculated,
                                                                               ///< Must not be zero. If count is greater than zero but less than the
                                                                               ///< total number of reports available in the raw data, then only that number of
                                                                               ///< reports will be calculated. If count is greater than the number of reports
                                                                               ///< available in the raw data buffer, then the driver shall update the value with
                                                                               ///< the actual number of metric reports calculated.
    zet_intel_metric_result_exp_t *pMetricResults);                            ///< [in,out][range(0, *pTotalMetricReportCount x reportSize)] buffer of calculated
                                                                               ///< metrics results. Report size is retrieved by the number of metrics returned by zetIntelMetricCalculationOperationGetReportFormatExp()

#ifndef ZET_INTEL_METRICS_RUNTIME_ENABLE_DISABLE_EXP_NAME
/// @brief Extension name for enabling and disabling Intel Metrics collection
#define ZET_INTEL_METRICS_RUNTIME_ENABLE_DISABLE_EXP_NAME "ZET_intel_metrics_runtime_enable_disable"
#endif // ZET_INTEL_METRICS_RUNTIME_ENABLE_DISABLE_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Metrics Runtime Enable Disable extension Version(s)
typedef enum _zet_intel_metrics_runtime_enable_disable_exp_version_t {
    ZET_INTEL_METRICS_RUNTIME_ENABLE_DISABLE_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                                        ///< version 1.0
    ZET_INTEL_METRICS_RUNTIME_ENABLE_DISABLE_EXP_VERSION_CURRENT = ZET_INTEL_METRICS_RUNTIME_ENABLE_DISABLE_EXP_VERSION_1_0, ///< latest known version
    ZET_INTEL_METRICS_RUNTIME_ENABLE_DISABLE_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zet_intel_metrics_runtime_enable_disable_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief This API Enables Metric collection for a device if not already enabled.
/// If device is a root-device, then its sub-devices are also enabled.
/// This API can be used as runtime alternative to setting ZET_ENABLE_METRICS=1.
ze_result_t ZE_APICALL zetIntelDeviceEnableMetricsExp(zet_device_handle_t hDevice);

///////////////////////////////////////////////////////////////////////////////
/// @brief This API Disables Metric for a device, if it was previously enabled.
/// If device is a root-device, then its sub-devices are also disabled.
/// The application has to ensure that all metric operations are complete and
/// all metric resources are released before this API is called.
/// If there are metric operations in progress, then ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE
/// is returned.
ze_result_t ZE_APICALL zetIntelDeviceDisableMetricsExp(zet_device_handle_t hDevice);

#ifndef ZET_INTEL_METRIC_HW_BUFFER_SIZE_EXP_NAME
/// @brief Extension name for query to read the Intel Level Zero Driver Version String
#define ZET_INTEL_METRIC_HW_BUFFER_SIZE_EXP_NAME "ZET_intel_get_hw_buffer_size"
#endif // ZET_INTEL_METRIC_HW_BUFFER_SIZE_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Maximum Hw Buffer Size extension Version(s)
typedef enum _zet_intel_metric_hw_buffer_size_exp_version_t {
    ZET_INTEL_METRIC_HW_BUFFER_SIZE_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                               ///< version 1.0
    ZET_INTEL_METRIC_HW_BUFFER_SIZE_EXP_VERSION_CURRENT = ZET_INTEL_METRIC_HW_BUFFER_SIZE_EXP_VERSION_1_0, ///< latest known version
    ZET_INTEL_METRIC_HW_BUFFER_SIZE_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zet_intel_metric_hw_buffer_size_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Metric hardware buffer size descriptor
/// This descriptor can be used as a "pNext" value to the zet_metric_streamer_desc_t.
/// This descriptor allow to request and query the allocated HW buffer size in bytes.
/// The sizeInBytes should not be used to estimate buffer overflow scenario (Use notifyNReports to detect it).
typedef struct _zet_intel_metric_hw_buffer_size_exp_desc_t {
    zet_structure_type_ext_t stype; ///< [in] type of this structure
    const void *pNext;              ///< [in][optional] must be null or a pointer to an extension-specific
                                    ///< structure (i.e. contains stype and pNext).
    size_t sizeInBytes;             ///< [in,out] size of the hardware buffer size in bytes.
                                    ///< If the requested value cannot be supported,
                                    ///< then the driver may use a value that can be supported and shall update this member.
                                    ///< When hNotificationEvent is set as input has precedence over hw_buffer_size_exp_desc_t when setting HW buffer size.
                                    ///< The actual size used by the HW will be updated in "sizeInBytes" member by the implementation.
} zet_intel_metric_hw_buffer_size_exp_desc_t;

#ifndef ZET_INTEL_METRIC_TYPE_IP_BITS_EXP_NAME
/// @brief Extension name to query the valid bits in metrics type IP
#define ZET_INTEL_METRIC_TYPE_IP_BITS_EXP_NAME "ZET_intel_metric_type_ip_bits"
#endif // ZET_INTEL_METRIC_TYPE_IP_BITS_EXP_NAME

////////////////////////////////////////////////////////////////////////////////
/// @brief Metric Type IP Valid Bits extension Version(s)
typedef enum _zet_intel_metric_type_ip_bits_exp_version_t {
    ZET_INTEL_METRIC_TYPE_IP_BITS_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                             ///< version 1.0
    ZET_INTEL_METRIC_TYPE_IP_BITS_EXP_VERSION_CURRENT = ZET_INTEL_METRIC_TYPE_IP_BITS_EXP_VERSION_1_0, ///< latest known version
    ZET_INTEL_METRIC_TYPE_IP_BITS_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zet_intel_metric_type_ip_bits_exp_version_t;

/////////////////////////////////////////////////////////////////////////////

#ifndef ZET_INTEL_MAX_CALCULATION_API_NAME_EXP
/// @brief Maximum calculation API name string size
#define ZET_INTEL_MAX_CALCULATION_API_NAME_EXP 256
#endif // ZET_INTEL_MAX_CALCULATION_API_NAME_EXP

/////////////////////////////////////////////////////////////////////////////
/// @brief Metrics type IP valid bits descriptor
/// Structure describing the valid bits and alignment requirements for the IP metric type address calculation.

typedef struct _zet_intel_metric_type_ip_bits_exp_t {
    uint32_t ipValidBits;                                            ///< [out] number of valid bits in metric type ZET_METRIC_TYPE_IP, before shifting left.
                                                                     ///< If the metric type ZET_METRIC_TYPE_IP is not supported in the queried metric group,
                                                                     ///< this value will be 0.
    uint32_t ipShiftLeftBitCount;                                    ///< [out] number of bits the IP address must be shifted left for alignment applicable to the
                                                                     ///< API listed in calculationApiName.
    char calculationApiName[ZET_INTEL_MAX_CALCULATION_API_NAME_EXP]; ///< [out] name of the Calculation API for the metric type.
    uint64_t reserved;                                               ///< [out] reserved for future use, must be zero.
} zet_intel_metric_type_ip_bits_exp_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief This API is used to query metric type IP valid bits and alignment requirements for each supported Calculation API.
ze_result_t ZE_APICALL zetIntelMetricTypeIpBitsExp(zet_metric_group_handle_t metricGroup,                      ///< [in] handle of the metric group
                                                   uint32_t *apiCount,                                         ///< [in,out] pointer to the number of API entries.
                                                                                                               ///< If count is zero, then the driver shall update the value with the
                                                                                                               ///< the number of APIs that support calculating the metric type IP.
                                                                                                               ///< If the metric type ZET_METRIC_TYPE_IP is not supported in the queried metric group,
                                                                                                               ///< this value will be 0.
                                                   zet_intel_metric_type_ip_bits_exp_t *pMetricTypeIpBitsExp); ///< [in,out][optional][range(0, *apiCount)] pointer to the array of structures describing
                                                                                                               ///< the bits for each API entry.

#ifndef ZET_INTEL_METRIC_GROUP_PARENT_EXP_NAME
/// @brief Extension name to query the parent group of Intel metric groups
#define ZET_INTEL_METRIC_GROUP_PARENT_EXP_NAME "ZET_intel_metric_group_parent"
#endif // ZET_INTEL_METRIC_GROUP_PARENT_EXP_NAME

///////////////////////////////////////////////////////////////////////////////
/// @brief Metric Group Parent extension Version(s)
typedef enum _zet_intel_metric_group_parent_exp_version_t {
    ZET_INTEL_METRIC_GROUP_PARENT_EXP_VERSION_1_0 = ZE_MAKE_VERSION(1, 0),                             ///< version 1.0
    ZET_INTEL_METRIC_GROUP_PARENT_EXP_VERSION_CURRENT = ZET_INTEL_METRIC_GROUP_PARENT_EXP_VERSION_1_0, ///< latest known version
    ZET_INTEL_METRIC_GROUP_PARENT_EXP_VERSION_FORCE_UINT32 = 0x7fffffff
} zet_intel_metric_group_parent_exp_version_t;

///////////////////////////////////////////////////////////////////////////////
/// @brief Query the parent group a metric group belongs to.
/// Metric groups with the same name but different parent groups collect data from different places.
/// This structure can be passed in the 'pNext' of zet_metric_group_properties_t
typedef struct _zet_intel_metric_group_parent_properties_exp_t {
    zet_structure_type_ext_t stype;                     ///< [in] type of this structure
    void *pNext;                                        ///< [in][optional] must be null or a pointer to an extension-specific
                                                        ///< structure (i.e. contains stype and pNext).
    uint32_t id;                                        ///< [out] ID of the parent group, the same for all metric groups
                                                        ///< of one parent group on the device.
    char name[ZET_MAX_METRIC_GROUP_NAME];               ///< [out] name of the parent group, a human readable string.
    char description[ZET_MAX_METRIC_GROUP_DESCRIPTION]; ///< [out] description of the parent group, a human readable string.
} zet_intel_metric_group_parent_properties_exp_t;

#if defined(__cplusplus)
} // extern "C"
#endif

#endif //_ZET_INTEL_GPU_METRIC_H
