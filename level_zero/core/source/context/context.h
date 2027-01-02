/*
 * Copyright (C) 2020-2027 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/device_bitfield.h"
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/memory_manager/allocation_type.h"
#include "shared/source/memory_manager/free_policy_type.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/os_interface/sys_calls_common.h"
#include "shared/source/unified_memory/unified_memory.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"
#include "shared/source/utilities/stackvec.h"

#include "level_zero/core/source/helpers/api_handle_helper.h"
#include "level_zero/driver_experimental/zex_context.h"
#include "level_zero/driver_experimental/zex_memory.h"
#include <level_zero/ze_api.h>
#include <level_zero/zet_api.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

struct _ze_context_handle_t : BaseHandle {};
static_assert(IsCompliantWithDdiHandlesExt<_ze_context_handle_t>);

struct _ze_physical_mem_handle_t : BaseHandle {};
static_assert(IsCompliantWithDdiHandlesExt<_ze_physical_mem_handle_t>);

namespace NEO {
class DeferredDeleter;
class GraphicsAllocation;
class MultiGraphicsAllocation;
class UsmMemAllocPool;
enum class HeapIndex : uint32_t;
struct MemoryFlags;
struct PhysicalMemoryAllocation;
struct SvmAllocationData;
struct UsmPoolLookupResult;
struct VirtualMemoryReservation;
} // namespace NEO

namespace L0 {
class DriverHandle;
struct Image;
struct StructuresLookupTable;
struct Device;
struct IpcCounterBasedEventData;

class ContextExt;

ContextExt *createContextExt(DriverHandle *driverHandle);
void destroyContextExt(ContextExt *ctxExt);

#pragma pack(1)
struct IpcMemoryData {
    uint64_t handle = 0;
    uint64_t poolOffset = 0;
    uint8_t type = 0;
};
#pragma pack()
static_assert(sizeof(IpcMemoryData) <= ZE_MAX_IPC_HANDLE_SIZE, "IpcMemoryData is bigger than ZE_MAX_IPC_HANDLE_SIZE");

#pragma pack(1)
struct IpcOpaqueMemoryData {
    union IpcHandle {
        int fd;
        uint64_t reserved;
    };
    IpcHandle handle = {};
    uint64_t poolOffset = 0;
    unsigned int processId = 0;
    IpcHandleType type = IpcHandleType::maxHandle;
    uint8_t memoryType = 0;
    IpcHandle opaqueHandle = {};
    uint8_t reservedHandleData[32] = {0};
    // Computes and returns the cache ID hash
    uint64_t computeCacheID() const noexcept;
    bool compressedMemory = false;
};
#pragma pack()
static_assert(sizeof(IpcOpaqueMemoryData) <= ZE_MAX_IPC_HANDLE_SIZE, "IpcOpaqueMemoryData is bigger than ZE_MAX_IPC_HANDLE_SIZE");

constexpr uint64_t ipcRangeHandleMagic = 0x4e454f5250434752ull;
constexpr uint32_t ipcRangeTransportVersion = 2u;
constexpr size_t virtualMemoryFoldHeadroom = MemoryConstants::pageSize2M;

#pragma pack(1)
// Header written at the start of the range transport host buffer, followed by numHandles
// per-chunk ze_ipc_mem_handle_t entries. The transport buffer is itself exported/imported
// through the normal single-allocation opaque IPC path.
struct IpcRangeTransportHeader {
    uint64_t magic = 0;
    uint32_t version = 0;
    uint32_t numHandles = 0;
    // Byte offset of the exporter's ptr within the first shared chunk; the importer adds it to the merged base.
    uint64_t leadingOffset = 0;
    // Selects the importer's merge path (host vs device).
    uint8_t rangeIsHost = 0;
};
#pragma pack()

constexpr uint64_t ipcOpaqueHashRatio = 0x9e3779b97f4a7c15ull;

template <class T>
inline void ipcHashCombine(uint64_t &seed, const T &v) {
    std::hash<T> h;
    seed ^= h(v) + ipcOpaqueHashRatio + (seed << 6) + (seed >> 2);
}

inline uint64_t normalizeIPCHandle(const IpcOpaqueMemoryData &x) {
    switch (x.type) {
    case IpcHandleType::fdHandle:
        return static_cast<uint64_t>(static_cast<int64_t>(x.handle.fd));
    case IpcHandleType::ntHandle:
        return x.handle.reserved;
    default:
        return 0ull;
    }
}

struct IpcHandleTracking {
    uint64_t refcnt = 0;
    NEO::GraphicsAllocation *alloc = nullptr;
    uint32_t handleId = 0;
    uint64_t ptr = 0;
    std::variant<IpcMemoryData, IpcOpaqueMemoryData> handleData;
    bool hasReservedHandleData = false;
    bool pooled = false;
};

struct IpcHandleExportData {
    NEO::GraphicsAllocation *alloc = nullptr;
    uint64_t handle = 0;
    uint32_t handleId = 0;
    uint64_t ptrAddress = 0;
    uint8_t memoryType = 0;
    NEO::UsmMemAllocPool *usmPool = nullptr;
    void *reservedHandleData = nullptr;
    uint64_t physicalOffset = 0;
};

#ifndef BIT
#define BIT(x) (1u << (x))
#endif

enum OpaqueHandlingType : uint8_t {
    none = 0,
    pidfd = BIT(0),
    sockets = BIT(1),
    nthandle = BIT(2)
};

struct ContextSettings {
    uint8_t useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets | OpaqueHandlingType::nthandle;
    bool enableSvmHeapReservation = true;
    IpcHandleType handleType = IpcHandleType::maxHandle;
    bool enableIpcHandleSharingByDefault = false;
    bool fabricAccessSupported = false;
};

struct Context : _ze_context_handle_t, NEO::NonCopyableAndNonMovableClass {
    Context(DriverHandle *driverHandle);
    virtual ~Context();

    inline static ze_memory_type_t parseUSMType(InternalMemoryType memoryType) {
        switch (memoryType) {
        case InternalMemoryType::sharedUnifiedMemory:
            return ZE_MEMORY_TYPE_SHARED;
        case InternalMemoryType::deviceUnifiedMemory:
        case InternalMemoryType::reservedDeviceMemory:
            return ZE_MEMORY_TYPE_DEVICE;
        case InternalMemoryType::hostUnifiedMemory:
        case InternalMemoryType::reservedHostMemory:
            return ZE_MEMORY_TYPE_HOST;
        default:
            return ZE_MEMORY_TYPE_UNKNOWN;
        }

        return ZE_MEMORY_TYPE_UNKNOWN;
    }

    MOCKABLE_VIRTUAL ze_result_t destroy();
    MOCKABLE_VIRTUAL ze_result_t getStatus();
    MOCKABLE_VIRTUAL DriverHandle *getDriverHandle();
    MOCKABLE_VIRTUAL ze_result_t allocHostMem(const ze_host_mem_alloc_desc_t *hostDesc,
                                              size_t size,
                                              size_t alignment,
                                              void **ptr);
    MOCKABLE_VIRTUAL ze_result_t allocDeviceMem(ze_device_handle_t hDevice,
                                                const ze_device_mem_alloc_desc_t *deviceDesc,
                                                size_t size,
                                                size_t alignment, void **ptr);
    MOCKABLE_VIRTUAL ze_result_t allocSharedMem(ze_device_handle_t hDevice,
                                                const ze_device_mem_alloc_desc_t *deviceDesc,
                                                const ze_host_mem_alloc_desc_t *hostDesc,
                                                size_t size,
                                                size_t alignment,
                                                void **ptr);
    MOCKABLE_VIRTUAL ze_result_t freeMem(const void *ptr);
    MOCKABLE_VIRTUAL ze_result_t freeMem(const void *ptr, NEO::FreePolicyType freePolicy);
    MOCKABLE_VIRTUAL ze_result_t freeMemExt(const ze_memory_free_ext_desc_t *pMemFreeDesc,
                                            void *ptr);
    MOCKABLE_VIRTUAL ze_result_t registerMemoryFreeCallback(zex_memory_free_callback_ext_desc_t *pfnCallbackDesc, void *ptr);
    MOCKABLE_VIRTUAL ze_result_t makeMemoryResident(ze_device_handle_t hDevice,
                                                    void *ptr,
                                                    size_t size);
    MOCKABLE_VIRTUAL ze_result_t evictMemory(ze_device_handle_t hDevice,
                                             void *ptr,
                                             size_t size);
    MOCKABLE_VIRTUAL ze_result_t makeImageResident(ze_device_handle_t hDevice, ze_image_handle_t hImage);
    MOCKABLE_VIRTUAL ze_result_t evictImage(ze_device_handle_t hDevice, ze_image_handle_t hImage);
    MOCKABLE_VIRTUAL ze_result_t getMemAddressRange(const void *ptr,
                                                    void **pBase,
                                                    size_t *pSize);
    MOCKABLE_VIRTUAL ze_result_t closeIpcMemHandle(const void *ptr);
    MOCKABLE_VIRTUAL ze_result_t putIpcMemHandle(ze_ipc_mem_handle_t ipcHandle);
    MOCKABLE_VIRTUAL ze_result_t putIpcEventPoolHandle(ze_ipc_event_pool_handle_t ipcEventPoolHandle);
    void trackIpcEventPoolHandle(uint64_t handle, NEO::GraphicsAllocation *alloc);
    void releaseIpcEventPoolHandle(uint64_t handle);
    void releaseIpcEventPoolHandleOnDestroy(uint64_t handle, const NEO::GraphicsAllocation *allocation);
    MOCKABLE_VIRTUAL ze_result_t getIpcMemHandle(const void *ptr,
                                                 void *pNext,
                                                 ze_ipc_mem_handle_t *pIpcHandle);
    MOCKABLE_VIRTUAL ze_result_t getIpcHandleFromFd(uint64_t handle, ze_ipc_mem_handle_t *pIpcHandle);
    MOCKABLE_VIRTUAL ze_result_t getFdFromIpcHandle(ze_ipc_mem_handle_t ipcHandle, uint64_t *pHandle);
    MOCKABLE_VIRTUAL ze_result_t lockMemory(ze_device_handle_t hDevice, void *ptr, size_t size);

    MOCKABLE_VIRTUAL ze_result_t
    getIpcMemHandles(
        const void *ptr,
        uint32_t *numIpcHandles,
        ze_ipc_mem_handle_t *pIpcHandles);

    MOCKABLE_VIRTUAL ze_result_t
    openIpcMemHandles(
        ze_device_handle_t hDevice,
        uint32_t numIpcHandles,
        ze_ipc_mem_handle_t *pIpcHandles,
        ze_ipc_memory_flags_t flags,
        void **pptr);

    MOCKABLE_VIRTUAL ze_result_t openIpcMemHandle(ze_device_handle_t hDevice,
                                                  const ze_ipc_mem_handle_t &handle,
                                                  ze_ipc_memory_flags_t flags,
                                                  void **ptr);

    MOCKABLE_VIRTUAL ze_result_t getMemAllocProperties(const void *ptr,
                                                       ze_memory_allocation_properties_t *pMemAllocProperties,
                                                       ze_device_handle_t *phDevice);
    MOCKABLE_VIRTUAL ze_result_t getImageAllocProperties(Image *image,
                                                         ze_image_allocation_ext_properties_t *pAllocProperties);
    MOCKABLE_VIRTUAL ze_result_t setAtomicAccessAttribute(ze_device_handle_t hDevice, const void *ptr, size_t size, ze_memory_atomic_attr_exp_flags_t attr);
    MOCKABLE_VIRTUAL ze_result_t getAtomicAccessAttribute(ze_device_handle_t hDevice, const void *ptr, size_t size, ze_memory_atomic_attr_exp_flags_t *pAttr);
    MOCKABLE_VIRTUAL ze_result_t createModule(ze_device_handle_t hDevice,
                                              const ze_module_desc_t *desc,
                                              ze_module_handle_t *phModule,
                                              ze_module_build_log_handle_t *phBuildLog);
    ze_result_t checkModuleCompatibility(ze_device_handle_t hDevice,
                                         const ze_module_desc_t *desc,
                                         ze_module_compatibility_properties_t *pCompatibilityProperties);
    MOCKABLE_VIRTUAL ze_result_t createSampler(ze_device_handle_t hDevice,
                                               const ze_sampler_desc_t *pDesc,
                                               ze_sampler_handle_t *phSampler);
    MOCKABLE_VIRTUAL ze_result_t createCommandQueue(ze_device_handle_t hDevice,
                                                    const ze_command_queue_desc_t *desc,
                                                    ze_command_queue_handle_t *commandQueue);
    ze_result_t createCommandList(ze_device_handle_t hDevice,
                                  const ze_command_list_desc_t *desc,
                                  ze_command_list_handle_t *commandList) {
        return createCommandList(hDevice, desc, commandList, 0u);
    }
    MOCKABLE_VIRTUAL ze_result_t createCommandList(ze_device_handle_t hDevice,
                                                   const ze_command_list_desc_t *desc,
                                                   ze_command_list_handle_t *commandList,
                                                   uint32_t estimatedNumberOfCommands);
    MOCKABLE_VIRTUAL ze_result_t createCommandListImmediate(ze_device_handle_t hDevice,
                                                            const ze_command_queue_desc_t *desc,
                                                            ze_command_list_handle_t *commandList);
    MOCKABLE_VIRTUAL ze_result_t activateMetricGroups(zet_device_handle_t hDevice,
                                                      uint32_t count,
                                                      zet_metric_group_handle_t *phMetricGroups);
    MOCKABLE_VIRTUAL ze_result_t reserveVirtualMem(const void *pStart,
                                                   size_t size,
                                                   void **pptr);
    MOCKABLE_VIRTUAL ze_result_t freeVirtualMem(const void *ptr,
                                                size_t size);
    MOCKABLE_VIRTUAL ze_result_t queryVirtualMemPageSizeWithStartAddress(ze_device_handle_t hDevice,
                                                                         const void *pStart,
                                                                         size_t size,
                                                                         size_t *pagesize);
    MOCKABLE_VIRTUAL ze_result_t queryVirtualMemPageSize(ze_device_handle_t hDevice,
                                                         size_t size,
                                                         size_t *pagesize);
    MOCKABLE_VIRTUAL ze_result_t createPhysicalMem(ze_device_handle_t hDevice,
                                                   ze_physical_mem_desc_t *desc,
                                                   ze_physical_mem_handle_t *phPhysicalMemory);
    MOCKABLE_VIRTUAL ze_result_t destroyPhysicalMem(ze_physical_mem_handle_t hPhysicalMemory);
    MOCKABLE_VIRTUAL ze_result_t getPhysicalMemProperties(ze_physical_mem_handle_t hPhysicalMemory,
                                                          ze_physical_mem_properties_t *pMemProperties);
    MOCKABLE_VIRTUAL ze_result_t mapVirtualMem(const void *ptr,
                                               size_t size,
                                               ze_physical_mem_handle_t hPhysicalMemory,
                                               size_t offset,
                                               ze_memory_access_attribute_t access);
    MOCKABLE_VIRTUAL ze_result_t unMapVirtualMem(const void *ptr,
                                                 size_t size);
    MOCKABLE_VIRTUAL ze_result_t setVirtualMemAccessAttribute(const void *ptr,
                                                              size_t size,
                                                              ze_memory_access_attribute_t access);
    MOCKABLE_VIRTUAL ze_result_t getVirtualMemAccessAttribute(const void *ptr,
                                                              size_t size,
                                                              ze_memory_access_attribute_t *access,
                                                              size_t *outSize);
    MOCKABLE_VIRTUAL ze_result_t openEventPoolIpcHandle(const ze_ipc_event_pool_handle_t &ipcEventPoolHandle,
                                                        ze_event_pool_handle_t *eventPoolHandle);

    ze_result_t openCounterBasedIpcHandle(const IpcCounterBasedEventData &ipcData, ze_event_handle_t *phEvent);

    MOCKABLE_VIRTUAL ze_result_t createEventPool(const ze_event_pool_desc_t *desc,
                                                 uint32_t numDevices,
                                                 ze_device_handle_t *phDevices,
                                                 ze_event_pool_handle_t *phEventPool);
    MOCKABLE_VIRTUAL ze_result_t createImage(ze_device_handle_t hDevice,
                                             const ze_image_desc_t *desc,
                                             ze_image_handle_t *phImage);
    MOCKABLE_VIRTUAL ze_result_t getVirtualAddressSpaceIpcHandle(ze_device_handle_t hDevice,
                                                                 ze_ipc_mem_handle_t *pIpcHandle);
    MOCKABLE_VIRTUAL ze_result_t putVirtualAddressSpaceIpcHandle(ze_ipc_mem_handle_t ipcHandle);

    MOCKABLE_VIRTUAL ze_result_t mapDeviceMemToHost(const void *ptr, void **pptr, void *pNext);
    MOCKABLE_VIRTUAL ze_result_t getHandleForAddressRange(void *pHandle, const void *ptr, size_t size, ze_intel_mem_range_handle_type_exp_t handleType, void *pNext);

    MOCKABLE_VIRTUAL ze_result_t getPitchFor2dImage(
        ze_device_handle_t hDevice,
        size_t imageWidth,
        size_t imageHeight,
        unsigned int elementSizeInBytes,
        size_t *rowPitch);

    MOCKABLE_VIRTUAL bool isShareableMemory(const void *exportDesc, bool exportableMemory, NEO::Device *neoDevice, bool ipcSupportedAllocationByDefault);
    MOCKABLE_VIRTUAL bool isLockableMemoryRequiredForHostMapping(NEO::Device *neoDevice);
    MOCKABLE_VIRTUAL std::pair<NEO::GraphicsAllocation *, void *> getMemHandlePtr(ze_device_handle_t hDevice, uint64_t handle, NEO::AllocationType allocationType, bool isHostIpcAllocation, unsigned int processId, ze_ipc_memory_flags_t flags, void *reservedHandleData, bool compressedMemory, bool isOpaqueHandle, uint64_t physicalOffset, int *reservedHandleImportError);
    MOCKABLE_VIRTUAL std::pair<NEO::GraphicsAllocation *, void *> importMemHandle(ze_device_handle_t hDevice, uint64_t handle, NEO::AllocationType allocationType, bool isHostIpcAllocation, unsigned int processId, ze_ipc_memory_flags_t flags, void *reservedHandleData, bool compressedMemory, bool isOpaqueHandle, uint64_t physicalOffset, NEO::SvmAllocationData &importedAllocData);
    MOCKABLE_VIRTUAL void closeExternalHandle(uint64_t handle);
    MOCKABLE_VIRTUAL void getDataFromIpcHandle(ze_device_handle_t hDevice, const ze_ipc_mem_handle_t &ipcHandle, uint64_t &handle, uint8_t &type, unsigned int &processId, uint64_t &poolOffset, void *&reservedHandleData, bool &compressedMemory, bool &isOpaqueHandle);
    MOCKABLE_VIRTUAL uint8_t isOpaqueHandleSupported(IpcHandleType *handleType);
    uint8_t isWddmOpaqueHandleSupported(IpcHandleType *handleType);
    uint8_t isDrmOpaqueHandleSupported(IpcHandleType *handleType);
    MOCKABLE_VIRTUAL void initOpaqueHandleResources();
    static bool isIPCHandleSharingSupportedByDefault();

    MOCKABLE_VIRTUAL ContextExt *getContextExt() {
        return contextExt;
    }
    MOCKABLE_VIRTUAL ze_result_t systemBarrier(ze_device_handle_t hDevice);

    static Context *fromHandle(ze_context_handle_t handle) { return static_cast<Context *>(handle); }
    inline ze_context_handle_t toHandle() { return this; }

    static uint64_t computeIpcCacheId(uint64_t handle, uint64_t poolOffset, uint32_t processId, uint8_t handleType, uint8_t memoryType);

    std::map<uint32_t, ze_device_handle_t> &getDevices() {
        return devices;
    }

    MOCKABLE_VIRTUAL void freePeerAllocationsFromAll(const void *ptr, bool blocking);
    void releasePooledIpcHandles(const void *poolPtr);
    void releaseIpcHandlesOfAllocation(const NEO::GraphicsAllocation *allocation);
    void freePeerAllocations(const void *ptr, bool blocking, Device *device);

    ze_result_t handleAllocationExtensions(NEO::GraphicsAllocation *alloc, ze_memory_type_t type,
                                           void *pNext, DriverHandle *driverHandle);

    RootDeviceIndicesContainer rootDeviceIndices;
    std::map<uint32_t, NEO::DeviceBitfield> deviceBitfields;
    ContextSettings settings;

    bool isDeviceDefinedForThisContext(Device *inDevice);

    void registerDeferredDeleterClient();

    void initDeviceHandles(uint32_t numDevices, ze_device_handle_t *deviceHandles) {
        this->numDevices = numDevices;
        if (numDevices > 0) {
            this->deviceHandles.assign(deviceHandles, deviceHandles + numDevices);
        }
    }
    void addDeviceHandle(ze_device_handle_t deviceHandle) {
        this->deviceHandles.push_back(deviceHandle);
        this->numDevices = static_cast<uint32_t>(this->deviceHandles.size());
    }
    NEO::VirtualMemoryReservation *findSupportedVirtualReservation(const void *ptr, size_t size);
    ze_result_t makePhysicalHostMemoryMappingResident(const NEO::MultiGraphicsAllocation &gpuAllocations, uint32_t ownerRootDeviceIndex, const NEO::VirtualMemoryReservation &reservation);
    ze_result_t mapPhysicalDeviceMemoryToPeers(NEO::MultiGraphicsAllocation &gpuAllocations, const NEO::PhysicalMemoryAllocation &physicalAllocation, const NEO::VirtualMemoryReservation &reservation, uint64_t gpuRange, size_t size, size_t offset, const NEO::MemoryFlags &mappingFlags);
    bool unMapPhysicalMemoryMappingsLocked(NEO::VirtualMemoryReservation *virtualMemoryReservation, uint64_t rangeStart, uint64_t rangeEnd);
    ze_result_t checkMemSizeLimit(Device *inDevice, size_t size, bool relaxedSizeAllowed, void **ptr);

    uint32_t getNumDevices() const {
        return numDevices;
    }
    NEO::UsmPoolLookupResult getUsmPoolOwningPtr(const void *ptr, NEO::SvmAllocationData *svmData);
    void *getPooledImagePtr(Device *device, Image &image);

    bool isSocketHandleSharingSupported() const { return (((settings.useOpaqueHandle & OpaqueHandlingType::sockets) == OpaqueHandlingType::sockets) && (settings.handleType == IpcHandleType::fdHandle)); }
    void registerIpcHandleWithServer(uint64_t handleId);
    void unregisterIpcHandleWithServer(uint64_t handleId);

    struct OpaqueHandleImportResult {
        uint64_t importHandle;
        bool success;
        bool opaqueHandlesAttempted = false;
        bool ownsImportHandle = false;
    };

    MOCKABLE_VIRTUAL OpaqueHandleImportResult importOpaqueHandleWithFallback(uint64_t handle,
                                                                             unsigned int processId,
                                                                             std::optional<uint64_t> cacheID,
                                                                             void *reservedHandleData,
                                                                             NEO::Device *neoDevice);
    std::pair<NEO::GraphicsAllocation *, void *> importOpaqueFdHandle(NEO::Device *neoDevice, uint64_t handle, NEO::AllocationType allocationType, bool isHostIpcAllocation, unsigned int processId, ze_ipc_memory_flags_t flags, void *reservedHandleData, bool compressedMemory, uint64_t physicalOffset, NEO::SvmAllocationData &importedAllocData);
    // Releases per-chunk handles already imported by a range open that fails partway through, before the
    // merged allocation (which would otherwise own them) is created. Each entry is {importHandle, cacheID}.
    // OS-specific: Linux closes the imported fd and drops its import-cache entry; Windows only drops the
    // cache entry (importOpaqueHandleWithFallback returns the peer handle unchanged, so there is no fd to close).
    MOCKABLE_VIRTUAL void releaseImportedRangeChunkHandles(const std::vector<std::pair<uint64_t, uint64_t>> &importedChunks);
    // Max range-IPC chunk handles for this OS ; 0 means unsupported.
    MOCKABLE_VIRTUAL uint32_t getMaxIpcRangeHandleCount();

  protected:
    ze_result_t getIpcMemHandlesImpl(const void *ptr, const void *pNext, uint32_t *numIpcHandles, ze_ipc_mem_handle_t *pIpcHandles);
    template <typename IpcDataT>
    void setIPCHandleData(const IpcHandleExportData &exportData, IpcDataT &ipcData);
    bool isAllocationSuitableForCompression(const StructuresLookupTable &structuresLookupTable, Device &device, size_t allocSize);
    bool isHostPtrImportMappable(const void *hostPtr, size_t size, const RootDeviceIndicesContainer &importRootDeviceIndices) const;
    bool isVirtualMemoryGranularityAligned(size_t value);
    ze_result_t validateVirtualMemoryRange(const void *ptr, size_t size);
    void initOpaqueHandleResourcesImpl();
    static std::once_flag opaqueHandleResourcesOnceFlag;

    size_t getPageAlignedSizeRequired(const void *pStart, size_t size, NEO::HeapIndex *heapRequired, size_t *pageSizeRequired);
    bool tryFreeViaPooling(const void *ptr, NEO::UsmMemAllocPool *usmPool, NEO::FreePolicyType policy);
    void freeSvmAllocation(void *ptr, NEO::SvmAllocationData *svmData, NEO::FreePolicyType policy);
    void markAllocationIpcExported(NEO::GraphicsAllocation *alloc, NEO::SvmAllocationData *allocData);
    void releaseIpcHandle(const void *ptr, const NEO::SvmAllocationData &allocData, NEO::UsmMemAllocPool *usmPool);
    void invokeMemFreeCallbacks(const void *ptr, NEO::SvmAllocationData &svmData, NEO::UsmMemAllocPool *usmPool);
    void eraseSharedMakeResidentAllocations(const NEO::SvmAllocationData &svmData);

    ze_result_t getIpcRangeHandle(const void *ptr, const ze_ipc_phys_mem_handle_range_ext_desc_t *desc, ze_ipc_mem_handle_t *pIpcHandle);
    ze_result_t exportIpcHandle(IpcHandleExportData exportData, NEO::SvmAllocationData *allocData, ze_ipc_mem_handle_t &ipcHandle);
    bool isFabricAccessRequestSupported(uint32_t ipcHandleTypeFlags, bool isDeviceMemory) const;
    ze_result_t openIpcRangeHandle(ze_device_handle_t hDevice, const ze_ipc_mem_handle_t &ipcHandle, ze_ipc_memory_flags_t flags, void **pptr);
    ze_result_t putIpcRangeHandle(const ze_ipc_mem_handle_t &ipcHandle);
    bool releaseIpcRangeTransportsInRange(const void *rangeBase, size_t rangeSize);
    bool isIpcRangeHandle(const ze_ipc_mem_handle_t &ipcHandle) const;
    uint64_t getIpcHandleKey(const ze_ipc_mem_handle_t &ipcHandle) const;
    void closeIpcHandleTracking(uint64_t handle);
    std::map<uint64_t, IpcHandleTracking *>::iterator eraseIpcHandleTracking(std::map<uint64_t, IpcHandleTracking *>::iterator ipcHandleIterator);
    template <typename ShouldEraseT>
    void eraseIpcHandleTrackingsIf(ShouldEraseT shouldErase);
    void releaseIpcRangeChunkHandles(const std::vector<uint64_t> &handleKeys);
    void releaseIpcRangeTransport(const void *transportPtr);

    struct IpcRangeChunkCacheKey {
        NEO::GraphicsAllocation *alloc = nullptr;
        uint64_t mappedStart = 0;
        uint64_t physicalOffset = 0;
        bool isHost = false;

        bool operator==(const IpcRangeChunkCacheKey &) const = default;
    };
    bool tryReuseIpcRangeExport(const void *ptr, size_t size, bool fabricAccessible, const std::vector<IpcRangeChunkCacheKey> &chunks, ze_ipc_mem_handle_t *pIpcHandle);

    struct IpcRangeTransportEntry {
        const void *baseAddress = nullptr;
        size_t rangeSize = 0;
        bool fabricAccessible = false;
        const void *transportPtr = nullptr;
        uint64_t transportHandleKey = 0;
        ze_ipc_mem_handle_t ipcHandle = {};
        uint64_t refCount = 1;
        std::vector<IpcRangeChunkCacheKey> chunkCacheKeys;
        std::vector<uint64_t> handleKeys;
    };
    std::vector<IpcRangeTransportEntry> ipcRangeTransports;
    std::mutex ipcRangeTransportMutex;
    std::atomic<bool> ipcRangeTransportsPresent{false};

    std::map<uint32_t, ze_device_handle_t> devices;
    std::vector<ze_device_handle_t> deviceHandles;
    DriverHandle *driverHandle = nullptr;
    uint32_t numDevices = 0;
    ContextExt *contextExt = nullptr;
    NEO::DeferredDeleter *deferredDeleter = nullptr;
    uint8_t powerHint = 0;

  public:
    void setPowerHint(uint8_t value) { powerHint = value; }
    uint8_t getPowerHint() const { return powerHint; }
};

static_assert(NEO::NonCopyableAndNonMovable<Context>);

} // namespace L0
