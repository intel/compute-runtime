/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/command_stream/preemption_mode.h"
#include "shared/source/device/device_info.h"
#include "shared/source/device/peer_access_disable_state.h"
#include "shared/source/helpers/common_types.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/engine_control.h"
#include "shared/source/helpers/engine_node_helper.h"
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/memory_manager/unified_memory_reuse.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"
#include "shared/source/utilities/pool_allocators.h"
#include "shared/source/utilities/reference_tracked_object.h"

#include "neo_igfxfmid.h"

#include <array>
#include <atomic>
#include <bitset>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace NEO {
class AILConfiguration;
class BindlessHeapsHelper;
class BuiltIns;
class CompilerInterface;
class CompilerProductHelper;
class Debugger;
class DebuggerL0;
class ExecutionEnvironment;
class FrontEndController;
class GfxCoreHelper;
class GmmClientContext;
class GmmHelper;
class GraphicsAllocation;
class ISAPoolAllocator;
class OSTime;
class PerformanceCounters;
class ProductHelper;
class ReleaseHelper;
class SipExternalLib;
class SubDevice;
class SyncBufferHandler;
class UsmMemAllocPool;
class UsmMemAllocPoolsFacade;
enum class CommandStreamReceiverType;
enum class EngineGroupType : uint32_t;
enum class HwQueuePriority : uint32_t;
struct PhysicalDevicePciBusInfo;

struct SelectorCopyEngine : NonCopyableAndNonMovableClass {
    std::atomic<bool> isMainUsed = false;
    std::atomic<uint32_t> selector = 0;
};

using EnginesT = std::vector<EngineControl>;
struct EngineGroupT {
    EngineGroupType engineGroupType;
    EnginesT engines;
};
using EngineGroupsT = std::vector<EngineGroupT>;
using CsrContainer = std::vector<std::unique_ptr<CommandStreamReceiver>>;

struct SecondaryContexts : NEO::NonCopyableAndNonMovableClass {
    SecondaryContexts() = default;
    SecondaryContexts(SecondaryContexts &&in) noexcept {
        this->engines = std::move(in.engines);
        this->regularCounter = in.regularCounter.load();
        this->highPriorityCounter = in.highPriorityCounter.load();
        this->assignedContextsCounter = in.assignedContextsCounter.load();
        this->regularEnginesTotal = in.regularEnginesTotal;
        this->highPriorityEnginesTotal = in.highPriorityEnginesTotal;
        this->internalEngineIndex = in.internalEngineIndex;
        this->npIndices = std::move(in.npIndices);
        this->hpIndices = std::move(in.hpIndices);
    }
    SecondaryContexts &operator=(SecondaryContexts &&other) noexcept = delete;

    EngineControl *getEngine(const EngineUsage usage, std::optional<HwQueuePriority> hwPriority);
    EngineControl *getEngineWithoutSharedContextPriorityOverride(const EngineUsage usage, std::optional<HwQueuePriority> hwPriority);
    EngineControl *selectEngine(const EngineUsage usage, std::optional<HwQueuePriority> hwPriority, bool sharedContextPriorityOverrideAllowed);
    std::optional<int32_t> selectLeastLoadedIndex(const std::vector<int32_t> &candidateIndices, std::optional<HwQueuePriority> hwPriority,
                                                  bool requireFreeAndInitialized, size_t scanStartOffset) const;

    EnginesT engines;                                 // vector of secondary EngineControls
    std::atomic<uint8_t> regularCounter = 0;          // Counter used to assign next regular EngineControl
    std::atomic<uint8_t> highPriorityCounter = 0;     // Counter used to assign next highPriority EngineControl
    std::atomic<uint8_t> assignedContextsCounter = 0; // Counter of assigned contexts in group
    uint32_t regularEnginesTotal = 0;
    uint32_t highPriorityEnginesTotal = 0;
    uint32_t internalEngineIndex = 0;

    std::vector<int32_t> npIndices;
    std::vector<int32_t> hpIndices;
    std::mutex mutex;
};

static_assert(NEO::NonCopyable<SecondaryContexts>);

struct RTDispatchGlobalsInfo {
    GraphicsAllocation *rtDispatchGlobalsArray = nullptr;
    std::vector<GraphicsAllocation *> rtStacks; // per tile
};

class Device : public ReferenceTrackedObject<Device>, NEO::NonCopyableAndNonMovableClass {
  public:
    ~Device() override;

    template <typename DeviceT, typename... ArgsT>
    static DeviceT *create(ArgsT &&...args) {
        DeviceT *device = new DeviceT(std::forward<ArgsT>(args)...);
        return createDeviceInternals(device);
    }

    virtual void incRefInternal() {
        ReferenceTrackedObject<Device>::incRefInternal();
    }
    virtual unique_ptr_if_unused<Device> decRefInternal() {
        return ReferenceTrackedObject<Device>::decRefInternal();
    }

    bool getDeviceAndHostTimer(uint64_t *deviceTimestamp, uint64_t *hostTimestamp) const;
    bool getHostTimer(uint64_t *hostTimestamp) const;
    const HardwareInfo &getHardwareInfo() const;
    const DeviceInfo &getDeviceInfo() const;
    EngineControl *tryGetEngine(aub_stream::EngineType engineType, EngineUsage engineUsage);
    EngineControl &getEngine(aub_stream::EngineType engineType, EngineUsage engineUsage);
    EngineGroupsT &getRegularEngineGroups() {
        return this->regularEngineGroups;
    }
    const EngineGroupT *tryGetRegularEngineGroup(EngineGroupType engineGroupType) const;
    size_t getEngineGroupIndexFromEngineGroupType(EngineGroupType engineGroupType) const;
    EngineControl &getEngine(uint32_t index);
    EngineControl &getDefaultEngine();
    EngineControl &getInternalEngine();
    EngineControl *getInternalCopyEngine();
    EngineControl *getInternalLinkCopyEngine();
    EngineControl *getHpCopyEngine();
    SelectorCopyEngine &getSelectorCopyEngine();
    MemoryManager *getMemoryManager() const;
    GmmHelper *getGmmHelper() const;
    GmmClientContext *getGmmClientContext() const;
    OSTime *getOSTime() const;
    double getProfilingTimerResolution();
    uint64_t getProfilingTimerClock();
    double getPlatformHostTimerResolution() const;
    GFXCORE_FAMILY getRenderCoreFamily() const;
    PerformanceCounters *getPerformanceCounters() { return performanceCounters.get(); }
    PreemptionMode getPreemptionMode() const { return preemptionMode; }
    void overridePreemptionMode(PreemptionMode mode) { preemptionMode = mode; }
    Debugger *getDebugger() const;
    void setDebugger(Debugger *debugger);
    DebuggerL0 *getL0Debugger();
    const EnginesT &getAllEngines() const;
    const std::string getDeviceName() const;

    ExecutionEnvironment *getExecutionEnvironment() const { return executionEnvironment; }
    const RootDeviceEnvironment &getRootDeviceEnvironment() const;
    RootDeviceEnvironment &getRootDeviceEnvironmentRef() const;
    static bool isBlitSplitEnabled();
    static bool isInitDeviceWithFirstSubmissionEnabled(CommandStreamReceiverType csrType);
    static std::vector<DeviceVector> groupDevices(DeviceVector devices);
    bool isBcsSplitSupported();
    bool isInitDeviceWithFirstSubmissionSupported(CommandStreamReceiverType csrType);
    bool areSharedSystemAllocationsAllowed() const;
    static bool areSharedSystemAllocationsAllowed(const HardwareInfo &hwInfo);
    template <typename SpecializedDeviceT>
    void setSpecializedDevice(SpecializedDeviceT *specializedDevice) {
        this->specializedDevice = reinterpret_cast<uintptr_t>(specializedDevice);
    }
    template <typename SpecializedDeviceT>
    SpecializedDeviceT *getSpecializedDevice() const {
        return reinterpret_cast<SpecializedDeviceT *>(specializedDevice);
    }
    MOCKABLE_VIRTUAL CompilerInterface *getCompilerInterface() const;
    SipExternalLib *getSipExternalLibInterface() const;
    BuiltIns *getBuiltIns() const;
    void allocateSyncBufferHandler();

    uint32_t getRootDeviceIndex() const {
        return this->rootDeviceIndex;
    }
    uint32_t getNumGenericSubDevices() const;
    uint32_t getNumAggregatedSubDevices() const;
    Device *getSubDevice(uint32_t deviceId) const;
    Device *getNearestGenericSubDevice(uint32_t deviceId);
    virtual Device *getRootDevice() const = 0;
    DeviceBitfield getDeviceBitfield() const { return deviceBitfield; };
    uint32_t getNumSubDevices() const { return numSubDevices; }
    virtual bool isSubDevice() const = 0;
    bool hasRootCsr() const { return rootCsrCreated; }

    BindlessHeapsHelper *getBindlessHeapsHelper() const;
    FrontEndController *getFrontEndController() const;

    using CreatePerformanceCountersFunc = std::unique_ptr<PerformanceCounters> (*)(Device *device);
    static CreatePerformanceCountersFunc createPerformanceCountersFunc;
    std::unique_ptr<SyncBufferHandler> syncBufferHandler;
    GraphicsAllocation *getRTMemoryBackedBuffer() { return rtMemoryBackedBuffer; }
    RTDispatchGlobalsInfo *getRTDispatchGlobals(uint32_t maxBvhLevels);
    bool rayTracingIsInitialized() const { return rtMemoryBackedBuffer != nullptr && rtDispatchGlobalsInfos.size() != 0; }
    void initializeRTMemoryBackedBuffer();
    void initializeRayTracing(uint32_t maxBvhLevels);
    void allocateRTDispatchGlobals(uint32_t maxBvhLevels);

    MOCKABLE_VIRTUAL uint64_t getGlobalMemorySize(uint32_t deviceBitfield) const;
    uint64_t getUsableMemorySize(uint64_t recycledMemorySize) const;
    const std::vector<SubDevice *> &getSubDevices() const { return subdevices; }
    bool getUuid(std::array<uint8_t, CommonConstants::uuidSize> &uuid);
    void generateUuid(std::array<uint8_t, CommonConstants::uuidSize> &uuid);
    void getAdapterLuid(std::array<uint8_t, CommonConstants::luidSize> &luid);
    MOCKABLE_VIRTUAL bool verifyAdapterLuid();
    void getAdapterMask(uint32_t &nodeMask);
    const GfxCoreHelper &getGfxCoreHelper() const;
    const ProductHelper &getProductHelper() const;
    const CompilerProductHelper &getCompilerProductHelper() const;
    MOCKABLE_VIRTUAL const ReleaseHelper &getReleaseHelper() const;
    MOCKABLE_VIRTUAL AILConfiguration *getAilConfigurationHelper() const;
    ISAPoolAllocator &getIsaPoolAllocator() {
        return *isaPoolAllocator;
    }
    LinearStreamPoolAllocator &getLinearStreamPoolAllocator() {
        return linearStreamPoolAllocator;
    }
    InternalHeapPoolAllocator &getInternalHeapPoolAllocator() {
        return internalHeapPoolAllocator;
    }
    TimestampPoolAllocator &getDeviceTimestampPoolAllocator() {
        return deviceTimestampPoolAllocator;
    }
    TimestampViewPoolAllocator &getDeviceTimestampViewPoolAllocator() {
        return deviceTimestampViewPoolAllocator;
    }
    GlobalSurfacePoolAllocator &getGlobalSurfacePoolAllocator() {
        return globalSurfacePoolAllocator;
    }
    ConstantSurfacePoolAllocator &getConstantSurfacePoolAllocator() {
        return constantSurfacePoolAllocator;
    }
    CommandBufferPoolAllocator &getCommandBufferPoolAllocator() {
        return commandBufferPoolAllocator;
    }
    SemaphorePoolAllocator &getSemaphorePoolAllocator() {
        return this->semaphorePoolAllocator;
    }
    UsmMemAllocPoolsFacade &getDeviceUsmMemAllocPoolFacade();
    UsmMemAllocPool *getUsmConstantSurfaceAllocPool() {
        return usmConstantSurfaceAllocPool.get();
    }
    UsmMemAllocPool *getUsmGlobalSurfaceAllocPool() {
        return usmGlobalSurfaceAllocPool.get();
    }
    MOCKABLE_VIRTUAL void stopDirectSubmissionAndWaitForCompletion();
    MOCKABLE_VIRTUAL void pollForCompletion();
    bool isAnyDirectSubmissionEnabled() const;
    bool isAnyDirectSubmissionLightEnabled() const;
    bool isStateSipRequired() const;
    bool isCompilerInterfaceRequired() const;

    MOCKABLE_VIRTUAL EngineControl *getSecondaryEngineCsr(EngineTypeUsage engineTypeUsage, std::optional<HwQueuePriority> hwPriority);
    EngineControl *getSecondaryEngineCsrWithoutSharedContextPriorityOverride(EngineTypeUsage engineTypeUsage, std::optional<HwQueuePriority> hwPriority);
    bool isSecondaryContextEngineType(aub_stream::EngineType type) {
        return EngineHelpers::isCcs(type) || EngineHelpers::isBcs(type);
    }

    GraphicsAllocation *getDebugSurface() const { return debugSurface; }
    void setDebugSurface(GraphicsAllocation *debugSurface) { this->debugSurface = debugSurface; };
    const CsrContainer &getSecondaryCsrs() const { return secondaryCsrs; }

    std::atomic<uint32_t> debugExecutionCounter = 0;

    void stopDirectSubmissionForCopyEngine();

    bool shouldLimitAllocationsReuse() const;
    bool shouldLimitAllocationsReuse(size_t additionalSize) const;

    uint32_t getMicrosecondResolution() const {
        return microsecondResolution;
    }

    void updateMaxPoolCount(uint32_t type, uint32_t maxPoolCount) {
        maxBufferPoolCount[type] = maxPoolCount;
    }

    bool requestPoolCreate(uint32_t type, uint32_t count) {
        if (maxBufferPoolCount[type] >= count + bufferPoolCount[type].fetch_add(count)) {
            return true;
        } else {
            bufferPoolCount[type] -= count;
            return false;
        }
    }

    void recordPoolsFreed(uint32_t type, uint32_t size) {
        bufferPoolCount[type] -= size;
    }

    UsmReuseInfo usmReuseInfo;
    UsmReuseInfo sharedUsmReuseInfo;

    void cleanupUsmAllocationPool();

    void resetUsmConstantSurfaceAllocPool(UsmMemAllocPool *usmMemAllocPool);
    void resetUsmGlobalSurfaceAllocPool(UsmMemAllocPool *usmMemAllocPool);

    std::unordered_map<uint32_t, bool> crossAccessEnabledDevices;
    bool canAccessPeer(Device *peerDevice);
    static void initializePeerAccessForDevices(const std::vector<NEO::Device *> &devices);
    MOCKABLE_VIRTUAL bool queryPeerAccess(Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle);

    std::optional<bool> hasAnyPeerAccess() const;

    void updatePeerAccessCache(Device *peerDevice, bool value) {
        this->crossAccessEnabledDevices[peerDevice->getRootDeviceIndex()] = value;
        peerDevice->crossAccessEnabledDevices[this->getRootDeviceIndex()] = value;
    }

    void setPeerAccess(Device &peerDevice, bool enabled);
    bool isPeerAccessEnabled(uint32_t peerRootDeviceIndex) const;
    bool isAnyPeerAccessDisabled() const;

    std::vector<uint32_t> getSpirvBaseCapabilities() const;
    void initializeSpirvQueries();
    MOCKABLE_VIRTUAL bool isDeferredImmediateCmdListEnabled() const {
        return deferredImmediateCmdListEnabled;
    }
    MOCKABLE_VIRTUAL bool areSecondaryEnginesAvailable() const {
        return secondaryEngines.size() > 0;
    }

  protected:
    Device() = delete;
    Device(ExecutionEnvironment *executionEnvironment, const uint32_t rootDeviceIndex);

    MOCKABLE_VIRTUAL void initializeCaps();
    EngineControl *acquireSecondaryEngineCsr(EngineTypeUsage engineTypeUsage, std::optional<HwQueuePriority> hwPriority, bool sharedContextPriorityOverrideAllowed);

    template <typename T>
    static T *createDeviceInternals(T *device) {
        if (false == device->createDeviceImpl()) {
            device->releaseDebuggerOfRootDevice();
            delete device;
            return nullptr;
        }
        return device;
    }

    MOCKABLE_VIRTUAL bool createDeviceImpl();
    void releaseDebuggerOfRootDevice();
    bool initDeviceWithEngines();
    bool initializeCommonResources();
    bool initDeviceFully();
    void initUsmReuseLimits();
    virtual bool createEngines();

    void addEngineToEngineGroup(EngineControl &engine);
    MOCKABLE_VIRTUAL bool createEngine(EngineTypeUsage engineTypeUsage);
    MOCKABLE_VIRTUAL bool initializeEngines();
    MOCKABLE_VIRTUAL bool createSecondaryEngine(CommandStreamReceiver *primaryCsr, EngineTypeUsage engineTypeUsage, SecondaryContexts &secondaryEnginesForType);

    MOCKABLE_VIRTUAL std::unique_ptr<CommandStreamReceiver> createCommandStreamReceiver() const;
    MOCKABLE_VIRTUAL SubDevice *createSubDevice(uint32_t subDeviceIndex);
    MOCKABLE_VIRTUAL size_t getMaxParameterSizeFromIGC() const;
    MOCKABLE_VIRTUAL bool isAnyDirectSubmissionEnabledImpl(bool light) const;
    double getPercentOfGlobalMemoryAvailable() const;
    virtual void createBindlessHeapsHelper() {}
    virtual void createFrontEndController() {}
    bool createSubDevices();
    bool createGenericSubDevices();
    bool genericSubDevicesAllowed();
    void finalizeRayTracing();
    bool createSecondaryContexts(const EngineControl &primaryEngine, SecondaryContexts &secondaryEnginesForType, uint32_t contextCount, uint32_t highPriorityContextCount);
    bool createLowPrioritySecondaryContexts(const EngineControl &primaryEngine);
    MOCKABLE_VIRTUAL bool initializeSecondaryEngine(const EngineControl &engineControl);
    bool isInternalEngineFromSecondaryContextEnabled() const;
    EngineControl *tryGetInternalSecondaryEngine(aub_stream::EngineType engineType);
    void allocateDebugSurface(size_t debugSurfaceSize);

    DeviceInfo deviceInfo = {};
    std::once_flag initializeSpirvQueriesOnce;

    std::unique_ptr<PerformanceCounters> performanceCounters;
    CsrContainer commandStreamReceivers;
    EnginesT allEngines;

    std::unordered_map<aub_stream::EngineType, SecondaryContexts> secondaryEngines;
    std::unordered_map<aub_stream::EngineType, SecondaryContexts> lowPrioritySecondaryEngines;
    CsrContainer secondaryCsrs;

    EngineGroupsT regularEngineGroups;
    std::vector<SubDevice *> subdevices;

    PreemptionMode preemptionMode = PreemptionMode::Disabled;
    ExecutionEnvironment *executionEnvironment = nullptr;
    uint32_t defaultEngineIndex = 0;
    uint32_t numSubDevices = 0;
    std::atomic_uint32_t regularCommandQueuesCreatedWithinDeviceCount{0};
    std::bitset<8> availableEnginesForCommandQueueusRoundRobin = 0;
    uint32_t queuesPerEngineCount = 1;
    bool hasGenericSubDevices = false;
    bool rootCsrCreated = false;
    const uint32_t rootDeviceIndex;
    GraphicsAllocation *debugSurface = nullptr;

    SelectorCopyEngine selectorCopyEngine = {};
    EngineControl *hpCopyEngine = nullptr;

    DeviceBitfield deviceBitfield = 1;

    uintptr_t specializedDevice = reinterpret_cast<uintptr_t>(nullptr);
    Debugger *debugger = nullptr;

    GraphicsAllocation *rtMemoryBackedBuffer = nullptr;
    std::vector<RTDispatchGlobalsInfo *> rtDispatchGlobalsInfos;

    std::unique_ptr<ISAPoolAllocator> isaPoolAllocator;
    LinearStreamPoolAllocator linearStreamPoolAllocator;
    InternalHeapPoolAllocator internalHeapPoolAllocator;
    TimestampPoolAllocator deviceTimestampPoolAllocator;
    GlobalSurfacePoolAllocator globalSurfacePoolAllocator;
    ConstantSurfacePoolAllocator constantSurfacePoolAllocator;
    CommandBufferPoolAllocator commandBufferPoolAllocator;
    SemaphorePoolAllocator semaphorePoolAllocator;
    TimestampViewPoolAllocator deviceTimestampViewPoolAllocator;
    std::unique_ptr<UsmMemAllocPoolsFacade> deviceUsmMemAllocPoolFacade;
    std::unique_ptr<UsmMemAllocPool> usmConstantSurfaceAllocPool;
    std::unique_ptr<UsmMemAllocPool> usmGlobalSurfaceAllocPool;

    std::array<std::atomic_uint32_t, 2> bufferPoolCount = {0u, 0u};
    std::array<uint32_t, 2> maxBufferPoolCount = {0u, 0u};
    uint32_t microsecondResolution = 1000u;

    std::optional<bool> hasPeerAccess = std::nullopt;
    PeerAccessDisableState peerAccessDisableState;
    bool deferredImmediateCmdListEnabled = true;

    struct {
        bool isValid = false;
        std::array<uint8_t, CommonConstants::uuidSize> id;
    } uuid;
    bool generateUuidFromPciBusInfo(const PhysicalDevicePciBusInfo &pciBusInfo, std::array<uint8_t, CommonConstants::uuidSize> &uuid);
};

inline EngineControl &Device::getDefaultEngine() {
    return allEngines[defaultEngineIndex];
}

inline SelectorCopyEngine &Device::getSelectorCopyEngine() {
    return selectorCopyEngine;
}

static_assert(NEO::NonCopyableAndNonMovable<Device>);

} // namespace NEO
