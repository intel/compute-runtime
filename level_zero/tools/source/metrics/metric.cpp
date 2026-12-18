/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/tools/source/metrics/metric.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/sub_device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"

#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/tools/source/metrics/metric_ip_sampling_source.h"
#include "level_zero/tools/source/metrics/metric_oa_source.h"

#include <algorithm>
#include <map>
#include <unordered_set>
#include <utility>

namespace L0 {

void MetricSource::getMetricGroupSourceIdProperty(zet_base_properties_t *property) {

    zet_metric_source_id_exp_t *groupProperty = reinterpret_cast<zet_metric_source_id_exp_t *>(property);
    groupProperty->sourceId = type;
}

void MetricSource::initComputeMetricScopes(MetricDeviceContext &metricDeviceContext) {

    if (!metricDeviceContext.isComputeMetricScopesInitialized()) {
        if (metricDeviceContext.isMultiDeviceCapable()) {
            // When supported, aggregated scope should be first (ID 0)
            auto &l0GfxCoreHelper = metricDeviceContext.getDevice().getNEODevice()->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
            if (l0GfxCoreHelper.supportMetricsAggregation()) {
                metricDeviceContext.addMetricScope(aggregatedScopeName, aggregatedScopeDescription, 0);
            }

            auto device = &metricDeviceContext.getDevice();

            for (uint32_t i = 0; i < device->numSubDevices; i++) {
                auto neoSubDevice = static_cast<NEO::SubDevice *>(device->subDevices[i]->getNEODevice());
                uint32_t subDeviceIndex = neoSubDevice->getSubDeviceIndex();

                std::string scopeName = std::string(computeScopeNamePrefix) + std::to_string(subDeviceIndex);
                std::string scopeDesc = std::string(computeScopeDescriptionPrefix) + std::to_string(subDeviceIndex);
                metricDeviceContext.addMetricScope(scopeName, scopeDesc, subDeviceIndex);
            }
        } else {
            auto subDeviceIndex = metricDeviceContext.getSubDeviceIndex();
            std::string scopeName = std::string(computeScopeNamePrefix) + std::to_string(subDeviceIndex);
            std::string scopeDesc = std::string(computeScopeDescriptionPrefix) + std::to_string(subDeviceIndex);
            metricDeviceContext.addMetricScope(scopeName, scopeDesc, subDeviceIndex);
        }

        metricDeviceContext.setComputeMetricScopeInitialized();
    }
}

uint32_t MetricSource::getRootDevMetricComputeScopeIdForSubDevice(MetricDeviceContext &metricDeviceContext) {
    UNRECOVERABLE_IF(metricDeviceContext.getDevice().getNEODevice()->isSubDevice() == false);
    uint32_t scopeId = metricDeviceContext.getSubDeviceIndex();
    auto &l0GfxCoreHelper = metricDeviceContext.getDevice().getNEODevice()->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
    if (l0GfxCoreHelper.supportMetricsAggregation()) {
        scopeId++;
    }
    return scopeId;
}

uint32_t MetricSource::getSubDeviceIdForComputeScopeId(MetricDeviceContext &metricDeviceContext, uint32_t scopeId) {
    uint32_t subDeviceId = scopeId;
    auto &l0GfxCoreHelper = metricDeviceContext.getDevice().getNEODevice()->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
    if ((scopeId > 0) && (metricDeviceContext.isMultiDeviceCapable()) && l0GfxCoreHelper.supportMetricsAggregation()) {
        subDeviceId--;
    }
    return subDeviceId;
}

void MetricSource::checkMetricsScopesAndGetExcludedMetrics(const std::vector<MetricImp *> &metrics,
                                                           uint32_t scopeCount,
                                                           zet_intel_metric_scope_exp_handle_t *phMetricScopes,
                                                           std::vector<MetricImp *> &excludedMetrics) {
    excludedMetrics.clear();
    std::unordered_set<MetricImp *> excludedMetricsSet;

    for (const auto &metric : metrics) {
        uint32_t metricSupportedScopeCount = 0;
        metric->getScopes(&metricSupportedScopeCount, nullptr);
        DEBUG_BREAK_IF(metricSupportedScopeCount == 0);

        std::vector<zet_intel_metric_scope_exp_handle_t> metricSupportedScopes(metricSupportedScopeCount);
        metric->getScopes(&metricSupportedScopeCount, metricSupportedScopes.data());

        // A metric is only excluded if it does not support any scope
        bool anyScopeSupported = false;
        for (uint32_t i = 0; (i < scopeCount) && !anyScopeSupported; i++) {
            for (const auto &supportedScope : metricSupportedScopes) {
                if (phMetricScopes[i] == supportedScope) {
                    anyScopeSupported = true;
                    break;
                }
            }
        }

        if (!anyScopeSupported && excludedMetricsSet.insert(metric).second) {
            excludedMetrics.push_back(metric);
        }
    }

    if (!excludedMetrics.empty()) {
        METRICS_LOG_INFO("Total excluded metrics: %zu", excludedMetrics.size());
    }
}

std::optional<zet_intel_metric_hw_buffer_size_exp_desc_t *> MetricSource::getHwBufferSizeDesc(zet_base_desc_t *baseDesc) {

    while (baseDesc != nullptr) {
        if (baseDesc->stype == ZET_INTEL_STRUCTURE_TYPE_METRIC_HW_BUFFER_SIZE_EXP_DESC) {
            return reinterpret_cast<zet_intel_metric_hw_buffer_size_exp_desc_t *>(baseDesc);
        }
        baseDesc = static_cast<zet_base_desc_t *>(const_cast<void *>(baseDesc->pNext));
    }

    return std::nullopt;
}

MetricDeviceContext::MetricDeviceContext(Device &inputDevice) : device(inputDevice) {
    auto deviceNeo = device.getNEODevice();
    std::tuple<uint32_t, uint32_t, uint32_t> subDeviceMap;
    uint32_t hwSubDeviceIndex = 0u;
    bool requiresSubDeviceHierarchy = false;
    if (deviceNeo->getExecutionEnvironment()->getSubDeviceHierarchy(deviceNeo->getRootDeviceIndex(), &subDeviceMap)) {
        hwSubDeviceIndex = std::get<1>(subDeviceMap);
        requiresSubDeviceHierarchy = true;
    }
    if (requiresSubDeviceHierarchy) {
        subDeviceIndex = hwSubDeviceIndex;
        multiDeviceCapable = false;
    } else {
        bool isSubDevice = deviceNeo->isSubDevice();
        subDeviceIndex = isSubDevice
                             ? static_cast<NEO::SubDevice *>(deviceNeo)->getSubDeviceIndex()
                             : 0;

        multiDeviceCapable = !isSubDevice && device.isImplicitScalingCapable() && deviceNeo->getNumGenericSubDevices() > 0;
    }
    metricSources[MetricSource::metricSourceTypeOa] = OaMetricSourceImp::create(*this);
    metricSources[MetricSource::metricSourceTypeIpSampling] = IpSamplingMetricSourceImp::create(*this);

    if (NEO::debugManager.flags.DisableProgrammableMetricsSupport.get()) {
        isProgrammableMetricsEnabled = false;
    }
}

bool MetricDeviceContext::enable() {
    bool status = false;
    for (auto const &entry : metricSources) {
        auto const &metricSource = entry.second;

        // Enable only if not already enabled.
        if (!isEnableChecked) {
            metricSource->enable();
        }
        status |= metricSource->isAvailable();
    }
    setMetricsCollectionAllowed(status);
    isEnableChecked = true;
    return status;
}

bool MetricDeviceContext::canDisable() {
    if (isMetricsCollectionAllowed) {
        for (auto const &entry : metricSources) {
            auto const &metricSource = entry.second;
            if (!metricSource->canDisable()) {
                return false;
            }
        }
    }
    return true;
}

void MetricDeviceContext::disable() {
    setMetricsCollectionAllowed(false);
}

ze_result_t MetricDeviceContext::metricGroupGet(uint32_t *pCount, zet_metric_group_handle_t *phMetricGroups) {

    ze_result_t result = ZE_RESULT_SUCCESS;
    uint32_t availableCount = 0;
    uint32_t requestCount = *pCount;

    if (!metricScopesInitialized) {
        auto status = initMetricScopes();
        if (status != ZE_RESULT_SUCCESS) {
            METRICS_LOG_ERR("initialization Metric Scopes failed with status %d", status);
            *pCount = 0;
            return status;
        }
    }

    for (auto const &entry : metricSources) {
        auto const &metricSource = entry.second;

        if (!metricSource->isAvailable()) {
            continue;
        }

        result = metricSource->metricGroupGet(&requestCount, phMetricGroups);
        if (result == ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE) {
            result = ZE_RESULT_SUCCESS;
            continue;
        }

        if (result != ZE_RESULT_SUCCESS) {
            METRICS_LOG_ERR("Failed to get metrics from source:  %d", result);
            break;
        }
        availableCount += requestCount;
        if (*pCount == 0) {
            requestCount = 0;
        } else {
            DEBUG_BREAK_IF(availableCount > *pCount);
            phMetricGroups += requestCount;
            requestCount = *pCount - availableCount;
            if (requestCount == 0) {
                break;
            }
        }
    }
    // If no source is avaialable, this condition is detected during initMetricScopes.
    if ((result == ZE_RESULT_SUCCESS) && (availableCount == 0)) {
        METRICS_LOG_ERR("%s", "No metric groups available");
        result = ZE_RESULT_ERROR_UNKNOWN;
    }

    *pCount = availableCount;
    return result;
}

ze_result_t MetricDeviceContext::activateMetricGroupsPreferDeferred(uint32_t count, zet_metric_group_handle_t *phMetricGroups) {

    if (!isMetricsCollectionAllowed) {
        METRICS_LOG_ERR("%s", "Cannot activate when metrics is disabled");
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }

    // Create a map of metric source types and Metric groups
    std::map<uint32_t, std::vector<zet_metric_group_handle_t>> metricGroupsPerMetricSourceMap{};
    for (auto index = 0u; index < count; index++) {
        auto &metricGroupSource =
            static_cast<MetricGroupImp *>(MetricGroup::fromHandle(phMetricGroups[index]))->getMetricSource();
        metricGroupsPerMetricSourceMap[metricGroupSource.getType()].push_back(phMetricGroups[index]);
    }

    std::optional<ze_result_t> firstError;
    for (auto const &entry : metricSources) {
        auto const &metricSourceEntry = entry.second;
        auto status = ZE_RESULT_SUCCESS;
        if (!metricSourceEntry->isAvailable()) {
            continue;
        }

        auto sourceType = metricSourceEntry->getType();

        if (auto it = metricGroupsPerMetricSourceMap.find(sourceType); it == metricGroupsPerMetricSourceMap.end()) {
            status = metricSourceEntry->activateMetricGroupsPreferDeferred(0, nullptr);
        } else {
            auto &metricGroupVec = it->second;
            status = metricSourceEntry->activateMetricGroupsPreferDeferred(
                static_cast<uint32_t>(metricGroupVec.size()),
                metricGroupVec.data());
        }

        if (status != ZE_RESULT_SUCCESS) {
            if (count != 0) {
                // Sources and sub-devices may already be partially switched; leave none of them activated.
                this->activateMetricGroupsPreferDeferred(0, nullptr);
                return status;
            }
            if (!firstError) {
                firstError = status;
            }
        }
    }

    return firstError.value_or(ZE_RESULT_SUCCESS);
}

ze_result_t MetricDeviceContext::appendMetricMemoryBarrier(CommandList &commandList) {

    bool isSuccess = false;
    for (auto const &entry : metricSources) {
        auto const &metricSource = entry.second;
        if (!metricSource->isAvailable()) {
            continue;
        }

        ze_result_t result = metricSource->appendMetricMemoryBarrier(commandList);
        if (result == ZE_RESULT_SUCCESS) {
            isSuccess = true;
        } else if (result != ZE_RESULT_ERROR_UNSUPPORTED_FEATURE) {
            return result;
        }
    }
    return isSuccess == false ? ZE_RESULT_ERROR_UNSUPPORTED_FEATURE : ZE_RESULT_SUCCESS;
}

bool MetricDeviceContext::isImplicitScalingCapable() const {
    return multiDeviceCapable;
}

ze_result_t MetricDeviceContext::activateMetricGroups() {
    for (auto const &entry : metricSources) {
        auto const &metricSource = entry.second;
        if (!metricSource->isAvailable()) {
            continue;
        }
        auto status = metricSource->activateMetricGroupsAlreadyDeferred();
        if (status != ZE_RESULT_SUCCESS) {
            return status;
        }
    }
    return ZE_RESULT_SUCCESS;
}

void MetricDeviceContext::enableMetricApiForDevice(zet_device_handle_t hDevice, bool &isFailed) {

    auto device = L0::Device::fromHandle(hDevice);
    std::lock_guard<std::mutex> lock(device->getMetricDeviceContext().enableMetricsMutex);
    // Initialize device.
    isFailed |= !device->metricContext->enable();

    // Initialize sub devices if available.
    for (uint32_t i = 0; i < device->numSubDevices; ++i) {
        isFailed |= !device->subDevices[i]->getMetricDeviceContext().enable();
    }
}

ze_result_t MetricDeviceContext::disableMetricApiForDevice(zet_device_handle_t hDevice) {

    auto device = L0::Device::fromHandle(hDevice);
    std::lock_guard<std::mutex> lock(device->getMetricDeviceContext().enableMetricsMutex);

    for (uint32_t i = 0; i < device->numSubDevices; ++i) {
        if (!device->subDevices[i]->getMetricDeviceContext().canDisable()) {
            METRICS_LOG_ERR("%s", "Cannot disable sub device, since metrics resources are still in use.");
            return ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE;
        }
    }

    if (!device->getMetricDeviceContext().canDisable()) {
        METRICS_LOG_ERR("%s", "Cannot disable root device, since metrics resources are still in use.");
        return ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE;
    }

    for (uint32_t i = 0; i < device->numSubDevices; ++i) {
        device->subDevices[i]->getMetricDeviceContext().disable();
    }
    device->getMetricDeviceContext().disable();
    return ZE_RESULT_SUCCESS;
}

ze_result_t MetricDeviceContext::enableMetricApi() {

    bool failed = false;

    for (auto &globalDriverHandle : *globalDriverHandles) {
        auto driverHandle = L0::DriverHandle::fromHandle(globalDriverHandle);
        auto rootDevices = std::vector<ze_device_handle_t>();
        auto subDevices = std::vector<ze_device_handle_t>();

        // Obtain root devices.
        uint32_t rootDeviceCount = 0;
        driverHandle->getDevice(&rootDeviceCount, nullptr);
        rootDevices.resize(rootDeviceCount);
        driverHandle->getDevice(&rootDeviceCount, rootDevices.data());

        for (auto rootDeviceHandle : rootDevices) {
            enableMetricApiForDevice(rootDeviceHandle, failed);
        }
        if (failed) {
            break;
        }
    }

    return failed
               ? ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE
               : ZE_RESULT_SUCCESS;
}

ze_result_t MetricDeviceContext::getConcurrentMetricGroups(uint32_t metricGroupCount,
                                                           zet_metric_group_handle_t *phMetricGroups,
                                                           uint32_t *pConcurrentGroupCount, uint32_t *pCountPerConcurrentGroup) {

    if (!areMetricGroupsFromSameDeviceHierarchy(metricGroupCount, phMetricGroups)) {
        METRICS_LOG_ERR("%s", "Mix of root device and sub-device metric group handle is not allowed");
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    std::map<MetricSource *, std::vector<zet_metric_group_handle_t>> metricGroupsPerMetricSourceMap{};
    for (auto index = 0u; index < metricGroupCount; index++) {
        auto &metricGroupSource =
            static_cast<MetricGroupImp *>(MetricGroup::fromHandle(phMetricGroups[index]))->getMetricSource();
        metricGroupsPerMetricSourceMap[&metricGroupSource].push_back(phMetricGroups[index]);
    }

    // Metric groups of different sources with the same domain use the same hardware unit,
    // so they cannot be in the same concurrent group.
    struct ConcurrentGroup {
        std::vector<zet_metric_group_handle_t> metricGroups{};
        std::vector<MetricSource *> sources{};
        std::vector<uint32_t> domains{};
    };
    std::vector<ConcurrentGroup> concurrentGroups{};

    for (auto &[source, metricGroups] : metricGroupsPerMetricSourceMap) {
        // Using maximum possible concurrent group count
        uint32_t perSourceConcurrentCount = static_cast<uint32_t>(metricGroups.size());
        std::vector<uint32_t> countPerConcurrentGroup(perSourceConcurrentCount);
        auto status = source->getConcurrentMetricGroups(metricGroups, &perSourceConcurrentCount, countPerConcurrentGroup.data());
        if (status != ZE_RESULT_SUCCESS) {
            METRICS_LOG_ERR("getConcurrentMetricGroups returned error status %d", status);
            *pConcurrentGroupCount = 0;
            return status;
        }

        auto metricGroupsStartOffset = metricGroups.begin();
        for (uint32_t groupIndex = 0; groupIndex < perSourceConcurrentCount; groupIndex++) {
            DEBUG_BREAK_IF(countPerConcurrentGroup[groupIndex] > static_cast<uint32_t>(metricGroups.end() - metricGroupsStartOffset));
            const auto metricGroupsEndOffset = metricGroupsStartOffset + countPerConcurrentGroup[groupIndex];

            std::vector<uint32_t> domains{};
            for (auto metricGroupIterator = metricGroupsStartOffset; metricGroupIterator != metricGroupsEndOffset; ++metricGroupIterator) {
                zet_metric_group_properties_t properties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
                MetricGroup::fromHandle(*metricGroupIterator)->getProperties(&properties);
                domains.push_back(properties.domain);
            }

            auto concurrentGroup = std::find_if(concurrentGroups.begin(), concurrentGroups.end(), [&](const ConcurrentGroup &group) {
                const auto hasSource = std::find(group.sources.begin(), group.sources.end(), source) != group.sources.end();
                const auto hasDomain = std::any_of(domains.begin(), domains.end(), [&group](uint32_t domain) {
                    return std::find(group.domains.begin(), group.domains.end(), domain) != group.domains.end();
                });
                return !hasSource && !hasDomain;
            });
            if (concurrentGroup == concurrentGroups.end()) {
                concurrentGroup = concurrentGroups.emplace(concurrentGroups.end());
            }
            concurrentGroup->metricGroups.insert(concurrentGroup->metricGroups.end(), metricGroupsStartOffset, metricGroupsEndOffset);
            concurrentGroup->sources.push_back(source);
            concurrentGroup->domains.insert(concurrentGroup->domains.end(), domains.begin(), domains.end());
            metricGroupsStartOffset = metricGroupsEndOffset;
        }
    }

    if (*pConcurrentGroupCount == 0) {
        *pConcurrentGroupCount = static_cast<uint32_t>(concurrentGroups.size());
        return ZE_RESULT_SUCCESS;
    }

    if (*pConcurrentGroupCount != concurrentGroups.size()) {
        METRICS_LOG_ERR("Input Concurrent Group Count %d is not same as expected %zu", *pConcurrentGroupCount, concurrentGroups.size());
        *pConcurrentGroupCount = 0;
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    // Update the count per concurrent group
    for (uint32_t index = 0u; index < *pConcurrentGroupCount; index++) {
        pCountPerConcurrentGroup[index] = static_cast<uint32_t>(concurrentGroups[index].metricGroups.size());
    }

    // Update the output metric groups
    size_t availableSize = metricGroupCount;
    for (auto &concurrentGroup : concurrentGroups) {
        memcpy_s(phMetricGroups, availableSize * sizeof(zet_metric_group_handle_t), concurrentGroup.metricGroups.data(), concurrentGroup.metricGroups.size() * sizeof(zet_metric_group_handle_t));

        availableSize -= concurrentGroup.metricGroups.size();
        phMetricGroups += concurrentGroup.metricGroups.size();
    }

    DEBUG_BREAK_IF(availableSize != 0);

    return ZE_RESULT_SUCCESS;
}

ze_result_t MetricDeviceContext::metricProgrammableGet(
    uint32_t *pCount, zet_metric_programmable_exp_handle_t *phMetricProgrammables) {

    if (!isProgrammableMetricsEnabled) {
        *pCount = 0;
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    ze_result_t result = ZE_RESULT_SUCCESS;
    uint32_t availableCount = 0;
    uint32_t requestCount = *pCount;
    for (auto const &entry : metricSources) {
        auto const &metricSource = entry.second;

        if (!metricSource->isAvailable()) {
            continue;
        }

        result = metricSource->metricProgrammableGet(&requestCount, phMetricProgrammables);
        if (result == ZE_RESULT_ERROR_UNSUPPORTED_FEATURE) {
            result = ZE_RESULT_SUCCESS;
            continue;
        }

        if (result != ZE_RESULT_SUCCESS) {
            // Currently there is no error possible other than unsupported feature
            DEBUG_BREAK_IF(true);
            break;
        }

        availableCount += requestCount;
        if (*pCount == 0) {
            requestCount = 0;
        } else {
            DEBUG_BREAK_IF(availableCount > *pCount);
            phMetricProgrammables += requestCount;
            requestCount = *pCount - availableCount;
            if (requestCount == 0) {
                break;
            }
        }
    }
    *pCount = availableCount;

    return result;
}

ze_result_t MetricDeviceContext::createMetricGroupsFromMetricsExp(uint32_t metricCount, zet_metric_handle_t *phMetrics,
                                                                  const char metricGroupNamePrefix[ZET_INTEL_MAX_METRIC_GROUP_NAME_PREFIX_EXP],
                                                                  const char description[ZET_MAX_METRIC_GROUP_DESCRIPTION],
                                                                  uint32_t *pMetricGroupCount,
                                                                  zet_metric_group_handle_t *phMetricGroups) {
    MetricGroupDescription metricGroupDesc(metricGroupNamePrefix, description);

    return createMetricGroupsFromMetricsImp(metricCount, phMetrics, &metricGroupDesc, pMetricGroupCount, phMetricGroups);
}

ze_result_t MetricDeviceContext::createMetricGroupsFromMetricsImp(uint32_t metricCount, zet_metric_handle_t *phMetrics,
                                                                  MetricGroupDescription *metricGroupDesc,
                                                                  uint32_t *pMetricGroupCount,
                                                                  zet_metric_group_handle_t *phMetricGroups) {
    if (!isProgrammableMetricsEnabled) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    if (metricCount == 0) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    zet_metric_group_handle_t *cleanupMetricGroups = phMetricGroups;

    // Create a map of metric source types and Metrics
    std::map<MetricSource *, std::vector<zet_metric_handle_t>> metricsPerMetricSourceMap{};
    for (auto index = 0u; index < metricCount; index++) {

        auto metricImp = static_cast<MetricImp *>(Metric::fromHandle(phMetrics[index]));
        if (metricImp->isImmutable()) {
            *pMetricGroupCount = 0;
            METRICS_LOG_ERR("%s", "Predefined metrics cannot be added to metric groups");
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        auto &metricSource = metricImp->getMetricSource();
        metricsPerMetricSourceMap[&metricSource].push_back(phMetrics[index]);
    }

    auto isGetMetricGroupCountPath = *pMetricGroupCount == 0u;
    uint32_t remainingMetricGroupCount = *pMetricGroupCount;
    auto cleanupApi = [&]() {
        if (!isGetMetricGroupCountPath) {
            for (uint32_t index = 0; index < (*pMetricGroupCount - remainingMetricGroupCount); index++) {
                zetMetricGroupDestroyExp(cleanupMetricGroups[index]);
            }
        }
    };

    for (auto &metricSourceEntry : metricsPerMetricSourceMap) {

        MetricSource *metricSource = metricSourceEntry.first;
        std::vector<zet_metric_group_handle_t> metricGroupList{};
        uint32_t metricGroupCountPerSource = remainingMetricGroupCount;
        auto status = metricSource->createMetricGroupsFromMetrics(metricSourceEntry.second, metricGroupDesc, &metricGroupCountPerSource, metricGroupList);
        if (status != ZE_RESULT_SUCCESS) {
            if (status == ZE_RESULT_ERROR_UNSUPPORTED_FEATURE) {
                continue;
            }
            cleanupApi();
            *pMetricGroupCount = 0;
            return status;
        }

        if (isGetMetricGroupCountPath) {
            *pMetricGroupCount += metricGroupCountPerSource;
        } else {
            memcpy_s(phMetricGroups, remainingMetricGroupCount * sizeof(zet_metric_group_handle_t), metricGroupList.data(), metricGroupCountPerSource * sizeof(metricGroupList[0]));
            DEBUG_BREAK_IF(metricGroupCountPerSource > remainingMetricGroupCount);
            phMetricGroups += metricGroupCountPerSource;
            remainingMetricGroupCount -= metricGroupCountPerSource;
            if (!remainingMetricGroupCount) {
                break;
            }
        }
    }

    *pMetricGroupCount = *pMetricGroupCount - remainingMetricGroupCount;
    return ZE_RESULT_SUCCESS;
}

bool MetricDeviceContext::areMetricGroupsFromSameDeviceHierarchy(uint32_t count, zet_metric_group_handle_t *phMetricGroups) {
    bool isRootDevice = isImplicitScalingCapable();

    // Verify whether metricGroups belong to the device hierarchy
    for (uint32_t index = 0; index < count; index++) {
        auto metricGroupImp = static_cast<MetricGroupImp *>(MetricGroup::fromHandle(phMetricGroups[index]));
        if (isRootDevice != metricGroupImp->isRootDevice()) {
            return false;
        }
    }
    return true;
}

bool MetricDeviceContext::areMetricsFromSameDeviceHierarchy(uint32_t count, zet_metric_handle_t *phMetrics) {
    bool isRootDevice = isImplicitScalingCapable();

    // Verify whether metricGroups belong to the device hierarchy
    for (uint32_t index = 0; index < count; index++) {
        auto metricImp = static_cast<MetricImp *>(Metric::fromHandle(phMetrics[index]));
        if (isRootDevice != metricImp->isRootDevice()) {
            return false;
        }
    }
    return true;
}

ze_result_t MetricDeviceContext::metricGroupCreate(const char name[ZET_MAX_METRIC_GROUP_NAME],
                                                   const char description[ZET_MAX_METRIC_GROUP_DESCRIPTION],
                                                   zet_metric_group_sampling_type_flag_t samplingType,
                                                   zet_metric_group_handle_t *pMetricGroupHandle) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

bool MetricDeviceContext::areMetricGroupsFromSameSource(uint32_t count, zet_metric_group_handle_t *phMetricGroups, uint32_t *sourceType) {
    DEBUG_BREAK_IF(count == 0);
    auto metricGroupImp = static_cast<MetricGroupImp *>(MetricGroup::fromHandle(phMetricGroups[0]));
    *sourceType = metricGroupImp->getMetricSource().getType();

    // Verify whether all metric groups have the same source type
    for (uint32_t index = 1; index < count; index++) {
        metricGroupImp = static_cast<MetricGroupImp *>(MetricGroup::fromHandle(phMetricGroups[index]));
        if (*sourceType != metricGroupImp->getMetricSource().getType()) {
            *sourceType = MetricSource::metricSourceTypeUndefined;
            return false;
        }
    }
    return true;
}

bool MetricDeviceContext::areMetricsFromSameSource(uint32_t count, zet_metric_handle_t *phMetrics, uint32_t *sourceType) {

    DEBUG_BREAK_IF(count == 0);
    auto metricImp = static_cast<MetricImp *>(Metric::fromHandle(phMetrics[0]));
    *sourceType = metricImp->getMetricSource().getType();

    // Verify whether all metrics have the same source type
    for (uint32_t index = 1; index < count; index++) {
        auto metricImp = static_cast<MetricImp *>(Metric::fromHandle(phMetrics[index]));
        if (*sourceType != metricImp->getMetricSource().getType()) {
            *sourceType = MetricSource::metricSourceTypeUndefined;
            return false;
        }
    }
    return true;
}

bool MetricDeviceContext::isAnyMetricGroupTimeBasedOrEventBased(uint32_t count, zet_metric_group_handle_t *phMetricGroups) {
    for (uint32_t index = 0; index < count; index++) {
        auto metricGroupImp = static_cast<MetricGroupImp *>(MetricGroup::fromHandle(phMetricGroups[index]));
        zet_metric_group_properties_t properties = {};
        metricGroupImp->getProperties(&properties);
        if (((properties.samplingType & ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED) != 0) ||
            ((properties.samplingType & ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED) != 0)) {
            return true;
        }
    }
    return false;
}

template <typename HandleType>
std::vector<HandleType> removeDuplicates(HandleType *inputArray, uint32_t count) {
    std::unordered_set<HandleType> uniqueHandles(inputArray, inputArray + count);
    return std::vector<HandleType>(uniqueHandles.begin(), uniqueHandles.end());
}

std::vector<MetricImp *> removeDuplicatesPreserveOrder(const std::vector<MetricImp *> &input) {
    std::unordered_set<MetricImp *> seen;
    std::vector<MetricImp *> result;
    result.reserve(input.size());
    for (auto *m : input) {
        if (!seen.contains(m)) {
            seen.insert(m);
            result.push_back(m);
        }
    }
    return result;
}

ze_result_t MetricDeviceContext::calcOperationCreate(zet_context_handle_t hContext,
                                                     zet_intel_metric_calculation_exp_desc_t *pCalculationDesc,
                                                     zet_intel_metric_calculation_operation_exp_handle_t *phCalculationOperation) {

    std::vector<zet_metric_group_handle_t> metricGroups =
        removeDuplicates(pCalculationDesc->phMetricGroups, pCalculationDesc->metricGroupCount);
    std::vector<zet_metric_handle_t> metrics =
        removeDuplicates(pCalculationDesc->phMetrics, pCalculationDesc->metricCount);

    uint32_t metricGroupsSourceType = MetricSource::metricSourceTypeUndefined;
    MetricGroupImp *metricGroupImp = nullptr;
    if (metricGroups.size() > 0) {
        if ((metricGroups.size() > 1) && (isAnyMetricGroupTimeBasedOrEventBased(static_cast<uint32_t>(metricGroups.size()), metricGroups.data()))) {
            METRICS_LOG_ERR("%s", "Calculation operation for Time-based or event-based metric groups cannot have more than one metric group");
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        if (!areMetricGroupsFromSameSource(static_cast<uint32_t>(metricGroups.size()), metricGroups.data(), &metricGroupsSourceType)) {
            METRICS_LOG_ERR("%s", "Metric groups must be from the same metric source ID");
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        if (!areMetricGroupsFromSameDeviceHierarchy(pCalculationDesc->metricGroupCount, pCalculationDesc->phMetricGroups)) {
            METRICS_LOG_ERR("%s", "Mix of root device and sub-device metric group handle is not allowed");
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        metricGroupImp = static_cast<MetricGroupImp *>(MetricGroup::fromHandle(metricGroups[0]));
    }

    uint32_t metricsSourceType = MetricSource::metricSourceTypeUndefined;
    MetricImp *metricImp = nullptr;
    if (metrics.size() > 0) {
        if (!areMetricsFromSameSource(static_cast<uint32_t>(metrics.size()), metrics.data(), &metricsSourceType)) {
            METRICS_LOG_ERR("%s", "Metrics must be from the same metric source ID");
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        metricImp = static_cast<MetricImp *>(Metric::fromHandle(pCalculationDesc->phMetrics[0]));
        // IpSampling does not use multi-device metrics
        if ((metricImp->getMetricSource().getType() != MetricSource::metricSourceTypeIpSampling) &&
            (!areMetricsFromSameDeviceHierarchy(pCalculationDesc->metricCount, pCalculationDesc->phMetrics))) {
            METRICS_LOG_ERR("%s", "Mix of root device and sub-device metric handle is not allowed");
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    }

    if (metricGroups.size() > 0) {
        if ((metrics.size() > 0) && (metricGroupsSourceType != metricsSourceType)) {
            METRICS_LOG_ERR("%s", "Metric groups and metrics must be from the same metric source ID");
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    } else if (metrics.size() == 0) {
        METRICS_LOG_ERR("%s", "Must define at least one metric group or metric");
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (pCalculationDesc->metricScopesCount == 0) {
        METRICS_LOG_ERR("%s", "Must define at least one metric scope");
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    } else if (device.getNEODevice()->isSubDevice()) {
        if (pCalculationDesc->metricScopesCount > 1) {
            METRICS_LOG_ERR("%s", "Sub-device can only calculate single metric scope");
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        auto metricScope = static_cast<MetricScopeImp *>(MetricScope::fromHandle(pCalculationDesc->phMetricScopes[0]));
        if (metricScope->getId() != 0) {
            METRICS_LOG_ERR("Sub-device can only use scope ID 0, got scope ID %d", metricScope->getId());
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    }

    std::vector<zet_intel_metric_scope_exp_handle_t> phMetricScopes;
    phMetricScopes = removeDuplicates(pCalculationDesc->phMetricScopes, static_cast<uint32_t>(pCalculationDesc->metricScopesCount));

    // order metricScopes by ID  in ascending order
    std::stable_sort(phMetricScopes.begin(), phMetricScopes.end(),
                     [](const zet_intel_metric_scope_exp_handle_t a, const zet_intel_metric_scope_exp_handle_t b) {
                         auto scopeA = static_cast<MetricScopeImp *>(MetricScope::fromHandle(a));
                         auto scopeB = static_cast<MetricScopeImp *>(MetricScope::fromHandle(b));
                         return scopeA->getId() < scopeB->getId();
                     });

    // Prepare new calculation descriptor with deduplicated metric groups and metrics
    zet_intel_metric_calculation_exp_desc_t filteredCalculationDesc = *pCalculationDesc;
    filteredCalculationDesc.metricGroupCount = static_cast<uint32_t>(metricGroups.size());
    filteredCalculationDesc.phMetricGroups = metricGroups.empty() ? nullptr : metricGroups.data();
    filteredCalculationDesc.metricCount = static_cast<uint32_t>(metrics.size());
    filteredCalculationDesc.phMetrics = metrics.empty() ? nullptr : metrics.data();
    filteredCalculationDesc.metricScopesCount = static_cast<uint32_t>(phMetricScopes.size());
    filteredCalculationDesc.phMetricScopes = phMetricScopes.empty() ? nullptr : phMetricScopes.data();

    MetricSource &metricSource = (metricGroupImp) ? metricGroupImp->getMetricSource() : metricImp->getMetricSource();
    ze_result_t status = metricSource.calcOperationCreate(*this, &filteredCalculationDesc, phCalculationOperation);
    if (status == ZE_INTEL_RESULT_WARNING_TIME_PARAMS_IGNORED_EXP) {
        pCalculationDesc->timeWindowsCount = filteredCalculationDesc.timeWindowsCount;
        pCalculationDesc->timeAggregationWindow = filteredCalculationDesc.timeAggregationWindow;
    }

    return status;
}

std::unique_ptr<MetricScopeImp> MetricScopeImp::create(zet_intel_metric_scope_properties_exp_t &scopeProperties, bool aggregated, uint32_t computeSubDeviceIndex) {
    return std::make_unique<MetricScopeImp>(scopeProperties, aggregated, computeSubDeviceIndex);
}

ze_result_t MetricDeviceContext::initMetricScopes() {

    bool anySourceAvailable = false;
    for (auto const &entry : metricSources) {
        auto const &metricSource = entry.second;

        if (!metricSource->isAvailable()) {
            continue;
        }
        anySourceAvailable = true;
        ze_result_t status = metricSource->initMetricScopes(*this);
        if (status != ZE_RESULT_SUCCESS) {
            metricScopesInitialized = true;
            return status;
        }
    }

    if (!anySourceAvailable) {
        METRICS_LOG_ERR("%s", "initialization of metric scopes failed since no metric source is available");
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }
    metricScopesInitialized = true;
    return ZE_RESULT_SUCCESS;
}

ze_result_t MetricDeviceContext::metricScopesGet(zet_context_handle_t hContext, uint32_t *pMetricScopesCount,
                                                 zet_intel_metric_scope_exp_handle_t *phMetricScopes) {

    if (!metricScopesInitialized) {
        auto status = initMetricScopes();
        if (status != ZE_RESULT_SUCCESS) {
            *pMetricScopesCount = 0;
            METRICS_LOG_ERR("initialization of metric scopes failed with status %d", status);
            return status;
        }
    }

    if (*pMetricScopesCount == 0) {
        *pMetricScopesCount = static_cast<uint32_t>(metricScopes.size());
        return ZE_RESULT_SUCCESS;
    }

    // User is expected to allocate space.
    DEBUG_BREAK_IF(phMetricScopes == nullptr);

    *pMetricScopesCount = std::min(*pMetricScopesCount, static_cast<uint32_t>(metricScopes.size()));

    for (uint32_t i = 0; i < *pMetricScopesCount; i++) {
        phMetricScopes[i] = metricScopes[i]->toHandle();
    }

    return ZE_RESULT_SUCCESS;
}

uint32_t MetricDeviceContext::addMetricScope(std::string_view scopeName, std::string_view scopeDescription, uint32_t scopeSubDeviceIndex) {

    // If scope exists, return id
    for (const auto &scopePtr : metricScopes) {
        if (scopePtr->isName(scopeName)) {
            return scopePtr->getId();
        }
    }

    // Create new scope
    zet_intel_metric_scope_properties_exp_t properties = {};
    snprintf(properties.name, sizeof(properties.name), "%s", scopeName.data());
    snprintf(properties.description, sizeof(properties.description), "%s", scopeDescription.data());
    properties.iD = static_cast<uint32_t>(metricScopes.size());
    bool aggregated = (scopeName == aggregatedScopeName);
    auto newScope = MetricScopeImp::create(properties, aggregated, scopeSubDeviceIndex);
    UNRECOVERABLE_IF(!newScope);
    metricScopes.push_back(std::move(newScope));

    return properties.iD;
}

void MetricDeviceContext::removeMetricScope(std::string_view scopeName) {
    std::erase_if(metricScopes, [scopeName](const std::unique_ptr<MetricScopeImp> &scope) {
        return scope->isName(scopeName);
    });
}

ze_result_t MetricScopeImp::getProperties(zet_intel_metric_scope_properties_exp_t *pProperties) {
    *pProperties = properties;
    return ZE_RESULT_SUCCESS;
}

ze_result_t MultiDeviceMetricImp::getProperties(zet_metric_properties_t *pProperties) {
    return subDeviceMetrics[0]->getProperties(pProperties);
}

MultiDeviceMetricImp *MultiDeviceMetricImp::create(MetricSource &metricSource, std::vector<MetricImp *> &subDeviceMetrics, std::vector<MetricScopeImp *> &metricScopes) {
    return new (std::nothrow) MultiDeviceMetricImp(metricSource, subDeviceMetrics, metricScopes);
}

MetricImp *MultiDeviceMetricImp::getMetricAtSubDeviceIndex(uint32_t index) {
    if (index < subDeviceMetrics.size()) {
        return subDeviceMetrics.at(index);
    }
    return nullptr;
}

ze_result_t MetricImp::getScopes(uint32_t *pCount, zet_intel_metric_scope_exp_handle_t *phScopes) {
    if (*pCount == 0) {
        *pCount = static_cast<uint32_t>(metricScopes.size());
        return ZE_RESULT_SUCCESS;
    }

    *pCount = std::min(*pCount, static_cast<uint32_t>(metricScopes.size()));
    for (uint32_t i = 0; i < *pCount; i++) {
        phScopes[i] = metricScopes[i]->toHandle();
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t metricGroupGet(zet_device_handle_t hDevice, uint32_t *pCount, zet_metric_group_handle_t *phMetricGroups) {
    auto device = Device::fromHandle(hDevice);
    return device->getMetricDeviceContext().metricGroupGet(pCount, phMetricGroups);
}

ze_result_t metricStreamerOpen(zet_context_handle_t hContext, zet_device_handle_t hDevice, zet_metric_group_handle_t hMetricGroup,
                               zet_metric_streamer_desc_t *pDesc, ze_event_handle_t hNotificationEvent,
                               zet_metric_streamer_handle_t *phMetricStreamer) {
    if (hNotificationEvent != nullptr && Event::fromHandle(hNotificationEvent)->isCounterBasedExplicitlyEnabled()) {
        METRICS_LOG_ERR("%s", "Counter based event is not supported as notification event");
        return ZE_RESULT_ERROR_INVALID_SYNCHRONIZATION_OBJECT;
    }
    return MetricGroup::fromHandle(hMetricGroup)->streamerOpen(hContext, hDevice, pDesc, hNotificationEvent, phMetricStreamer);
}

bool MultiDomainDeferredActivationTracker::activateMetricGroupsDeferred(uint32_t count, zet_metric_group_handle_t *phMetricGroups) {

    // Activation: postpone until zetMetricStreamerOpen or zeCommandQueueExecuteCommandLists
    // Deactivation: execute immediately.
    if (phMetricGroups == nullptr) {
        return deActivateAllDomains();
    }

    auto isMetricGroupProvided = [phMetricGroups, count](const zet_metric_group_handle_t hMetricGroup) {
        for (auto index = 0u; index < count; index++) {
            if (hMetricGroup == phMetricGroups[index]) {
                return true;
            }
        }
        return false;
    };

    // Deactivate existing metric groups which are not provided in phMetricGroups
    bool isDeactivated = true;
    std::vector<uint32_t> deactivateList = {};
    for (const auto &[domainId, metricGroupPair] : domains) {
        const auto &hMetricGroup = metricGroupPair.first;
        if (isMetricGroupProvided(hMetricGroup) == false) {
            isDeactivated &= deActivateDomain(domainId);
            deactivateList.push_back(domainId);
        }
    }

    // Remove deactivated ones from the map
    for (const auto &domainId : deactivateList) {
        domains.erase(domainId);
    }

    if (!isDeactivated) {
        return false;
    }

    // Activate-deferred new metric groups if any
    for (auto index = 0u; index < count; index++) {

        zet_metric_group_handle_t hMetricGroup = MetricGroup::fromHandle(phMetricGroups[index])->getMetricGroupForSubDevice(subDeviceIndex);
        zet_metric_group_properties_t properties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
        auto metricGroup = MetricGroup::fromHandle(hMetricGroup);
        metricGroup->getProperties(&properties);
        auto domain = properties.domain;

        // Domain already associated with the same handle.
        if (domains[domain].first == hMetricGroup) {
            continue;
        }

        domains[domain].first = hMetricGroup;
        domains[domain].second = false;
    }
    return true;
}

ze_result_t MultiDomainDeferredActivationTracker::activateMetricGroupsAlreadyDeferred() {
    for (auto &entry : domains) {
        auto &metricGroupEntry = entry.second;
        DEBUG_BREAK_IF(metricGroupEntry.first == nullptr);
        auto metricGroup = MetricGroup::fromHandle(metricGroupEntry.first);
        if (!metricGroup->activate()) {
            METRICS_LOG_ERR("%s", "Metric group activation failed");
            return ZE_RESULT_ERROR_UNKNOWN;
        }
        metricGroupEntry.second = true;
    }
    return ZE_RESULT_SUCCESS;
}

bool MultiDomainDeferredActivationTracker::deActivateDomain(uint32_t domain) {
    auto &metricGroupPair = domains[domain];
    if (metricGroupPair.second == true) {
        return MetricGroup::fromHandle(metricGroupPair.first)->deactivate();
    }
    return true;
}

bool MultiDomainDeferredActivationTracker::deActivateAllDomains() {
    bool isDeactivated = true;
    for (auto &entry : domains) {
        isDeactivated &= deActivateDomain(entry.first);
    }
    domains.clear();
    return isDeactivated;
}

bool MultiDomainDeferredActivationTracker::isMetricGroupActivated(const zet_metric_group_handle_t hMetricGroup) const {
    for (auto const &entry : domains) {
        auto const &metricGroup = entry.second;
        if (metricGroup.first == hMetricGroup) {
            return true;
        }
    }
    return false;
}

bool MultiDomainDeferredActivationTracker::isMetricGroupActivatedInHw() const {
    for (auto const &entry : domains) {
        auto const &metricGroup = entry.second;
        if (metricGroup.second == true) {
            return true;
        }
    }
    return false;
}

void MetricCollectorEventNotify::attachEvent(ze_event_handle_t hEvent) {
    // Associate L0 notification event with metric notification.
    pNotificationEvent = Event::fromHandle(hEvent);
    if (pNotificationEvent != nullptr) {
        pNotificationEvent->setMetricNotification(this);
    }
}

void MetricCollectorEventNotify::detachEvent() {
    // Remove association to L0 event.
    if (pNotificationEvent != nullptr) {
        pNotificationEvent->setMetricNotification(nullptr);
    }
}

void MetricGroupUserDefined::updateErrorString(std::string &errorString, size_t *errorStringSize, char *pErrorString) {
    if (*errorStringSize == 0) {
        *errorStringSize = errorString.length() + 1;
    } else {
        *errorStringSize = std::min(*errorStringSize, errorString.length() + 1);
        strncpy_s(pErrorString, *errorStringSize, errorString.data(), *errorStringSize);
    }
}

MetricProgrammable *HomogeneousMultiDeviceMetricProgrammable::create(MetricSource &metricSource,
                                                                     std::vector<MetricProgrammable *> &subDeviceProgrammables) {
    return static_cast<MetricProgrammable *>(new (std::nothrow) HomogeneousMultiDeviceMetricProgrammable(metricSource, subDeviceProgrammables));
}

ze_result_t HomogeneousMultiDeviceMetricProgrammable::getProperties(zet_metric_programmable_exp_properties_t *pProperties) {
    return subDeviceProgrammables[0]->getProperties(pProperties);
}

ze_result_t HomogeneousMultiDeviceMetricProgrammable::getParamInfo(uint32_t *pParameterCount, zet_metric_programmable_param_info_exp_t *pParameterInfo) {
    return subDeviceProgrammables[0]->getParamInfo(pParameterCount, pParameterInfo);
}

ze_result_t HomogeneousMultiDeviceMetricProgrammable::getParamValueInfo(uint32_t parameterOrdinal, uint32_t *pValueInfoCount,
                                                                        zet_metric_programmable_param_value_info_exp_t *pValueInfo) {
    return subDeviceProgrammables[0]->getParamValueInfo(parameterOrdinal, pValueInfoCount, pValueInfo);
}

ze_result_t HomogeneousMultiDeviceMetricProgrammable::createMetric(zet_metric_programmable_param_value_exp_t *pParameterValues,
                                                                   uint32_t parameterCount, const char name[ZET_MAX_METRIC_NAME],
                                                                   const char description[ZET_MAX_METRIC_DESCRIPTION],
                                                                   uint32_t *pMetricHandleCount, zet_metric_handle_t *phMetricHandles) {

    auto isCountEstimationPath = *pMetricHandleCount == 0;
    ze_result_t status = ZE_RESULT_SUCCESS;

    uint32_t expectedMetricHandleCount = 0;
    auto isExpectedHandleCount = [&](const uint32_t actualHandleCount) {
        if (expectedMetricHandleCount != 0 && expectedMetricHandleCount != actualHandleCount) {
            METRICS_LOG_ERR("Unexpected Metric Handle Count for subdevice expected:%d, actual:%d", expectedMetricHandleCount, actualHandleCount);
            return false;
        }
        expectedMetricHandleCount = actualHandleCount;
        return true;
    };

    if (isCountEstimationPath) {
        for (auto &subDeviceProgrammable : subDeviceProgrammables) {
            uint32_t metricHandleCount = 0;
            status = subDeviceProgrammable->createMetric(pParameterValues, parameterCount, name, description, &metricHandleCount, nullptr);
            if (status != ZE_RESULT_SUCCESS || metricHandleCount == 0u) {
                *pMetricHandleCount = 0;
                return status;
            }
            if (!isExpectedHandleCount(metricHandleCount)) {
                *pMetricHandleCount = 0;
                return ZE_RESULT_ERROR_UNKNOWN;
            }
        }
        *pMetricHandleCount = expectedMetricHandleCount;
        return status;
    }

    std::vector<std::vector<zet_metric_handle_t>> metricHandlesPerSubDeviceList{};
    auto cleanupApi = [&]() {
        for (auto &metricHandlesPerSubDevice : metricHandlesPerSubDeviceList) {
            for (auto &metricHandle : metricHandlesPerSubDevice) {
                if (metricHandle != nullptr) {
                    [[maybe_unused]] auto status = static_cast<MetricImp *>(metricHandle)->destroy();
                    DEBUG_BREAK_IF(status != ZE_RESULT_SUCCESS);
                }
            }
            metricHandlesPerSubDevice.clear();
        }
        metricHandlesPerSubDeviceList.clear();
    };

    metricHandlesPerSubDeviceList.resize(subDeviceProgrammables.size());
    for (uint32_t index = 0; index < static_cast<uint32_t>(subDeviceProgrammables.size()); index++) {
        auto &subDeviceProgrammable = subDeviceProgrammables[index];
        uint32_t metricHandleCount = *pMetricHandleCount;

        metricHandlesPerSubDeviceList[index].resize(metricHandleCount);
        status = subDeviceProgrammable->createMetric(pParameterValues, parameterCount, name, description, &metricHandleCount, metricHandlesPerSubDeviceList[index].data());
        if (status != ZE_RESULT_SUCCESS || metricHandleCount == 0u) {
            cleanupApi();
            *pMetricHandleCount = 0;
            return status;
        }
        if (!isExpectedHandleCount(metricHandleCount)) {
            cleanupApi();
            *pMetricHandleCount = 0;
            return ZE_RESULT_ERROR_UNKNOWN;
        }
        metricHandlesPerSubDeviceList[index].resize(metricHandleCount);
    }

    DEBUG_BREAK_IF(metricHandlesPerSubDeviceList[0].size() > *pMetricHandleCount);

    // Create Root device Metric handles from sub-device handles
    for (uint32_t index = 0; index < static_cast<uint32_t>(metricHandlesPerSubDeviceList[0].size()); index++) {
        std::vector<MetricImp *> homogenousMetricList{};
        homogenousMetricList.reserve(subDeviceProgrammables.size());
        for (auto &metricHandlesPerSubdevice : metricHandlesPerSubDeviceList) {
            homogenousMetricList.push_back(static_cast<MetricImp *>(Metric::fromHandle(metricHandlesPerSubdevice[index])));
        }
        std::vector<MetricScopeImp *> metricScopes{};
        phMetricHandles[index] = HomogeneousMultiDeviceMetricCreated::create(metricSource, homogenousMetricList, metricScopes)->toHandle();
    }

    *pMetricHandleCount = static_cast<uint32_t>(metricHandlesPerSubDeviceList[0].size());
    return ZE_RESULT_SUCCESS;
}

ze_result_t HomogeneousMultiDeviceMetricCreated::destroy() {

    auto status = ZE_RESULT_SUCCESS;
    for (auto &subDeviceMetric : subDeviceMetrics) {
        ze_result_t subDeviceStatus = subDeviceMetric->destroy();
        // Hold the first error
        if (status == ZE_RESULT_SUCCESS) {
            status = subDeviceStatus;
        }
    }

    // release only if object is unused
    if (status != ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE) {
        subDeviceMetrics.clear();
        delete this;
    }
    return status;
}

MetricImp *HomogeneousMultiDeviceMetricCreated::create(MetricSource &metricSource, std::vector<MetricImp *> &subDeviceMetrics, std::vector<MetricScopeImp *> &metricScopes) {
    return new (std::nothrow) HomogeneousMultiDeviceMetricCreated(metricSource, subDeviceMetrics, metricScopes);
}

ze_result_t MetricCalcOpImp::getMetricsFromCalcOp(uint32_t *pCount, zet_metric_handle_t *phMetrics, bool isExcludedMetrics, zet_intel_metric_scope_exp_handle_t *phMetricScopes) {
    uint32_t requestedSize = *pCount;
    uint32_t metricsInReportCount = getMetricsInReportCount();

    *pCount = isExcludedMetrics ? getExcludedMetricsCount() : metricsInReportCount;

    if (requestedSize == 0) {
        return ZE_RESULT_SUCCESS;
    }

    if (requestedSize < *pCount) {
        METRICS_LOG_ERR("%s", "Metric count can't be smaller than report size");
        *pCount = 0;
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (isExcludedMetrics) {
        for (uint32_t index = 0; index < *pCount; index++) {
            phMetrics[index] = excludedMetrics[index]->toHandle();
        }
    } else {
        for (uint32_t metricIndex = 0; metricIndex < metricsInReportCount; metricIndex++) {
            phMetrics[metricIndex] = metricsInReport[metricIndex]->toHandle();
            phMetricScopes[metricIndex] = metricScopesInReport[metricIndex]->toHandle();
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t MetricCalcOpImp::getReportFormat(uint32_t *pCount, zet_metric_handle_t *phMetrics, zet_intel_metric_scope_exp_handle_t *phMetricScopes) {
    return getMetricsFromCalcOp(pCount, phMetrics, false, phMetricScopes);
}

ze_result_t MetricCalcOpImp::getExcludedMetrics(uint32_t *pCount, zet_metric_handle_t *phMetrics) {
    return getMetricsFromCalcOp(pCount, phMetrics, true, nullptr);
}

ze_result_t metricProgrammableGet(zet_device_handle_t hDevice, uint32_t *pCount, zet_metric_programmable_exp_handle_t *phMetricProgrammables) {
    auto device = Device::fromHandle(hDevice);
    return static_cast<MetricDeviceContext &>(device->getMetricDeviceContext()).metricProgrammableGet(pCount, phMetricProgrammables);
}

ze_result_t metricProgrammableGetProperties(
    zet_metric_programmable_exp_handle_t hMetricProgrammable,
    zet_metric_programmable_exp_properties_t *pProperties) {
    return L0::MetricProgrammable::fromHandle(hMetricProgrammable)->getProperties(pProperties);
}

ze_result_t metricProgrammableGetParamInfo(
    zet_metric_programmable_exp_handle_t hMetricProgrammable,
    uint32_t *pParameterCount,
    zet_metric_programmable_param_info_exp_t *pParameterInfo) {
    return L0::MetricProgrammable::fromHandle(hMetricProgrammable)->getParamInfo(pParameterCount, pParameterInfo);
}

ze_result_t metricProgrammableGetParamValueInfo(
    zet_metric_programmable_exp_handle_t hMetricProgrammable,
    uint32_t parameterOrdinal,
    uint32_t *pValueInfoCount,
    zet_metric_programmable_param_value_info_exp_t *pValueInfo) {
    return L0::MetricProgrammable::fromHandle(hMetricProgrammable)->getParamValueInfo(parameterOrdinal, pValueInfoCount, pValueInfo);
}

ze_result_t metricCreateFromProgrammable(
    zet_metric_programmable_exp_handle_t hMetricProgrammable,
    zet_metric_programmable_param_value_exp_t *pParameterValues,
    uint32_t parameterCount,
    const char name[ZET_MAX_METRIC_NAME],
    const char description[ZET_MAX_METRIC_DESCRIPTION],
    uint32_t *pMetricHandleCount,
    zet_metric_handle_t *phMetricHandles) {
    return L0::MetricProgrammable::fromHandle(hMetricProgrammable)->createMetric(pParameterValues, parameterCount, name, description, pMetricHandleCount, phMetricHandles);
}

ze_result_t metricCalculationOperationCreate(
    zet_context_handle_t hContext,
    zet_device_handle_t hDevice,
    zet_intel_metric_calculation_exp_desc_t *pCalculationDesc,
    zet_intel_metric_calculation_operation_exp_handle_t *phCalculationOperation) {

    Device *device = L0::Device::fromHandle(hDevice);
    return device->getMetricDeviceContext().calcOperationCreate(hContext, pCalculationDesc, phCalculationOperation);
}

ze_result_t metricCalculationOperationDestroy(
    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation) {
    return MetricCalcOp::fromHandle(hCalculationOperation)->destroy();
}

ze_result_t metricCalculationGetReportFormat(
    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation,
    uint32_t *pCount,
    zet_metric_handle_t *phMetrics,
    zet_intel_metric_scope_exp_handle_t *phMetricScopes) {
    return MetricCalcOp::fromHandle(hCalculationOperation)->getReportFormat(pCount, phMetrics, phMetricScopes);
}

ze_result_t metricCalculationGetExcludedMetrics(
    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation,
    uint32_t *pCount,
    zet_metric_handle_t *phMetrics) {
    return MetricCalcOp::fromHandle(hCalculationOperation)->getExcludedMetrics(pCount, phMetrics);
}

ze_result_t metricCalculateValues(
    const size_t rawDataSize,
    const uint8_t *pRawData,
    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation,
    bool lastCall,
    size_t *usedSize,
    uint32_t *pTotalMetricReportsCount,
    zet_intel_metric_result_exp_t *pMetricResults) {
    return MetricCalcOp::fromHandle(hCalculationOperation)->metricCalculateValues(rawDataSize, pRawData, lastCall, usedSize, pTotalMetricReportsCount, pMetricResults);
}

ze_result_t metricsEnable(zet_device_handle_t hDevice) {
    auto isFailed = false;

    MetricDeviceContext::enableMetricApiForDevice(hDevice, isFailed);
    return isFailed ? ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE : ZE_RESULT_SUCCESS;
}

ze_result_t metricsDisable(zet_device_handle_t hDevice) {
    return MetricDeviceContext::disableMetricApiForDevice(hDevice);
}

ze_result_t metricScopesGet(
    zet_context_handle_t hContext,
    zet_device_handle_t hDevice,
    uint32_t *pMetricScopesCount,
    zet_intel_metric_scope_exp_handle_t *phMetricScopes) {

    Device *device = L0::Device::fromHandle(hDevice);
    return device->getMetricDeviceContext().metricScopesGet(hContext, pMetricScopesCount, phMetricScopes);
}

ze_result_t metricScopeGetProperties(
    zet_intel_metric_scope_exp_handle_t hMetricScope,
    zet_intel_metric_scope_properties_exp_t *pMetricScopeProperties) {

    return static_cast<MetricScopeImp *>(MetricScopeImp::fromHandle(hMetricScope))->getProperties(pMetricScopeProperties);
}

ze_result_t metricAppendMarker(zet_command_list_handle_t hCommandList, zet_metric_group_handle_t hMetricGroup, uint32_t value) {
    if (nullptr != hCommandList) {
        return CommandList::fromHandle(hCommandList)->appendMetricMarker(hMetricGroup, value);
    }
    auto metricGroupImp = static_cast<MetricGroupImp *>(L0::MetricGroup::fromHandle(hMetricGroup));
    return metricGroupImp->getMetricSource().appendMarker(hCommandList, hMetricGroup, value);
}

ze_result_t getMetricSupportedScopes(
    zet_metric_handle_t hMetric,
    uint32_t *pScopesCount,
    zet_intel_metric_scope_exp_handle_t *phMetricScopes) {

    auto metricImp = static_cast<MetricImp *>(Metric::fromHandle(hMetric));
    return metricImp->getScopes(pScopesCount, phMetricScopes);
}

ze_result_t metricTypeIpBitsGet(
    zet_metric_group_handle_t hMetricGroup,
    uint32_t *pApiCount,
    zet_intel_metric_type_ip_bits_exp_t *pMetricTypeIpBits) {

    auto metricGroupImp = static_cast<MetricGroupImp *>(L0::MetricGroup::fromHandle(hMetricGroup));
    return metricGroupImp->getMetricSource().getMetricTypeIpBits(pApiCount, pMetricTypeIpBits);
}

MetricGroupDescription::MetricGroupDescription(const char inMetricGroupNamePrefix[ZET_INTEL_MAX_METRIC_GROUP_NAME_PREFIX_EXP], const char inDescription[ZET_MAX_METRIC_GROUP_DESCRIPTION]) {
    strncpy_s(namePrefix, ZET_INTEL_MAX_METRIC_GROUP_NAME_PREFIX_EXP, inMetricGroupNamePrefix, ZET_INTEL_MAX_METRIC_GROUP_NAME_PREFIX_EXP);
    strncpy_s(description, ZET_MAX_METRIC_GROUP_DESCRIPTION, inDescription, ZET_MAX_METRIC_GROUP_DESCRIPTION);
}

} // namespace L0
