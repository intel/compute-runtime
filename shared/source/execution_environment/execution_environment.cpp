/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/execution_environment.h"

#include "shared/source/built_ins/built_ins.h"
#include "shared/source/built_ins/sip.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device_group_sort_key.h"
#include "shared/source/direct_submission/direct_submission_controller.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/affinity_mask.h"
#include "shared/source/helpers/bindless_heaps_helper.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/string_helpers.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/os_agnostic_memory_manager.h"
#include "shared/source/memory_manager/unified_memory_reuse_cleaner.h"
#include "shared/source/os_interface/driver_info.h"
#include "shared/source/os_interface/os_environment.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/logger.h"

#include <algorithm>

namespace NEO {
ExecutionEnvironment::ExecutionEnvironment() {
    this->configureNeoEnvironment();
}

UsmReusePerfLogger &ExecutionEnvironment::getUsmReusePerfLogger() const {
    std::call_once(usmReusePerfLoggerOnceFlag, [this] {
        usmReusePerfLogger = std::make_unique<UsmReusePerfLogger>();
    });
    return *usmReusePerfLogger;
}

void ExecutionEnvironment::addLeoPlatformKey(const HardwareInfo &hwInfo) {
    const DeviceGroupSortKey key{hwInfo.platform.eProductFamily, hwInfo.capabilityTable.isIntegratedDevice};
    for (const auto &existingKey : leoPlatformKeys) {
        if (existingKey.productFamily == key.productFamily) {
            return;
        }
    }
    auto position = std::upper_bound(leoPlatformKeys.begin(), leoPlatformKeys.end(), key, compareDeviceGroups);
    leoPlatformKeys.insert(position, key);
}

void ExecutionEnvironment::releaseRootDeviceEnvironmentResources(RootDeviceEnvironment *rootDeviceEnvironment) {
    if (rootDeviceEnvironment == nullptr) {
        return;
    }
    SipKernel::freeSipKernels(rootDeviceEnvironment, memoryManager.get());
    if (rootDeviceEnvironment->builtins.get()) {
        rootDeviceEnvironment->builtins->freeSipKernels(memoryManager.get());
        rootDeviceEnvironment->builtins.reset();
    }
    rootDeviceEnvironment->releaseDummyAllocation();
    rootDeviceEnvironment->bindlessHeapsHelper.reset();
}

ExecutionEnvironment::~ExecutionEnvironment() {
    if (directSubmissionController) {
        directSubmissionController->stopThread();
    }
    if (memoryManager) {
        memoryManager->freeRemainingAllocations();
        memoryManager->commonCleanup();
        for (const auto &rootDeviceEnvironment : this->rootDeviceEnvironments) {
            releaseRootDeviceEnvironmentResources(rootDeviceEnvironment.get());
        }
    }
    rootDeviceEnvironments.clear();
    mapOfSubDeviceIndices.clear();
    this->restoreCcsMode();
}

bool ExecutionEnvironment::initializeMemoryManager() {
    if (this->memoryManager) {
        return memoryManager->isInitialized();
    }

    auto csrType = obtainCsrTypeFromIntegerValue(debugManager.flags.SetCommandStreamReceiver.get(), CommandStreamReceiverType::hardware);

    switch (csrType) {
    case CommandStreamReceiverType::tbx:
    case CommandStreamReceiverType::tbxWithAub:
    case CommandStreamReceiverType::aub:
    case CommandStreamReceiverType::nullAub:
        memoryManager = std::make_unique<OsAgnosticMemoryManager>(*this);
        break;
    case CommandStreamReceiverType::hardware:
    case CommandStreamReceiverType::hardwareWithAub:
    default: {
        auto driverModelType = DriverModelType::unknown;
        if (this->rootDeviceEnvironments[0]->osInterface && this->rootDeviceEnvironments[0]->osInterface->getDriverModel()) {
            driverModelType = this->rootDeviceEnvironments[0]->osInterface->getDriverModel()->getDriverModelType();
        }
        memoryManager = MemoryManager::createMemoryManager(*this, driverModelType);
    } break;
    }

    memoryManager->initUsmReuseLimits();

    return memoryManager->isInitialized();
}

void ExecutionEnvironment::calculateMaxOsContextCount() {
    MemoryManager::maxOsContextCount = 0u;
    for (const auto &rootDeviceEnvironment : this->rootDeviceEnvironments) {
        auto hwInfo = rootDeviceEnvironment->getHardwareInfo();
        auto &gfxCoreHelper = rootDeviceEnvironment->getHelper<GfxCoreHelper>();
        auto &engineInstances = gfxCoreHelper.getGpgpuEngineInstances(*rootDeviceEnvironment);
        auto osContextCount = static_cast<uint32_t>(engineInstances.size());
        auto subDevicesCount = GfxCoreHelper::getSubDevicesCount(hwInfo);
        bool hasRootCsr = subDevicesCount > 1;
        const bool lowPriorityContextGroupSupported = rootDeviceEnvironment->isLowPriorityContextGroupSupported();

        uint32_t numContextGroupEngines = 0;
        for (const auto &engine : engineInstances) {
            const bool lowPriorityContextGroupEngine = engine.second == EngineUsage::lowPriority && lowPriorityContextGroupSupported;
            if (engine.second == EngineUsage::regular || engine.second == EngineUsage::highPriority || lowPriorityContextGroupEngine) {
                numContextGroupEngines++;
            }
        }

        uint32_t numRootContexts = hasRootCsr ? 1 : 0;
        uint32_t numSecondaryContexts = 0;
        if (gfxCoreHelper.areSecondaryContextsSupported()) {

            auto groupCount = rootDeviceEnvironment->getContextGroupContextsCountForAggregatedProcesses();
            numSecondaryContexts += numContextGroupEngines * groupCount;
            osContextCount -= numContextGroupEngines;

            uint32_t rootContextGroupsCount = 1;
            if (hasRootCsr && rootDeviceEnvironment->isRootLowPriorityContextGroupSupported(rootDeviceEnvironment->getRootDeviceBitfield())) {
                rootContextGroupsCount++;
            }
            numRootContexts *= rootContextGroupsCount * groupCount;
        }

        MemoryManager::maxOsContextCount += (numSecondaryContexts + osContextCount) * subDevicesCount + numRootContexts;
    }
}

void ExecutionEnvironment::registerDirectSubmission(CommandStreamReceiver &csr) {
    if (auto controller = initializeDirectSubmissionController()) {
        controller->registerDirectSubmission(&csr);
    }
}

void ExecutionEnvironment::unregisterDirectSubmission(CommandStreamReceiver &csr) {
    if (directSubmissionController) {
        directSubmissionController->unregisterDirectSubmission(&csr);
    }
}

DirectSubmissionController *ExecutionEnvironment::initializeDirectSubmissionController() {
    std::lock_guard<std::mutex> lockForInit(initializeDirectSubmissionControllerMutex);
    auto initializeDirectSubmissionController = DirectSubmissionController::isSupported();

    if (debugManager.flags.SetCommandStreamReceiver.get() > 0 && !debugManager.isDirectSubmissionInSimulationModeEnabled()) {
        initializeDirectSubmissionController = false;
    }

    if (debugManager.flags.EnableDirectSubmissionController.get() != -1) {
        initializeDirectSubmissionController = debugManager.flags.EnableDirectSubmissionController.get();
    }

    if (initializeDirectSubmissionController && this->directSubmissionController == nullptr) {
        this->directSubmissionController = std::make_unique<DirectSubmissionController>();
        this->directSubmissionController->startThread();
    }

    return directSubmissionController.get();
}

void ExecutionEnvironment::initializeUnifiedMemoryReuseCleaner(bool isAnyDirectSubmissionLightEnabled) {
    std::lock_guard<std::mutex> lock(initializeUnifiedMemoryReuseCleanerMutex);
    auto initializeUnifiedMemoryReuseCleaner = UnifiedMemoryReuseCleaner::isSupported();

    if (debugManager.flags.ExperimentalUSMAllocationReuseCleaner.get() != -1) {
        initializeUnifiedMemoryReuseCleaner = debugManager.flags.ExperimentalUSMAllocationReuseCleaner.get() == 1;
    }

    if (initializeUnifiedMemoryReuseCleaner && nullptr == this->unifiedMemoryReuseCleaner) {
        this->unifiedMemoryReuseCleaner = std::make_unique<UnifiedMemoryReuseCleaner>(isAnyDirectSubmissionLightEnabled);
    }
}

void ExecutionEnvironment::prepareRootDeviceEnvironments(uint32_t numRootDevices) {
    if (rootDeviceEnvironments.size() < numRootDevices) {
        rootDeviceEnvironments.resize(numRootDevices);
    }
    for (auto rootDeviceIndex = 0u; rootDeviceIndex < numRootDevices; rootDeviceIndex++) {
        if (!rootDeviceEnvironments[rootDeviceIndex]) {
            rootDeviceEnvironments[rootDeviceIndex] = std::make_unique<RootDeviceEnvironment>(*this, rootDeviceIndex);
        }
    }
}

void ExecutionEnvironment::prepareForCleanup() const {
    this->markCleanupInProgress();
    if (unifiedMemoryReuseCleaner) {
        unifiedMemoryReuseCleaner->stopThread();
    }
    for (auto &rootDeviceEnvironment : rootDeviceEnvironments) {
        if (rootDeviceEnvironment) {
            rootDeviceEnvironment->prepareForCleanup();
        }
    }
}

void ExecutionEnvironment::prepareRootDeviceEnvironment(const uint32_t rootDeviceIndexForReInit) {
    rootDeviceEnvironments[rootDeviceIndexForReInit] = std::make_unique<RootDeviceEnvironment>(*this, rootDeviceIndexForReInit);
}

int ExecutionEnvironment::setErrorDescription(const std::string &str) {
    auto threadId = std::this_thread::get_id();
    {
        std::lock_guard<std::mutex> errorDescsLock(errorDescsMutex);
        errorDescs[threadId] = str;
    }
    return static_cast<int>(str.size());
}

void ExecutionEnvironment::getErrorDescription(const char **ppString) {
    auto threadId = std::this_thread::get_id();
    {
        std::lock_guard<std::mutex> errorDescsLock(errorDescsMutex);
        *ppString = errorDescs[threadId].c_str();
    }
}

int ExecutionEnvironment::clearErrorDescription() {
    auto threadId = std::this_thread::get_id();
    {
        std::lock_guard<std::mutex> errorDescsLock(errorDescsMutex);
        if (auto it = errorDescs.find(threadId); it != errorDescs.end()) {
            it->second.clear();
        }
    }
    return 0;
}

bool ExecutionEnvironment::getSubDeviceHierarchy(uint32_t index, std::tuple<uint32_t, uint32_t, uint32_t> *subDeviceMap) {
    if (auto it = mapOfSubDeviceIndices.find(index); it != mapOfSubDeviceIndices.end()) {
        *subDeviceMap = it->second;
        return true;
    } else {
        return false;
    }
}

static bool parseAffinityMaskIndex(const std::string &value, uint32_t &index) {
    char *endPtr = nullptr;
    auto parsedValue = std::strtoull(value.c_str(), &endPtr, 0);
    if (endPtr == value.c_str() || parsedValue > std::numeric_limits<uint32_t>::max()) {
        return false;
    }
    index = static_cast<uint32_t>(parsedValue);
    return true;
}

void ExecutionEnvironment::parseAffinityMask() {
    const auto &affinityMaskString = debugManager.flags.ZE_AFFINITY_MASK.get();

    if (!isAffinityMaskSet(affinityMaskString)) {
        return;
    }

    // If the user has requested FLAT or COMBINED device hierarchy models, then report all the sub devices as devices.
    bool exposeSubDevices = this->deviceHierarchyMode != DeviceHierarchyMode::composite;

    // Reserve at least for a size equal to rootDeviceEnvironments.size() times four,
    // which is enough for typical configurations
    uint32_t numRootDevices = static_cast<uint32_t>(rootDeviceEnvironments.size());
    uint32_t numDevices = numRootDevices;
    size_t reservedSizeForIndices = numRootDevices * 4;
    RootDeviceIndicesMap mapOfIndices;
    mapOfIndices.reserve(reservedSizeForIndices);
    uint32_t hwSubDevicesCount = 0u;

    if (exposeSubDevices) {
        for (uint32_t currentRootDevice = 0u; currentRootDevice < numRootDevices; currentRootDevice++) {
            auto hwInfo = rootDeviceEnvironments[currentRootDevice]->getHardwareInfo();

            hwSubDevicesCount = GfxCoreHelper::getSubDevicesCount(hwInfo);
            uint32_t currentSubDevice = 0;
            mapOfIndices.push_back(std::make_tuple(currentRootDevice, currentSubDevice));
            for (currentSubDevice = 1; currentSubDevice < hwSubDevicesCount; currentSubDevice++) {
                mapOfIndices.push_back(std::make_tuple(currentRootDevice, currentSubDevice));
            }
        }

        numDevices = static_cast<uint32_t>(mapOfIndices.size());
    }

    std::vector<AffinityMaskHelper> affinityMaskHelper(numRootDevices);

    auto affinityMaskEntries = StringHelpers::split(affinityMaskString, ",");

    // Index of the Device to be returned to the user, not the physical device index.
    uint32_t deviceIndex = 0;
    for (const auto &entry : affinityMaskEntries) {
        auto subEntries = StringHelpers::split(entry, ".");
        uint32_t entryIndex = 0u;
        uint32_t subDeviceIndex = 0u;
        if (subEntries.empty() || subEntries.size() > 2 ||
            !parseAffinityMaskIndex(subEntries[0], entryIndex) ||
            (subEntries.size() == 2 && !parseAffinityMaskIndex(subEntries[1], subDeviceIndex))) {
            PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "Error: Invalid ZE_AFFINITY_MASK format - %s\n", entry.c_str());
            continue;
        }

        if (entryIndex >= numDevices) {
            continue;
        } else if (exposeSubDevices) {
            // tiles as devices
            // so ignore X.Y
            if (subEntries.size() > 1) {
                continue;
            }

            std::tuple<uint32_t, uint32_t> indexKey = mapOfIndices[entryIndex];
            auto hwDeviceIndex = std::get<0>(indexKey);
            auto tileIndex = std::get<1>(indexKey);

            affinityMaskHelper[hwDeviceIndex].enableGenericSubDevice(tileIndex);
            // Store the Physical Hierarchy for this SubDevice mapped to the Device Index passed to the user.
            mapOfSubDeviceIndices[deviceIndex++] = std::make_tuple(hwDeviceIndex, tileIndex, hwSubDevicesCount);
        } else {
            // cards as devices
            auto hwInfo = rootDeviceEnvironments[entryIndex]->getHardwareInfo();
            auto subDevicesCount = GfxCoreHelper::getSubDevicesCount(hwInfo);

            if (subEntries.size() > 1) {
                if (subDeviceIndex < subDevicesCount) {
                    // Store the Physical Hierarchy for this SubDevice mapped to the Device Index passed to the user.
                    mapOfSubDeviceIndices[entryIndex] = std::make_tuple(entryIndex, subDeviceIndex, subDevicesCount);
                    affinityMaskHelper[entryIndex].enableGenericSubDevice(subDeviceIndex); // Mask: X.Y
                }
            } else {
                affinityMaskHelper[entryIndex].enableAllGenericSubDevices(subDevicesCount); // Mask: X
            }
        }
    }

    std::vector<std::unique_ptr<RootDeviceEnvironment>> filteredEnvironments;
    for (uint32_t i = 0u; i < numRootDevices; i++) {
        if (!affinityMaskHelper[i].isDeviceEnabled()) {
            continue;
        }

        rootDeviceEnvironments[i]->deviceAffinityMask = affinityMaskHelper[i].getGenericSubDevicesMask();
        filteredEnvironments.emplace_back(rootDeviceEnvironments[i].release());
    }

    // Peer access is evaluated only within a product family, so hidden devices of other families cannot import allocations.
    rootDevicesHiddenByAffinityMask = std::any_of(rootDeviceEnvironments.begin(), rootDeviceEnvironments.end(), [&filteredEnvironments](const auto &hiddenEnvironment) {
        return hiddenEnvironment && std::any_of(filteredEnvironments.begin(), filteredEnvironments.end(), [&hiddenEnvironment](const auto &keptEnvironment) {
                   return hiddenEnvironment->getHardwareInfo()->platform.eProductFamily == keptEnvironment->getHardwareInfo()->platform.eProductFamily;
               });
    });
    rootDeviceEnvironments.swap(filteredEnvironments);
}

void ExecutionEnvironment::sortNeoDevices() {
    std::sort(rootDeviceEnvironments.begin(), rootDeviceEnvironments.end(), comparePciIdBusNumber);
}

void ExecutionEnvironment::setDeviceHierarchyMode(const GfxCoreHelper &gfxCoreHelper) {
    std::string deviceHierarchyMode = NEO::debugManager.flags.ZE_FLAT_DEVICE_HIERARCHY.get();
    if (strcmp(deviceHierarchyMode.c_str(), "COMPOSITE") == 0) {
        this->deviceHierarchyMode = DeviceHierarchyMode::composite;
    } else if (strcmp(deviceHierarchyMode.c_str(), "FLAT") == 0) {
        this->deviceHierarchyMode = DeviceHierarchyMode::flat;
    } else if (strcmp(deviceHierarchyMode.c_str(), "COMBINED") == 0) {
        this->deviceHierarchyMode = DeviceHierarchyMode::combined;
    } else {
        this->deviceHierarchyMode = gfxCoreHelper.getDefaultDeviceHierarchy();
    }
}

void ExecutionEnvironment::adjustCcsCountImpl(RootDeviceEnvironment *rootDeviceEnvironment) const {
    auto hwInfo = rootDeviceEnvironment->getMutableHardwareInfo();
    auto &productHelper = rootDeviceEnvironment->getHelper<ProductHelper>();
    productHelper.adjustNumberOfCcs(*hwInfo);
}

bool ExecutionEnvironment::adjustCcsCount() {
    if (!parseCcsCountLimitations()) {
        return false;
    }

    for (auto rootDeviceIndex = 0u; rootDeviceIndex < rootDeviceEnvironments.size(); rootDeviceIndex++) {
        auto &rootDeviceEnvironment = rootDeviceEnvironments[rootDeviceIndex];
        UNRECOVERABLE_IF(!rootDeviceEnvironment);
        if (!rootDeviceEnvironment->isNumberOfCcsLimited()) {
            adjustCcsCountImpl(rootDeviceEnvironment.get());
        }
    }

    return true;
}

bool ExecutionEnvironment::adjustCcsCount(const uint32_t rootDeviceIndex) const {
    auto &rootDeviceEnvironment = rootDeviceEnvironments[rootDeviceIndex];
    UNRECOVERABLE_IF(!rootDeviceEnvironment);
    if (auto it = rootDeviceNumCcsMap.find(rootDeviceIndex); it != rootDeviceNumCcsMap.end()) {
        if (!rootDeviceEnvironment->setNumberOfCcs(it->second)) {
            return false;
        }
    } else {
        adjustCcsCountImpl(rootDeviceEnvironment.get());
    }

    return true;
}

bool ExecutionEnvironment::parseCcsCountLimitations() {
    const auto &numberOfCcsString = debugManager.flags.ZEX_NUMBER_OF_CCS.get();

    if (numberOfCcsString.compare("default") == 0 ||
        numberOfCcsString.empty()) {
        return true;
    }

    for (auto rootDeviceIndex = 0u; rootDeviceIndex < rootDeviceEnvironments.size(); rootDeviceIndex++) {
        auto &rootDeviceEnvironment = rootDeviceEnvironments[rootDeviceIndex];
        UNRECOVERABLE_IF(!rootDeviceEnvironment);
        auto &productHelper = rootDeviceEnvironment->getHelper<ProductHelper>();
        if (!productHelper.parseCcsMode(numberOfCcsString, rootDeviceNumCcsMap, rootDeviceIndex, rootDeviceEnvironment.get())) {
            return false;
        }
    }

    return true;
}

void ExecutionEnvironment::configureNeoEnvironment() {
    if (debugManager.flags.NEO_CAL_ENABLED.get()) {
        debugManager.flags.UseKmdMigration.setIfDefault(0);
        debugManager.flags.SplitBcsSize.setIfDefault(256);
    }
}

bool ExecutionEnvironment::comparePciIdBusNumber(std::unique_ptr<RootDeviceEnvironment> &rootDeviceEnvironment1, std::unique_ptr<RootDeviceEnvironment> &rootDeviceEnvironment2) {
    const auto pciOrderVar = debugManager.flags.ZE_ENABLE_PCI_ID_DEVICE_ORDER.get();
    if (!pciOrderVar) {
        auto isIntegrated1 = rootDeviceEnvironment1->getHardwareInfo()->capabilityTable.isIntegratedDevice;
        auto isIntegrated2 = rootDeviceEnvironment2->getHardwareInfo()->capabilityTable.isIntegratedDevice;
        if (isIntegrated1 != isIntegrated2) {
            return isIntegrated2;
        }
    }

    // BDF sample format is : 00:02.0
    auto pciBusInfo1 = rootDeviceEnvironment1->osInterface->getDriverModel()->getPciBusInfo();
    auto pciBusInfo2 = rootDeviceEnvironment2->osInterface->getDriverModel()->getPciBusInfo();

    if (pciBusInfo1.pciDomain != pciBusInfo2.pciDomain) {
        return (pciBusInfo1.pciDomain < pciBusInfo2.pciDomain);
    }

    if (pciBusInfo1.pciBus != pciBusInfo2.pciBus) {
        return (pciBusInfo1.pciBus < pciBusInfo2.pciBus);
    }

    if (pciBusInfo1.pciDevice != pciBusInfo2.pciDevice) {
        return (pciBusInfo1.pciDevice < pciBusInfo2.pciDevice);
    }

    return (pciBusInfo1.pciFunction < pciBusInfo2.pciFunction);
}

} // namespace NEO
