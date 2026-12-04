/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/gmm_helper/adapter_bdf.h"
#include "shared/source/helpers/device_bitfield.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/helpers/engine_control.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/windows/d3dkmthk_wrapper.h"
#include "shared/source/os_interface/windows/sharedata_wrapper.h"
#include "shared/source/os_interface/windows/wddm/wddm_defs.h"
#include "shared/source/os_interface/windows/wddm_residency_controller.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"
#include "shared/source/utilities/stackvec.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

struct _SYSTEM_INFO;
typedef struct _SYSTEM_INFO SYSTEM_INFO;

namespace NEO {
enum PreemptionMode : uint32_t;
enum class AllocationType;
enum class WaitStatus;
class CommandStreamReceiver;
class ExecutionEnvironment;
class Gdi;
class HwDeviceId;
class HwDeviceIdWddm;
class GfxPartition;
class Gmm;
class GmmMemory;
class GmmPageTableMngr;
class KmdWaiter;
class MmioTimestampPtrHelper;
class OsContext;
class OsContextWin;
class ProductHelper;
class SettingsReader;
class WddmAllocation;
class WddmInterface;
class WddmResidencyLogger;
class WddmResidentAllocationsContainer;

struct AllocationStorageData;
struct FeatureTable;
struct HardwareInfo;
struct MemoryFlags;
struct MonitoredFence;
struct OsHandleData;
struct OsHandleStorage;
struct OSMemory;
struct RootDeviceEnvironment;
struct WorkaroundTable;

enum class HeapIndex : uint32_t;

unsigned int readEnablePreemptionRegKey();
CREATECONTEXT_PVTDATA initPrivateData(OsContextWin &osContext);
CREATEHWQUEUE_PVTDATA initHwQueuePrivateData(OsContextWin &osContext);

class Wddm : public DriverModel {
  public:
    static constexpr DriverModelType driverModelType = DriverModelType::wddm;
    static constexpr std::uint64_t gpuHangIndication{std::numeric_limits<std::uint64_t>::max()};

    typedef HRESULT(WINAPI *CreateDXGIFactoryFcn)(REFIID riid, void **ppFactory);
    typedef HRESULT(WINAPI *DXCoreCreateAdapterFactoryFcn)(REFIID riid, void **ppFactory);
    typedef void(WINAPI *GetSystemInfoFcn)(SYSTEM_INFO *pSystemInfo);

    ~Wddm() override;

    static Wddm *createWddm(std::unique_ptr<HwDeviceIdWddm> &&hwDeviceId, RootDeviceEnvironment &rootDeviceEnvironment);
    bool init();

    MOCKABLE_VIRTUAL bool evict(const D3DKMT_HANDLE *handleList, uint32_t numOfHandles, uint64_t &sizeToTrim, bool evictNeeded);
    MOCKABLE_VIRTUAL bool makeResident(const D3DKMT_HANDLE *handles, uint32_t count, bool cantTrimFurther, uint64_t *numberOfBytesToTrim, size_t totalSize);
    MOCKABLE_VIRTUAL bool mapGpuVirtualAddress(Gmm *gmm, D3DKMT_HANDLE handle, D3DGPU_VIRTUAL_ADDRESS minimumAddress, D3DGPU_VIRTUAL_ADDRESS maximumAddress, D3DGPU_VIRTUAL_ADDRESS preferredAddress, D3DGPU_VIRTUAL_ADDRESS &gpuPtr, AllocationType type, const MemoryFlags *flags, D3DGPU_SIZE_T offsetInPages);
    bool mapGpuVirtualAddress(AllocationStorageData *allocationStorageData);
    MOCKABLE_VIRTUAL NTSTATUS reserveGpuVirtualAddress(D3DGPU_VIRTUAL_ADDRESS baseAddress, D3DGPU_VIRTUAL_ADDRESS minimumAddress, D3DGPU_VIRTUAL_ADDRESS maximumAddress, D3DGPU_SIZE_T size, D3DGPU_VIRTUAL_ADDRESS *reservedAddress);
    MOCKABLE_VIRTUAL bool createContext(OsContextWin &osContext);
    MOCKABLE_VIRTUAL void applyAdditionalContextFlags(CREATECONTEXT_PVTDATA &privateData, OsContextWin &osContext);
    MOCKABLE_VIRTUAL void applyAdditionalMapGPUVAFields(D3DDDI_MAPGPUVIRTUALADDRESS &mapGPUVA, Gmm *gmm, AllocationType type);
    bool mapGpuVirtualAddressOnPeerAdapters(const D3DDDI_MAPGPUVIRTUALADDRESS &mapGPUVA, Gmm *gmm);
    uint64_t mapGpuVirtualAddressThroughGmm(D3DDDI_MAPGPUVIRTUALADDRESS &mapGPUVA, Gmm *gmm, D3DGPU_VIRTUAL_ADDRESS &gpuPtr);
    MOCKABLE_VIRTUAL uint64_t freeGmmGpuVirtualAddress(Gmm *gmm, D3DGPU_VIRTUAL_ADDRESS gpuPtr, uint64_t size, bool explicitFreeRequired);
    MOCKABLE_VIRTUAL bool freeGpuVirtualAddress(D3DGPU_VIRTUAL_ADDRESS &gpuPtr, uint64_t size);
    MOCKABLE_VIRTUAL NTSTATUS createAllocation(const void *cpuPtr, const Gmm *gmm, D3DKMT_HANDLE &outHandle, D3DKMT_HANDLE &outResourceHandle, uint64_t *outSharedHandle);
    MOCKABLE_VIRTUAL NTSTATUS createAllocation(const void *cpuPtr, const Gmm *gmm, D3DKMT_HANDLE &outHandle, D3DKMT_HANDLE &outResourceHandle, uint64_t *outSharedHandle, bool createNTHandle);
    MOCKABLE_VIRTUAL bool createAllocation(const Gmm *gmm, D3DKMT_HANDLE &outHandle);
    MOCKABLE_VIRTUAL NTSTATUS createAllocationsAndMapGpuVa(OsHandleStorage &osHandles);
    MOCKABLE_VIRTUAL bool destroyAllocations(const D3DKMT_HANDLE *handles, uint32_t allocationCount, D3DKMT_HANDLE resourceHandle);
    MOCKABLE_VIRTUAL bool verifySharedHandle(D3DKMT_HANDLE osHandle);
    MOCKABLE_VIRTUAL bool openSharedHandle(const OsHandleData &osHandleData, WddmAllocation *alloc);
    MOCKABLE_VIRTUAL bool verifyNTHandle(HANDLE handle);
    bool openNTHandle(const OsHandleData &osHandleData, WddmAllocation *alloc);
    MOCKABLE_VIRTUAL void *lockResource(const D3DKMT_HANDLE &handle, bool applyMakeResidentPriorToLock, size_t size);
    MOCKABLE_VIRTUAL void unlockResource(const D3DKMT_HANDLE &handle, bool applyMakeResidentPriorToLock);

    MOCKABLE_VIRTUAL bool setAllocationPriority(const D3DKMT_HANDLE *handles, uint32_t allocationCount, uint32_t priority);

    MOCKABLE_VIRTUAL bool destroyContext(D3DKMT_HANDLE context);
    MOCKABLE_VIRTUAL bool queryAdapterInfo();
    MOCKABLE_VIRTUAL void translateFromKmd(PLATFORM &platform);
    MOCKABLE_VIRTUAL NTSTATUS createNTHandle(const D3DKMT_HANDLE *resourceHandle, HANDLE *ntHandle);
    MOCKABLE_VIRTUAL HANDLE getSharedHandle(const OsHandleData &osHandleData);
    MOCKABLE_VIRTUAL HANDLE openNTHandleFromName(const void *name, bool forceGlobal);

    MOCKABLE_VIRTUAL bool submit(uint64_t commandBuffer, size_t size, void *commandHeader, WddmSubmitArguments &submitArguments);
    MOCKABLE_VIRTUAL bool waitFromCpu(uint64_t lastFenceValue, const MonitoredFence &monitoredFence, bool busyWait);
    MOCKABLE_VIRTUAL WaitStatus waitFromCpu(uint64_t lastFenceValue, OsContextWin &osContext, uint64_t timeoutNanoseconds);
    MOCKABLE_VIRTUAL std::unique_ptr<KmdWaiter> createMonitoredFenceKmdWaiter(const OsContextWin &osContext, uint64_t fenceValue);

    MOCKABLE_VIRTUAL NTSTATUS escape(D3DKMT_ESCAPE &escapeCommand);
    MOCKABLE_VIRTUAL MmioTimestampPtrHelper createMmioTimestampPtrHelper(D3DKMT_HANDLE context);
    WddmResidencyController &getResidencyController() { return residencyController; }
    MOCKABLE_VIRTUAL VOID *registerTrimCallback(PFND3DKMT_TRIMNOTIFICATIONCALLBACK callback);
    void unregisterTrimCallback() override {
        this->getResidencyController().unregisterCallback();
    };
    void unregisterTrimCallback(PFND3DKMT_TRIMNOTIFICATIONCALLBACK callback, VOID *trimCallbackHandle);
    MOCKABLE_VIRTUAL void releaseReservedAddress(void *reservedAddress);
    MOCKABLE_VIRTUAL bool reserveValidAddressRange(size_t size, void *&reservedMem);

    MOCKABLE_VIRTUAL void *virtualAlloc(void *inPtr, size_t size, bool topDownHint);
    MOCKABLE_VIRTUAL void virtualFree(void *ptr, size_t size);

    MOCKABLE_VIRTUAL bool isShutdownInProgress();
    MOCKABLE_VIRTUAL bool isDebugAttachAvailable();
    MOCKABLE_VIRTUAL bool isNativeFenceAvailable();

    bool isGpuHangDetected(OsContext &osContext) override;
    static bool isGpuHangIndicated(const OsContextWin &osContext);

    bool waitExternalSemaphoresFromCpu(std::span<const ExternalSemaphoreOperation> waits) override;
    bool signalExternalSemaphoresFromCpu(std::span<const ExternalSemaphoreOperation> signals) override;
    MOCKABLE_VIRTUAL bool waitExternalSemaphoresFromGpu(OsContextWin &osContext, std::span<const ExternalSemaphoreOperation> waits);

    bool configureDeviceAddressSpace();
    const FeatureTable &getFeatureTable() const {
        return *featureTable;
    }

    GT_SYSTEM_INFO *getGtSysInfo() const {
        DEBUG_BREAK_IF(!gtSystemInfo);
        return gtSystemInfo.get();
    }

    const GMM_GFX_PARTITIONING &getGfxPartition() const {
        return gfxPartition;
    }

    void initGfxPartition(GfxPartition &outGfxPartition, uint32_t rootDeviceIndex, size_t numRootDevices, bool useFrontWindowPool, const ProductHelper *productHelper) const;

    const std::string &getDeviceRegistryPath() const {
        return deviceRegistryPath;
    }

    uint64_t getSystemSharedMemory() const;
    uint64_t getDedicatedVideoMemory() const;

    uint64_t getMaxApplicationAddress() const;

    HwDeviceIdWddm *getHwDeviceId() const {
        return hwDeviceId.get();
    }
    D3DKMT_HANDLE getAdapter() const;
    D3DKMT_HANDLE getDeviceHandle() const override { return device; }
    D3DKMT_HANDLE getPagingQueue() const { return pagingQueue; }
    D3DKMT_HANDLE getPagingQueueSyncObject() const { return pagingQueueSyncObject; }
    Gdi *getGdi() const;
    MOCKABLE_VIRTUAL bool verifyAdapterLuid(LUID adapterLuid) const;
    LUID getAdapterLuid() const;

    PFND3DKMT_ESCAPE getEscapeHandle() const;

    uint32_t getHwContextId() const {
        return static_cast<uint32_t>(hwContextId);
    }

    uintptr_t getWddmMinAddress() const {
        return this->minAddress;
    }
    WddmInterface *getWddmInterface() const {
        return wddmInterface.get();
    }

    unsigned int getEnablePreemptionRegValue();
    MOCKABLE_VIRTUAL volatile uint64_t *getPagingFenceAddress() {
        return pagingFenceAddress;
    }
    WddmResidentAllocationsContainer *getTemporaryResourcesContainer() {
        return temporaryResources.get();
    }
    void updatePagingFenceValue(uint64_t newPagingFenceValue);
    GmmMemory *getGmmMemory() const {
        return gmmMemory.get();
    }

    uint64_t getCurrentPagingFenceValue() {
        return currentPagingFenceValue.load();
    }

    void waitOnPagingFenceFromCpu(uint64_t pagingFenceValueToWait, bool isKmdWaitNeeded);
    bool isLatePreemptionStartSupported(const HardwareInfo &hwInfo) override;

    MOCKABLE_VIRTUAL void waitOnPagingFenceFromCpu(bool isKmdWaitNeeded) {
        waitOnPagingFenceFromCpu(getCurrentPagingFenceValue(), isKmdWaitNeeded);
    }

    MOCKABLE_VIRTUAL void delayPagingFenceFromCpu(int64_t delayTime);

    void setGmmInputArgs(void *args) override;

    WddmVersion getWddmVersion();
    static CreateDXGIFactoryFcn createDxgiFactory;
    static DXCoreCreateAdapterFactoryFcn dXCoreCreateAdapterFactory;

    uint32_t getRequestedEUCount() const;

    WddmResidencyLogger *getResidencyLogger() {
        return residencyLogger.get();
    }

    const RootDeviceEnvironment &getRootDeviceEnvironment() const { return rootDeviceEnvironment; }
    const HardwareInfo *getHardwareInfo() const override;

    MOCKABLE_VIRTUAL uint32_t getTimestampFrequency() const { return timestampFrequency; }

    MOCKABLE_VIRTUAL bool perfOpenEuStallStream(uint32_t sampleRate, uint32_t minBufferSize);
    MOCKABLE_VIRTUAL bool perfDisableEuStallStream();
    MOCKABLE_VIRTUAL bool perfReadEuStallStream(uint8_t *pRawData, size_t *pRawDataSize, uint32_t *pOutRetCode);

    PhysicalDevicePciBusInfo getPciBusInfo() const override;

    size_t getMaxMemAllocSize() const override;
    bool isDriverAvailable() override;

    static std::vector<std::unique_ptr<HwDeviceId>> discoverDevices(ExecutionEnvironment &executionEnvironment);

    PhysicalDevicePciSpeedInfo getPciSpeedInfo() const override;
    bool buildTopologyMapping();

    uint32_t getAdditionalAdapterInfoOptions() const {
        return additionalAdapterInfoOptions;
    }

    template <bool onlyInitialized, typename F>
    void forEachContextWithinWddm(F func) {
        auto engines = getRegisteredEnginesForThisDevice();
        if (engines == nullptr) {
            return;
        }
        for (auto &engine : *engines) {
            if constexpr (onlyInitialized) {
                if (!isEngineInitialized(engine)) {
                    continue;
                }
            }
            func(engine);
        }
    }
    const std::vector<EngineControl> *getRegisteredEnginesForThisDevice() const;
    static bool isEngineInitialized(const EngineControl &engine);

    bool getDeviceExecutionState(D3DKMT_DEVICESTATE_TYPE stateType, void *privateData);
    bool getDeviceState() override;
    bool needsNotifyAubCaptureCallback() const;
    void initializePageTableManager(std::unique_ptr<GmmPageTableMngr> &manager, void *csrHandle) const;

  protected:
    struct ExternalSemaphoreSyncObjects {
        StackVec<D3DKMT_HANDLE, 4> handles;
        StackVec<uint64_t, 4> fenceValues;
    };
    static ExternalSemaphoreSyncObjects getExternalSemaphoreSyncObjects(std::span<const ExternalSemaphoreOperation> operations);

    struct MonitoredFenceWaitObjects {
        D3DKMT_HANDLE handles[2] = {};
        uint64_t fenceValues[2] = {};
        UINT objectCount = 1;
        UINT waitAny = 0;

        void setUpWait(D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU &waitFromCpu) const {
            waitFromCpu.ObjectCount = objectCount;
            waitFromCpu.ObjectHandleArray = handles;
            waitFromCpu.FenceValueArray = fenceValues;
            waitFromCpu.Flags.WaitAny = waitAny;
        }
    };
    static MonitoredFenceWaitObjects getMonitoredFenceWaitObjects(const MonitoredFence &monitoredFence, const OsContextWin *osContext, uint64_t fenceValue);

    bool translateTopologyInfo(TopologyMapping &mapping);
    CommandStreamReceiver *getCsrForMonitoredFence(const MonitoredFence &monitoredFence);
    MOCKABLE_VIRTUAL HANDLE createMonitoredFenceKmdWaitEvent();
    MOCKABLE_VIRTUAL bool resetMonitoredFenceKmdWaitEvent(HANDLE eventHandle);
    MOCKABLE_VIRTUAL bool waitForMonitoredFenceKmdWaitEvent(HANDLE eventHandle, uint32_t timeoutMilliseconds);

    class MonitoredFenceKmdWaiter;
    struct KmdWaitHandles {
        HANDLE eventHandle = nullptr;
        HANDLE timerHandle = nullptr;
    };
    void releaseUnusedKmdWaitHandles();

    struct PeerPagingQueue {
        std::atomic<uint64_t> currentFenceValue{0};
        volatile uint64_t *fenceAddress = nullptr;
        D3DKMT_HANDLE handle = 0;
        D3DKMT_HANDLE syncObject = 0;
    };
    MOCKABLE_VIRTUAL volatile uint64_t *getPeerPagingFenceAddress(const PeerPagingQueue &peerPagingQueue) {
        return peerPagingQueue.fenceAddress;
    }

    Wddm(std::unique_ptr<HwDeviceIdWddm> &&hwDeviceId, RootDeviceEnvironment &rootDeviceEnvironment);
    MOCKABLE_VIRTUAL bool waitOnGPU(D3DKMT_HANDLE context);
    bool waitOnPeerPagingFenceFromGpu(D3DKMT_HANDLE context, uint32_t physicalAdapterIndex);
    bool waitOnPagingFenceFromGpu(D3DKMT_HANDLE context, D3DKMT_HANDLE pagingFenceSyncObject, uint64_t pagingFenceValue, volatile uint64_t *pagingFenceCpuAddress);
    uint32_t getPhysicalAdapterIndex(const DeviceBitfield &deviceBitfield) const;
    bool createDevice(PreemptionMode preemptionMode);
    bool createPagingQueue();
    bool destroyPagingQueue();
    bool evictFromPagingQueues(const D3DKMT_HANDLE *handleList, uint32_t numOfHandles, uint64_t &sizeToTrim, bool evictNeeded, size_t pagingQueueCount);
    bool destroyDevice();
    MOCKABLE_VIRTUAL void createPagingFenceLogger();
    bool setLowPriorityContextParam(D3DKMT_HANDLE contextHandle);
    bool adjustEvictNeededParameter(bool evictNeeded) {
        if (evictNeeded == false && platformSupportsEvictIfNecessary == false) {
            evictNeeded = true;
        }
        if (forceEvictOnlyIfNecessary != -1) {
            evictNeeded = !forceEvictOnlyIfNecessary;
        }
        return evictNeeded;
    }
    void setPlatformSupportEvictIfNecessaryFlag();
    void populateAdditionalAdapterInfoOptions(const ADAPTER_INFO_KMD &adapterInfo);
    void populateIpVersion(HardwareInfo &hwInfo);
    void setNewResourceBoundToPageTable();
    void setProcessPowerThrottling();
    void setThreadPriority();
    bool getReadOnlyFlagValue(const void *cpuPtr) const;
    bool isReadOnlyFlagFallbackSupported() const;
    bool isReadOnlyFlagFallbackAvailable(const D3DKMT_CREATEALLOCATION &createAllocation) const;
    void setAdditionalEngines();

    WddmResidencyController residencyController;

    GMM_GFX_PARTITIONING gfxPartition{};
    AdapterBdf adapterBDF{};

    std::string deviceRegistryPath;

    std::atomic<std::uint64_t> currentPagingFenceValue{0};

    uint64_t systemSharedMemory = 0;
    uint64_t dedicatedVideoMemory = 0;
    uint64_t lmemBarSize = 0;

    // Adapter information
    std::unique_ptr<PLATFORM_KMD> gfxPlatform;
    std::unique_ptr<GT_SYSTEM_INFO> gtSystemInfo;
    std::unique_ptr<FeatureTable> featureTable;
    std::unique_ptr<WorkaroundTable> workaroundTable;

    std::unique_ptr<SKU_FEATURE_TABLE_KMD> gfxFeatureTable;
    std::unique_ptr<WA_TABLE_KMD> gfxWorkaroundTable;

    std::unique_ptr<HwDeviceIdWddm> hwDeviceId;
    std::unique_ptr<GmmMemory> gmmMemory;
    std::unique_ptr<WddmInterface> wddmInterface;
    std::unique_ptr<WddmResidentAllocationsContainer> temporaryResources;
    std::unique_ptr<WddmResidencyLogger> residencyLogger;
    std::unique_ptr<OSMemory> osMemory;

    static GetSystemInfoFcn getSystemInfo;
    RootDeviceEnvironment &rootDeviceEnvironment;

    volatile uint64_t *pagingFenceAddress = nullptr;
    int64_t pagingFenceDelayTime = 0;

    uintptr_t maximumApplicationAddress = 0;
    uintptr_t minAddress = 0;

    unsigned long hwContextId = 0;

    D3DKMT_HANDLE device = 0;
    D3DKMT_HANDLE pagingQueue = 0;
    D3DKMT_HANDLE pagingQueueSyncObject = 0;
    std::vector<PeerPagingQueue> peerPagingQueues;

    uint32_t maxRenderFrequency = 0;
    uint32_t timestampFrequency = 0u;
    uint32_t additionalAdapterInfoOptions = 0u;
    uint32_t numPhysicalAdapters = 0u;
    int32_t forceEvictOnlyIfNecessary = -1;

    uint8_t segmentId[3]{};

    unsigned int enablePreemptionRegValue = 1;

    bool platformSupportsEvictIfNecessary = false;
    bool instrumentationEnabled = false;
    bool checkDeviceState = false;
    bool useAdditionalEngine = false;
    std::mutex unusedKmdWaitHandlesMutex;
    // Reused, because closing handles right after a wakeup delays the return from the wait.
    std::vector<KmdWaitHandles> unusedKmdWaitHandles;
};
} // namespace NEO
