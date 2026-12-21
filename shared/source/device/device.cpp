/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/device.h"

#include "shared/source/ail/ail_configuration.h"
#include "shared/source/built_ins/sip.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/front_end_controller.h"
#include "shared/source/command_stream/preemption.h"
#include "shared/source/command_stream/submission_status.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/debugger/debugger_l0.h"
#include "shared/source/device/device_group_sort_key.h"
#include "shared/source/device/sub_device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/bcs_split_settings.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/options.h"
#include "shared/source/helpers/queue_priority.h"
#include "shared/source/helpers/ray_tracing_helper.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/unified_memory_pooling.h"
#include "shared/source/os_interface/driver_info.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/os_time.h"
#include "shared/source/os_interface/performance_counters.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/os_interface/query_peer_access.h"
#include "shared/source/program/sync_buffer_handler.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/source/sip_external_lib/sip_external_lib.h"
#include "shared/source/unified_memory/usm_memory_support.h"
#include "shared/source/utilities/generic_pool.h"
#include "shared/source/utilities/isa_pool_allocator.h"
#include "shared/source/utilities/software_tags_manager.h"

#include <algorithm>
#include <sstream>
#include <tuple>

namespace NEO {

decltype(&PerformanceCounters::create) Device::createPerformanceCountersFunc = PerformanceCounters::create;
extern CommandStreamReceiver *createCommandStream(ExecutionEnvironment &executionEnvironment,
                                                  uint32_t rootDeviceIndex,
                                                  const DeviceBitfield deviceBitfield);

Device::Device(ExecutionEnvironment *executionEnvironment, const uint32_t rootDeviceIndex)
    : executionEnvironment(executionEnvironment), rootDeviceIndex(rootDeviceIndex),
      isaPoolAllocator(std::make_unique<ISAPoolAllocator>(this)),
      linearStreamPoolAllocator(this),
      internalHeapPoolAllocator(this),
      deviceTimestampPoolAllocator(this),
      globalSurfacePoolAllocator(this),
      constantSurfacePoolAllocator(this),
      commandBufferPoolAllocator(this),
      semaphorePoolAllocator(this),
      deviceTimestampViewPoolAllocator(this),
      deviceUsmMemAllocPoolFacade(std::make_unique<UsmMemAllocPoolsFacade>()) {
    this->executionEnvironment->incRefInternal();
    this->executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->setDummyBlitProperties(rootDeviceIndex);
    debugger = this->executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->debugger.get();
    if (auto ailHelper = this->executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getAILConfigurationHelper(); ailHelper && ailHelper->isAdjustMicrosecondResolutionRequired()) {
        microsecondResolution = ailHelper->getMicrosecondResolution();
    }
}

Device::~Device() {
    DEBUG_BREAK_IF(nullptr == executionEnvironment->memoryManager.get());

    if (performanceCounters) {
        performanceCounters->shutdown();
    }

    for (auto &engine : allEngines) {
        engine.commandStreamReceiver->flushBatchedSubmissions();
    }
    allEngines.clear();
    finalizeRayTracing();

    for (auto subdevice : subdevices) {
        if (subdevice) {
            delete subdevice;
        }
    }
    subdevices.clear();

    syncBufferHandler.reset();
    isaPoolAllocator->releasePools();
    deviceTimestampPoolAllocator.releasePools();
    globalSurfacePoolAllocator.releasePools();
    constantSurfacePoolAllocator.releasePools();
    if (deviceUsmMemAllocPoolFacade) {
        deviceUsmMemAllocPoolFacade->cleanup();
    }
    if (usmConstantSurfaceAllocPool) {
        usmConstantSurfaceAllocPool->cleanup();
    }
    if (usmGlobalSurfaceAllocPool) {
        usmGlobalSurfaceAllocPool->cleanup();
    }

    if (this->getRootDeviceEnvironment().osInterface) {
        this->getRootDeviceEnvironment().osInterface->unregisterTrimCallback();
    }

    secondaryCsrs.clear();
    executionEnvironment->memoryManager->releaseSecondaryOsContexts(this->getRootDeviceIndex());
    commandStreamReceivers.clear();
    linearStreamPoolAllocator.releasePools();
    internalHeapPoolAllocator.releasePools();
    commandBufferPoolAllocator.releasePools();
    semaphorePoolAllocator.releasePools();
    deviceTimestampViewPoolAllocator.releasePools();
    executionEnvironment->memoryManager->waitForDeletions();

    executionEnvironment->decRefInternal();
}

SubDevice *Device::createSubDevice(uint32_t subDeviceIndex) {
    return Device::create<SubDevice>(executionEnvironment, subDeviceIndex, *getRootDevice());
}

bool Device::genericSubDevicesAllowed() {
    uint32_t subDeviceCount = GfxCoreHelper::getSubDevicesCount(&getHardwareInfo());
    deviceBitfield = this->getRootDeviceEnvironment().getRootDeviceBitfield();

    numSubDevices = static_cast<uint32_t>(deviceBitfield.count());
    if (numSubDevices == 1 && (executionEnvironment->getDeviceHierarchyMode() != DeviceHierarchyMode::combined || subDeviceCount == 1)) {
        numSubDevices = 0;
    }

    return (numSubDevices > 0);
}

bool Device::createGenericSubDevices() {
    UNRECOVERABLE_IF(!subdevices.empty());
    uint32_t subDeviceCount = GfxCoreHelper::getSubDevicesCount(&getHardwareInfo());

    subdevices.resize(subDeviceCount, nullptr);

    for (auto i = 0u; i < subDeviceCount; i++) {
        if (!deviceBitfield.test(i)) {
            continue;
        }
        auto subDevice = createSubDevice(i);
        if (!subDevice) {
            return false;
        }
        subdevices[i] = subDevice;
    }

    hasGenericSubDevices = true;
    return true;
}

bool Device::createSubDevices() {
    if (genericSubDevicesAllowed()) {
        return createGenericSubDevices();
    }

    return true;
}

bool Device::createDeviceImpl() {
    if (getRootDeviceEnvironment().isWddmOnLinux() || !getGfxCoreHelper().areSecondaryContextsSupported()) {
        deferredImmediateCmdListEnabled = false;
    }

    preemptionMode = PreemptionHelper::getDefaultPreemptionMode(getHardwareInfo());

    auto &productHelper = getProductHelper();
    if (productHelper.isFrontEndControllerEnabled()) {
        createFrontEndController();
    }
    if (!isSubDevice()) {

        // init sub devices first
        if (!createSubDevices()) {
            return false;
        }

        // initialize common resources once
        if (!initializeCommonResources()) {
            return false;
        }
    }

    // create engines
    if (!initDeviceWithEngines()) {
        return false;
    }

    // go back to root-device init
    if (isSubDevice()) {
        return true;
    }

    if (getL0Debugger()) {
        getL0Debugger()->initialize();
    }

    // continue proper init for all devices
    return initDeviceFully();
}

bool Device::initDeviceWithEngines() {
    auto &productHelper = getProductHelper();
    if (getDebugger() && productHelper.disableL3CacheForDebug(getHardwareInfo())) {
        getGmmHelper()->forceAllResourcesUncached();
    }

    getRootDeviceEnvironmentRef().initOsTime();

    initializeCaps();

    return createEngines();
}

bool Device::initializeCommonResources() {
    if (getExecutionEnvironment()->isDebuggingEnabled()) {
        const auto rootDeviceIndex = getRootDeviceIndex();
        auto rootDeviceEnvironment = getExecutionEnvironment()->rootDeviceEnvironments[rootDeviceIndex].get();
        rootDeviceEnvironment->initDebuggerL0(this);
        if (rootDeviceEnvironment->debugger == nullptr) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Debug mode is not enabled in the system.\n");
            return false;
        }
    }

    if (this->isCompilerInterfaceRequired() && getCompilerInterface() == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Compiler interface is required, but not available.\n");
        getExecutionEnvironment()->setDependencyUnavailableError(true);
        return false;
    }

    if (this->isStateSipRequired()) {
        if (!SipKernel::initSipKernel(SipKernel::getSipKernelType(*this), *this)) {
            return false;
        }
        const bool isDebugSurfaceRequired = getL0Debugger();
        if (isDebugSurfaceRequired) {
            auto debugSurfaceSize = NEO::SipKernel::getSipKernel(*this, nullptr).getStateSaveAreaSize(this);
            if (debugSurfaceSize) {
                allocateDebugSurface(debugSurfaceSize);
            } else {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Unable to determine debug surface size.\n");
                return false;
            }
        }
    }

    this->resetUsmConstantSurfaceAllocPool(new UsmMemAllocPool);
    this->resetUsmGlobalSurfaceAllocPool(new UsmMemAllocPool);

    return true;
}

void Device::initUsmReuseLimits() {
    const auto &hwInfo = getHardwareInfo();
    constexpr double defaultFractionForRecycling = 0.08;
    constexpr double defaultFractionForLimitThreshold = 0.8;

    auto ailConfiguration = this->getAilConfigurationHelper();
    const bool limitDeviceMemoryForReuse = ailConfiguration && ailConfiguration->limitAmountOfDeviceMemoryForRecycling();

    const bool deviceCacheEnabledByDefault = NEO::ApiSpecificConfig::isDeviceAllocationCacheEnabled() && this->getProductHelper().isDeviceUsmAllocationReuseSupported() && !limitDeviceMemoryForReuse;
    const bool sharedCacheEnabledByDefault = hwInfo.caps.sharedUsmAllocationReuseSupported && !limitDeviceMemoryForReuse;

    // each cache's fraction of total memory: flag value (percent, 0 disables) overrides the default; -1 keeps the default
    auto cacheFractionFromFlag = [](int32_t flagValue, bool enabledByDefault, double defaultFraction) -> double {
        if (flagValue == -1) {
            return enabledByDefault ? defaultFraction : 0.0;
        }
        return 0.01 * std::min(100, flagValue);
    };

    const double deviceCacheFraction = cacheFractionFromFlag(debugManager.flags.ExperimentalEnableDeviceAllocationCache.get(), deviceCacheEnabledByDefault, defaultFractionForRecycling);
    const double sharedCacheFraction = cacheFractionFromFlag(debugManager.flags.ExperimentalEnableSharedAllocationCache.get(), sharedCacheEnabledByDefault, defaultFractionForRecycling);

    const auto totalDeviceMemory = this->getGlobalMemorySize(static_cast<uint32_t>(this->getDeviceBitfield().to_ulong()));
    // device and shared caches keep separate recycling budgets so one cannot starve the other
    const auto deviceMaxAllocationsSavedForReuseSize = static_cast<uint64_t>(deviceCacheFraction * totalDeviceMemory);
    const auto sharedMaxAllocationsSavedForReuseSize = static_cast<uint64_t>(sharedCacheFraction * totalDeviceMemory);

    const auto limitAllocationsReuseThreshold = [&]() -> uint64_t {
        const auto limitFlagValue = debugManager.flags.ExperimentalUSMAllocationReuseLimitThreshold.get();
        if (limitFlagValue == -1) {
            return static_cast<uint64_t>(defaultFractionForLimitThreshold * totalDeviceMemory);
        }
        if (limitFlagValue == 0) {
            return UsmReuseInfo::notLimited;
        }
        return static_cast<uint64_t>((limitFlagValue / 100.0) * totalDeviceMemory);
    }();

    this->usmReuseInfo.init(deviceMaxAllocationsSavedForReuseSize, limitAllocationsReuseThreshold);
    this->sharedUsmReuseInfo.init(sharedMaxAllocationsSavedForReuseSize, limitAllocationsReuseThreshold);
}

bool Device::shouldLimitAllocationsReuse() const {
    return this->shouldLimitAllocationsReuse(0u);
}

bool Device::shouldLimitAllocationsReuse(size_t additionalSize) const {
    const bool isIntegratedDevice = getHardwareInfo().capabilityTable.isIntegratedDevice;
    if (isIntegratedDevice) {
        return getMemoryManager()->shouldLimitAllocationsReuse(additionalSize);
    }
    return getMemoryManager()->getUsedLocalMemorySize(getRootDeviceIndex()) + additionalSize >= this->getRootDevice()->usmReuseInfo.getLimitAllocationsReuseThreshold();
}

void Device::cleanupUsmAllocationPool() {
    if (deviceUsmMemAllocPoolFacade) {
        deviceUsmMemAllocPoolFacade->cleanup();
    }
}

void Device::resetUsmConstantSurfaceAllocPool(UsmMemAllocPool *usmMemAllocPool) {
    this->usmConstantSurfaceAllocPool.reset(usmMemAllocPool);
}

void Device::resetUsmGlobalSurfaceAllocPool(UsmMemAllocPool *usmMemAllocPool) {
    this->usmGlobalSurfaceAllocPool.reset(usmMemAllocPool);
}

bool Device::initDeviceFully() {

    if (!getRootDeviceEnvironment().isExposeSingleDeviceMode()) {
        for (auto &subdevice : this->subdevices) {
            if (subdevice && !subdevice->initDeviceFully()) {
                return false;
            }
        }
    }

    if (!initializeEngines()) {
        return false;
    }

    getDefaultEngine().osContext->setDefaultContext(true);
    getOSTime()->initTimestampPtr(*getDefaultEngine().osContext);

    for (auto &engine : allEngines) {
        auto commandStreamReceiver = engine.commandStreamReceiver;
        commandStreamReceiver->postInitFlagsSetup();
    }

    auto &registeredEngines = executionEnvironment->memoryManager->getRegisteredEngines(rootDeviceIndex);
    uint32_t defaultEngineIndexWithinMemoryManager = 0;
    for (auto engineIndex = 0u; engineIndex < registeredEngines.size(); engineIndex++) {
        OsContext *engine = registeredEngines[engineIndex].osContext;
        if (engine == getDefaultEngine().osContext) {
            defaultEngineIndexWithinMemoryManager = engineIndex;
            break;
        }
    }
    executionEnvironment->memoryManager->setDefaultEngineIndex(getRootDeviceIndex(), defaultEngineIndexWithinMemoryManager);

    auto &hwInfo = getHardwareInfo();
    if (getRootDeviceEnvironment().osInterface) {
        if (hwInfo.capabilityTable.instrumentationEnabled) {
            performanceCounters = createPerformanceCountersFunc(this);
        }
    }

    if (debugManager.flags.EnableSWTags.get() && !getRootDeviceEnvironment().tagsManager->isInitialized()) {
        getRootDeviceEnvironment().tagsManager->initialize(*this);
    }

    createBindlessHeapsHelper();
    uuid.isValid = false;
    initUsmReuseLimits();

    if (getRootDeviceEnvironment().osInterface == nullptr) {
        return true;
    }
    auto &gfxCoreHelper = getGfxCoreHelper();

    if (debugManager.flags.EnableChipsetUniqueUUID.get() != 0) {
        if (gfxCoreHelper.isChipsetUniqueUUIDSupported()) {
            auto &productHelper = getProductHelper();
            auto deviceIndex = isSubDevice() ? static_cast<SubDevice *>(this)->getSubDeviceIndex() + 1 : 0;
            uuid.isValid = productHelper.getUuid(getRootDeviceEnvironment().osInterface->getDriverModel(), getRootDevice()->getNumSubDevices(), deviceIndex, uuid.id);
        }
    }

    if (!uuid.isValid) {
        PhysicalDevicePciBusInfo pciBusInfo = getRootDeviceEnvironment().osInterface->getDriverModel()->getPciBusInfo();
        uuid.isValid = generateUuidFromPciBusInfo(pciBusInfo, uuid.id);
    }

    return true;
}

bool Device::createEngines() {
    auto &gfxCoreHelper = getGfxCoreHelper();
    auto gpgpuEngines = gfxCoreHelper.getGpgpuEngineInstances(getRootDeviceEnvironment());

    for (auto &engine : gpgpuEngines) {

        if (isSubDevice() && getRootDeviceEnvironment().isExposeSingleDeviceMode() && EngineHelpers::isComputeEngine(engine.first)) {
            continue;
        }

        if (!createEngine(engine)) {
            return false;
        }
    }

    if (gfxCoreHelper.areSecondaryContextsSupported()) {
        auto hpCopyEngine = getHpCopyEngine();

        for (auto engineGroupType : {EngineGroupType::compute, EngineGroupType::copy, EngineGroupType::linkedCopy}) {
            auto engineGroup = tryGetRegularEngineGroup(engineGroupType);

            if (!engineGroup) {
                continue;
            }

            auto contextCount = gfxCoreHelper.getContextGroupContextsCount();
            bool hpEngineAvailable = false;

            if (NEO::EngineHelper::isCopyOnlyEngineType(engineGroupType)) {
                hpEngineAvailable = hpCopyEngine != nullptr;
            }

            auto highPriorityContextCount = gfxCoreHelper.getContextGroupHpContextsCount(engineGroupType, hpEngineAvailable);

            if (getRootDeviceEnvironment().osInterface && getRootDeviceEnvironment().osInterface->getAggregatedProcessCount() > 1) {
                const auto numProcesses = getRootDeviceEnvironment().osInterface->getAggregatedProcessCount();

                contextCount = std::max(contextCount / numProcesses, 2u);
                highPriorityContextCount = std::max(contextCount / 2, 1u);

            } else {
                if (engineGroupType == EngineGroupType::copy || engineGroupType == EngineGroupType::linkedCopy) {
                    gfxCoreHelper.adjustCopyEngineRegularContextCount(engineGroup->engines.size(), contextCount);
                }
            }

            if (debugManager.flags.OverrideNumHighPriorityContexts.get() != -1) {
                highPriorityContextCount = static_cast<uint32_t>(debugManager.flags.OverrideNumHighPriorityContexts.get());
            }
            for (uint32_t engineIndex = 0; engineIndex < static_cast<uint32_t>(engineGroup->engines.size()); engineIndex++) {
                auto engineType = engineGroup->engines[engineIndex].getEngineType();

                if ((static_cast<uint32_t>(debugManager.flags.SecondaryContextEngineTypeMask.get()) & (1 << static_cast<uint32_t>(engineType))) == 0) {
                    continue;
                }

                UNRECOVERABLE_IF(secondaryEngines.contains(engineType));
                auto &secondaryEnginesForType = secondaryEngines[engineType];

                auto primaryEngine = engineGroup->engines[engineIndex];

                if (!createSecondaryContexts(primaryEngine, secondaryEnginesForType, contextCount, highPriorityContextCount)) {
                    return false;
                }
            }
        }

        if (hpCopyEngine) {
            auto engineType = hpCopyEngine->getEngineType();
            if ((static_cast<uint32_t>(debugManager.flags.SecondaryContextEngineTypeMask.get()) & (1 << static_cast<uint32_t>(engineType))) != 0) {

                UNRECOVERABLE_IF(secondaryEngines.contains(engineType));
                auto &secondaryEnginesForType = secondaryEngines[engineType];

                auto primaryEngine = *hpCopyEngine;

                auto contextCount = this->getRootDeviceEnvironment().getContextGroupContextsCountForAggregatedProcesses();

                if (!createSecondaryContexts(primaryEngine, secondaryEnginesForType, contextCount, contextCount)) {
                    return false;
                }
            }
        }

        for (auto &engine : this->allEngines) {
            if (engine.osContext->isLowPriority() && engine.osContext->isPartOfContextGroup()) {
                if (!this->createLowPrioritySecondaryContexts(engine)) {
                    return false;
                }
            }
        }
    }

    return true;
}

bool Device::createLowPrioritySecondaryContexts(const EngineControl &primaryEngine) {
    auto engineType = primaryEngine.getEngineType();
    auto [secondaryEnginesIt, inserted] = this->lowPrioritySecondaryEngines.try_emplace(engineType);
    if (!inserted) {
        return true;
    }
    auto &secondaryEnginesForType = secondaryEnginesIt->second;

    constexpr uint32_t highPriorityContextCount = 0;
    return this->createSecondaryContexts(primaryEngine, secondaryEnginesForType, this->getRootDeviceEnvironment().getContextGroupContextsCountForAggregatedProcesses(), highPriorityContextCount);
}

bool Device::createSecondaryContexts(const EngineControl &primaryEngine, SecondaryContexts &secondaryEnginesForType, uint32_t contextCount, uint32_t highPriorityContextCount) {
    auto regularContextCount = contextCount - highPriorityContextCount;
    secondaryEnginesForType.regularEnginesTotal = regularContextCount;
    secondaryEnginesForType.highPriorityEnginesTotal = highPriorityContextCount;
    secondaryEnginesForType.regularCounter = 0;
    secondaryEnginesForType.highPriorityCounter = 0;
    secondaryEnginesForType.assignedContextsCounter = 1;

    constexpr uint32_t reservedInternalEngineIndex = 1;
    const bool isLowPriorityGroup = primaryEngine.osContext->isLowPriority();
    if (isInternalEngineFromSecondaryContextEnabled() && !isLowPriorityGroup && regularContextCount > reservedInternalEngineIndex) {
        secondaryEnginesForType.internalEngineIndex = reservedInternalEngineIndex;
        secondaryEnginesForType.assignedContextsCounter = reservedInternalEngineIndex + 1;
    }

    NEO::EngineTypeUsage engineTypeUsage;
    engineTypeUsage.first = primaryEngine.getEngineType();
    engineTypeUsage.second = primaryEngine.getEngineUsage();

    UNRECOVERABLE_IF(engineTypeUsage.second != EngineUsage::regular && engineTypeUsage.second != EngineUsage::highPriority && engineTypeUsage.second != EngineUsage::lowPriority);

    secondaryEnginesForType.engines.push_back(primaryEngine);
    for (uint32_t i = 1; i < contextCount; i++) {

        if (i >= regularContextCount) {
            engineTypeUsage.second = EngineUsage::highPriority;
        }
        this->createSecondaryEngine(primaryEngine.commandStreamReceiver, engineTypeUsage, secondaryEnginesForType);
        if (regularContextCount == 0) {
            this->secondaryCsrs.back()->getOsContext().setExclusivelyHpContext();
        }
    }

    UNRECOVERABLE_IF(primaryEngine.osContext->isPartOfContextGroup() == false);
    if (regularContextCount == 0) {
        primaryEngine.osContext->setExclusivelyHpContext();
    }

    if (secondaryEnginesForType.internalEngineIndex != 0) {
        auto &reservedEngine = secondaryEnginesForType.engines[secondaryEnginesForType.internalEngineIndex];
        reservedEngine.osContext->setReservedForInternalEngine(true);
        if (getRootDeviceEnvironment().isExposeSingleDeviceMode()) {
            return primaryEngine.commandStreamReceiver->initializeResources(this->getPreemptionMode());
        }
    }
    return true;
}

void Device::allocateDebugSurface(size_t debugSurfaceSize) {
    this->debugSurface = getMemoryManager()->allocateGraphicsMemoryWithProperties(
        {getRootDeviceIndex(), true,
         debugSurfaceSize,
         NEO::AllocationType::debugContextSaveArea,
         false,
         false,
         getDeviceBitfield()});

    for (auto &subdevice : this->subdevices) {
        if (subdevice) {
            subdevice->debugSurface = this->debugSurface;
        }
    }
}

void Device::addEngineToEngineGroup(EngineControl &engine) {
    auto &hardwareInfo = this->getHardwareInfo();
    auto &gfxCoreHelper = getGfxCoreHelper();
    auto &productHelper = getProductHelper();
    auto &rootDeviceEnvironment = this->getRootDeviceEnvironment();

    EngineGroupType engineGroupType = gfxCoreHelper.getEngineGroupType(engine.getEngineType(), engine.getEngineUsage(), hardwareInfo);
    productHelper.adjustEngineGroupType(engineGroupType);

    if (!gfxCoreHelper.isSubDeviceEngineSupported(rootDeviceEnvironment, getDeviceBitfield(), engine.getEngineType())) {
        return;
    }

    if (EngineHelper::isCopyOnlyEngineType(engineGroupType) && !hardwareInfo.capabilityTable.blitterOperationsSupported) {
        return;
    }

    if (this->regularEngineGroups.empty() || this->regularEngineGroups.back().engineGroupType != engineGroupType) {
        this->regularEngineGroups.push_back(EngineGroupT{});
        this->regularEngineGroups.back().engineGroupType = engineGroupType;
    }

    auto &engines = this->regularEngineGroups.back().engines;

    if (engines.size() > 0 && engines.back().getEngineType() == engine.getEngineType()) {
        return; // Type already added. Exposing multiple contexts for the same engine is disabled.
    }

    engines.push_back(engine);
}

std::unique_ptr<CommandStreamReceiver> Device::createCommandStreamReceiver() const {
    return std::unique_ptr<CommandStreamReceiver>(createCommandStream(*executionEnvironment, getRootDeviceIndex(), getDeviceBitfield()));
}

bool Device::createEngine(EngineTypeUsage engineTypeUsage) {
    const auto &hwInfo = getHardwareInfo();
    auto &gfxCoreHelper = getGfxCoreHelper();
    const auto engineType = engineTypeUsage.first;
    const auto engineUsage = engineTypeUsage.second;
    const auto defaultEngineType = getChosenEngineType(hwInfo);
    const bool isDefaultEngine = defaultEngineType == engineType && engineUsage == EngineUsage::regular;

    bool primaryEngineTypeAllowed = (EngineHelpers::isCcs(engineType) || EngineHelpers::isBcs(engineType));

    if (debugManager.flags.SecondaryContextEngineTypeMask.get() != -1) {
        primaryEngineTypeAllowed &= (static_cast<uint32_t>(debugManager.flags.SecondaryContextEngineTypeMask.get()) & (1 << static_cast<uint32_t>(engineType))) != 0;
    }

    const bool isLowPriorityPrimaryEngine = engineUsage == EngineUsage::lowPriority && this->getRootDeviceEnvironment().isLowPriorityContextGroupSupported();
    const bool isPrimaryEngine = primaryEngineTypeAllowed && (engineUsage == EngineUsage::regular || engineUsage == EngineUsage::highPriority || isLowPriorityPrimaryEngine);
    const bool useContextGroup = isPrimaryEngine && gfxCoreHelper.areSecondaryContextsSupported();

    UNRECOVERABLE_IF(EngineHelpers::isBcs(engineType) && !hwInfo.capabilityTable.blitterOperationsSupported);

    std::unique_ptr<CommandStreamReceiver> commandStreamReceiver = createCommandStreamReceiver();
    if (!commandStreamReceiver) {
        return false;
    }

    if (commandStreamReceiver->needsPageTableManager()) {
        commandStreamReceiver->createPageTableManager();
    }

    EngineDescriptor engineDescriptor(engineTypeUsage, getDeviceBitfield(), preemptionMode, false);

    auto osContext = executionEnvironment->memoryManager->createAndRegisterOsContext(commandStreamReceiver.get(), engineDescriptor);
    osContext->setContextGroupCount(useContextGroup ? gfxCoreHelper.getContextGroupContextsCount() : 0);
    osContext->setIsPrimaryEngine(isPrimaryEngine);
    osContext->setIsDefaultEngine(isDefaultEngine);
    if (isPrimaryEngine) {
        osContext->overrideHwPriority(gfxCoreHelper.getHwQueuePriority(getLowestQueuePriorityLevel(gfxCoreHelper)));
    }
    DEBUG_BREAK_IF(getDeviceBitfield().count() > 1 && !osContext->isRootDevice());

    commandStreamReceiver->setupContext(*osContext);
    commandStreamReceiver->setDevice(this);

    if (osContext->isImmediateContextInitializationEnabled(isDefaultEngine)) {
        if (!commandStreamReceiver->initializeResources(this->getPreemptionMode())) {
            return false;
        }
    }

    if (!commandStreamReceiver->initializeTagAllocation()) {
        return false;
    }

    if (!commandStreamReceiver->createGlobalFenceAllocation()) {
        return false;
    }

    EngineControl engine{commandStreamReceiver.get(), osContext};
    allEngines.push_back(engine);
    if (engineUsage == EngineUsage::regular) {
        addEngineToEngineGroup(engine);
    }

    if (NEO::EngineHelpers::isBcs(engine.osContext->getEngineType()) && engine.osContext->isHighPriority()) {
        hpCopyEngine = &allEngines[allEngines.size() - 1];
    }

    commandStreamReceivers.push_back(std::move(commandStreamReceiver));

    return true;
}

bool Device::initializeEngines() {
    if (NEO::debugManager.flags.NEO_L0_SYSMAN_NO_CONTEXT_MODE.get()) {
        return true;
    }
    auto &compilerProductHelper = this->getCompilerProductHelper();
    auto heaplessModeEnabled = compilerProductHelper.isHeaplessModeEnabled(this->getHardwareInfo());

    bool defaultEngineAlreadySet = false;
    for (auto initializeLowPriorityEngines : {true, false}) {
        for (uint32_t engineIndex = 0; engineIndex < allEngines.size(); engineIndex++) {
            auto &engine = allEngines[engineIndex];
            if (engine.osContext->isLowPriority() != initializeLowPriorityEngines) {
                continue;
            }

            bool firstSubmissionDone = false;
            if (engine.osContext->getIsDefaultEngine() && !defaultEngineAlreadySet) {
                defaultEngineAlreadySet = true;
                defaultEngineIndex = engineIndex;

                if (engine.osContext->isDebuggableContext() ||
                    this->isInitDeviceWithFirstSubmissionSupported(engine.commandStreamReceiver->getType())) {
                    if (SubmissionStatus::success != engine.commandStreamReceiver->initializeDeviceWithFirstSubmission(*this)) {
                        return false;
                    }
                    firstSubmissionDone = true;
                }
            }

            bool isHeaplessPrologRequired = engine.osContext->getIsPrimaryEngine() && heaplessModeEnabled;
            bool initializeDevice = (engine.osContext->isPartOfContextGroup() || isHeaplessPrologRequired) && !firstSubmissionDone;

            if (initializeDevice) {
                engine.commandStreamReceiver->initializeResources(this->getPreemptionMode());

                if (!engine.commandStreamReceiver->isStateInitSubmissionDeferred()) {
                    engine.commandStreamReceiver->initializeDeviceWithFirstSubmission(*this);
                }
            }
        }
    }
    return true;
}

bool Device::createSecondaryEngine(CommandStreamReceiver *primaryCsr, EngineTypeUsage engineTypeUsage, SecondaryContexts &secondaryEnginesForType) {
    std::unique_ptr<CommandStreamReceiver> commandStreamReceiver = createCommandStreamReceiver();
    if (!commandStreamReceiver) {
        return false;
    }

    EngineDescriptor engineDescriptor(engineTypeUsage, primaryCsr->peekDeviceBitfield(), preemptionMode, primaryCsr->getOsContext().isRootDevice());

    auto osContext = executionEnvironment->memoryManager->createAndRegisterSecondaryOsContext(&primaryCsr->getOsContext(), commandStreamReceiver.get(), engineDescriptor);
    osContext->incRefInternal();
    commandStreamReceiver->setupContext(*osContext);
    commandStreamReceiver->setPrimaryCsr(primaryCsr);
    commandStreamReceiver->setDevice(getRootDevice());

    DEBUG_BREAK_IF(osContext->getDeviceBitfield().count() > 1 && !osContext->isRootDevice());

    EngineControl engine{commandStreamReceiver.get(), osContext};

    secondaryEnginesForType.engines.push_back(engine);
    secondaryCsrs.push_back(std::move(commandStreamReceiver));

    return true;
}

EngineControl *Device::getSecondaryEngineCsr(EngineTypeUsage engineTypeUsage, std::optional<HwQueuePriority> hwPriority) {
    return acquireSecondaryEngineCsr(engineTypeUsage, hwPriority, true);
}

EngineControl *Device::getSecondaryEngineCsrWithoutSharedContextPriorityOverride(EngineTypeUsage engineTypeUsage, std::optional<HwQueuePriority> hwPriority) {
    return acquireSecondaryEngineCsr(engineTypeUsage, hwPriority, false);
}

EngineControl *Device::acquireSecondaryEngineCsr(EngineTypeUsage engineTypeUsage, std::optional<HwQueuePriority> hwPriority, bool sharedContextPriorityOverrideAllowed) {
    auto &secondaryEnginesForUsage = engineTypeUsage.second == EngineUsage::lowPriority ? this->lowPrioritySecondaryEngines : this->secondaryEngines;
    auto secondaryEnginesIt = secondaryEnginesForUsage.find(engineTypeUsage.first);
    if (secondaryEnginesIt == secondaryEnginesForUsage.end()) {
        return nullptr;
    }

    auto &secondaryEnginesForType = secondaryEnginesIt->second;

    auto engineControl = secondaryEnginesForType.selectEngine(engineTypeUsage.second, hwPriority, sharedContextPriorityOverrideAllowed);

    if (engineControl == nullptr) {
        return nullptr;
    }

    if (!this->initializeSecondaryEngine(*engineControl)) {
        engineControl->commandStreamReceiver->releaseQueueOwnership();
        return nullptr;
    }

    if (engineTypeUsage.second == EngineUsage::highPriority && EngineHelpers::isBcs(engineTypeUsage.first)) {
        this->getRootDeviceEnvironmentRef().setHighPriorityCopyContextInUse();
    }
    return engineControl;
}

bool Device::initializeSecondaryEngine(const EngineControl &engineControl) {
    const bool isPrimaryContextInGroup = engineControl.osContext->getIsPrimaryEngine() && engineControl.osContext->isPartOfContextGroup();
    if (isPrimaryContextInGroup) {
        return true;
    }

    auto commandStreamReceiver = engineControl.commandStreamReceiver;
    auto lock = commandStreamReceiver->obtainUniqueOwnership();

    if (commandStreamReceiver->isInitialized()) {
        return true;
    }

    if (commandStreamReceiver->needsPageTableManager()) {
        commandStreamReceiver->createPageTableManager();
    }

    return commandStreamReceiver->initializeResources(this->getPreemptionMode()) &&
           commandStreamReceiver->initializeTagAllocation();
}

bool Device::isInternalEngineFromSecondaryContextEnabled() const {
    return EngineHelpers::isInternalEngineFromContextGroupEnabled(this->getRootDeviceEnvironment());
}

EngineControl *Device::tryGetInternalSecondaryEngine(aub_stream::EngineType engineType) {
    if (!this->isInternalEngineFromSecondaryContextEnabled()) {
        return nullptr;
    }

    auto secondaryEnginesIt = this->secondaryEngines.find(engineType);
    if (secondaryEnginesIt == this->secondaryEngines.end()) {
        return nullptr;
    }

    auto &secondaryEnginesForType = secondaryEnginesIt->second;
    auto &engineControl = secondaryEnginesForType.engines[secondaryEnginesForType.internalEngineIndex];

    if (!this->initializeSecondaryEngine(engineControl)) {
        return &secondaryEnginesForType.engines[0];
    }
    return &engineControl;
}

const HardwareInfo &Device::getHardwareInfo() const { return *getRootDeviceEnvironment().getHardwareInfo(); }

const DeviceInfo &Device::getDeviceInfo() const {
    return deviceInfo;
}

double Device::getProfilingTimerResolution() {
    return getOSTime()->getDynamicDeviceTimerResolution();
}

uint64_t Device::getProfilingTimerClock() {
    return getOSTime()->getDynamicDeviceTimerClock();
}

bool Device::isBcsSplitSupported() {
    auto &productHelper = getProductHelper();
    auto bcsSplit = productHelper.getBcsSplitSettings(getHardwareInfo()).enabled && Device::isBlitSplitEnabled();

    if (debugManager.flags.SplitBcsCopy.get() != -1) {
        bcsSplit = debugManager.flags.SplitBcsCopy.get();
    }

    return bcsSplit;
}

bool Device::isInitDeviceWithFirstSubmissionSupported(CommandStreamReceiverType csrType) {
    const auto &hwInfo = getHardwareInfo();
    return hwInfo.caps.initDeviceWithFirstSubmissionRequired &&
           Device::isInitDeviceWithFirstSubmissionEnabled(csrType);
}

double Device::getPlatformHostTimerResolution() const {
    if (getOSTime()) {
        return getOSTime()->getHostTimerResolution();
    }

    return 0.0;
}

GFXCORE_FAMILY Device::getRenderCoreFamily() const {
    return this->getHardwareInfo().platform.eRenderCoreFamily;
}

Debugger *Device::getDebugger() const {
    return debugger;
}

bool Device::areSharedSystemAllocationsAllowed() const {
    return Device::areSharedSystemAllocationsAllowed(this->getHardwareInfo());
}

bool Device::areSharedSystemAllocationsAllowed(const HardwareInfo &hwInfo) {
    if ((debugManager.flags.EnableRecoverablePageFaults.get() == 0) || (debugManager.flags.EnableSharedSystemUsmSupport.get() == 0)) {
        return false;
    }
    uint64_t mask = (UnifiedSharedMemoryFlags::access | UnifiedSharedMemoryFlags::atomicAccess | UnifiedSharedMemoryFlags::concurrentAccess | UnifiedSharedMemoryFlags::concurrentAtomicAccess);
    if (hwInfo.capabilityTable.sharedSystemMemCapabilities & mask) {
        return true;
    }
    return false;
}

size_t Device::getEngineGroupIndexFromEngineGroupType(EngineGroupType engineGroupType) const {
    for (size_t i = 0; i < regularEngineGroups.size(); i++) {
        if (regularEngineGroups[i].engineGroupType == engineGroupType) {
            return i;
        }
    }
    UNRECOVERABLE_IF(true);
    return 0;
}

EngineControl *Device::tryGetEngine(aub_stream::EngineType engineType, EngineUsage engineUsage) {
    for (auto &engine : allEngines) {
        if ((engine.getEngineType() == engineType) &&
            (engine.getEngineUsage() == engineUsage)) {
            return &engine;
        }
    }

    if (debugManager.flags.OverrideInvalidEngineWithDefault.get()) {
        return &allEngines[0];
    }
    return nullptr;
}

EngineControl &Device::getEngine(aub_stream::EngineType engineType, EngineUsage engineUsage) {
    auto engine = tryGetEngine(engineType, engineUsage);
    UNRECOVERABLE_IF(!engine);
    return *engine;
}

EngineControl &Device::getEngine(uint32_t index) {
    UNRECOVERABLE_IF(index >= allEngines.size());
    return allEngines[index];
}

bool Device::getDeviceAndHostTimer(uint64_t *deviceTimestamp, uint64_t *hostTimestamp) const {
    TimeStampData timeStamp;
    auto retVal = getOSTime()->getGpuCpuTime(&timeStamp, true);
    if (retVal == TimeQueryStatus::success) {
        *hostTimestamp = timeStamp.cpuTimeinNS;
        if (debugManager.flags.EnableDeviceBasedTimestamps.get()) {
            auto resolution = getOSTime()->getDynamicDeviceTimerResolution();
            *deviceTimestamp = getGfxCoreHelper().getGpuTimeStampInNS(timeStamp.gpuTimeStamp, resolution);
        } else {
            *deviceTimestamp = *hostTimestamp;
        }
        return true;
    }
    return false;
}

bool Device::getHostTimer(uint64_t *hostTimestamp) const {
    return getOSTime()->getCpuTime(hostTimestamp);
}

uint32_t Device::getNumGenericSubDevices() const {
    return (hasRootCsr() ? getNumSubDevices() : 0);
}

uint32_t Device::getNumAggregatedSubDevices() const {
    if (this->getHardwareInfo().capabilityTable.hasMultiplePhysicalAdapters()) {
        return 1u;
    }
    return std::max(this->getNumGenericSubDevices(), 1u);
}

Device *Device::getSubDevice(uint32_t deviceId) const {
    UNRECOVERABLE_IF(deviceId >= subdevices.size());
    return subdevices[deviceId];
}

Device *Device::getNearestGenericSubDevice(uint32_t deviceId) {
    if (subdevices.empty() || !hasRootCsr()) {
        return this;
    }
    UNRECOVERABLE_IF(deviceId >= subdevices.size());
    return subdevices[deviceId];
}

BindlessHeapsHelper *Device::getBindlessHeapsHelper() const {
    return getRootDeviceEnvironment().getBindlessHeapsHelper();
}

FrontEndController *Device::getFrontEndController() const {
    return getRootDeviceEnvironment().getFrontEndController();
}

GmmClientContext *Device::getGmmClientContext() const {
    return getGmmHelper()->getClientContext();
}

void Device::allocateSyncBufferHandler() {
    static std::mutex mutex;
    std::unique_lock<std::mutex> lock(mutex);
    if (syncBufferHandler.get() == nullptr) {
        syncBufferHandler = std::make_unique<SyncBufferHandler>(*this);
    }
}

UsmMemAllocPoolsFacade &Device::getDeviceUsmMemAllocPoolFacade() {
    return *deviceUsmMemAllocPoolFacade;
}

uint64_t Device::getGlobalMemorySize(uint32_t deviceBitfield) const {
    auto globalMemorySize = getMemoryManager()->isLocalMemorySupported(this->getRootDeviceIndex())
                                ? getMemoryManager()->getLocalMemorySize(this->getRootDeviceIndex(), deviceBitfield)
                                : getMemoryManager()->getSystemSharedMemory(this->getRootDeviceIndex());
    globalMemorySize = std::min(globalMemorySize, getMemoryManager()->getMaxApplicationAddress() + 1);
    double percentOfGlobalMemoryAvailable = getPercentOfGlobalMemoryAvailable();
    globalMemorySize = static_cast<uint64_t>(static_cast<double>(globalMemorySize) * percentOfGlobalMemoryAvailable);

    if (debugManager.flags.ClDeviceGlobalMemSizeAvailablePercent.get() == -1 &&
        !getMemoryManager()->isLocalMemorySupported(this->getRootDeviceIndex())) {
        const uint64_t internalResourcesSize = 450 * MemoryConstants::megaByte;
        globalMemorySize = std::max(static_cast<uint64_t>(0), globalMemorySize - internalResourcesSize);
    }

    return globalMemorySize;
}

uint64_t Device::getUsableMemorySize(uint64_t recycledMemorySize) const {
    const auto totalMemorySize = getDeviceInfo().globalMemSize;
    const auto kmdUsedMemorySize = getMemoryManager()->isLocalMemorySupported(this->getRootDeviceIndex())
                                       ? getMemoryManager()->getCurrentUsedLocalMemorySize(this->getRootDeviceIndex(), static_cast<uint32_t>(getDeviceBitfield().to_ulong()))
                                       : getMemoryManager()->getCurrentUsedSystemSharedMemorySize(this->getRootDeviceIndex());
    const auto usedMemorySize = kmdUsedMemorySize - std::min(kmdUsedMemorySize, recycledMemorySize);

    if (usedMemorySize > totalMemorySize) {
        return 0;
    }

    return totalMemorySize - usedMemorySize;
}

double Device::getPercentOfGlobalMemoryAvailable() const {
    if (debugManager.flags.ClDeviceGlobalMemSizeAvailablePercent.get() != -1) {
        return 0.01 * static_cast<double>(debugManager.flags.ClDeviceGlobalMemSizeAvailablePercent.get());
    }
    return getMemoryManager()->getPercentOfGlobalMemoryAvailable(this->getRootDeviceIndex());
}

NEO::DebuggerL0 *Device::getL0Debugger() {
    auto debugger = getDebugger();
    return debugger ? static_cast<NEO::DebuggerL0 *>(debugger) : nullptr;
}

const std::vector<EngineControl> &Device::getAllEngines() const {
    return this->allEngines;
}

const RootDeviceEnvironment &Device::getRootDeviceEnvironment() const {
    return *executionEnvironment->rootDeviceEnvironments[getRootDeviceIndex()];
}

RootDeviceEnvironment &Device::getRootDeviceEnvironmentRef() const {
    return *executionEnvironment->rootDeviceEnvironments[getRootDeviceIndex()];
}

EngineControl &Device::getInternalEngine() {
    if (this->allEngines[0].commandStreamReceiver->getType() != CommandStreamReceiverType::hardware) {
        return this->getDefaultEngine();
    }

    auto engineType = getChosenEngineType(getHardwareInfo());
    auto internalEngineDevice = getRootDeviceEnvironment().isExposeSingleDeviceMode() ? this : this->getNearestGenericSubDevice(0);

    if (auto internalSecondaryEngine = internalEngineDevice->tryGetInternalSecondaryEngine(engineType)) {
        return *internalSecondaryEngine;
    }
    if (auto dedicatedInternalEngine = internalEngineDevice->tryGetEngine(engineType, EngineUsage::internal)) {
        return *dedicatedInternalEngine;
    }
    return internalEngineDevice->getEngine(engineType, EngineUsage::regular);
}

EngineControl *Device::getInternalCopyEngine() {
    if (!getHardwareInfo().capabilityTable.blitterOperationsSupported) {
        return nullptr;
    }

    const auto &productHelper = this->getProductHelper();
    auto expectedEngine = productHelper.getDefaultCopyEngine();

    if (debugManager.flags.ForceBCSForInternalCopyEngine.get() != -1) {
        expectedEngine = EngineHelpers::mapBcsIndexToEngineType(debugManager.flags.ForceBCSForInternalCopyEngine.get(), true);
    }

    if (auto internalSecondaryEngine = this->tryGetInternalSecondaryEngine(expectedEngine)) {
        return internalSecondaryEngine;
    }

    for (auto &engine : allEngines) {
        if (engine.osContext->getEngineType() == expectedEngine &&
            engine.osContext->isInternalEngine()) {
            return &engine;
        }
    }
    return nullptr;
}

EngineControl *Device::getInternalLinkCopyEngine() {
    const auto internalUsage = true;
    const auto bcsEngineType = EngineHelpers::getBcsEngineType(this->getRootDeviceEnvironment(), this->getDeviceBitfield(), this->getSelectorCopyEngine(), internalUsage);
    if (!this->getGfxCoreHelper().preferInternalBcsEngine()) {
        return this->tryGetEngine(bcsEngineType, EngineUsage::regular);
    }

    if (auto internalSecondaryEngine = this->tryGetInternalSecondaryEngine(bcsEngineType)) {
        return internalSecondaryEngine;
    }
    auto dedicatedInternalEngine = this->tryGetEngine(bcsEngineType, EngineUsage::internal);
    if (dedicatedInternalEngine == nullptr && this->isInternalEngineFromSecondaryContextEnabled()) {
        return this->tryGetEngine(bcsEngineType, EngineUsage::regular);
    }
    return dedicatedInternalEngine;
}

EngineControl *Device::getHpCopyEngine() {
    return hpCopyEngine;
}

RTDispatchGlobalsInfo *Device::getRTDispatchGlobals(uint32_t maxBvhLevels) {
    if (rtDispatchGlobalsInfos.size() == 0) {
        return nullptr;
    }

    size_t last = rtDispatchGlobalsInfos.size() - 1;
    if (maxBvhLevels > last) {
        return nullptr;
    }

    for (size_t i = last; i >= maxBvhLevels; i--) {
        if (rtDispatchGlobalsInfos[i] != nullptr) {
            return rtDispatchGlobalsInfos[i];
        }

        if (i == 0) {
            break;
        }
    }

    allocateRTDispatchGlobals(maxBvhLevels);
    return rtDispatchGlobalsInfos[maxBvhLevels];
}

void Device::initializeRayTracing(uint32_t maxBvhLevels) {
    initializeRTMemoryBackedBuffer();

    while (rtDispatchGlobalsInfos.size() <= maxBvhLevels) {
        rtDispatchGlobalsInfos.push_back(nullptr);
    }
}

void Device::initializeRTMemoryBackedBuffer() {
    if (rtMemoryBackedBuffer == nullptr) {
        auto size = RayTracingHelper::getTotalMemoryBackedFifoSize(*this);

        AllocationProperties allocProps(getRootDeviceIndex(), true, size, AllocationType::buffer, true, getDeviceBitfield());
        auto &productHelper = getProductHelper();
        allocProps.flags.resource48Bit = productHelper.is48bResourceNeededForRayTracing();
        allocProps.flags.isHostInaccessibleAllocation = true;

        rtMemoryBackedBuffer = getMemoryManager()->allocateGraphicsMemoryWithProperties(allocProps);
    }
}

void Device::finalizeRayTracing() {
    getMemoryManager()->freeGraphicsMemory(rtMemoryBackedBuffer);
    rtMemoryBackedBuffer = nullptr;

    for (size_t i = 0; i < rtDispatchGlobalsInfos.size(); i++) {
        auto rtDispatchGlobalsInfo = rtDispatchGlobalsInfos[i];
        if (rtDispatchGlobalsInfo == nullptr) {
            continue;
        }
        for (size_t j = 0; j < rtDispatchGlobalsInfo->rtStacks.size(); j++) {
            getMemoryManager()->freeGraphicsMemory(rtDispatchGlobalsInfo->rtStacks[j]);
            rtDispatchGlobalsInfo->rtStacks[j] = nullptr;
        }

        getMemoryManager()->freeGraphicsMemory(rtDispatchGlobalsInfo->rtDispatchGlobalsArray);
        rtDispatchGlobalsInfo->rtDispatchGlobalsArray = nullptr;

        delete rtDispatchGlobalsInfos[i];
        rtDispatchGlobalsInfos[i] = nullptr;
    }
}

OSTime *Device::getOSTime() const { return getRootDeviceEnvironment().osTime.get(); };

bool Device::getUuid(std::array<uint8_t, CommonConstants::uuidSize> &uuid) {
    if (this->uuid.isValid) {
        uuid = this->uuid.id;

        auto hwInfo = getHardwareInfo();
        auto subDevicesCount = GfxCoreHelper::getSubDevicesCount(&hwInfo);

        if (subDevicesCount > 1 && deviceBitfield.count() == 1) {
            // In case of no sub devices created (bits set in affinity mask == 1), return the UUID of enabled sub-device.
            uint32_t subDeviceIndex = Math::log2(static_cast<uint32_t>(deviceBitfield.to_ulong()));
            uuid[CommonConstants::uuidSize - 1] = subDeviceIndex + 1;
        }
    }
    return this->uuid.isValid;
}

bool Device::generateUuidFromPciBusInfo(const PhysicalDevicePciBusInfo &pciBusInfo, std::array<uint8_t, CommonConstants::uuidSize> &uuid) {
    if (pciBusInfo.pciDomain != PhysicalDevicePciBusInfo::invalidValue) {
        generateUuid(uuid);

        /* Device UUID uniquely identifies a device within a system.
         * We generate it based on device information along with PCI information
         * This guarantees uniqueness of UUIDs on a system even when multiple
         * identical Intel GPUs are present.
         */

        /* We want to have UUID matching between different GPU APIs (including outside
         * of compute_runtime project - i.e. other than L0 or OCL). This structure definition
         * has been agreed upon by various Intel driver teams.
         *
         * Consult other driver teams before changing this.
         */

        struct DeviceUUID {
            uint16_t vendorID;
            uint16_t deviceID;
            uint16_t revisionID;
            uint16_t pciDomain;
            uint8_t pciBus;
            uint8_t pciDev;
            uint8_t pciFunc;
            uint8_t reserved[4];
            uint8_t subDeviceID;
        };
        static_assert(sizeof(DeviceUUID) == CommonConstants::uuidSize);

        DeviceUUID deviceUUID{};
        memcpy_s(&deviceUUID, sizeof(DeviceUUID), uuid.data(), uuid.size());

        deviceUUID.pciDomain = static_cast<uint16_t>(pciBusInfo.pciDomain);
        deviceUUID.pciBus = static_cast<uint8_t>(pciBusInfo.pciBus);
        deviceUUID.pciDev = static_cast<uint8_t>(pciBusInfo.pciDevice);
        deviceUUID.pciFunc = static_cast<uint8_t>(pciBusInfo.pciFunction);

        memcpy_s(uuid.data(), uuid.size(), &deviceUUID, sizeof(DeviceUUID));

        return true;
    }
    return false;
}

void Device::generateUuid(std::array<uint8_t, CommonConstants::uuidSize> &uuid) {
    const auto &deviceInfo = getDeviceInfo();
    const auto &hardwareInfo = getHardwareInfo();
    uint32_t rootDeviceIndex = getRootDeviceIndex();
    uint16_t vendorId = static_cast<uint16_t>(deviceInfo.vendorId);
    uint16_t deviceId = static_cast<uint16_t>(hardwareInfo.platform.usDeviceID);
    uint16_t revisionId = static_cast<uint16_t>(hardwareInfo.platform.usRevId);
    uint8_t subDeviceId = isSubDevice() ? static_cast<SubDevice *>(this)->getSubDeviceIndex() + 1 : 0;
    uuid.fill(0);
    memcpy_s(&uuid[0], sizeof(uint32_t), &vendorId, sizeof(vendorId));
    memcpy_s(&uuid[2], sizeof(uint32_t), &deviceId, sizeof(deviceId));
    memcpy_s(&uuid[4], sizeof(uint32_t), &revisionId, sizeof(revisionId));
    memcpy_s(&uuid[6], sizeof(uint32_t), &rootDeviceIndex, sizeof(rootDeviceIndex));
    uuid[15] = subDeviceId;
}

void Device::getAdapterMask(uint32_t &nodeMask) {
    if (verifyAdapterLuid()) {
        nodeMask = 1;
        if (getHardwareInfo().capabilityTable.hasMultiplePhysicalAdapters()) {
            nodeMask = 1u << SubDevice::getSubDeviceId(*this);
        }
    }
}

const GfxCoreHelper &Device::getGfxCoreHelper() const {
    return getRootDeviceEnvironment().getHelper<GfxCoreHelper>();
}

const ProductHelper &Device::getProductHelper() const {
    return getRootDeviceEnvironment().getHelper<ProductHelper>();
}

const CompilerProductHelper &Device::getCompilerProductHelper() const {
    return getRootDeviceEnvironment().getHelper<CompilerProductHelper>();
}

const ReleaseHelper &Device::getReleaseHelper() const {
    return getRootDeviceEnvironment().getReleaseHelper();
}

AILConfiguration *Device::getAilConfigurationHelper() const {
    return getRootDeviceEnvironment().getAILConfigurationHelper();
}

void Device::stopDirectSubmissionAndWaitForCompletion() {
    for (auto &engine : allEngines) {
        auto csr = engine.commandStreamReceiver;
        if (csr->isAnyDirectSubmissionEnabled()) {
            csr->stopDirectSubmission(true, true);
        }
    }

    for (auto &secondaryCsr : getSecondaryCsrs()) {
        if (secondaryCsr->isAnyDirectSubmissionEnabled()) {
            secondaryCsr->stopDirectSubmission(true, true);
        }
    }
}

void Device::pollForCompletion() {
    if (allEngines.size() == 0 || !getDefaultEngine().commandStreamReceiver->isAubMode()) {
        return;
    }

    for (auto &engine : allEngines) {
        auto csr = engine.commandStreamReceiver;
        csr->pollForCompletion();
    }

    for (auto &subDevice : subdevices) {
        if (subDevice != nullptr) {
            subDevice->pollForCompletion();
        }
    }
}

bool Device::isAnyDirectSubmissionEnabled() const {
    return this->isAnyDirectSubmissionEnabledImpl(false);
}

bool Device::isAnyDirectSubmissionLightEnabled() const {
    return this->isAnyDirectSubmissionEnabledImpl(true);
}

bool Device::isAnyDirectSubmissionEnabledImpl(bool light) const {
    for (const auto &engine : allEngines) {
        auto enabled = light ? engine.osContext->isDirectSubmissionLightActive() : engine.commandStreamReceiver->isAnyDirectSubmissionEnabled();
        if (enabled) {
            return true;
        }
    }
    return false;
}

void Device::allocateRTDispatchGlobals(uint32_t maxBvhLevels) {
    UNRECOVERABLE_IF(rtDispatchGlobalsInfos.size() < maxBvhLevels + 1);
    UNRECOVERABLE_IF(rtDispatchGlobalsInfos[maxBvhLevels] != nullptr);

    uint32_t extraBytesLocal = 0;
    uint32_t extraBytesGlobal = 0;
    uint32_t dispatchGlobalsStride = MemoryConstants::pageSize64k;
    UNRECOVERABLE_IF(RayTracingHelper::getDispatchGlobalSize() > dispatchGlobalsStride);

    bool allocFailed = false;

    uint32_t tileCount = 1;
    if (this->getNumSubDevices() > 1) {
        // If device encompasses multiple tiles, allocate RTDispatchGlobals for each tile
        tileCount = this->getNumSubDevices();
    }

    const auto &hwInfo = this->getHardwareInfo();
    auto dispatchGlobalsSize = tileCount * dispatchGlobalsStride;
    auto rtStackSize = RayTracingHelper::getRTStackSizePerTile(hwInfo, tileCount, maxBvhLevels, extraBytesLocal, extraBytesGlobal);

    std::unique_ptr<RTDispatchGlobalsInfo> dispatchGlobalsInfo = std::make_unique<RTDispatchGlobalsInfo>();

    auto &productHelper = getProductHelper();

    GraphicsAllocation *dispatchGlobalsArrayAllocation = nullptr;

    AllocationProperties arrayAllocProps(getRootDeviceIndex(), true, dispatchGlobalsSize,
                                         AllocationType::globalSurface, true, getDeviceBitfield());
    arrayAllocProps.flags.resource48Bit = productHelper.is48bResourceNeededForRayTracing();
    arrayAllocProps.flags.isHostInaccessibleAllocation = true;
    dispatchGlobalsArrayAllocation = getMemoryManager()->allocateGraphicsMemoryWithProperties(arrayAllocProps);

    if (dispatchGlobalsArrayAllocation == nullptr) {
        return;
    }

    auto maxBvhLevelsToProgram = maxBvhLevels;
    if (maxBvhLevels == 8) {
        maxBvhLevelsToProgram = 0;
    }

    for (unsigned int tile = 0; tile < tileCount; tile++) {
        DeviceBitfield deviceBitfield =
            (tileCount == 1)
                ? this->getDeviceBitfield()
                : subdevices[tile]->getDeviceBitfield();

        AllocationProperties allocProps(getRootDeviceIndex(), true, rtStackSize, AllocationType::buffer, true, deviceBitfield);
        allocProps.flags.resource48Bit = productHelper.is48bResourceNeededForRayTracing();
        allocProps.flags.isHostInaccessibleAllocation = true;

        auto rtStackAllocation = getMemoryManager()->allocateGraphicsMemoryWithProperties(allocProps);

        if (rtStackAllocation == nullptr) {
            allocFailed = true;
            break;
        }

        auto rtStacksPerDss = RayTracingHelper::getNumRtStacksPerDss(hwInfo);

        RTDispatchGlobals dispatchGlobals = {
            .rtMemBasePtr = rtStackAllocation->getGpuAddress() + rtStackSize,
            .callStackHandlerKSP = reinterpret_cast<uint64_t>(nullptr),
            .stackSizePerRay = hwInfo.caps.stackSizePerRay,
            .numDSSRTStacks = rtStacksPerDss,
            .maxBVHLevels = maxBvhLevelsToProgram,
            .flags = RTDispatchGlobals::depthTestLessEqualFlag,
        };

        getGfxCoreHelper().adjustRTDispatchGlobals(dispatchGlobals, rtStacksPerDss);

        MemoryTransferHelper::transferMemoryToAllocation(productHelper.isBlitCopyRequiredForLocalMemory(this->getRootDeviceEnvironment(), *dispatchGlobalsArrayAllocation),
                                                         *this,
                                                         dispatchGlobalsArrayAllocation,
                                                         tile * dispatchGlobalsStride,
                                                         &dispatchGlobals,
                                                         sizeof(RTDispatchGlobals));

        dispatchGlobalsInfo->rtStacks.push_back(rtStackAllocation);
    }

    if (allocFailed) {
        for (auto allocation : dispatchGlobalsInfo->rtStacks) {
            getMemoryManager()->freeGraphicsMemory(allocation);
        }

        getMemoryManager()->freeGraphicsMemory(dispatchGlobalsArrayAllocation);
        return;
    }

    dispatchGlobalsInfo->rtDispatchGlobalsArray = dispatchGlobalsArrayAllocation;
    rtDispatchGlobalsInfos[maxBvhLevels] = dispatchGlobalsInfo.release();
}

MemoryManager *Device::getMemoryManager() const {
    return executionEnvironment->memoryManager.get();
}

GmmHelper *Device::getGmmHelper() const {
    return getRootDeviceEnvironment().getGmmHelper();
}

CompilerInterface *Device::getCompilerInterface() const {
    return executionEnvironment->rootDeviceEnvironments[getRootDeviceIndex()]->getCompilerInterface();
}

bool Device::isStateSipRequired() const {
    return getPreemptionMode() == PreemptionMode::MidThread || getDebugger() != nullptr;
}

bool Device::isCompilerInterfaceRequired() const {
    return isStateSipRequired() && SipKernel::selectSipClassType(getGfxCoreHelper()) == SipClassType::builtins;
}

void Device::releaseDebuggerOfRootDevice() {
    setDebugger(nullptr);
    getRootDeviceEnvironmentRef().debugger.reset();
}

SipExternalLib *Device::getSipExternalLibInterface() const {
    return executionEnvironment->rootDeviceEnvironments[getRootDeviceIndex()]->getSipExternalLibInterface();
}

BuiltIns *Device::getBuiltIns() const {
    return executionEnvironment->rootDeviceEnvironments[getRootDeviceIndex()]->getBuiltIns();
}

const EngineGroupT *Device::tryGetRegularEngineGroup(EngineGroupType engineGroupType) const {
    for (auto &engineGroup : regularEngineGroups) {
        if (engineGroup.engineGroupType == engineGroupType) {
            return &engineGroup;
        }
    }
    return nullptr;
}

static bool isHwPriorityUsable(const OsContext &osContext, std::optional<HwQueuePriority> hwPriority) {
    if (!osContext.hasHwPriority() || osContext.isPriorityChangeSupported()) {
        return true;
    }
    const auto requestedPriority = hwPriority.has_value() ? hwPriority : osContext.getDefaultHwPriority();
    return requestedPriority.has_value() && osContext.getHwPriority() == requestedPriority.value();
}

static bool isHwPriorityMatching(const OsContext &osContext, std::optional<HwQueuePriority> hwPriority) {
    const auto requestedPriority = hwPriority.has_value() ? hwPriority : osContext.getDefaultHwPriority();
    if (!requestedPriority.has_value()) {
        return !osContext.hasHwPriority();
    }
    return osContext.hasHwPriority() && (osContext.getHwPriority() == requestedPriority.value());
}

namespace {
struct LeastLoadedCandidate {
    void consider(int32_t candidateIndex, TaskCountType candidateLoad, uint32_t candidateOwningQueueCount, TaskCountType candidateTaskCount) {
        const auto candidateRank = std::make_tuple(candidateLoad, candidateOwningQueueCount, candidateTaskCount);
        if (!this->index.has_value() || (candidateRank < std::make_tuple(this->load, this->owningQueueCount, this->taskCount))) {
            this->index = candidateIndex;
            this->load = candidateLoad;
            this->owningQueueCount = candidateOwningQueueCount;
            this->taskCount = candidateTaskCount;
        }
    }

    std::optional<int32_t> index;
    TaskCountType load = 0;
    uint32_t owningQueueCount = 0;
    TaskCountType taskCount = 0;
};
} // namespace

std::optional<int32_t> SecondaryContexts::selectLeastLoadedIndex(const std::vector<int32_t> &candidateIndices, std::optional<HwQueuePriority> hwPriority,
                                                                 bool requireFreeAndInitialized, size_t scanStartOffset) const {
    if (candidateIndices.empty()) {
        return std::nullopt;
    }

    LeastLoadedCandidate usableCandidate;
    LeastLoadedCandidate matchingPriorityCandidate;

    for (size_t i = 0; i < candidateIndices.size(); i++) {
        const auto index = candidateIndices[(scanStartOffset + i) % candidateIndices.size()];
        auto &engine = engines[index];
        auto commandStreamReceiver = engine.commandStreamReceiver;

        if (requireFreeAndInitialized && (commandStreamReceiver->getOwningQueueCount() > 0 || !commandStreamReceiver->isInitialized())) {
            continue;
        }
        if (!isHwPriorityUsable(*engine.osContext, hwPriority)) {
            continue;
        }

        const auto load = commandStreamReceiver->getOutstandingWorkCount();
        const auto owningQueueCount = commandStreamReceiver->getOwningQueueCount();
        const auto taskCount = commandStreamReceiver->peekTaskCount();
        usableCandidate.consider(index, load, owningQueueCount, taskCount);
        if (!requireFreeAndInitialized && isHwPriorityMatching(*engine.osContext, hwPriority)) {
            matchingPriorityCandidate.consider(index, load, owningQueueCount, taskCount);
        }
    }

    return matchingPriorityCandidate.index.has_value() ? matchingPriorityCandidate.index : usableCandidate.index;
}

EngineControl *SecondaryContexts::getEngine(EngineUsage usage, std::optional<HwQueuePriority> hwPriority) {
    return selectEngine(usage, hwPriority, true);
}

EngineControl *SecondaryContexts::getEngineWithoutSharedContextPriorityOverride(EngineUsage usage, std::optional<HwQueuePriority> hwPriority) {
    return selectEngine(usage, hwPriority, false);
}

EngineControl *SecondaryContexts::selectEngine(EngineUsage usage, std::optional<HwQueuePriority> hwPriority, bool sharedContextPriorityOverrideAllowed) {
    auto secondaryEngineIndex = 0;
    bool sharedContextSelected = false;

    std::lock_guard<std::mutex> guard(mutex);

    const bool regularPoolUsage = (usage == EngineUsage::regular || usage == EngineUsage::lowPriority);
    const bool poolSelectionSupported = (regularPoolUsage || usage == EngineUsage::highPriority);
    const auto &assignedIndices = usage == EngineUsage::highPriority ? hpIndices : npIndices;

    std::optional<int32_t> reusableIndex;
    if (poolSelectionSupported) {
        reusableIndex = selectLeastLoadedIndex(assignedIndices, hwPriority, true, 0u);
    }

    if (reusableIndex.has_value()) {
        secondaryEngineIndex = reusableIndex.value();
    } else if (usage == EngineUsage::highPriority) {
        if (highPriorityEnginesTotal == 0) {
            return nullptr;
        }
        // Use index from  reserved HP pool
        if (hpIndices.size() < highPriorityEnginesTotal) {
            secondaryEngineIndex = (highPriorityCounter.fetch_add(1)) % (highPriorityEnginesTotal);
            secondaryEngineIndex += regularEnginesTotal;
            hpIndices.push_back(secondaryEngineIndex);
        }
        // Check if there is free index
        else if (assignedContextsCounter < regularEnginesTotal) {
            secondaryEngineIndex = assignedContextsCounter.fetch_add(1);
            highPriorityCounter.fetch_add(1);
            hpIndices.push_back(secondaryEngineIndex);
        }
        // Assign from existing indices
        else {
            const auto scanStartOffset = (highPriorityCounter.fetch_add(1)) % (hpIndices.size());
            auto leastLoadedIndex = selectLeastLoadedIndex(hpIndices, hwPriority, false, scanStartOffset);
            secondaryEngineIndex = leastLoadedIndex.has_value() ? leastLoadedIndex.value() : hpIndices[scanStartOffset];
            sharedContextSelected = true;
        }

        if (engines[secondaryEngineIndex].osContext->getEngineUsage() != EngineUsage::highPriority) {
            engines[secondaryEngineIndex].osContext->overrideEngineUsage(EngineUsage::highPriority);
        }

    } else if (regularPoolUsage) {
        if (regularEnginesTotal == 0) {
            return nullptr;
        }
        bool isSameHwPriority = (hwPriority.has_value() && engines[secondaryEngineIndex].osContext->hasHwPriority())
                                    ? (hwPriority.value() == engines[secondaryEngineIndex].osContext->getHwPriority())
                                    : true;
        bool priorityChangeSupported = engines[secondaryEngineIndex].osContext->isPriorityChangeSupported();

        if (npIndices.size() == 0 && (isSameHwPriority || priorityChangeSupported)) {
            regularCounter.fetch_add(1);
            npIndices.push_back(secondaryEngineIndex);
        }
        // Check if there is free index
        else if (assignedContextsCounter < regularEnginesTotal) {
            secondaryEngineIndex = assignedContextsCounter.fetch_add(1);
            regularCounter.fetch_add(1);
            npIndices.push_back(secondaryEngineIndex);
        } else if (npIndices.size() == 0) {
            regularCounter.fetch_add(1);
            npIndices.push_back(secondaryEngineIndex);
        }
        // Assign from existing indices
        else {
            const auto scanStartOffset = (regularCounter.fetch_add(1)) % (npIndices.size());
            auto leastLoadedIndex = selectLeastLoadedIndex(npIndices, hwPriority, false, scanStartOffset);
            secondaryEngineIndex = leastLoadedIndex.has_value() ? leastLoadedIndex.value() : npIndices[scanStartOffset];
            sharedContextSelected = true;
        }
    } else {
        DEBUG_BREAK_IF(true);
    }

    DEBUG_BREAK_IF(internalEngineIndex != 0 && static_cast<uint32_t>(secondaryEngineIndex) == internalEngineIndex);
    auto &selectedEngine = engines[secondaryEngineIndex];
    if (sharedContextSelected && !sharedContextPriorityOverrideAllowed && hwPriority.has_value() && !isHwPriorityMatching(*selectedEngine.osContext, hwPriority)) {
        return nullptr;
    }
    if (hwPriority.has_value()) {
        selectedEngine.osContext->overrideHwPriority(hwPriority.value());
    } else if (reusableIndex.has_value() && selectedEngine.osContext->getDefaultHwPriority().has_value()) {
        selectedEngine.osContext->overrideHwPriority(selectedEngine.osContext->getDefaultHwPriority().value());
    }
    selectedEngine.commandStreamReceiver->retainQueueOwnership();

    if (debugManager.flags.PrintSecondaryContextEngineInfo.get()) {
        std::stringstream contextEngineInfo;
        contextEngineInfo << "SecondaryContexts::getEngine-> engineType: " << EngineHelpers::engineTypeToString(engines[secondaryEngineIndex].getEngineType()).c_str() << " engineUsage: " << EngineHelpers::engineUsageToString(usage).c_str() << " index: " << secondaryEngineIndex << " osContextId: " << engines[secondaryEngineIndex].osContext->getContextId() << " osContext->hwPriority: " << (engines[secondaryEngineIndex].osContext->hasHwPriority() ? std::to_string(static_cast<uint32_t>(engines[secondaryEngineIndex].osContext->getHwPriority())) : "std::nullopt") << " \n";
        PRINT_STRING(debugManager.flags.PrintSecondaryContextEngineInfo.get(), stdout, "%s", contextEngineInfo.str().c_str());
    }
    return &engines[secondaryEngineIndex];
}

void Device::stopDirectSubmissionForCopyEngine() {
    auto internalBcsEngine = getInternalCopyEngine();
    if (internalBcsEngine == nullptr || !internalBcsEngine->osContext->isInternalEngine() || getHardwareInfo().featureTable.ftrBcsInfo.count() > 1) {
        return;
    }
    auto regularBcsEngine = tryGetEngine(internalBcsEngine->osContext->getEngineType(), EngineUsage::regular);
    if (regularBcsEngine == nullptr) {
        return;
    }
    auto regularBcs = regularBcsEngine->commandStreamReceiver;
    if (regularBcs->isAnyDirectSubmissionEnabled()) {
        regularBcs->stopDirectSubmission(false, true);
    }
}

std::vector<DeviceVector> Device::groupDevices(DeviceVector devices) {
    std::map<PRODUCT_FAMILY, size_t> productsMap;
    std::vector<DeviceVector> outDevices;
    for (auto &device : devices) {
        if (device) {
            auto productFamily = device->getHardwareInfo().platform.eProductFamily;
            auto result = productsMap.find(productFamily);
            if (result == productsMap.end()) {
                productsMap.emplace(productFamily, productsMap.size());
                outDevices.emplace_back();
            }
            auto productId = productsMap[productFamily];
            outDevices[productId].push_back(std::move(device));
        }
    }
    std::sort(outDevices.begin(), outDevices.end(), [](DeviceVector &lhs, DeviceVector &rhs) -> bool {
        auto &leftHwInfo = lhs[0]->getHardwareInfo();  // NOLINT(clang-analyzer-cplusplus.Move) - MSVC assumes usage of moved vector
        auto &rightHwInfo = rhs[0]->getHardwareInfo(); // NOLINT(clang-analyzer-cplusplus.Move)
        return compareDeviceGroups({leftHwInfo.platform.eProductFamily, leftHwInfo.capabilityTable.isIntegratedDevice},
                                   {rightHwInfo.platform.eProductFamily, rightHwInfo.capabilityTable.isIntegratedDevice});
    });
    return outDevices;
}

namespace {
void releasePeerAccessProbeAllocation(Device &device, GraphicsAllocation *probeAllocation, uint64_t &handle) {
    auto memoryManager = device.getMemoryManager();
    if (handle != std::numeric_limits<uint64_t>::max()) {
        memoryManager->closeInternalHandle(handle, 0u, probeAllocation);
    }
    memoryManager->freeGraphicsMemory(probeAllocation);
}
} // namespace

bool Device::queryPeerAccess(Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) {
    return NEO::queryPeerAccess(*this, peerDevice, probeAllocPtr, handle);
}

bool Device::canAccessPeer(Device *peerDevice) {
    if (NEO::debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.get() != -1) {
        return !!NEO::debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.get();
    }

    const uint32_t rootDeviceIndex = this->getRootDeviceIndex();
    const uint32_t peerRootDeviceIndex = peerDevice->getRootDeviceIndex();

    if (rootDeviceIndex == peerRootDeviceIndex) {
        return true;
    }

    auto handle = std::numeric_limits<uint64_t>::max();
    GraphicsAllocation *probeAllocation = nullptr;

    auto lock = executionEnvironment->obtainPeerAccessQueryLock();
    if (!this->crossAccessEnabledDevices.contains(peerRootDeviceIndex)) {
        bool canAccess = this->queryPeerAccess(*peerDevice, &probeAllocation, &handle);
        this->updatePeerAccessCache(peerDevice, canAccess);
    }

    if (probeAllocation) {
        releasePeerAccessProbeAllocation(*this, probeAllocation, handle);
    }
    return this->crossAccessEnabledDevices[peerRootDeviceIndex];
}

std::optional<bool> Device::hasAnyPeerAccess() const {
    if (this->getHardwareInfo().capabilityTable.hasMultiplePhysicalAdapters()) {
        return true;
    }
    return this->hasPeerAccess;
}

void Device::initializePeerAccessForDevices(const std::vector<NEO::Device *> &devices) {
    for (auto &device : devices) {
        const auto &hwInfo = device->getHardwareInfo();
        if (!hwInfo.caps.queryPeerAccess) {
            continue;
        }

        device->hasPeerAccess = false;
        const auto deviceRootIndex = device->getRootDeviceIndex();

        GraphicsAllocation *probeAllocation = nullptr;
        uint64_t handle = std::numeric_limits<uint64_t>::max();

        for (auto &peerDevice : devices) {
            const auto peerRootIndex = peerDevice->getRootDeviceIndex();
            if (deviceRootIndex == peerRootIndex) {
                continue;
            }

            bool canAccess = false;
            if (auto it = device->crossAccessEnabledDevices.find(peerRootIndex); it == device->crossAccessEnabledDevices.end()) {
                auto lock = device->getExecutionEnvironment()->obtainPeerAccessQueryLock();
                canAccess = device->queryPeerAccess(*peerDevice, &probeAllocation, &handle);
                device->updatePeerAccessCache(peerDevice, canAccess);
            } else {
                canAccess = it->second;
            }

            if (canAccess) {
                device->hasPeerAccess = true;
            }
        }

        if (probeAllocation) {
            releasePeerAccessProbeAllocation(*device, probeAllocation, handle);
        }
    }
}

void Device::setPeerAccess(Device &peerDevice, bool enabled) {
    auto rootDevice = this->getRootDevice();
    auto peerRootDevice = peerDevice.getRootDevice();
    if (rootDevice == peerRootDevice) {
        return;
    }

    PeerAccessDisableState::setPair(rootDevice->peerAccessDisableState, rootDevice->getRootDeviceIndex(),
                                    peerRootDevice->peerAccessDisableState, peerRootDevice->getRootDeviceIndex(), !enabled);
}

bool Device::isPeerAccessEnabled(uint32_t peerRootDeviceIndex) const {
    return !this->getRootDevice()->peerAccessDisableState.isDisabled(peerRootDeviceIndex);
}

bool Device::isAnyPeerAccessDisabled() const {
    return this->getRootDevice()->peerAccessDisableState.isAnyDisabled();
}

void Device::setDebugger(Debugger *debugger) {
    this->debugger = debugger;

    for (auto subdevice : subdevices) {
        if (subdevice) {
            subdevice->setDebugger(debugger);
        }
    }
}
} // namespace NEO
