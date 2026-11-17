/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/debugger/debugger.h"
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/unified_memory_pooling_facade.h"
#include "shared/source/memory_manager/unified_memory_properties.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include "level_zero/core/source/driver/base_driver.h"
#include "level_zero/core/source/helpers/api_handle_helper.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

static_assert(IsCompliantWithDdiHandlesExt<_ze_driver_handle_t>);

namespace NEO {
class Device;
class MemoryManager;
class OsLibrary;
class SVMAllocsManager;
class SvmMapBasedAllocationTracker;
class GraphicsAllocation;
class StagingBufferManager;
class IpcSocketServer;
struct SvmAllocationData;
enum class AllocationType;
enum class ExternalMemoryType;

struct IpcSocketServerDeleter {
    void operator()(IpcSocketServer *ptr) const;
};
} // namespace NEO

namespace L0 {
struct Device;
class HostPointerManager;
struct FabricVertex;
struct FabricEdge;
struct Image;
class ImageAllocationCache;
struct IpcHandleTracking;

class DriverHandle : public BaseDriver, public NEO::NonCopyableAndNonMovableClass {
  public:
    ~DriverHandle() override;
    DriverHandle();

    static constexpr uint32_t initialDriverVersionValue = 0x01030000;

    uint64_t getNextModuleId() { return moduleIdCounter.fetch_add(1, std::memory_order_relaxed); }

    MOCKABLE_VIRTUAL ze_result_t createContext(const ze_context_desc_t *desc,
                                               uint32_t numDevices,
                                               ze_device_handle_t *phDevices,
                                               ze_context_handle_t *phContext);
    MOCKABLE_VIRTUAL ze_result_t getDevice(uint32_t *pCount, ze_device_handle_t *phDevices);
    MOCKABLE_VIRTUAL ze_result_t getProperties(ze_driver_properties_t *properties);
    MOCKABLE_VIRTUAL ze_result_t getApiVersion(ze_api_version_t *version);
    MOCKABLE_VIRTUAL ze_result_t getIPCProperties(ze_driver_ipc_properties_t *pIPCProperties);
    ze_result_t getExtensionFunctionAddress(const char *pFuncName, void **pfunc) override;
    MOCKABLE_VIRTUAL ze_result_t getExtensionProperties(uint32_t *pCount,
                                                        ze_driver_extension_properties_t *pExtensionProperties);
    std::vector<std::pair<std::string, uint32_t>> getStandardExtensions() const;
    std::vector<std::pair<std::string, uint32_t>> getExperimentalExtensions() const;

    MOCKABLE_VIRTUAL NEO::MemoryManager *getMemoryManager();
    MOCKABLE_VIRTUAL void setMemoryManager(NEO::MemoryManager *memoryManager);
    MOCKABLE_VIRTUAL bool findAllocationDataForRange(const void *buffer,
                                                     size_t size,
                                                     NEO::SvmAllocationData *&allocData);
    MOCKABLE_VIRTUAL std::vector<NEO::SvmAllocationData *> findAllocationsWithinRange(const void *buffer,
                                                                                      size_t size,
                                                                                      bool *allocationRangeCovered);

    MOCKABLE_VIRTUAL NEO::SVMAllocsManager *getSvmAllocsManager();
    MOCKABLE_VIRTUAL NEO::StagingBufferManager *getStagingBufferManager();
    ImageAllocationCache *getImageAllocationCache() const { return this->imageAllocationCache.get(); }
    ze_result_t initialize(std::vector<std::unique_ptr<NEO::Device>> neoDevices);

    MOCKABLE_VIRTUAL ze_result_t sysmanEventsListen(uint32_t timeout, uint32_t count, zes_device_handle_t *phDevices,
                                                    uint32_t *pNumDeviceEvents, zes_event_type_flags_t *pEvents);

    MOCKABLE_VIRTUAL ze_result_t sysmanEventsListenEx(uint64_t timeout, uint32_t count, zes_device_handle_t *phDevices,
                                                      uint32_t *pNumDeviceEvents, zes_event_type_flags_t *pEvents);

    MOCKABLE_VIRTUAL ze_result_t importExternalPointer(void *ptr, size_t size);
    MOCKABLE_VIRTUAL ze_result_t releaseImportedPointer(void *ptr);
    MOCKABLE_VIRTUAL ze_result_t getHostPointerBaseAddress(void *ptr, void **baseAddress);

    MOCKABLE_VIRTUAL NEO::GraphicsAllocation *findHostPointerAllocation(void *ptr, size_t size, uint32_t rootDeviceIndex);
    MOCKABLE_VIRTUAL NEO::GraphicsAllocation *getDriverSystemMemoryAllocation(void *ptr,
                                                                              size_t size,
                                                                              uint32_t rootDeviceIndex,
                                                                              uintptr_t *gpuAddress);
    ze_result_t getPeerImage(Device *device, L0::Image *image, L0::Image **peerImage);
    NEO::GraphicsAllocation *getPeerAllocation(Device *device,
                                               NEO::SvmAllocationData *allocData,
                                               void *basePtr,
                                               uintptr_t *peerGpuAddress,
                                               NEO::SvmAllocationData **peerAllocData,
                                               bool decompressP2PAllocation);
    NEO::GraphicsAllocation *findPeerAllocation(Device *device, const void *ptr);
    NEO::GraphicsAllocation *resolveMemoryAllocation(Device *device, void *ptr, size_t size, bool allowImport);
    bool peerReservedHandleDataAvailable(Device *srcDevice, Device *peerDevice);

    MOCKABLE_VIRTUAL bool isFabricAccessSupported();

    NEO::GraphicsAllocation *getCounterPeerAllocation(Device *device, NEO::GraphicsAllocation &graphicsAllocation);
    void initializeVertexes();
    MOCKABLE_VIRTUAL ze_result_t fabricVertexGetExp(uint32_t *pCount, ze_fabric_vertex_handle_t *phDevices);
    void createHostPointerManager();

    bool isRemoteImageNeeded(Image *image, Device *device);
    bool isRemoteResourceNeeded(const NEO::SvmAllocationData &allocData, Device *device);
    bool isRemoteSharedSystemBackedAllocation(const NEO::SvmAllocationData &allocData, Device *device);
    ze_result_t fabricEdgeGetExp(ze_fabric_vertex_handle_t hVertexA, ze_fabric_vertex_handle_t hVertexB,
                                 uint32_t *pCount, ze_fabric_edge_handle_t *phEdges);
    MOCKABLE_VIRTUAL uint32_t getEventMaxPacketCount(uint32_t numDevices, ze_device_handle_t *deviceHandles) const;

    MOCKABLE_VIRTUAL ze_result_t loadRTASLibrary();
    MOCKABLE_VIRTUAL ze_result_t createRTASBuilder(const ze_rtas_builder_exp_desc_t *desc, ze_rtas_builder_exp_handle_t *phBuilder);
    MOCKABLE_VIRTUAL ze_result_t createRTASBuilderExt(const ze_rtas_builder_ext_desc_t *desc, ze_rtas_builder_ext_handle_t *phBuilder);
    MOCKABLE_VIRTUAL ze_result_t createRTASParallelOperation(ze_rtas_parallel_operation_exp_handle_t *phParallelOperation);
    MOCKABLE_VIRTUAL ze_result_t createRTASParallelOperationExt(ze_rtas_parallel_operation_ext_handle_t *phParallelOperation);
    MOCKABLE_VIRTUAL ze_result_t formatRTASCompatibilityCheck(ze_rtas_format_exp_t rtasFormatA, ze_rtas_format_exp_t rtasFormatB);
    MOCKABLE_VIRTUAL ze_result_t formatRTASCompatibilityCheckExt(ze_rtas_format_ext_t rtasFormatA, ze_rtas_format_ext_t rtasFormatB);

    MOCKABLE_VIRTUAL int setErrorDescription(const std::string &str);
    MOCKABLE_VIRTUAL ze_result_t getErrorDescription(const char **ppString);
    MOCKABLE_VIRTUAL ze_result_t clearErrorDescription();

    MOCKABLE_VIRTUAL void *importFdHandle(NEO::Device *neoDevice, ze_ipc_memory_flags_t flags, uint64_t handle, NEO::AllocationType allocationType, bool isHostIpcAllocation, void *basePointer, NEO::GraphicsAllocation **pAlloc, NEO::SvmAllocationData &importedAllocData, bool compressedMemory, uint64_t physicalOffset);
    MOCKABLE_VIRTUAL void *importFdHandles(NEO::Device *neoDevice, ze_ipc_memory_flags_t flags, const std::vector<NEO::osHandle> &handles, void *basePointer, NEO::GraphicsAllocation **pAlloc, NEO::SvmAllocationData &importedAllocData, bool compressedMemory, const std::vector<uint64_t> &physicalOffsets);
    MOCKABLE_VIRTUAL std::pair<NEO::GraphicsAllocation *, void *> importNTHandle(ze_device_handle_t hDevice, void *handle, const void *name, NEO::ExternalMemoryType type, size_t size, NEO::AllocationType allocationType, bool isHostIpcAllocation, uint32_t parentProcessId, bool compressedMemory, uint64_t physicalOffset, NEO::SvmAllocationData &importedAllocData);
    MOCKABLE_VIRTUAL bool initializeIpcSocketServer();
    MOCKABLE_VIRTUAL bool registerIpcHandleWithServer(uint64_t handleId, int fd);

    MOCKABLE_VIRTUAL bool tryGetCachedImportHandle(uint64_t cacheID, uint64_t &importHandle);

    std::map<uint64_t, IpcHandleTracking *> &getIPCHandleMap() { return this->ipcHandles; };
    [[nodiscard]] std::unique_lock<std::mutex> lockIPCHandleMap() { return std::unique_lock<std::mutex>(this->ipcHandleMapMutex); };

    void setCachedImportHandle(uint64_t cacheID, uint64_t importHandle);
    void clearCachedImportHandle(uint64_t cacheID);
    int duplicateFd(int fd);
    void closeFd(int fd);
    void initHostUsmAllocPool(bool multiDevice);
    void initHostUsmAllocPoolOnce();
    void initDeviceUsmAllocPool(NEO::Device &device, bool multiDevice);
    void initDeviceUsmAllocPoolOnce();
    void initUsmPooling();
    uint64_t getRecycledDeviceMemorySize(NEO::Device &device);
    bool releaseRecycledDeviceMemory(NEO::Device &device);
    NEO::UsmMemAllocPoolsFacade::CustomCleanupFn getPoolCleanupFn();
    NEO::PeerAllocationsFn getPeerAllocationsFn();
    NEO::UsmPoolLookupResult getHostUsmPoolOwningPtr(const void *ptr);
    NEO::UsmPoolLookupResult getUsmPoolOwningPtr(const void *ptr, NEO::SvmAllocationData *svmData);

    void shutdownIpcSocketServer();
    bool unregisterIpcHandleWithServer(uint64_t handleId);
    std::string getIpcSocketServerPath();

    std::unique_ptr<HostPointerManager> hostPointerManager;

    std::mutex sharedMakeResidentAllocationsLock;
    std::map<void *, NEO::GraphicsAllocation *> sharedMakeResidentAllocations;

    std::vector<Device *> devices;
    std::vector<ze_device_handle_t> devicesToExpose;
    std::vector<FabricVertex *> fabricVertices;
    std::vector<FabricEdge *> fabricEdges;
    std::vector<FabricEdge *> fabricIndirectEdges;

    std::mutex rtasLock;

    static const std::vector<std::pair<std::string, uint32_t>> standardExtensions;
    static const std::vector<std::pair<std::string, uint32_t>> experimentalExtensions;

    uint64_t uuidTimestamp = 0u;
    unsigned int pid = 0;

    NEO::MemoryManager *memoryManager = nullptr;
    NEO::SVMAllocsManager *svmAllocsManager = nullptr;
    NEO::UsmMemAllocPoolsFacade usmHostMemAllocPoolFacade;
    ze_context_handle_t defaultContext = nullptr;
    std::unique_ptr<NEO::StagingBufferManager> stagingBufferManager;
    std::unique_ptr<ImageAllocationCache> imageAllocationCache;

    std::unique_ptr<NEO::OsLibrary> rtasLibraryHandle;
    bool rtasLibraryUnavailable = false;

    uint32_t numDevices = 0;
    std::atomic<uint64_t> moduleIdCounter{0};

    std::map<uint64_t, IpcHandleTracking *> ipcHandles;
    std::mutex ipcHandleMapMutex;

    struct CachedImportEntry {
        int fd;
        uint32_t refCount;
    };

    std::map<uint64_t, CachedImportEntry> opaqueHandleImportCache;
    std::mutex opaqueHandleImportCacheMutex;

    std::unique_ptr<NEO::IpcSocketServer, NEO::IpcSocketServerDeleter> ipcSocketServer;
    std::mutex ipcSocketServerMutex;

    RootDeviceIndicesContainer rootDeviceIndices;
    std::map<uint32_t, NEO::DeviceBitfield> deviceBitfields;
    void updateRootDeviceBitFields(std::unique_ptr<NEO::Device> &neoDevice);

    // Environment Variables
    NEO::DebuggingMode enableProgramDebugging = NEO::DebuggingMode::disabled;
    bool enableSysman = false;
    bool enablePciIdDeviceOrder = false;
    bool lazyInitUsmPools = false;
    bool enableIpcHandleSharingByDefault = true;
    std::once_flag hostUsmPoolOnceFlag;
    std::once_flag deviceUsmPoolOnceFlag;

    ze_context_handle_t getDefaultContext() const {
        return defaultContext;
    }
    void setupDevicesToExpose();

    static DriverHandle *fromHandle(ze_driver_handle_t handle) { return static_cast<DriverHandle *>(handle); }
    inline ze_driver_handle_t toHandle() { return this; }

    static DriverHandle *create(std::vector<std::unique_ptr<NEO::Device>> devices, ze_result_t *returnValue);

  protected:
    NEO::GraphicsAllocation *getPeerAllocation(Device *device,
                                               NEO::SvmMapBasedAllocationTracker &storage,
                                               NEO::SvmAllocationData *allocData,
                                               void *basePtr,
                                               uintptr_t *peerGpuAddress,
                                               NEO::SvmAllocationData **peerAllocData,
                                               bool decompressP2PAllocation);
};

static_assert(NEO::NonCopyableAndNonMovable<DriverHandle>);

} // namespace L0
