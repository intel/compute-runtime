/*
 * Copyright (C) 2020-2027 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/context/context.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/bindless_heaps_helper.h"
#include "shared/source/helpers/cache_policy.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/compression_selector.h"
#include "shared/source/memory_manager/deferred_deleter.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/memory_manager/pool_info.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/memory_manager/unified_memory_pooling.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/os_interface/sys_calls_common.h"
#include "shared/source/utilities/cpu_info.h"
#include "shared/source/utilities/stackvec.h"

#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/helpers/error_code_helper_l0.h"
#include "level_zero/core/source/helpers/properties_parser.h"
#include "level_zero/core/source/image/image.h"
#include "level_zero/core/source/image/image_allocation_cache.h"
#include "level_zero/core/source/memory/memory_operations_helper.h"
#include "level_zero/core/source/module/module.h"
#include "level_zero/driver_experimental/zex_memory.h"
#include "level_zero/zer_api.h"

#include <algorithm>
#include <atomic>
#include <cstring>

namespace NEO {
enum class AtomicAccessMode : uint32_t;
} // namespace NEO

namespace L0 {

namespace {

InternalMemoryType getPhysicalMemoryType(const NEO::GraphicsAllocation &allocation) {
    return allocation.getAllocationType() == NEO::AllocationType::buffer ? InternalMemoryType::reservedDeviceMemory : InternalMemoryType::reservedHostMemory;
}

InternalIpcMemoryType getIpcMemoryType(InternalMemoryType memoryType, uint64_t physicalOffset) {
    if (physicalOffset != 0) {
        if (memoryType == InternalMemoryType::reservedDeviceMemory) {
            return InternalIpcMemoryType::reservedDeviceMemory;
        }
        if (memoryType == InternalMemoryType::reservedHostMemory) {
            return InternalIpcMemoryType::reservedHostMemory;
        }
    }
    return memoryType == InternalMemoryType::hostUnifiedMemory ? InternalIpcMemoryType::hostUnifiedMemory : InternalIpcMemoryType::deviceUnifiedMemory;
}

} // namespace

ze_result_t Context::destroy() {
    this->driverHandle->svmAllocsManager->drainAllDeferFreeAllocsBlocking();
    delete this;

    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::getStatus() {
    for (auto device : this->driverHandle->devices) {
        if (device->resourcesReleased) {
            return ZE_RESULT_ERROR_DEVICE_LOST;
        }
    }
    return ZE_RESULT_SUCCESS;
}

DriverHandle *Context::getDriverHandle() {
    return this->driverHandle;
}

Context::Context(DriverHandle *driverHandle) {
    this->driverHandle = driverHandle;

    if (driverHandle == nullptr) {
        return;
    }

    this->contextExt = createContextExt(driverHandle);

    // Determine context settings based on device capabilities.
    settings.enableSvmHeapReservation = true;
    for (auto &device : this->driverHandle->devices) {
        auto &productHelper = device->getNEODevice()->getProductHelper();
        if (!productHelper.isSvmHeapReservationSupported()) {
            settings.enableSvmHeapReservation = false;
            break;
        }
    }
    // NOTE: Calling a virtual method in a constructor is discouraged, but it's safe in
    // this case because derived classes do not override this method. If derived class
    // needs to override, then derived class ctor must call overriden function (example
    // ContextDerived::isOpaqueHandleSupported) to enforce correct behavior.
    // Using Class::method syntax to make it explicit which class method is called and
    // avoid clang-tidy warning.
    settings.useOpaqueHandle = Context::isOpaqueHandleSupported(&settings.handleType);
    // Inherit IPC handle sharing setting from driver handle
    settings.enableIpcHandleSharingByDefault = driverHandle->enableIpcHandleSharingByDefault;
    settings.fabricAccessSupported = driverHandle->isFabricAccessSupported();
}

void Context::registerDeferredDeleterClient() {
    auto memoryManager = this->driverHandle->getMemoryManager();
    if (memoryManager->isAsyncDeleterEnabled()) {
        this->deferredDeleter = memoryManager->getDeferredDeleter();
        this->deferredDeleter->addClient();
    }
}

Context::~Context() {
    if (this->deferredDeleter) {
        this->deferredDeleter->removeClient();
    }
    destroyContextExt(this->contextExt);
}

ze_result_t Context::allocHostMem(const ze_host_mem_alloc_desc_t *hostMemDesc,
                                  size_t size,
                                  size_t alignment,
                                  void **ptr) {

    const size_t requestedSize = size;
    if (NEO::debugManager.flags.ForceExtendedUSMBufferSize.get() >= 1) {
        size += (MemoryConstants::pageSize * NEO::debugManager.flags.ForceExtendedUSMBufferSize.get());
    }

    bool relaxedSizeAllowed = NEO::debugManager.flags.AllowUnrestrictedSize.get();
    if (hostMemDesc->pNext) {
        const ze_base_desc_t *extendedDesc = reinterpret_cast<const ze_base_desc_t *>(hostMemDesc->pNext);
        if (extendedDesc->stype == ZE_STRUCTURE_TYPE_RELAXED_ALLOCATION_LIMITS_EXP_DESC) {
            const ze_relaxed_allocation_limits_exp_desc_t *relaxedLimitsDesc =
                reinterpret_cast<const ze_relaxed_allocation_limits_exp_desc_t *>(extendedDesc);
            if (!(relaxedLimitsDesc->flags & ZE_RELAXED_ALLOCATION_LIMITS_EXP_FLAG_MAX_SIZE)) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
            relaxedSizeAllowed = true;
        }
    }

    if (size == 0 || (relaxedSizeAllowed == false &&
                      (size > this->driverHandle->devices[0]->getNEODevice()->getDeviceInfo().maxMemAllocSize))) {
        *ptr = nullptr;
        return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
    }

    StructuresLookupTable lookupTable = {};

    lookupTable.relaxedSizeAllowed = NEO::debugManager.flags.AllowUnrestrictedSize.get();
    auto parseResult = prepareL0StructuresLookupTable(lookupTable, hostMemDesc->pNext);

    if (parseResult != ZE_RESULT_SUCCESS) {
        return parseResult;
    }

    if (!isFabricAccessRequestSupported(lookupTable.ipcHandleTypeFlags, false)) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    if (lookupTable.isSharedHandle) {
        if (lookupTable.sharedHandleType.isFdHandle()) {
            ze_ipc_memory_flags_t flags = {};
            if (hostMemDesc->flags & ZE_HOST_MEM_ALLOC_FLAG_BIAS_UNCACHED) {
                flags |= ZE_IPC_MEMORY_FLAG_BIAS_UNCACHED;
            }
            *ptr = getMemHandlePtr(this->devices.begin()->second,
                                   lookupTable.sharedHandleType.fd,
                                   NEO::AllocationType::bufferHostMemory,
                                   true,
                                   0u,
                                   flags,
                                   nullptr, false, false, 0u, nullptr)
                       .second;
            if (nullptr == *ptr) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        } else {
            NEO::SvmAllocationData importedAllocData(Device::fromHandle(this->devices.begin()->second)->getRootDeviceIndex());
            auto imported = this->driverHandle->importNTHandle(this->devices.begin()->second,
                                                               lookupTable.sharedHandleType,
                                                               size,
                                                               NEO::AllocationType::bufferHostMemory, true, 0, false, 0u, importedAllocData);
            *ptr = imported.second;
            if (*ptr == nullptr) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
            this->driverHandle->getSvmAllocsManager()->insertSVMAlloc(importedAllocData);
        }
        return ZE_RESULT_SUCCESS;
    }

    NEO::UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::hostUnifiedMemory,
                                                         alignment,
                                                         this->rootDeviceIndices,
                                                         this->deviceBitfields);

    if (hostMemDesc->flags & ZE_HOST_MEM_ALLOC_FLAG_BIAS_UNCACHED) {
        unifiedMemoryProperties.allocationFlags.flags.locallyUncachedResource = 1;
    }

    if (hostMemDesc->flags & ZE_HOST_MEM_ALLOC_FLAG_MEM_READ_ONLY) {
        unifiedMemoryProperties.allocationFlags.flags.readOnly = 1;
    }

    if (hostMemDesc->flags & ZEX_HOST_MEM_ALLOC_FLAG_USE_HOST_PTR) {
        unifiedMemoryProperties.allocationFlags.hostptr = reinterpret_cast<uintptr_t>(*ptr);
    }

    unifiedMemoryProperties.ipcHandleTypeFlags = lookupTable.ipcHandleTypeFlags;

    if (lookupTable.isExternalMemmapSystem) {
        const bool unalignedImport = NEO::debugManager.flags.EnableUsmHostPtrFragments.get() == 1 &&
                                     !isAligned<MemoryConstants::pageSize>(lookupTable.externalMemmapSystem.systemMemory, lookupTable.externalMemmapSystem.size);
        if (unalignedImport) {
            if (alignment != 0) {
                return ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT;
            }
            if (requestedSize != lookupTable.externalMemmapSystem.size) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
            if (!isHostPtrImportMappable(lookupTable.externalMemmapSystem.systemMemory, lookupTable.externalMemmapSystem.size, this->rootDeviceIndices)) {
                return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
            }
        }
        if (!this->driverHandle->getMemoryManager()->isHostMemoryMappable(lookupTable.externalMemmapSystem.systemMemory, lookupTable.externalMemmapSystem.size,
                                                                          !unifiedMemoryProperties.allocationFlags.flags.readOnly)) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        unifiedMemoryProperties.allocationFlags.hostptr = reinterpret_cast<uintptr_t>(lookupTable.externalMemmapSystem.systemMemory);
        unifiedMemoryProperties.isExternalMemmapAllocation = true;
        auto usmPtr = this->driverHandle->svmAllocsManager->createUnifiedMemoryAllocation(lookupTable.externalMemmapSystem.size,
                                                                                          unifiedMemoryProperties);
        if (usmPtr) {
            *ptr = usmPtr;
            return ZE_RESULT_SUCCESS;
        }
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if ((hostMemDesc->flags & ZEX_HOST_MEM_ALLOC_FLAG_USE_HOST_PTR) && !isHostPtrImportMappable(*ptr, size, this->rootDeviceIndices)) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    unifiedMemoryProperties.allocationFlags.flags.ipcSupportedAllocationByDefault = 0;
    auto neoDevice = L0::Device::fromHandle(this->devices.begin()->second)->getNEODevice();
    if (NEO::debugManager.flags.EnableipcSupportedAllocationByDefault.get()) {
        const auto &hwInfo = neoDevice->getHardwareInfo();
        unifiedMemoryProperties.allocationFlags.flags.ipcSupportedAllocationByDefault = hwInfo.caps.shareMemoryWithoutNTHandle;
    }
    unifiedMemoryProperties.allocationFlags.flags.shareable = isShareableMemory(hostMemDesc->pNext, static_cast<uint32_t>(lookupTable.exportMemory), neoDevice, unifiedMemoryProperties.allocationFlags.flags.ipcSupportedAllocationByDefault);

    if (false == lookupTable.exportMemory) {
        if (size <= NEO::PoolInfo::getHostMaxPoolableSize()) {
            this->driverHandle->initHostUsmAllocPoolOnce();
            if (auto usmPtrFromPool = this->driverHandle->usmHostMemAllocPoolFacade.createUnifiedMemoryAllocation(size, unifiedMemoryProperties)) {
                *ptr = usmPtrFromPool;
                return ZE_RESULT_SUCCESS;
            }
        }
    }

    auto usmPtr = this->driverHandle->svmAllocsManager->createHostUnifiedMemoryAllocation(size,
                                                                                          unifiedMemoryProperties);
    if (usmPtr == nullptr) {
        if (driverHandle->svmAllocsManager->getNumClaimableDeferFreeAllocs() > 0) {
            this->driverHandle->svmAllocsManager->freeSVMAllocDeferImpl();
            usmPtr = this->driverHandle->svmAllocsManager->createHostUnifiedMemoryAllocation(size,
                                                                                             unifiedMemoryProperties);
            if (usmPtr) {
                *ptr = usmPtr;
                return ZE_RESULT_SUCCESS;
            }
        }
        return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
    }

    *ptr = usmPtr;

    return ZE_RESULT_SUCCESS;
}

bool Context::isHostPtrImportMappable(const void *hostPtr, size_t size, const RootDeviceIndicesContainer &importRootDeviceIndices) const {
    if (NEO::debugManager.flags.EnableUsmHostPtrFragments.get() != 1 || NEO::isL3Capable(hostPtr, size)) {
        return true;
    }
    const auto memoryManager = this->driverHandle->getMemoryManager();
    return std::all_of(importRootDeviceIndices.begin(), importRootDeviceIndices.end(), [memoryManager](const uint32_t rootDeviceIndex) {
        return memoryManager->isCachelineMisalignedHostMemoryMappable(rootDeviceIndex);
    });
}

bool Context::isDeviceDefinedForThisContext(Device *inDevice) {
    uint32_t deviceIndex = inDevice->getRootDeviceIndex();
    return this->getDevices().contains(deviceIndex);
}

ze_result_t Context::checkMemSizeLimit(Device *inDevice, size_t size, bool relaxedSizeAllowed, void **ptr) {
    auto neoDevice = inDevice->getNEODevice();
    if (size == 0 || (relaxedSizeAllowed == false &&
                      (size > neoDevice->getDeviceInfo().maxMemAllocSize))) {
        *ptr = nullptr;
        return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
    }

    const auto physicalMemSize = inDevice->getDeviceMemoryPhysicalSizeInBytes();

    uint64_t memSizeLimit = physicalMemSize;
    if (physicalMemSize == 0) {
        uint64_t globalMemSize = neoDevice->getDeviceInfo().globalMemSize;

        uint32_t numSubDevices = neoDevice->getNumGenericSubDevices();
        if ((!inDevice->isImplicitScalingCapable()) && (numSubDevices > 1)) {
            globalMemSize = globalMemSize / numSubDevices;
        }
        memSizeLimit = globalMemSize;
    }
    if (relaxedSizeAllowed && (size > memSizeLimit)) {
        *ptr = nullptr;
        return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::allocDeviceMem(ze_device_handle_t hDevice,
                                    const ze_device_mem_alloc_desc_t *deviceMemDesc,
                                    size_t size,
                                    size_t alignment, void **ptr) {

    if (NEO::debugManager.flags.ForceExtendedUSMBufferSize.get() >= 1) {
        size += (MemoryConstants::pageSize * NEO::debugManager.flags.ForceExtendedUSMBufferSize.get());
    }

    auto device = Device::fromHandle(hDevice);
    if (isDeviceDefinedForThisContext(device) == false) {
        return ZE_RESULT_ERROR_DEVICE_LOST;
    }

    StructuresLookupTable lookupTable = {};

    lookupTable.relaxedSizeAllowed = NEO::debugManager.flags.AllowUnrestrictedSize.get();
    auto parseResult = prepareL0StructuresLookupTable(lookupTable, deviceMemDesc->pNext);

    if (parseResult != ZE_RESULT_SUCCESS) {
        return parseResult;
    }

    if (!isFabricAccessRequestSupported(lookupTable.ipcHandleTypeFlags, true)) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto neoDevice = device->getNEODevice();
    auto rootDeviceIndex = neoDevice->getRootDeviceIndex();
    auto deviceBitfields = this->driverHandle->deviceBitfields;

    deviceBitfields[rootDeviceIndex] = neoDevice->getDeviceBitfield();

    if (lookupTable.isSharedHandle) {
        if (lookupTable.sharedHandleType.isFdHandle()) {
            ze_ipc_memory_flags_t flags = {};
            if (deviceMemDesc->flags & ZE_DEVICE_MEM_ALLOC_FLAG_BIAS_UNCACHED) {
                flags |= ZE_IPC_MEMORY_FLAG_BIAS_UNCACHED;
            }
            *ptr = getMemHandlePtr(hDevice,
                                   lookupTable.sharedHandleType.fd,
                                   NEO::AllocationType::buffer,
                                   false,
                                   0u,
                                   flags,
                                   nullptr, false, false, 0u, nullptr)
                       .second;
            if (nullptr == *ptr) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
            closeExternalHandle(lookupTable.sharedHandleType.fd);
        } else {
            NEO::SvmAllocationData importedAllocData(rootDeviceIndex);
            auto imported = this->driverHandle->importNTHandle(hDevice,
                                                               lookupTable.sharedHandleType,
                                                               size,
                                                               NEO::AllocationType::buffer,
                                                               false, 0, false, 0u, importedAllocData);
            *ptr = imported.second;
            if (*ptr == nullptr) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
            this->driverHandle->getSvmAllocsManager()->insertSVMAlloc(importedAllocData);
        }
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t checkResult = checkMemSizeLimit(device, size, lookupTable.relaxedSizeAllowed, ptr);
    if (checkResult != ZE_RESULT_SUCCESS) {
        return checkResult;
    }

    deviceBitfields[rootDeviceIndex] = neoDevice->getDeviceBitfield();
    NEO::UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::deviceUnifiedMemory, alignment, this->driverHandle->rootDeviceIndices, deviceBitfields);
    unifiedMemoryProperties.allocationFlags.flags.ipcSupportedAllocationByDefault = 0;
    if (NEO::debugManager.flags.EnableipcSupportedAllocationByDefault.get()) {
        const auto &hwInfo = neoDevice->getHardwareInfo();
        unifiedMemoryProperties.allocationFlags.flags.ipcSupportedAllocationByDefault = hwInfo.caps.shareMemoryWithoutNTHandle;
    }
    unifiedMemoryProperties.allocationFlags.flags.shareable = isShareableMemory(deviceMemDesc->pNext, static_cast<uint32_t>(lookupTable.exportMemory), neoDevice, unifiedMemoryProperties.allocationFlags.flags.ipcSupportedAllocationByDefault);
    unifiedMemoryProperties.device = neoDevice;
    unifiedMemoryProperties.allocationFlags.flags.compressedHint = isAllocationSuitableForCompression(lookupTable, *device, size);
    unifiedMemoryProperties.allocationFlags.flags.uncompressedHint = lookupTable.uncompressedHint;

    if (deviceMemDesc->flags & ZE_DEVICE_MEM_ALLOC_FLAG_BIAS_UNCACHED) {
        unifiedMemoryProperties.allocationFlags.flags.locallyUncachedResource = 1;
    }

    if (lookupTable.rayTracingMemory == true) {
        auto &productHelper = neoDevice->getProductHelper();
        unifiedMemoryProperties.allocationFlags.flags.resource48Bit = productHelper.is48bResourceNeededForRayTracing();
        unifiedMemoryProperties.allocationFlags.allocFlags.rtAllocation = 1;
    }

    if (lookupTable.writeCombinedMemory) {
        unifiedMemoryProperties.allocationFlags.allocFlags.allocWriteCombined = 1;
    }

    unifiedMemoryProperties.ipcHandleTypeFlags = lookupTable.ipcHandleTypeFlags;
    unifiedMemoryProperties.makeDeviceBufferLockable = lookupTable.uncompressedHint && !unifiedMemoryProperties.allocationFlags.flags.shareable && isLockableMemoryRequiredForHostMapping(neoDevice);

    if (false == lookupTable.exportMemory && false == unifiedMemoryProperties.makeDeviceBufferLockable) {
        if (size <= NEO::PoolInfo::getMaxPoolableSize(neoDevice->getGfxCoreHelper())) {
            this->driverHandle->initDeviceUsmAllocPoolOnce();
            if (auto usmPtrFromPool = neoDevice->getDeviceUsmMemAllocPoolFacade().createUnifiedMemoryAllocation(size, unifiedMemoryProperties)) {
                *ptr = usmPtrFromPool;
                return ZE_RESULT_SUCCESS;
            }
        }
    }

    void *usmPtr =
        this->driverHandle->svmAllocsManager->createUnifiedMemoryAllocation(size, unifiedMemoryProperties);
    if (usmPtr == nullptr && this->driverHandle->releaseRecycledDeviceMemory(*neoDevice)) {
        usmPtr =
            this->driverHandle->svmAllocsManager->createUnifiedMemoryAllocation(size, unifiedMemoryProperties);
    }
    if (usmPtr == nullptr) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    ze_result_t ret{ZE_RESULT_SUCCESS};

    if (this->driverHandle->getMemoryManager()->isLocalOnlyAllocationMode()) {
        auto *allocData{this->driverHandle->svmAllocsManager->getSVMAlloc(usmPtr)};
        DEBUG_BREAK_IF(allocData == nullptr);
        auto *gpuAllocation{allocData->gpuAllocations.getDefaultGraphicsAllocation()};
        DEBUG_BREAK_IF(gpuAllocation == nullptr);

        if (allocData->memoryType == InternalMemoryType::deviceUnifiedMemory && gpuAllocation->storageInfo.localOnlyRequired) {
            ret = this->makeMemoryResident(hDevice, usmPtr, size);
        }
    }
    if (ret == ZE_RESULT_SUCCESS) {
        *ptr = usmPtr;
    } else {
        this->freeMem(usmPtr);
    }
    return ret;
}

ze_result_t Context::allocSharedMem(ze_device_handle_t hDevice,
                                    const ze_device_mem_alloc_desc_t *deviceMemDesc,
                                    const ze_host_mem_alloc_desc_t *hostMemDesc,
                                    size_t size,
                                    size_t alignment,
                                    void **ptr) {

    if (NEO::debugManager.flags.ForceExtendedUSMBufferSize.get() >= 1) {
        size += (MemoryConstants::pageSize * NEO::debugManager.flags.ForceExtendedUSMBufferSize.get());
    }

    auto device = Device::fromHandle(this->devices.begin()->second);
    if (hDevice != nullptr) {
        device = Device::fromHandle(hDevice);
    }
    auto neoDevice = device->getNEODevice();

    StructuresLookupTable lookupTable = {};

    lookupTable.relaxedSizeAllowed = NEO::debugManager.flags.AllowUnrestrictedSize.get();
    auto parseResult = prepareL0StructuresLookupTable(lookupTable, deviceMemDesc->pNext);

    if (parseResult != ZE_RESULT_SUCCESS) {
        return parseResult;
    }

    if (!isFabricAccessRequestSupported(lookupTable.ipcHandleTypeFlags, false)) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    ze_result_t checkResult = checkMemSizeLimit(device, size, lookupTable.relaxedSizeAllowed, ptr);
    if (checkResult != ZE_RESULT_SUCCESS) {
        return checkResult;
    }

    auto deviceBitfields = this->deviceBitfields;
    NEO::Device *unifiedMemoryPropertiesDevice = nullptr;
    if (hDevice) {
        device = Device::fromHandle(hDevice);
        if (isDeviceDefinedForThisContext(device) == false) {
            return ZE_RESULT_ERROR_DEVICE_LOST;
        }

        neoDevice = device->getNEODevice();
        auto rootDeviceIndex = neoDevice->getRootDeviceIndex();
        unifiedMemoryPropertiesDevice = neoDevice;
        deviceBitfields[rootDeviceIndex] = neoDevice->getDeviceBitfield();
    }

    NEO::UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory,
                                                         alignment,
                                                         this->rootDeviceIndices,
                                                         deviceBitfields);
    unifiedMemoryProperties.device = unifiedMemoryPropertiesDevice;

    if (deviceMemDesc->flags & ZE_DEVICE_MEM_ALLOC_FLAG_BIAS_UNCACHED) {
        unifiedMemoryProperties.allocationFlags.flags.locallyUncachedResource = 1;
    }

    if (deviceMemDesc->flags & ZE_DEVICE_MEM_ALLOC_FLAG_BIAS_INITIAL_PLACEMENT) {
        unifiedMemoryProperties.allocationFlags.allocFlags.usmInitialPlacementGpu = 1;
    }

    if (hostMemDesc->flags & ZE_HOST_MEM_ALLOC_FLAG_BIAS_INITIAL_PLACEMENT) {
        unifiedMemoryProperties.allocationFlags.allocFlags.usmInitialPlacementCpu = 1;
    }

    if (lookupTable.rayTracingMemory) {
        auto &productHelper = neoDevice->getProductHelper();
        unifiedMemoryProperties.allocationFlags.flags.resource48Bit = productHelper.is48bResourceNeededForRayTracing();
    }

    if (hostMemDesc->flags & ZEX_HOST_MEM_ALLOC_FLAG_USE_HOST_PTR) {
        const auto importRootDeviceIndices = unifiedMemoryProperties.device ? RootDeviceIndicesContainer{unifiedMemoryProperties.getRootDeviceIndex()} : unifiedMemoryProperties.rootDeviceIndices;
        if (!isHostPtrImportMappable(*ptr, size, importRootDeviceIndices)) {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        unifiedMemoryProperties.allocationFlags.hostptr = reinterpret_cast<uintptr_t>(*ptr);
    }

    auto usmPtr = this->driverHandle->svmAllocsManager->createSharedUnifiedMemoryAllocation(size,
                                                                                            unifiedMemoryProperties,
                                                                                            static_cast<void *>(neoDevice->getSpecializedDevice<L0::Device>()));
    if (usmPtr == nullptr) {
        if (driverHandle->svmAllocsManager->getNumClaimableDeferFreeAllocs() > 0) {
            this->driverHandle->svmAllocsManager->freeSVMAllocDeferImpl();
            usmPtr = this->driverHandle->svmAllocsManager->createSharedUnifiedMemoryAllocation(size,
                                                                                               unifiedMemoryProperties,
                                                                                               static_cast<void *>(neoDevice->getSpecializedDevice<L0::Device>()));
            if (usmPtr) {
                *ptr = usmPtr;
                return ZE_RESULT_SUCCESS;
            }
        }
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    *ptr = usmPtr;

    return ZE_RESULT_SUCCESS;
}

void Context::freePeerAllocations(const void *ptr, bool blocking, Device *device) {
    auto peerAllocationsOwner = device->getPeerAllocationsOwner();
    std::unique_lock<NEO::SpinLock> lock(peerAllocationsOwner->peerAllocations.mutex);

    auto iter = peerAllocationsOwner->peerAllocations.allocations.find(ptr);
    if (iter != peerAllocationsOwner->peerAllocations.allocations.end()) {
        auto peerAllocData = &iter->second;
        auto peerAlloc = peerAllocData->gpuAllocations.getDefaultGraphicsAllocation();
        auto peerPtr = reinterpret_cast<void *>(peerAlloc->getGpuAddress());
        if (peerAllocData->mappedAllocData) {
            const auto &gpuAllocations = peerAllocData->gpuAllocations;
            for (const auto &graphicsAllocation : gpuAllocations.getGraphicsAllocations()) {
                this->driverHandle->getMemoryManager()->freeGraphicsMemory(graphicsAllocation);
            }
            peerAllocationsOwner->peerAllocations.allocations.erase(iter);
        } else {
            peerAllocationsOwner->peerAllocations.allocations.erase(iter);
            lock.unlock();
            this->driverHandle->svmAllocsManager->freeSVMAlloc(peerPtr, blocking);
        }
    }

    for (auto &subDevice : device->subDevices) {
        if (subDevice->getPeerAllocationsOwner() != subDevice) {
            continue;
        }
        this->freePeerAllocations(ptr, blocking, subDevice);
    }
}

void Context::freePeerAllocationsFromAll(const void *ptr, bool blocking) {
    for (auto &pairDevice : this->devices) {
        this->freePeerAllocations(ptr, blocking, Device::fromHandle(pairDevice.second));
    }
}

NEO::UsmPoolLookupResult Context::getUsmPoolOwningPtr(const void *ptr, NEO::SvmAllocationData *svmData) {
    DEBUG_BREAK_IF(nullptr == svmData);

    return this->driverHandle->getUsmPoolOwningPtr(ptr, svmData);
}

bool Context::tryFreeViaPooling(const void *ptr, NEO::UsmMemAllocPool *usmPool, NEO::FreePolicyType policy) {
    if (usmPool) {
        [[maybe_unused]] const bool status = usmPool->freeAndTrim(ptr, policy);
        DEBUG_BREAK_IF(false == status);
        return true;
    }
    return false;
}

void Context::invokeMemFreeCallbacks(const void *ptr, NEO::SvmAllocationData &svmData, NEO::UsmMemAllocPool *usmPool) {
    std::vector<NEO::MemFreeCallback> callbacks;
    if (usmPool) {
        callbacks = usmPool->takeMemFreeCallbacks(ptr);
    } else {
        std::lock_guard<std::mutex> lock(this->driverHandle->svmAllocsManager->getMemFreeCallbacksMutex());
        callbacks = std::exchange(svmData.memFreeCallbacks, {});
    }
    // Callbacks run outside the lock, so one that registers again does not deadlock. A callback
    // must not free the memory being freed: the list is already empty, so the recursive free
    // would run to completion and the outer free would then free the allocation a second time.
    for (const auto &callback : callbacks) {
        callback.function(callback.userData);
    }
}

void Context::markAllocationIpcExported(NEO::GraphicsAllocation *alloc, NEO::SvmAllocationData *allocData) {
    if (allocData) {
        allocData->isExportedAllocation = true;
    }
    this->driverHandle->getMemoryManager()->registerIpcExportedAllocation(alloc);
}

template <typename ShouldEraseT>
void Context::eraseIpcHandleTrackingsIf(ShouldEraseT shouldErase) {
    auto lockIPC = this->driverHandle->lockIPCHandleMap();
    auto &ipcMap = this->driverHandle->getIPCHandleMap();
    for (auto ipcHandleIterator = ipcMap.begin(); ipcHandleIterator != ipcMap.end();) {
        if (shouldErase(ipcHandleIterator->first, *ipcHandleIterator->second)) {
            ipcHandleIterator = this->eraseIpcHandleTracking(ipcHandleIterator);
        } else {
            ipcHandleIterator++;
        }
    }
}

void Context::releaseIpcHandle(const void *ptr, const NEO::SvmAllocationData &allocData, NEO::UsmMemAllocPool *usmPool) {
    if (usmPool || !allocData.isExportedAllocation) {
        return;
    }
    const uint64_t addressForIpc = reinterpret_cast<uint64_t>(ptr);
    this->eraseIpcHandleTrackingsIf([addressForIpc](uint64_t, const IpcHandleTracking &tracking) { return tracking.ptr == addressForIpc; });
}

void Context::releaseIpcHandlesOfAllocation(const NEO::GraphicsAllocation *allocation) {
    std::lock_guard<std::mutex> lock(this->ipcRangeTransportMutex);
    std::vector<uint64_t> releasedHandles;
    this->eraseIpcHandleTrackingsIf([allocation, &releasedHandles](uint64_t handle, const IpcHandleTracking &tracking) {
        if (tracking.alloc != allocation) {
            return false;
        }
        releasedHandles.push_back(handle);
        return true;
    });
    for (auto &rangeTransport : this->ipcRangeTransports) {
        std::erase_if(rangeTransport.handleKeys, [&releasedHandles](uint64_t handleKey) {
            return std::find(releasedHandles.begin(), releasedHandles.end(), handleKey) != releasedHandles.end();
        });
    }
}

void Context::releasePooledIpcHandles(const void *poolPtr) {
    const uint64_t poolAddress = castToUint64(poolPtr);
    this->eraseIpcHandleTrackingsIf([poolAddress](uint64_t, const IpcHandleTracking &tracking) { return tracking.pooled && tracking.ptr == poolAddress; });
}

void Context::eraseSharedMakeResidentAllocations(const NEO::SvmAllocationData &svmData) {
    auto basePtr = addrToPtr(svmData.gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress());
    std::lock_guard<std::mutex> lock(this->driverHandle->sharedMakeResidentAllocationsLock);
    auto &allocations = this->driverHandle->sharedMakeResidentAllocations;
    allocations.erase(allocations.lower_bound(basePtr), allocations.lower_bound(ptrOffset(basePtr, svmData.size)));
}

void Context::freeSvmAllocation(void *ptr, NEO::SvmAllocationData *svmData, NEO::FreePolicyType policy) {
    auto svmAllocsManager = this->driverHandle->svmAllocsManager;
    if (svmAllocsManager->getNumClaimableDeferFreeAllocs() > 0) {
        svmAllocsManager->freeSVMAllocDeferImpl();
        svmData = svmAllocsManager->getSVMAlloc(ptr);
        if (nullptr == svmData) {
            return;
        }
    }
    if (svmAllocsManager->tryFreeViaReuseCache(ptr, *svmData, policy)) {
        return;
    }
    svmAllocsManager->freeSVMAllocImpl(ptr, policy, svmData);
}

ze_result_t Context::freeMem(const void *ptr) {
    return this->freeMem(ptr, NEO::FreePolicyType::none);
}

ze_result_t Context::freeMem(const void *ptr, NEO::FreePolicyType freePolicy) {
    auto allocData = this->driverHandle->svmAllocsManager->getSVMAlloc(ptr);
    if (allocData == nullptr) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto poolLookup = getUsmPoolOwningPtr(ptr, allocData);
    if (poolLookup.pool && false == poolLookup.isAllocatedInPool()) {
        // ptr is within usm pool address space but is not allocated
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    this->invokeMemFreeCallbacks(ptr, *allocData, poolLookup.pool);

    this->releaseIpcHandle(ptr, *allocData, poolLookup.pool);

    if (allocData->memoryType == InternalMemoryType::sharedUnifiedMemory) {
        this->eraseSharedMakeResidentAllocations(*allocData);
    }

    if (this->tryFreeViaPooling(ptr, poolLookup.pool, freePolicy)) {
        return ZE_RESULT_SUCCESS;
    }

    this->freeSvmAllocation(const_cast<void *>(ptr), allocData, freePolicy);

    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::freeMemExt(const ze_memory_free_ext_desc_t *pMemFreeDesc,
                                void *ptr) {
    if (pMemFreeDesc->freePolicy == ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_BLOCKING_FREE) {
        return this->freeMem(ptr, NEO::FreePolicyType::blocking);
    }
    if (pMemFreeDesc->freePolicy == ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE) {
        return this->freeMem(ptr, NEO::FreePolicyType::defer);
    }
    return this->freeMem(ptr, NEO::FreePolicyType::none);
}

ze_result_t Context::registerMemoryFreeCallback(zex_memory_free_callback_ext_desc_t *pfnCallbackDesc, void *ptr) {
    auto allocation = this->driverHandle->svmAllocsManager->getSVMAlloc(ptr);
    if (allocation == nullptr) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto *usmPool = getUsmPoolOwningPtr(ptr, allocation).pool;
    if (usmPool) {
        if (false == usmPool->addMemFreeCallback(ptr, {pfnCallbackDesc->pfnCallback, pfnCallbackDesc->pUserData})) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    } else {
        std::lock_guard<std::mutex> lock(this->driverHandle->svmAllocsManager->getMemFreeCallbacksMutex());
        allocation->memFreeCallbacks.push_back({pfnCallbackDesc->pfnCallback, pfnCallbackDesc->pUserData});
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::makeMemoryResident(ze_device_handle_t hDevice, void *ptr, size_t size) {
    Device *device = L0::Device::fromHandle(hDevice);
    NEO::Device *neoDevice = device->getNEODevice();
    auto allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(ptr);
    if (allocData) {
        if (auto poolLookup = getUsmPoolOwningPtr(ptr, allocData); poolLookup.pool) {
            if (false == poolLookup.isAllocatedInPool()) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }

            auto poolBase = addrToPtr(poolLookup.pool->getPoolAddress());
            auto poolAllocation = device->getDriverHandle()->resolveMemoryAllocation(device, poolBase, poolLookup.pool->getPoolSize(), true);
            if (poolAllocation == nullptr) {
                return device->getDriverHandle()->isPeerAccessRefused(device, poolBase, poolLookup.pool->getPoolSize()) ? ZE_RESULT_ERROR_UNSUPPORTED_FEATURE : ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
            auto result = poolLookup.pool->makeChunkResident(ptr, neoDevice, poolAllocation);
            return changeMemoryOperationStatusToL0ResultType(result);
        }
    }
    auto allocation = device->getDriverHandle()->resolveMemoryAllocation(device, ptr, size, true);
    if (allocation == nullptr) {
        return device->getDriverHandle()->isPeerAccessRefused(device, ptr, size) ? ZE_RESULT_ERROR_UNSUPPORTED_FEATURE : ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    if (allocation->isLockedMemory()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    NEO::MemoryOperationsHandler *memoryOperationsIface = neoDevice->getRootDeviceEnvironment().memoryOperationsInterface.get();
    auto success = memoryOperationsIface->makeResident(neoDevice, std::span<NEO::GraphicsAllocation *>(&allocation, 1), true, true);
    ze_result_t res = changeMemoryOperationStatusToL0ResultType(success);

    if (ZE_RESULT_SUCCESS == res) {
        if (allocData && allocData->memoryType == InternalMemoryType::sharedUnifiedMemory) {
            auto driverHandle = device->getDriverHandle();
            std::lock_guard<std::mutex> lock(driverHandle->sharedMakeResidentAllocationsLock);
            driverHandle->sharedMakeResidentAllocations.emplace(ptr, allocation);
        }
    }

    return res;
}

ze_result_t Context::evictMemory(ze_device_handle_t hDevice, void *ptr, size_t size) {
    Device *device = L0::Device::fromHandle(hDevice);
    NEO::Device *neoDevice = device->getNEODevice();
    if (auto allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(ptr); allocData) {
        if (auto poolLookup = getUsmPoolOwningPtr(ptr, allocData); poolLookup.pool) {
            auto result = poolLookup.pool->evictChunk(ptr, neoDevice);
            return changeMemoryOperationStatusToL0ResultType(result);
        }
    }
    auto allocation = device->getDriverHandle()->resolveMemoryAllocation(device, ptr, size, false);
    if (allocation == nullptr) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    {
        auto driverHandle = device->getDriverHandle();
        std::lock_guard<std::mutex> lock(driverHandle->sharedMakeResidentAllocationsLock);
        driverHandle->sharedMakeResidentAllocations.erase(ptr);
    }

    NEO::MemoryOperationsHandler *memoryOperationsIface = neoDevice->getRootDeviceEnvironment().memoryOperationsInterface.get();
    auto success = memoryOperationsIface->evict(neoDevice, *allocation);
    return changeMemoryOperationStatusToL0ResultType(success);
}

void *Context::getPooledImagePtr(Device *device, Image &image) {
    auto imagePtr = addrToPtr(image.getAllocation()->getGpuAddress() + image.getImageInfo().offset);
    auto allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(imagePtr);
    if (allocData && this->getUsmPoolOwningPtr(imagePtr, allocData).pool) {
        return imagePtr;
    }
    return nullptr;
}

ze_result_t Context::makeImageResident(ze_device_handle_t hDevice, ze_image_handle_t hImage) {
    auto image = Image::fromHandle(hImage);
    auto alloc = image->getAllocation();
    auto implicitArgsAlloc = image->getImplicitArgsAllocation();

    NEO::Device *neoDevice = L0::Device::fromHandle(hDevice)->getNEODevice();
    NEO::MemoryOperationsHandler *memoryOperationsIface = neoDevice->getRootDeviceEnvironment().memoryOperationsInterface.get();
    ze_result_t result = ZE_RESULT_SUCCESS;
    if (auto pooledImagePtr = this->getPooledImagePtr(L0::Device::fromHandle(hDevice), *image)) {
        result = this->makeMemoryResident(hDevice, pooledImagePtr, image->getImageInfo().size);
    } else {
        result = changeMemoryOperationStatusToL0ResultType(memoryOperationsIface->makeResident(neoDevice, std::span<NEO::GraphicsAllocation *>(&alloc, 1), true, true));
    }
    if (implicitArgsAlloc) {
        memoryOperationsIface->makeResident(neoDevice, std::span<NEO::GraphicsAllocation *>(&implicitArgsAlloc, 1), true, true);
    }
    return result;
}
ze_result_t Context::evictImage(ze_device_handle_t hDevice, ze_image_handle_t hImage) {
    auto image = Image::fromHandle(hImage);
    if (auto pooledImagePtr = this->getPooledImagePtr(L0::Device::fromHandle(hDevice), *image)) {
        return this->evictMemory(hDevice, pooledImagePtr, image->getImageInfo().size);
    }
    auto alloc = image->getAllocation();

    NEO::Device *neoDevice = L0::Device::fromHandle(hDevice)->getNEODevice();
    NEO::MemoryOperationsHandler *memoryOperationsIface = neoDevice->getRootDeviceEnvironment().memoryOperationsInterface.get();
    auto success = memoryOperationsIface->evict(neoDevice, *alloc);
    if (success == NEO::MemoryOperationsStatus::memoryNotFound) {
        return ZE_RESULT_SUCCESS;
    }
    return changeMemoryOperationStatusToL0ResultType(success);
}

ze_result_t Context::getMemAddressRange(const void *ptr,
                                        void **pBase,
                                        size_t *pSize) {
    NEO::SvmAllocationData *allocData = this->driverHandle->svmAllocsManager->getSVMAlloc(ptr);
    if (allocData) {
        auto poolLookup = getUsmPoolOwningPtr(ptr, allocData);
        if (poolLookup.pool) {
            if (false == poolLookup.isAllocatedInPool()) {
                // ptr is within usm pool address space but is not allocated
                return ZE_RESULT_ERROR_ADDRESS_NOT_FOUND;
            }
            if (pBase) {
                *pBase = poolLookup.pooledAllocationBasePtr;
            }

            if (pSize) {
                *pSize = poolLookup.pooledAllocationSize;
            }
        } else {
            NEO::GraphicsAllocation *alloc;
            alloc = allocData->gpuAllocations.getDefaultGraphicsAllocation();
            if (pBase) {
                uint64_t *allocBase = reinterpret_cast<uint64_t *>(pBase);
                *allocBase = alloc->getGpuAddress();
            }

            if (pSize) {
                *pSize = allocData->size;
            }
        }

        return ZE_RESULT_SUCCESS;
    }
    return ZE_RESULT_ERROR_ADDRESS_NOT_FOUND;
}

std::pair<NEO::GraphicsAllocation *, void *> Context::getMemHandlePtr(ze_device_handle_t hDevice, uint64_t handle, NEO::AllocationType allocationType, bool isHostIpcAllocation, unsigned int processId, ze_ipc_memory_flags_t flags, void *reservedHandleData, bool compressedMemory, bool isOpaqueHandle, uint64_t physicalOffset, int *reservedHandleImportError) {
    NEO::SvmAllocationData importedAllocData(Device::fromHandle(hDevice)->getRootDeviceIndex());
    auto imported = importMemHandle(hDevice, handle, allocationType, isHostIpcAllocation, processId, flags, reservedHandleData, compressedMemory, isOpaqueHandle, physicalOffset, importedAllocData);
    if (imported.first != nullptr) {
        this->driverHandle->getSvmAllocsManager()->insertSVMAllocAfterImport(importedAllocData);
    }
    if (reservedHandleImportError) {
        *reservedHandleImportError = importedAllocData.reservedHandleImportError;
    }
    return imported;
}

ze_result_t Context::closeIpcMemHandle(const void *ptr) {
    return this->freeMem(ptr);
}

void Context::registerIpcHandleWithServer(uint64_t handleId) {
    if (!isSocketHandleSharingSupported()) {
        return;
    }

    if (!driverHandle->initializeIpcSocketServer()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "Failed to initialize IPC socket server for handle %lu\n", handleId);
    } else if (!driverHandle->registerIpcHandleWithServer(handleId, static_cast<int>(handleId))) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "Failed to register handle %lu with IPC socket server\n", handleId);
    }
}

void Context::unregisterIpcHandleWithServer(uint64_t handleId) {
    if (!isSocketHandleSharingSupported()) {
        return;
    }

    driverHandle->unregisterIpcHandleWithServer(handleId);
}

ze_result_t Context::putIpcMemHandle(ze_ipc_mem_handle_t ipcHandle) {
    if (isIpcRangeHandle(ipcHandle)) {
        return putIpcRangeHandle(ipcHandle);
    }
    uint64_t handle = getIpcHandleKey(ipcHandle);
    auto lock = driverHandle->lockIPCHandleMap();
    closeIpcHandleTracking(handle);
    return ZE_RESULT_SUCCESS;
}

uint64_t Context::getIpcHandleKey(const ze_ipc_mem_handle_t &ipcHandle) const {
    uint64_t handle = 0;
    if (settings.useOpaqueHandle) {
        using IpcDataT = IpcOpaqueMemoryData;
        const IpcDataT &ipcData = *reinterpret_cast<const IpcDataT *>(ipcHandle.data);
        handle = ipcData.type == IpcHandleType::fdHandle
                     ? static_cast<uint64_t>(ipcData.handle.fd)
                     : ipcData.handle.reserved;
    } else {
        using IpcDataT = IpcMemoryData;
        const IpcDataT &ipcData = *reinterpret_cast<const IpcDataT *>(ipcHandle.data);
        handle = ipcData.handle;
    }
    return handle;
}

void Context::closeIpcHandleTracking(uint64_t handle) {
    auto &ipcMap = driverHandle->getIPCHandleMap();
    auto ipcIter = ipcMap.find(handle);
    if (ipcIter != ipcMap.end() && false == ipcIter->second->pooled) {
        IpcHandleTracking *trackIPC = ipcIter->second;
        trackIPC->refcnt -= 1;
        if (trackIPC->refcnt == 0) {
            this->eraseIpcHandleTracking(ipcIter);
        }
    }
}

std::map<uint64_t, IpcHandleTracking *>::iterator Context::eraseIpcHandleTracking(std::map<uint64_t, IpcHandleTracking *>::iterator ipcHandleIterator) {
    uint64_t handle = ipcHandleIterator->first;
    IpcHandleTracking *handleTracking = ipcHandleIterator->second;
    auto *memoryManager = this->driverHandle->getMemoryManager();
    if (handleTracking->hasReservedHandleData) {
        memoryManager->closeInternalHandleWithReservedData(handle, handleTracking->handleId, handleTracking->alloc, std::get<IpcOpaqueMemoryData>(handleTracking->handleData).reservedHandleData);
    } else {
        memoryManager->closeInternalHandle(handle, handleTracking->handleId, handleTracking->alloc);
    }
    if ((settings.useOpaqueHandle == OpaqueHandlingType::sockets) && settings.handleType == IpcHandleType::fdHandle) {
        this->driverHandle->unregisterIpcHandleWithServer(handle);
    }
    delete handleTracking;
    return this->driverHandle->getIPCHandleMap().erase(ipcHandleIterator);
}

void Context::trackIpcEventPoolHandle(uint64_t handle, NEO::GraphicsAllocation *alloc) {
    auto lock = driverHandle->lockIPCHandleMap();
    auto &ipcMap = driverHandle->getIPCHandleMap();
    auto ipcIter = ipcMap.find(handle);
    if (ipcIter != ipcMap.end()) {
        ipcIter->second->refcnt += 1;
    } else {
        IpcHandleTracking *handleTracking = new IpcHandleTracking;
        handleTracking->alloc = alloc;
        handleTracking->refcnt = 1;
        handleTracking->ptr = alloc ? alloc->getGpuAddress() : 0u;
        ipcMap.emplace(handle, handleTracking);
    }
}

void Context::releaseIpcEventPoolHandle(uint64_t handle) {
    auto lock = driverHandle->lockIPCHandleMap();
    auto &ipcMap = driverHandle->getIPCHandleMap();
    auto ipcIter = ipcMap.find(handle);
    if (ipcIter != ipcMap.end()) {
        IpcHandleTracking *trackIPC = ipcIter->second;
        trackIPC->refcnt -= 1;
        if (trackIPC->refcnt == 0) {
            this->eraseIpcHandleTracking(ipcIter);
        }
    }
}

void Context::releaseIpcEventPoolHandleOnDestroy(uint64_t handle, const NEO::GraphicsAllocation *allocation) {
    auto lock = driverHandle->lockIPCHandleMap();
    auto &ipcMap = driverHandle->getIPCHandleMap();
    auto ipcIter = ipcMap.find(handle);
    if (ipcIter != ipcMap.end() && ipcIter->second->alloc == allocation) {
        this->eraseIpcHandleTracking(ipcIter);
    }
}

ze_result_t Context::putIpcEventPoolHandle(ze_ipc_event_pool_handle_t ipcEventPoolHandle) {
    // getIpcHandle always writes IpcOpaqueEventPoolData, so parse it as such (see event.h).
    IpcOpaqueEventPoolData &ipcData = *reinterpret_cast<IpcOpaqueEventPoolData *>(ipcEventPoolHandle.data);
    this->releaseIpcEventPoolHandle(ipcData.handle.val);
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::getIpcHandleFromFd(uint64_t handle, ze_ipc_mem_handle_t *pIpcHandle) {
    std::map<uint64_t, IpcHandleTracking *>::iterator ipcHandleIterator;
    auto lock = driverHandle->lockIPCHandleMap();
    auto &ipcMap = driverHandle->getIPCHandleMap();
    auto ipcIter = ipcMap.find(handle);
    if (ipcIter != ipcMap.end()) {
        IpcHandleTracking *trackIPC = ipcIter->second;
        if (settings.useOpaqueHandle) {
            using IpcDataT = IpcOpaqueMemoryData;
            IpcDataT &ipcData = *reinterpret_cast<IpcDataT *>(pIpcHandle->data);
            const auto *trackedIpcData = std::get_if<IpcDataT>(&trackIPC->handleData);
            ipcData = trackedIpcData ? *trackedIpcData : IpcDataT{};
        } else {
            using IpcDataT = IpcMemoryData;
            IpcDataT &ipcData = *reinterpret_cast<IpcDataT *>(pIpcHandle->data);
            const auto *trackedIpcData = std::get_if<IpcDataT>(&trackIPC->handleData);
            ipcData = trackedIpcData ? *trackedIpcData : IpcDataT{};
        }
    } else {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::getFdFromIpcHandle(ze_ipc_mem_handle_t ipcHandle, uint64_t *pHandle) {
    uint64_t handle = 0;
    if (settings.useOpaqueHandle) {
        if (settings.handleType == IpcHandleType::fdHandle) {
            using IpcDataOpaqueT = IpcOpaqueMemoryData;
            IpcDataOpaqueT &ipcData = *reinterpret_cast<IpcDataOpaqueT *>(ipcHandle.data);
            handle = static_cast<uint64_t>(ipcData.handle.fd);
        } else {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    } else {
        using IpcDataT = IpcMemoryData;
        IpcDataT &ipcData = *reinterpret_cast<IpcDataT *>(ipcHandle.data);
        handle = ipcData.handle;
    }
    std::map<uint64_t, IpcHandleTracking *>::iterator ipcHandleIterator;
    auto lock = this->driverHandle->lockIPCHandleMap();
    ipcHandleIterator = this->driverHandle->getIPCHandleMap().find(handle);
    if (ipcHandleIterator != this->driverHandle->getIPCHandleMap().end()) {
        *pHandle = ipcHandleIterator->first;
    } else {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::getIpcMemHandlesImpl(const void *ptr,
                                          const void *pNext,
                                          uint32_t *numIpcHandles,
                                          ze_ipc_mem_handle_t *pIpcHandles) {

    if (pNext != nullptr) {
        auto *baseProperties = reinterpret_cast<const ze_base_properties_t *>(pNext);
        if (baseProperties->stype == ZE_STRUCTURE_TYPE_IPC_PHYS_MEM_HANDLE_RANGE_EXT_DESC) {
            return getIpcRangeHandle(ptr, reinterpret_cast<const ze_ipc_phys_mem_handle_range_ext_desc_t *>(pNext), pIpcHandles);
        }
    }

    NEO::UsmMemAllocPool *usmPool = nullptr;
    InternalMemoryType type = InternalMemoryType::notSpecified;
    NEO::GraphicsAllocation *alloc = nullptr;
    bool fabricAccessibleHandle = false;
    bool allocSupportsIpc = false;
    uint64_t allocationBaseAddress = castToUint64(ptr);

    NEO::SvmAllocationData *allocData = this->driverHandle->svmAllocsManager->getSVMAlloc(ptr);
    if (!allocData) {
        auto lock = this->driverHandle->getMemoryManager()->lockPhysicalMemoryAllocationMap();
        auto it = this->driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().find(const_cast<void *>(ptr));
        if (it == this->driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().end()) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        NEO::PhysicalMemoryAllocation *allocationNode = it->second;
        alloc = allocationNode->allocation;
        type = getPhysicalMemoryType(*alloc);
        fabricAccessibleHandle = allocationNode->ipcHandleTypeFlags & ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE;
        allocSupportsIpc = allocationNode->ipcHandleTypeFlags != 0;
    } else {
        type = allocData->memoryType;

        auto poolLookup = getUsmPoolOwningPtr(ptr, allocData);

        if (poolLookup.pool && false == poolLookup.isAllocatedInPool()) {
            // ptr is within usm pool address space but is not allocated
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        usmPool = poolLookup.pool;
        alloc = allocData->gpuAllocations.getDefaultGraphicsAllocation();
        allocationBaseAddress = usmPool ? castToUint64(poolLookup.pooledAllocationBasePtr) : alloc->getGpuAddress();
        fabricAccessibleHandle = allocData->ipcHandleTypeFlags & ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE;
        allocSupportsIpc = allocData->ipcHandleTypeFlags != 0;
    }

    if (!allocSupportsIpc && !settings.enableIpcHandleSharingByDefault) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    auto memoryManager = this->driverHandle->getMemoryManager();

    auto rootDeviceEnv = memoryManager->peekExecutionEnvironment().rootDeviceEnvironments[alloc->getRootDeviceIndex()].get();
    auto &l0GfxCoreHelper = rootDeviceEnv->getHelper<L0GfxCoreHelper>();
    l0GfxCoreHelper.p2pDecompressBufferIfRequired(alloc, this->getDriverHandle());

    if (numIpcHandles) {
        uint32_t numHandles = alloc->getNumHandles();
        if (*numIpcHandles == 0 || *numIpcHandles > numHandles) {
            *numIpcHandles = numHandles;
        }
    }

    if (pIpcHandles == nullptr) {
        return ZE_RESULT_SUCCESS;
    }

    uint64_t physicalOffset = allocData ? allocData->mappedPhysicalOffset : 0u;
    uint8_t ipcType = static_cast<uint8_t>(getIpcMemoryType(type, physicalOffset));

    if (pNext) {
        auto *extendedProperties = reinterpret_cast<const ze_base_properties_t *>(pNext);
        if (extendedProperties->stype != ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        auto *ipcHandleTypeDesc = reinterpret_cast<const ze_ipc_mem_handle_type_ext_desc_t *>(pNext);
        const bool isDeviceMemory = type == InternalMemoryType::deviceUnifiedMemory || type == InternalMemoryType::reservedDeviceMemory;
        if (!isFabricAccessRequestSupported(ipcHandleTypeDesc->typeFlags, isDeviceMemory)) {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        if (ipcHandleTypeDesc->typeFlags & ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE) {
            fabricAccessibleHandle = true;
        }
    }

    uint32_t loopCount = numIpcHandles ? *numIpcHandles : 1u;
    for (uint32_t i = 0u; i < loopCount; i++) {
        uint8_t reservedHandleDataStorage[sizeof(IpcOpaqueMemoryData::reservedHandleData)] = {0};
        void *reservedHandleData = fabricAccessibleHandle ? reservedHandleDataStorage : nullptr;
        const IpcHandleExportData exportData{
            .alloc = alloc,
            .handleId = i,
            .ptrAddress = allocationBaseAddress,
            .memoryType = ipcType,
            .usmPool = usmPool,
            .reservedHandleData = reservedHandleData,
            .physicalOffset = physicalOffset};
        auto result = this->exportIpcHandle(exportData, allocData, pIpcHandles[i]);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
    }
    return ZE_RESULT_SUCCESS;
}

uint64_t IpcOpaqueMemoryData::computeCacheID() const noexcept {
    // Copy values to avoid misaligned reference binding due to #pragma pack(1)
    uint64_t poolOffsetCopy = poolOffset;

    return Context::computeIpcCacheId(normalizeIPCHandle(*this), poolOffsetCopy, static_cast<uint32_t>(processId), static_cast<uint8_t>(type), memoryType);
}

uint64_t Context::computeIpcCacheId(uint64_t handle, uint64_t poolOffset, uint32_t processId, uint8_t handleType, uint8_t memoryType) {
    uint64_t hash = 0;

    ipcHashCombine(hash, handle);
    ipcHashCombine(hash, poolOffset);
    ipcHashCombine(hash, processId);
    ipcHashCombine(hash, handleType);
    ipcHashCombine(hash, memoryType);

    return hash;
}

ze_result_t Context::getIpcMemHandle(const void *ptr,
                                     void *pNext,
                                     ze_ipc_mem_handle_t *pIpcHandle) {
    return getIpcMemHandlesImpl(ptr, pNext, nullptr, pIpcHandle);
}

ze_result_t Context::getIpcMemHandles(const void *ptr,
                                      uint32_t *numIpcHandles,
                                      ze_ipc_mem_handle_t *pIpcHandles) {
    DEBUG_BREAK_IF(numIpcHandles == nullptr);
    return getIpcMemHandlesImpl(ptr, nullptr, numIpcHandles, pIpcHandles);
}

ze_result_t Context::openIpcMemHandle(ze_device_handle_t hDevice,
                                      const ze_ipc_mem_handle_t &pIpcHandle,
                                      ze_ipc_memory_flags_t flags,
                                      void **ptr) {
    uint64_t handle;
    uint8_t type;
    unsigned int processId;
    uint64_t poolOffset;
    bool compressedMemory = false;
    void *reservedHandleData = nullptr;

    if (isIpcRangeHandle(pIpcHandle)) {
        return openIpcRangeHandle(hDevice, pIpcHandle, flags, ptr);
    }

    bool isOpaqueHandle = false;
    getDataFromIpcHandle(hDevice, pIpcHandle, handle, type, processId, poolOffset, reservedHandleData, compressedMemory, isOpaqueHandle);

    NEO::AllocationType allocationType = NEO::AllocationType::unknown;
    uint64_t physicalOffset = 0;
    bool applyVaOffset = true;
    if (type == static_cast<uint8_t>(InternalIpcMemoryType::deviceUnifiedMemory)) {
        allocationType = NEO::AllocationType::buffer;
    } else if (type == static_cast<uint8_t>(InternalIpcMemoryType::hostUnifiedMemory)) {
        allocationType = NEO::AllocationType::bufferHostMemory;
    } else if (type == static_cast<uint8_t>(InternalIpcMemoryType::reservedDeviceMemory)) {
        allocationType = NEO::AllocationType::buffer;
        physicalOffset = poolOffset;
        applyVaOffset = false;
    } else if (type == static_cast<uint8_t>(InternalIpcMemoryType::reservedHostMemory)) {
        // Reserved host memory imports the whole shared object mapped contiguously, with the
        // GPU virtual address equal to the CPU virtual address. The exporter's physical offset
        // therefore resolves to a plain VA offset on the returned pointer (as with pooled host
        // memory) - unlike reserved device memory, it does not need a bind-time physical offset.
        allocationType = NEO::AllocationType::bufferHostMemory;
    } else {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    int reservedHandleImportError = 0;
    *ptr = getMemHandlePtr(hDevice,
                           handle,
                           allocationType,
                           allocationType == NEO::AllocationType::bufferHostMemory,
                           processId,
                           flags,
                           reservedHandleData,
                           compressedMemory,
                           isOpaqueHandle,
                           physicalOffset,
                           &reservedHandleImportError)
               .second;
    if (nullptr == *ptr) {
        return getErrorCodeForFabricError(reservedHandleImportError, ZE_RESULT_ERROR_INVALID_ARGUMENT);
    }

    if (applyVaOffset) {
        *ptr = ptrOffset(*ptr, poolOffset);
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::openIpcMemHandles(ze_device_handle_t hDevice,
                                       uint32_t numIpcHandles,
                                       ze_ipc_mem_handle_t *pIpcHandles,
                                       ze_ipc_memory_flags_t flags,
                                       void **pptr) {
    std::vector<NEO::osHandle> handles;
    handles.reserve(numIpcHandles);

    uint64_t poolOffset = 0u;
    for (uint32_t i = 0; i < numIpcHandles; i++) {
        uint64_t handle;
        uint8_t type;
        unsigned int processId;
        bool compressedMemory = false;
        bool isOpaqueHandle = false;
        void *reservedHandleData = nullptr;
        getDataFromIpcHandle(hDevice, pIpcHandles[i], handle, type, processId, poolOffset, reservedHandleData, compressedMemory, isOpaqueHandle);

        if (type != static_cast<uint8_t>(InternalIpcMemoryType::deviceUnifiedMemory)) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        handles.push_back(static_cast<NEO::osHandle>(handle));
    }

    auto device = Device::fromHandle(hDevice);
    auto neoDevice = device->getNEODevice();
    if (device->isImplicitScalingCapable()) {
        neoDevice = device->getNEODevice()->getRootDevice();
    }
    NEO::SvmAllocationData allocDataInternal(neoDevice->getRootDeviceIndex());
    *pptr = this->driverHandle->importFdHandles(neoDevice, flags, handles, nullptr, nullptr, allocDataInternal, false, {});
    if (nullptr == *pptr) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    this->driverHandle->getSvmAllocsManager()->insertSVMAlloc(allocDataInternal);

    *pptr = ptrOffset(*pptr, poolOffset);

    return ZE_RESULT_SUCCESS;
}

bool Context::isIpcRangeHandle(const ze_ipc_mem_handle_t &ipcHandle) const {
    if (!settings.useOpaqueHandle) {
        return false;
    }
    IpcOpaqueMemoryData opaqueData{};
    std::memcpy(&opaqueData, ipcHandle.data, sizeof(opaqueData));
    const bool validHandleType = (opaqueData.type == IpcHandleType::fdHandle) || (opaqueData.type == IpcHandleType::ntHandle);
    return validHandleType && (opaqueData.memoryType == static_cast<uint8_t>(InternalIpcMemoryType::ipcRangeTransport));
}

bool Context::isFabricAccessRequestSupported(uint32_t ipcHandleTypeFlags, bool isDeviceMemory) const {
    return (ipcHandleTypeFlags & ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE) == 0 || (settings.fabricAccessSupported && isDeviceMemory);
}

ze_result_t Context::exportIpcHandle(IpcHandleExportData exportData, NEO::SvmAllocationData *allocData, ze_ipc_mem_handle_t &ipcHandle) {
    const bool useOpaqueFormat = this->settings.useOpaqueHandle != OpaqueHandlingType::none;
    if (!useOpaqueFormat) {
        exportData.reservedHandleData = nullptr;
    }
    // A non-null reservedHandleData requests fabric (cross-OS) handle data; createInternalHandle fills it
    // and setIPCHandleData stores it in the handle so it can be imported on another OS.
    int ret = exportData.alloc->createInternalHandle(this->driverHandle->getMemoryManager(), exportData.handleId, exportData.handle, exportData.reservedHandleData);
    if (ret < 0) {
        if (exportData.reservedHandleData && this->driverHandle->getMemoryManager()->isReservedHandleDataExportUnsupported(exportData.alloc->getRootDeviceIndex())) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                         "zeMemGetIpcHandleWithProperties: ZE_RESULT_ERROR_UNSUPPORTED_FEATURE - fabric accessible IPC handle requested but fabric access is not supported\n");
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        return getErrorCodeForFabricError(ret, ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY);
    }
    this->markAllocationIpcExported(exportData.alloc, allocData);
    if (exportData.usmPool) {
        exportData.usmPool->markChunkExported(addrToPtr(exportData.ptrAddress));
    }

    std::memset(ipcHandle.data, 0, sizeof(ipcHandle.data));
    auto writeIpcHandle = [&](auto ipcData) {
        this->setIPCHandleData(exportData, ipcData);
        std::memcpy(ipcHandle.data, &ipcData, sizeof(ipcData));
    };
    if (useOpaqueFormat) {
        writeIpcHandle(IpcOpaqueMemoryData{});
    } else {
        writeIpcHandle(IpcMemoryData{});
    }
    return ZE_RESULT_SUCCESS;
}

bool Context::tryReuseIpcRangeExport(const void *ptr, size_t size, bool fabricAccessible, const std::vector<IpcRangeChunkCacheKey> &chunks, ze_ipc_mem_handle_t *pIpcHandle) {
    std::lock_guard<std::mutex> rangeLock(this->ipcRangeTransportMutex);
    auto ipcLock = this->driverHandle->lockIPCHandleMap();
    auto &ipcMap = this->driverHandle->getIPCHandleMap();
    for (auto &entry : this->ipcRangeTransports) {
        if (entry.baseAddress != ptr || entry.rangeSize != size || entry.fabricAccessible != fabricAccessible ||
            entry.chunkCacheKeys != chunks || entry.handleKeys.size() != chunks.size()) {
            continue;
        }

        auto transportIt = ipcMap.find(entry.transportHandleKey);
        if (transportIt == ipcMap.end() || transportIt->second->ptr != castToUint64(entry.transportPtr)) {
            continue;
        }
        std::vector<IpcHandleTracking *> chunkTrackings;
        chunkTrackings.reserve(entry.handleKeys.size());
        for (size_t i = 0; i < entry.handleKeys.size(); ++i) {
            auto handleIt = ipcMap.find(entry.handleKeys[i]);
            if (handleIt == ipcMap.end() || handleIt->second->alloc != chunks[i].alloc) {
                break;
            }
            chunkTrackings.push_back(handleIt->second);
        }
        if (chunkTrackings.size() != entry.handleKeys.size()) {
            continue;
        }

        ++transportIt->second->refcnt;
        for (auto *tracking : chunkTrackings) {
            ++tracking->refcnt;
        }
        ++entry.refCount;
        *pIpcHandle = entry.ipcHandle;
        return true;
    }
    return false;
}

ze_result_t Context::getIpcRangeHandle(const void *ptr,
                                       const ze_ipc_phys_mem_handle_range_ext_desc_t *desc,
                                       ze_ipc_mem_handle_t *pIpcHandle) {
    if (pIpcHandle == nullptr || desc == nullptr) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    if (ptr == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_INVALID_NULL_POINTER - ptr is null\n");
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }
    if (desc->size == 0) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_INVALID_SIZE - range size is 0\n");
        return ZE_RESULT_ERROR_INVALID_SIZE;
    }

    // Range IPC is supported only on the opaque IPC handle path; legacy handle data is not supported.
    if (!settings.useOpaqueHandle) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    const uint32_t maxHandleCount = getMaxIpcRangeHandleCount();
    if (maxHandleCount == 0u) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto memoryManager = this->driverHandle->getMemoryManager();
    std::vector<ze_ipc_mem_handle_t> handles;
    std::vector<uint64_t> handleKeys;

    const uint64_t rangeStart = reinterpret_cast<uint64_t>(ptr);
    const uint64_t rangeEnd = rangeStart + desc->size;

    // Snapshot the contiguous mapped allocations of the range while holding the reservation-map
    // lock, then perform the fd export (createInternalHandle ioctl) outside the lock to avoid
    // holding a global lock across ioctls and any lock-order inversion with the memory manager mutex.
    std::vector<IpcRangeChunkCacheKey> chunkAllocations;
    bool reservationFound = false;
    {
        auto lock = memoryManager->lockVirtualMemoryReservationMap();
        auto &reservationMap = memoryManager->getVirtualMemoryReservationMap();

        // ptr need not be the reservation base; locate the reservation whose virtual address
        // range contains ptr.
        NEO::VirtualMemoryReservation *reservation = nullptr;
        auto it = reservationMap.lower_bound(const_cast<void *>(ptr));
        if (it != reservationMap.end() && reinterpret_cast<uint64_t>(it->first) == rangeStart) {
            reservation = it->second;
        } else if (it != reservationMap.begin()) {
            auto prev = std::prev(it);
            // lower_bound guarantees prev's base is below rangeStart, so only the end needs checking.
            const uint64_t prevEnd = reinterpret_cast<uint64_t>(prev->first) + prev->second->virtualAddressRange.size;
            if (rangeStart < prevEnd) {
                reservation = prev->second;
            }
        }

        if (reservation != nullptr) {
            reservationFound = true;
            uint64_t expectedNext = rangeStart;

            for (auto &mappedPair : reservation->mappedAllocations) {
                NEO::MemoryMappedRange *range = mappedPair.second;
                const uint64_t mappedStart = reinterpret_cast<uint64_t>(range->ptr);
                const uint64_t mappedEnd = mappedStart + range->size;
                if (mappedStart >= rangeEnd) {
                    break;
                }
                if (mappedEnd <= rangeStart) {
                    continue;
                }
                // A mapping that starts past the next expected address leaves a hole in the range.
                if (mappedStart > expectedNext) {
                    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                                 "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_ADDRESS_NOT_FOUND - hole in range [0x%llx, 0x%llx): expected mapping at 0x%llx but next mapping starts at 0x%llx\n",
                                 static_cast<unsigned long long>(rangeStart), static_cast<unsigned long long>(rangeEnd),
                                 static_cast<unsigned long long>(expectedNext), static_cast<unsigned long long>(mappedStart));
                    return ZE_RESULT_ERROR_ADDRESS_NOT_FOUND;
                }
                NEO::GraphicsAllocation *alloc = range->mappedAllocation.allocation;
                if (alloc == nullptr) {
                    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                                 "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_ADDRESS_NOT_FOUND - mapping at 0x%llx has no backing graphics allocation\n",
                                 static_cast<unsigned long long>(mappedStart));
                    return ZE_RESULT_ERROR_ADDRESS_NOT_FOUND;
                }
                const bool isHost = (alloc->getAllocationType() == NEO::AllocationType::bufferHostMemory);
                chunkAllocations.push_back({alloc, mappedStart, range->mappedPhysicalOffset, isHost});
                expectedNext = mappedEnd;
            }

            if (expectedNext < rangeEnd) {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                             "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_ADDRESS_NOT_FOUND - range [0x%llx, 0x%llx) not fully mapped: coverage ends at 0x%llx\n",
                             static_cast<unsigned long long>(rangeStart), static_cast<unsigned long long>(rangeEnd),
                             static_cast<unsigned long long>(expectedNext));
                return ZE_RESULT_ERROR_ADDRESS_NOT_FOUND;
            }
        }
    }

    const ze_ipc_mem_handle_type_ext_desc_t *handleTypeDesc = nullptr;
    for (auto extDesc = reinterpret_cast<const ze_base_desc_t *>(desc->pNext); extDesc != nullptr && handleTypeDesc == nullptr;
         extDesc = reinterpret_cast<const ze_base_desc_t *>(extDesc->pNext)) {
        if (extDesc->stype == ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC) {
            handleTypeDesc = reinterpret_cast<const ze_ipc_mem_handle_type_ext_desc_t *>(extDesc);
        }
    }
    const uint32_t typeFlags = handleTypeDesc ? handleTypeDesc->typeFlags : 0u;

    if (!reservationFound) {
        // ptr is not part of a virtual-memory reservation. When it is a normal allocation and the
        // requested range fits within that allocation, export it through the regular single-handle
        // IPC path instead of treating it as a range. Only a size exceeding the allocation is invalid.
        NEO::SvmAllocationData *allocData = this->driverHandle->svmAllocsManager->getSVMAlloc(ptr);
        size_t effectiveAllocSize = 0u;
        if (allocData != nullptr) {
            // Bound against the pooled sub-allocation, not the whole USM pool, so an oversized request is
            // rejected instead of exporting past ptr's allocation (matches getMemAddressRange).
            auto usmPoolLookup = getUsmPoolOwningPtr(ptr, allocData);
            effectiveAllocSize = usmPoolLookup.pool ? usmPoolLookup.pooledAllocationSize : allocData->size;
        }
        if (allocData != nullptr && desc->size <= effectiveAllocSize) {
            return getIpcMemHandlesImpl(ptr, handleTypeDesc, nullptr, pIpcHandle);
        }
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_INVALID_ARGUMENT - ptr 0x%llx is not a virtual-memory reservation and requested size exceeds the allocation (svmAlloc=%p allocSize=%zu requestedSize=%zu)\n",
                     static_cast<unsigned long long>(rangeStart), static_cast<void *>(allocData),
                     effectiveAllocSize, desc->size);
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (chunkAllocations.empty()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_ADDRESS_NOT_FOUND - no mapped chunks found within range [0x%llx, 0x%llx)\n",
                     static_cast<unsigned long long>(rangeStart), static_cast<unsigned long long>(rangeEnd));
        return ZE_RESULT_ERROR_ADDRESS_NOT_FOUND;
    }

    // A range must be homogeneous: a host/device mix cannot merge into one contiguous allocation.
    const bool rangeIsHost = chunkAllocations.front().isHost;
    for (auto &chunk : chunkAllocations) {
        if (chunk.isHost != rangeIsHost) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                         "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_INVALID_ARGUMENT - range mixes host and device reserved memory\n");
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    }

    if (!isFabricAccessRequestSupported(typeFlags, !rangeIsHost)) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_UNSUPPORTED_FEATURE - fabric accessible handle is not supported for this range\n");
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    const bool fabricAccessible = (typeFlags & ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE) != 0;

    if (tryReuseIpcRangeExport(ptr, desc->size, fabricAccessible, chunkAllocations, pIpcHandle)) {
        return ZE_RESULT_SUCCESS;
    }

    // Each chunk consumes an OS Handle on export/import, so reject a range that exceeds max handle count.
    if (chunkAllocations.size() > maxHandleCount) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_UNSUPPORTED_SIZE - %zu handles exceeds the maximum of %u\n",
                     chunkAllocations.size(), maxHandleCount);
        return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
    }

    const size_t transportSize = sizeof(IpcRangeTransportHeader) + chunkAllocations.size() * sizeof(ze_ipc_mem_handle_t);
    handles.reserve(chunkAllocations.size());
    handleKeys.reserve(chunkAllocations.size());
    for (auto &chunk : chunkAllocations) {
        // A non-zero physical offset selects the reserved type so setIPCHandleData stores it in poolOffset.
        uint8_t ipcType;
        if (chunk.isHost) {
            ipcType = static_cast<uint8_t>(chunk.physicalOffset != 0 ? InternalIpcMemoryType::reservedHostMemory : InternalIpcMemoryType::hostUnifiedMemory);
        } else {
            ipcType = static_cast<uint8_t>(chunk.physicalOffset != 0 ? InternalIpcMemoryType::reservedDeviceMemory : InternalIpcMemoryType::deviceUnifiedMemory);
        }
        uint8_t reservedHandleDataStorage[sizeof(IpcOpaqueMemoryData::reservedHandleData)] = {0};
        void *reservedHandleData = fabricAccessible ? reservedHandleDataStorage : nullptr;
        ze_ipc_mem_handle_t ipcHandle = {};
        const IpcHandleExportData chunkExportData{
            .alloc = chunk.alloc,
            .ptrAddress = chunk.mappedStart,
            .memoryType = ipcType,
            .reservedHandleData = reservedHandleData,
            .physicalOffset = chunk.physicalOffset};
        auto result = this->exportIpcHandle(chunkExportData, nullptr, ipcHandle);
        if (result != ZE_RESULT_SUCCESS) {
            releaseIpcRangeChunkHandles(handleKeys);
            return result;
        }
        handles.push_back(ipcHandle);
        handleKeys.push_back(getIpcHandleKey(ipcHandle));
    }

    // The transport host buffer carries the header + per-chunk handles and is itself exported as the
    // returned range handle. shareable is deliberately left unset: it routes the allocation through the
    // KMD path (MemoryPool::systemCpuInaccessible, cpuPtr == nullptr), which defeats the CPU access the
    // exporter needs to write the blob and the importer to read it back.
    NEO::UnifiedMemoryProperties transportProperties(InternalMemoryType::hostUnifiedMemory,
                                                     MemoryConstants::pageSize,
                                                     this->rootDeviceIndices,
                                                     this->deviceBitfields);
    void *transportPtr = this->driverHandle->svmAllocsManager->createHostUnifiedMemoryAllocation(transportSize, transportProperties);
    if (transportPtr == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "zeMemGetIpcHandleWithProperties(range): ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY - failed to allocate %zu bytes of host transport memory to store %zu range IPC handles\n",
                     transportSize, handles.size());
        releaseIpcRangeChunkHandles(handleKeys);
        return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
    }

    auto transportSvmData = this->driverHandle->svmAllocsManager->getSVMAlloc(transportPtr);
    auto transportAlloc = transportSvmData ? transportSvmData->gpuAllocations.getDefaultGraphicsAllocation() : nullptr;
    if (transportAlloc == nullptr) {
        this->freeMem(transportPtr);
        releaseIpcRangeChunkHandles(handleKeys);
        return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
    }

    uint8_t transportReservedHandleData[sizeof(IpcOpaqueMemoryData::reservedHandleData)] = {0};
    const IpcHandleExportData transportExportData{
        .alloc = transportAlloc,
        .ptrAddress = reinterpret_cast<uint64_t>(transportPtr),
        .memoryType = static_cast<uint8_t>(InternalIpcMemoryType::hostUnifiedMemory),
        .reservedHandleData = fabricAccessible ? transportReservedHandleData : nullptr};
    auto result = this->exportIpcHandle(transportExportData, transportSvmData, *pIpcHandle);
    if (result != ZE_RESULT_SUCCESS) {
        this->freeMem(transportPtr);
        releaseIpcRangeChunkHandles(handleKeys);
        return result;
    }
    // Stamp the discriminator read back by isIpcRangeHandle. The real host-vs-device merge path is
    // carried in the header (rangeIsHost), so this byte is free to mark the handle as a range transport.
    reinterpret_cast<IpcOpaqueMemoryData *>(pIpcHandle->data)->memoryType = static_cast<uint8_t>(InternalIpcMemoryType::ipcRangeTransport);

    IpcRangeTransportHeader header{};
    header.magic = ipcRangeHandleMagic;
    header.version = ipcRangeTransportVersion;
    header.numHandles = static_cast<uint32_t>(handles.size());
    // First chunk is exported whole; carry the delta from its base to ptr so an interior ptr resolves correctly.
    header.leadingOffset = rangeStart - chunkAllocations.front().mappedStart;
    header.rangeIsHost = rangeIsHost ? 1u : 0u;

    auto transportBase = reinterpret_cast<uint8_t *>(transportPtr);
    std::memcpy(transportBase, &header, sizeof(header));
    std::memcpy(transportBase + sizeof(header), handles.data(), handles.size() * sizeof(ze_ipc_mem_handle_t));

    {
        std::lock_guard<std::mutex> lock(this->ipcRangeTransportMutex);
        IpcRangeTransportEntry entry;
        entry.baseAddress = ptr;
        entry.rangeSize = desc->size;
        entry.fabricAccessible = fabricAccessible;
        entry.transportPtr = transportPtr;
        entry.transportHandleKey = getIpcHandleKey(*pIpcHandle);
        entry.ipcHandle = *pIpcHandle;
        entry.chunkCacheKeys = std::move(chunkAllocations);
        entry.handleKeys = std::move(handleKeys);
        this->ipcRangeTransports.push_back(std::move(entry));
        this->ipcRangeTransportsPresent.store(true, std::memory_order_release);
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::openIpcRangeHandle(ze_device_handle_t hDevice,
                                        const ze_ipc_mem_handle_t &ipcHandle,
                                        ze_ipc_memory_flags_t flags,
                                        void **pptr) {
    if (pptr == nullptr) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    // Range IPC is supported only on the opaque IPC handle path; legacy handle data is not supported.
    if (!settings.useOpaqueHandle) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    if (getMaxIpcRangeHandleCount() == 0u) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    // The range handle is the transport buffer's opaque IPC handle. Import that single shareable host
    // allocation through the normal path, read the header + per-chunk handles out of its bytes, then
    // release it - the transport carries no user data of its own.
    uint64_t transportHandle = 0;
    uint8_t transportType = 0;
    unsigned int transportProcessId = 0;
    uint64_t transportPoolOffset = 0;
    bool transportCompressed = false;
    bool transportIsOpaque = false;
    void *transportReservedHandleData = nullptr;
    getDataFromIpcHandle(hDevice, ipcHandle, transportHandle, transportType, transportProcessId, transportPoolOffset, transportReservedHandleData, transportCompressed, transportIsOpaque);

    auto memoryManager = this->driverHandle->getMemoryManager();
    NEO::SvmAllocationData transportAllocData(Device::fromHandle(hDevice)->getRootDeviceIndex());
    auto transportImport = importMemHandle(hDevice,
                                           transportHandle,
                                           NEO::AllocationType::bufferHostMemory,
                                           true,
                                           transportProcessId,
                                           flags,
                                           transportReservedHandleData,
                                           transportCompressed,
                                           transportIsOpaque,
                                           0u,
                                           transportAllocData);
    auto transportAllocation = NEO::makeUniqueGraphicsAllocation(memoryManager, transportImport.first);
    void *transportPtr = transportImport.second;
    if (transportPtr == nullptr || transportAllocation == nullptr) {
        return getErrorCodeForFabricError(transportAllocData.reservedHandleImportError, ZE_RESULT_ERROR_INVALID_ARGUMENT);
    }

    IpcRangeTransportHeader header{};
    std::memcpy(&header, transportPtr, sizeof(header));
    if (header.magic != ipcRangeHandleMagic || header.version != ipcRangeTransportVersion || header.numHandles == 0) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    // numHandles is peer-controlled; reject a header claiming more handles than the imported transport holds.
    const uint64_t requiredTransportSize = sizeof(IpcRangeTransportHeader) + static_cast<uint64_t>(header.numHandles) * sizeof(ze_ipc_mem_handle_t);
    if (requiredTransportSize > transportAllocation->getUnderlyingBufferSize()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    const bool rangeIsHost = (header.rangeIsHost != 0);

    std::vector<ze_ipc_mem_handle_t> ipcHandles(header.numHandles);
    std::memcpy(ipcHandles.data(), reinterpret_cast<uint8_t *>(transportPtr) + sizeof(header), header.numHandles * sizeof(ze_ipc_mem_handle_t));

    transportAllocation.reset();

    auto device = Device::fromHandle(hDevice);
    auto neoDevice = device->getNEODevice();
    if (device->isImplicitScalingCapable()) {
        neoDevice = device->getNEODevice()->getRootDevice();
    }

    std::vector<NEO::osHandle> handles;
    handles.reserve(header.numHandles);
    // importOpaqueHandleWithFallback creates a fresh per-chunk handle (on Linux a new fd plus an import-cache
    // entry). If a later chunk is rejected or the merged allocation fails to build, chunks 0..i-1 already
    // imported here would leak because no allocation ever takes ownership of them. Track {importHandle, cacheID}
    // per chunk and release them on every failure exit - the import-side counterpart of releaseIpcRangeChunkHandles.
    std::vector<std::pair<uint64_t, uint64_t>> importedChunks;
    importedChunks.reserve(header.numHandles);
    // Per-chunk physical offset (carried in each chunk's poolOffset) so the importer reproduces each object at the same offset.
    std::vector<uint64_t> physicalOffsets;
    physicalOffsets.reserve(header.numHandles);
    constexpr uint64_t noImportCacheID = 0u;
    bool remoteReadDenied = false;
    for (uint32_t i = 0; i < header.numHandles; i++) {
        uint64_t handle;
        uint8_t type;
        unsigned int processId;
        uint64_t chunkPoolOffset = 0u;
        bool compressedMemory = false;
        bool isOpaqueHandle = false;
        void *reservedHandleData = nullptr;
        getDataFromIpcHandle(hDevice, ipcHandles[i], handle, type, processId, chunkPoolOffset, reservedHandleData, compressedMemory, isOpaqueHandle);

        // Each chunk must match the range's memory class (reserved or plain variant of it).
        const bool chunkIsHost = (type == static_cast<uint8_t>(InternalIpcMemoryType::hostUnifiedMemory)) ||
                                 (type == static_cast<uint8_t>(InternalIpcMemoryType::reservedHostMemory));
        const bool chunkIsDevice = (type == static_cast<uint8_t>(InternalIpcMemoryType::deviceUnifiedMemory)) ||
                                   (type == static_cast<uint8_t>(InternalIpcMemoryType::reservedDeviceMemory));
        if ((rangeIsHost && !chunkIsHost) || (!rangeIsHost && !chunkIsDevice)) {
            releaseImportedRangeChunkHandles(importedChunks);
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        // Only opaque per-chunk handles are accepted. A non-opaque handle means legacy handle data
        // (unsupported for range) or a handle modified by the user, so reject it.
        if (!isOpaqueHandle) {
            releaseImportedRangeChunkHandles(importedChunks);
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        IpcOpaqueMemoryData chunkData{};
        std::memcpy(&chunkData, ipcHandles[i].data, sizeof(chunkData));
        const uint64_t cacheID = chunkData.computeCacheID();
        auto importResult = importOpaqueHandleWithFallback(handle, processId, cacheID, reservedHandleData, neoDevice);
        uint64_t importHandle = importResult.importHandle;
        uint64_t importCacheID = cacheID;
        if (!importResult.success) {
            const int reservedHandleFd = reservedHandleData ? memoryManager->getImportHandleFromReservedHandleData(reservedHandleData, neoDevice->getRootDeviceIndex()) : -1;
            if (reservedHandleFd < 0) {
                releaseImportedRangeChunkHandles(importedChunks);
                return getErrorCodeForFabricError(reservedHandleFd, ZE_RESULT_ERROR_INVALID_ARGUMENT);
            }
            importHandle = static_cast<uint64_t>(reservedHandleFd);
            importCacheID = noImportCacheID;
            remoteReadDenied = remoteReadDenied || !memoryManager->isRemoteReadAllowedForReservedHandleData(reservedHandleData, neoDevice->getRootDeviceIndex());
        }
        handles.push_back(static_cast<NEO::osHandle>(importHandle));
        importedChunks.push_back({importHandle, importCacheID});
        physicalOffsets.push_back(chunkPoolOffset);
    }

    NEO::SvmAllocationData allocDataInternal(neoDevice->getRootDeviceIndex());
    allocDataInternal.remoteReadDenied = remoteReadDenied;
    NEO::GraphicsAllocation *rangeAllocation = nullptr;
    if (rangeIsHost) {
        // Host reserved memory uses CPU mmap and cannot go through the device merge.
        NEO::AllocationProperties hostProperties{neoDevice->getRootDeviceIndex(),
                                                 MemoryConstants::pageSize,
                                                 NEO::AllocationType::bufferHostMemory,
                                                 neoDevice->getDeviceBitfield()};
        rangeAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, hostProperties, physicalOffsets, false);
        if (rangeAllocation == nullptr) {
            releaseImportedRangeChunkHandles(importedChunks);
            return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
        }
        allocDataInternal.gpuAllocations.addAllocation(rangeAllocation);
        allocDataInternal.cpuAllocation = nullptr;
        allocDataInternal.size = rangeAllocation->getUnderlyingBufferSize();
        allocDataInternal.memoryType = InternalMemoryType::hostUnifiedMemory;
        allocDataInternal.device = neoDevice;
        allocDataInternal.isImportedAllocation = true;
        rangeAllocation->setIsImported();
        allocDataInternal.setAllocId(++this->driverHandle->svmAllocsManager->allocationsCounter);
        this->driverHandle->getSvmAllocsManager()->insertSVMAlloc(allocDataInternal);
        *pptr = reinterpret_cast<void *>(rangeAllocation->getGpuAddress());
    } else {
        *pptr = this->driverHandle->importFdHandles(neoDevice, flags, handles, nullptr, &rangeAllocation, allocDataInternal, false, physicalOffsets);
        if (nullptr == *pptr) {
            releaseImportedRangeChunkHandles(importedChunks);
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        this->driverHandle->getSvmAllocsManager()->insertSVMAlloc(allocDataInternal);
    }

    // PRIME_FD_TO_HANDLE transfers ownership to the merged BOs; the temporary fds are no longer needed.
    releaseImportedRangeChunkHandles(importedChunks);

    // Shift the merged base by the exporter's intra-chunk offset so an interior ptr resolves to its window.
    // The SVM entry stays keyed on the merged base and spans the whole imported chunks (the SVM range
    // tracker keys on getGpuAddressWithoutOffset and looks up by base+size, so it must cover every byte the
    // importer can dereference); zeMemGetAddressRange therefore reports the merged allocation extent, not the
    // exporter's sub-window.
    if (header.leadingOffset != 0) {
        *pptr = reinterpret_cast<void *>(reinterpret_cast<uint8_t *>(*pptr) + header.leadingOffset);
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::putIpcRangeHandle(const ze_ipc_mem_handle_t &ipcHandle) {
    const uint64_t transportHandleKey = getIpcHandleKey(ipcHandle);

    std::lock_guard<std::mutex> lock(this->ipcRangeTransportMutex);
    for (auto it = this->ipcRangeTransports.begin(); it != this->ipcRangeTransports.end(); ++it) {
        if (it->transportHandleKey == transportHandleKey) {
            releaseIpcRangeChunkHandles(it->handleKeys);
            {
                auto ipcLock = driverHandle->lockIPCHandleMap();
                closeIpcHandleTracking(it->transportHandleKey);
            }
            if (--it->refCount == 0) {
                releaseIpcRangeTransport(it->transportPtr);
                this->ipcRangeTransports.erase(it);
            }
            break;
        }
    }
    this->ipcRangeTransportsPresent.store(!this->ipcRangeTransports.empty(), std::memory_order_release);

    return ZE_RESULT_SUCCESS;
}

void Context::releaseIpcRangeChunkHandles(const std::vector<uint64_t> &handleKeys) {
    if (handleKeys.empty()) {
        return;
    }
    auto lock = driverHandle->lockIPCHandleMap();
    for (auto handle : handleKeys) {
        closeIpcHandleTracking(handle);
    }
}

void Context::releaseIpcRangeTransport(const void *transportPtr) {
    if (transportPtr == nullptr) {
        return;
    }
    // freeMem closes the exported transport IPC handle (matched by ptr in the IPC handle map) and frees
    // the host allocation in one step.
    this->freeMem(transportPtr);
}

bool Context::releaseIpcRangeTransportsInRange(const void *rangeBase, size_t rangeSize) {
    if (!this->ipcRangeTransportsPresent.load(std::memory_order_acquire)) {
        return false;
    }
    const uint64_t rangeStart = castToUint64(rangeBase);
    const uint64_t rangeEnd = rangeStart + rangeSize;
    std::lock_guard<std::mutex> lock(this->ipcRangeTransportMutex);
    bool released = false;
    for (auto it = this->ipcRangeTransports.begin(); it != this->ipcRangeTransports.end();) {
        const uint64_t exportAddress = castToUint64(it->baseAddress);
        if (exportAddress >= rangeStart && exportAddress < rangeEnd) {
            for (uint64_t i = 0; i < it->refCount; ++i) {
                releaseIpcRangeChunkHandles(it->handleKeys);
            }
            releaseIpcRangeTransport(it->transportPtr);
            it = this->ipcRangeTransports.erase(it);
            released = true;
        } else {
            ++it;
        }
    }
    this->ipcRangeTransportsPresent.store(!this->ipcRangeTransports.empty(), std::memory_order_release);
    return released;
}

ze_result_t Context::openEventPoolIpcHandle(const ze_ipc_event_pool_handle_t &ipcEventPoolHandle,
                                            ze_event_pool_handle_t *eventPoolHandle) {
    return EventPool::openEventPoolIpcHandle(ipcEventPoolHandle, eventPoolHandle, driverHandle, this, this->numDevices, this->deviceHandles.data());
}

ze_result_t Context::openCounterBasedIpcHandle(const IpcCounterBasedEventData &ipcData, ze_event_handle_t *phEvent) {
    return Event::openCounterBasedIpcHandle(ipcData, phEvent, driverHandle, this, this->numDevices, this->deviceHandles.data());
}

ze_result_t Context::handleAllocationExtensions(NEO::GraphicsAllocation *alloc, ze_memory_type_t type, void *pNext, DriverHandle *driverHandle) {
    if (pNext != nullptr) {
        ze_base_properties_t *extendedProperties =
            reinterpret_cast<ze_base_properties_t *>(pNext);
        if (extendedProperties->stype == ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_FD) {
            ze_external_memory_export_fd_t *extendedMemoryExportProperties =
                reinterpret_cast<ze_external_memory_export_fd_t *>(extendedProperties);
            if (type == ZE_MEMORY_TYPE_SHARED) {
                return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
            }
            ze_ipc_mem_handle_t ipcHandle;
            uint64_t handle = 0;
            auto result = getIpcMemHandle(reinterpret_cast<void *>(alloc->getGpuAddress()), nullptr, &ipcHandle);
            if (result != ZE_RESULT_SUCCESS) {
                // If this memory is not an SVM Allocation like Images, then retrieve only the handle untracked.
                auto ret = alloc->peekInternalHandle(driverHandle->getMemoryManager(), handle, nullptr);
                if (ret < 0) {
                    return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
                }
            } else {
                using IpcDataT = IpcMemoryData;
                IpcDataT &ipcData = *reinterpret_cast<IpcDataT *>(ipcHandle.data);
                handle = ipcData.handle;
            }
            extendedMemoryExportProperties->fd = static_cast<int>(handle);
        } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_WIN32) {
            ze_external_memory_export_win32_handle_t *exportStructure = reinterpret_cast<ze_external_memory_export_win32_handle_t *>(extendedProperties);
            if (exportStructure->flags != ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_WIN32) {
                return ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION;
            }
            uint64_t handle = 0;
            int ret = alloc->peekInternalHandle(driverHandle->getMemoryManager(), handle, nullptr);
            if (ret < 0) {
                return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
            }
            exportStructure->handle = reinterpret_cast<void *>(handle);
        } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_MEMORY_SUB_ALLOCATIONS_EXP_PROPERTIES) {
            const auto numHandles = alloc->getNumHandles();
            if (numHandles > 0) {
                ze_memory_sub_allocations_exp_properties_t *extendedSubAllocProperties =
                    reinterpret_cast<ze_memory_sub_allocations_exp_properties_t *>(extendedProperties);
                if (extendedSubAllocProperties->pCount == nullptr) {
                    return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
                }
                if ((*extendedSubAllocProperties->pCount == 0) || (*extendedSubAllocProperties->pCount > numHandles)) {
                    *extendedSubAllocProperties->pCount = numHandles;
                }
                if (extendedSubAllocProperties->pSubAllocations) {
                    for (uint32_t i = 0; i < *extendedSubAllocProperties->pCount; i++) {
                        extendedSubAllocProperties->pSubAllocations[i].base = reinterpret_cast<void *>(alloc->getHandleAddressBase(i));
                        extendedSubAllocProperties->pSubAllocations[i].size = alloc->getHandleSize(i);
                    }
                    // If pSubAllocations nullptr, then user getting Count first and calling second time
                }
                return ZE_RESULT_SUCCESS;
            }
            return ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION;
        } else {
            return ZE_RESULT_ERROR_INVALID_ENUMERATION;
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::getMemAllocProperties(const void *ptr,
                                           ze_memory_allocation_properties_t *pMemAllocProperties,
                                           ze_device_handle_t *phDevice) {
    const auto alloc = driverHandle->svmAllocsManager->getSVMAlloc(ptr);
    const auto allocId = nullptr != alloc ? alloc->getAllocId(ptr) : 0u;
    if (0u == allocId) {
        pMemAllocProperties->type = ZE_MEMORY_TYPE_UNKNOWN;
        return ZE_RESULT_SUCCESS;
    }

    pMemAllocProperties->type = Context::parseUSMType(alloc->memoryType);
    pMemAllocProperties->pageSize = alloc->pageSizeForAlignment;
    pMemAllocProperties->id = allocId;

    if (phDevice != nullptr) {
        if (alloc->device == nullptr) {
            *phDevice = nullptr;
        } else {
            auto device = static_cast<NEO::Device *>(alloc->device)->getSpecializedDevice<Device>();
            DEBUG_BREAK_IF(device == nullptr);
            *phDevice = device->toHandle();
        }
    }
    if (pMemAllocProperties->pNext == nullptr) {
        return ZE_RESULT_SUCCESS;
    }
    return handleAllocationExtensions(alloc->gpuAllocations.getDefaultGraphicsAllocation(),
                                      pMemAllocProperties->type,
                                      pMemAllocProperties->pNext,
                                      driverHandle);
}

ze_result_t Context::getImageAllocProperties(Image *image, ze_image_allocation_ext_properties_t *pAllocProperties) {
    NEO::GraphicsAllocation *alloc = image->getAllocation();

    if (alloc == nullptr) {
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    pAllocProperties->id = 0;

    void *firstAllocationExtension = pAllocProperties->pNext;
    for (auto properties = static_cast<ze_base_properties_t *>(pAllocProperties->pNext); properties != nullptr; properties = static_cast<ze_base_properties_t *>(properties->pNext)) {
        if (properties->stype == ZE_INTEL_STRUCTURE_TYPE_IMAGE_ALLOCATION_DEVICE_EXP_PROPERTIES) {
            reinterpret_cast<ze_intel_image_allocation_device_exp_properties_t *>(properties)->hDevice = image->getDevice()->toHandle();
            if (firstAllocationExtension == properties) {
                firstAllocationExtension = properties->pNext;
            }
        }
    }

    return handleAllocationExtensions(alloc, ZE_MEMORY_TYPE_DEVICE, firstAllocationExtension, driverHandle);
}

ze_result_t Context::setAtomicAccessAttribute(ze_device_handle_t hDevice, const void *ptr, size_t size, ze_memory_atomic_attr_exp_flags_t attr) {
    if (nullptr == hDevice) {
        // no support for atomics for multi-device shared allocations at the moment
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto device = Device::fromHandle(hDevice);
    auto allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(ptr);
    const bool sharedSystemAllocEnabled = device->getNEODevice()->areSharedSystemAllocationsAllowed();

    if (allocData == nullptr && !sharedSystemAllocEnabled) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (allocData != nullptr) {
        ze_memory_allocation_properties_t memoryProperties = {};
        this->getMemAllocProperties(ptr, &memoryProperties, &hDevice);
        if (memoryProperties.type != ZE_MEMORY_TYPE_SHARED) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    }

    const bool isSharedSystemAlloc = ((allocData == nullptr) && sharedSystemAllocEnabled);

    auto attrEval = static_cast<uint32_t>(attr);

    ze_device_memory_access_properties_t memProp;
    device->getMemoryAccessProperties(&memProp);
    NEO::AtomicAccessMode mode = NEO::AtomicAccessMode::invalid;

    if (attrEval & ZE_MEMORY_ATOMIC_ATTR_EXP_FLAG_DEVICE_ATOMICS) {
        auto deviceAllocCapabilities = memProp.deviceAllocCapabilities;
        if (!(deviceAllocCapabilities & ZE_MEMORY_ACCESS_CAP_FLAG_ATOMIC)) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        mode = NEO::AtomicAccessMode::device;
    }
    if (attrEval & ZE_MEMORY_ATOMIC_ATTR_EXP_FLAG_HOST_ATOMICS) {
        auto hostAllocCapabilities = memProp.hostAllocCapabilities;
        if (!(hostAllocCapabilities & ZE_MEMORY_ACCESS_CAP_FLAG_ATOMIC)) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        mode = NEO::AtomicAccessMode::host;
    }

    if (attrEval & ZE_MEMORY_ATOMIC_ATTR_EXP_FLAG_SYSTEM_ATOMICS) {
        if (isSharedSystemAlloc) {
            auto sharedSystemAllocCapabilities = memProp.sharedSystemAllocCapabilities;
            if (!(sharedSystemAllocCapabilities & ZE_MEMORY_ACCESS_CAP_FLAG_CONCURRENT_ATOMIC)) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        } else {
            auto sharedSingleDeviceAllocCapabilities = memProp.sharedSingleDeviceAllocCapabilities;
            auto sharedCrossDeviceAllocCapabilities = memProp.sharedCrossDeviceAllocCapabilities;
            if ((!(sharedSingleDeviceAllocCapabilities & ZE_MEMORY_ACCESS_CAP_FLAG_CONCURRENT_ATOMIC)) &&
                (!(sharedCrossDeviceAllocCapabilities & ZE_MEMORY_ACCESS_CAP_FLAG_CONCURRENT_ATOMIC))) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        }
        mode = NEO::AtomicAccessMode::system;
    }

    if (attr == 0) {
        if (isSharedSystemAlloc) {
            auto sharedSystemAllocCapabilities = memProp.sharedSystemAllocCapabilities;
            if (!(sharedSystemAllocCapabilities & ZE_MEMORY_ACCESS_CAP_FLAG_CONCURRENT_ATOMIC)) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        }
        mode = NEO::AtomicAccessMode::none;
    }

    if ((attrEval & ZE_MEMORY_ATOMIC_ATTR_EXP_FLAG_NO_HOST_ATOMICS) || (attrEval & ZE_MEMORY_ATOMIC_ATTR_EXP_FLAG_NO_ATOMICS) || (attrEval & ZE_MEMORY_ATOMIC_ATTR_EXP_FLAG_NO_DEVICE_ATOMICS) || (attrEval & ZE_MEMORY_ATOMIC_ATTR_EXP_FLAG_NO_SYSTEM_ATOMICS)) {
        mode = NEO::AtomicAccessMode::none;
    }

    if (mode == NEO::AtomicAccessMode::invalid) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (isSharedSystemAlloc) {
        auto unifiedMemoryManager = driverHandle->getSvmAllocsManager();
        if (!unifiedMemoryManager->sharedSystemAtomicAccess(*device->getNEODevice(), mode, ptr, size)) {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
    } else {
        auto memoryManager = device->getDriverHandle()->getMemoryManager();
        auto alloc = allocData->gpuAllocations.getGraphicsAllocation(device->getRootDeviceIndex());
        if (alloc == nullptr) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        // set even if the call fails, since the KMD may already have changed the mode
        allocData->isAtomicAccessSet = true;
        if (!memoryManager->setAtomicAccess(alloc, size, mode, device->getRootDeviceIndex())) {
            device->atomicAccessAllocations.erase(allocData);
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        device->atomicAccessAllocations[allocData] = attr;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::getAtomicAccessAttribute(ze_device_handle_t hDevice, const void *ptr, size_t size, ze_memory_atomic_attr_exp_flags_t *pAttr) {

    auto device = Device::fromHandle(hDevice);
    auto allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(ptr);
    const bool sharedSystemAllocEnabled = device->getNEODevice()->areSharedSystemAllocationsAllowed();
    const bool isSharedSystemAlloc = ((allocData == nullptr) && sharedSystemAllocEnabled);

    if (allocData == nullptr && !sharedSystemAllocEnabled) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (isSharedSystemAlloc) {

        auto unifiedMemoryManager = driverHandle->getSvmAllocsManager();
        auto mode = unifiedMemoryManager->getSharedSystemAtomicAccess(*device->getNEODevice(), ptr, size);
        switch (mode) {
        case NEO::AtomicAccessMode::device:
            *pAttr = ZE_MEMORY_ATOMIC_ATTR_EXP_FLAG_DEVICE_ATOMICS;
            break;
        case NEO::AtomicAccessMode::host:
            *pAttr = ZE_MEMORY_ATOMIC_ATTR_EXP_FLAG_HOST_ATOMICS;
            break;
        case NEO::AtomicAccessMode::system:
            *pAttr = ZE_MEMORY_ATOMIC_ATTR_EXP_FLAG_SYSTEM_ATOMICS;
            break;
        case NEO::AtomicAccessMode::none:
            *pAttr = 0;
            break;
        default:
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    } else {
        if (auto it = device->atomicAccessAllocations.find(allocData); it != device->atomicAccessAllocations.end()) {
            *pAttr = it->second;
            return ZE_RESULT_SUCCESS;
        }
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::mapDeviceMemToHost(const void *ptr, void **pptr, void *pNext) {

    if (pNext) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto allocData = this->driverHandle->svmAllocsManager->getSVMAlloc(ptr);
    if (!allocData) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto gpuAllocation = allocData->gpuAllocations.getDefaultGraphicsAllocation();
    if (gpuAllocation->isCompressionEnabled() || !this->driverHandle->memoryManager->isCpuMappingCoherent(*gpuAllocation)) {
        return ZE_RESULT_ERROR_INCOMPATIBLE_RESOURCE;
    }

    auto cpuPtr = this->driverHandle->memoryManager->lockResource(gpuAllocation);
    if (!cpuPtr) {
        return ZE_RESULT_ERROR_INCOMPATIBLE_RESOURCE;
    }

    *pptr = ptrOffset(cpuPtr, ptrDiff(ptr, gpuAllocation->getGpuAddress()));

    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::getHandleForAddressRange(void *pHandle, const void *ptr, size_t size, ze_intel_mem_range_handle_type_exp_t handleType, void *pNext) {
    if (pHandle == nullptr || ptr == nullptr) {
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }
    if (size == 0u) {
        return ZE_RESULT_ERROR_INVALID_SIZE;
    }
    if (handleType != ZE_INTEL_MEM_RANGE_HANDLE_TYPE_EXP_DMA_BUF_FD) {
        return ZE_RESULT_ERROR_INVALID_ENUMERATION;
    }

    auto allocData = this->driverHandle->svmAllocsManager->getSVMAlloc(ptr);
    if (allocData == nullptr) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    auto poolLookup = this->getUsmPoolOwningPtr(ptr, allocData);
    if (poolLookup.pool && false == poolLookup.isAllocatedInPool()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto alloc = allocData->gpuAllocations.getDefaultGraphicsAllocation();
    auto memoryManager = this->driverHandle->getMemoryManager();
    auto &rootDeviceEnvironment = *memoryManager->peekExecutionEnvironment().rootDeviceEnvironments[alloc->getRootDeviceIndex()];
    auto osInterface = rootDeviceEnvironment.osInterface.get();
    if (!osInterface || osInterface->getDriverModel()->getDriverModelType() != NEO::DriverModelType::drm) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    // The handle names the whole backing object, so the allocation has to map all of it from its start for the reported location to hold.
    const bool isDeviceMemory = allocData->memoryType == InternalMemoryType::deviceUnifiedMemory ||
                                allocData->memoryType == InternalMemoryType::reservedDeviceMemory;
    if (!isDeviceMemory || alloc->getNumHandles() > 1u || alloc->isPartialObjectMapping()) {
        return ZE_RESULT_ERROR_INCOMPATIBLE_RESOURCE;
    }

    auto decompressStatus = NEO::MemoryOperationsStatus::unsupported;
    if (memoryManager->peekExecutionEnvironment().isResourceDecompressionEnabled()) {
        decompressStatus = rootDeviceEnvironment.memoryOperationsInterface->decompress(allocData->device->getRootDevice(), *alloc);
    }
    const bool uncompressed = decompressStatus == NEO::MemoryOperationsStatus::unsupported ? !alloc->isCompressionEnabled()
                                                                                           : decompressStatus == NEO::MemoryOperationsStatus::success;
    if (!uncompressed) {
        return ZE_RESULT_ERROR_INCOMPATIBLE_RESOURCE;
    }

    const int fd = memoryManager->obtainDmaBufFd(*alloc);
    if (fd < 0) {
        return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
    }
    this->markAllocationIpcExported(alloc, allocData);

    *static_cast<int *>(pHandle) = fd;
    for (auto extension = static_cast<ze_base_properties_t *>(pNext); extension != nullptr; extension = static_cast<ze_base_properties_t *>(extension->pNext)) {
        if (static_cast<ze_structure_type_ext_t>(extension->stype) == ZE_INTEL_STRUCTURE_TYPE_MEM_RANGE_LOCATION_EXP_PROPERTIES) {
            auto location = reinterpret_cast<ze_intel_mem_range_location_exp_properties_t *>(extension);
            location->base = addrToPtr(alloc->getGpuAddress());
            location->offset = ptrDiff(ptr, location->base);
            location->size = alloc->getUnderlyingBufferSize();
        }
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::createModule(ze_device_handle_t hDevice,
                                  const ze_module_desc_t *desc,
                                  ze_module_handle_t *phModule,
                                  ze_module_build_log_handle_t *phBuildLog) {
    return L0::Device::fromHandle(hDevice)->createModule(desc, phModule, phBuildLog, ModuleType::user);
}

ze_result_t Context::checkModuleCompatibility(ze_device_handle_t hDevice,
                                              const ze_module_desc_t *desc,
                                              ze_module_compatibility_properties_t *pCompatibilityProperties) {
    return Module::checkCompatibility(L0::Device::fromHandle(hDevice), desc, pCompatibilityProperties);
}

ze_result_t Context::createSampler(ze_device_handle_t hDevice,
                                   const ze_sampler_desc_t *pDesc,
                                   ze_sampler_handle_t *phSampler) {
    return L0::Device::fromHandle(hDevice)->createSampler(pDesc, phSampler);
}

ze_result_t Context::createCommandQueue(ze_device_handle_t hDevice,
                                        const ze_command_queue_desc_t *desc,
                                        ze_command_queue_handle_t *commandQueue) {
    return L0::Device::fromHandle(hDevice)->createCommandQueue(desc, commandQueue, this->getPowerHint());
}

ze_result_t Context::createCommandList(ze_device_handle_t hDevice,
                                       const ze_command_list_desc_t *desc,
                                       ze_command_list_handle_t *commandList,
                                       uint32_t estimatedNumberOfCommands) {
    auto ret = L0::Device::fromHandle(hDevice)->createCommandList(desc, commandList, estimatedNumberOfCommands);
    if (*commandList) {
        L0::CommandList::fromHandle(*commandList)->setCmdListContext(this->toHandle());
    }
    return ret;
}

ze_result_t Context::createCommandListImmediate(ze_device_handle_t hDevice,
                                                const ze_command_queue_desc_t *desc,
                                                ze_command_list_handle_t *commandList) {
    auto ret = L0::Device::fromHandle(hDevice)->createCommandListImmediate(desc, commandList, this->getPowerHint());
    if (*commandList) {
        L0::CommandList::fromHandle(*commandList)->setCmdListContext(this->toHandle());
    }
    return ret;
}

ze_result_t Context::activateMetricGroups(zet_device_handle_t hDevice,
                                          uint32_t count,
                                          zet_metric_group_handle_t *phMetricGroups) {
    return L0::Device::fromHandle(hDevice)->activateMetricGroupsDeferred(count, phMetricGroups);
}

NEO::VirtualMemoryReservation *Context::findSupportedVirtualReservation(const void *ptr, size_t size) {
    void *address = const_cast<void *>(ptr);
    auto allocation = this->driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().lower_bound(address);
    if (allocation != this->driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().end()) {
        if (ptr == allocation->first && ptrOffset(reinterpret_cast<uint64_t>(allocation->first), allocation->second->virtualAddressRange.size) >= ptrOffset(reinterpret_cast<uint64_t>(address), size)) {
            return allocation->second;
        }
    }
    if (allocation != this->driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().begin()) {
        allocation--;
        if (ptrOffset(allocation->first, allocation->second->virtualAddressRange.size) >= ptrOffset(address, size)) {
            return allocation->second;
        }
    }
    return nullptr;
}

ze_result_t Context::reserveVirtualMem(const void *pStart,
                                       size_t size,
                                       void **pptr) {

    if (alignUp(size, MemoryConstants::pageSize) != size) {
        return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
    }

    NEO::AddressRange addressRange{};
    RootDeviceIndicesContainer reservedOnRootDeviceIndices;
    uint64_t reservationBase = 0;
    size_t reservationTotalSize = 0;
    size_t foldHeadroom = 0;

    const uint64_t maxCpuVa = NEO::CpuInfo::getInstance().getMaxCpuVirtualAddress();
    uint64_t requiredStartAddress = castToUint64(pStart);

    bool reserveOnSvmHeap = requiredStartAddress <= maxCpuVa;
    reserveOnSvmHeap &= settings.enableSvmHeapReservation;
    reserveOnSvmHeap &= NEO::debugManager.flags.EnableReservingInSvmRange.get();

    if (reserveOnSvmHeap) {

        // A folded physical offset places object byte 0 below the reported pointer, so keep owned space there.
        reservationTotalSize = alignUp(size, MemoryConstants::pageSize2M) + MemoryConstants::pageSize2M + virtualMemoryFoldHeadroom;
        addressRange = this->driverHandle->getMemoryManager()->reserveCpuAddressWithZeroBaseRetry(requiredStartAddress, reservationTotalSize);
        if (addressRange.address == 0) {
            return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
        }
        DEBUG_BREAK_IF(addressRange.address + reservationTotalSize > maxCpuVa);

        reservationBase = addressRange.address;
        addressRange.address = alignUp(addressRange.address, MemoryConstants::pageSize2M) + virtualMemoryFoldHeadroom;
        addressRange.size = size;
        // Alignment padding is owned too, so a claim beyond this would overlap the reservation itself.
        foldHeadroom = addressRange.address - reservationBase;
    } else {

        bool useStartAddressHint = (requiredStartAddress != 0ULL);

        NEO::HeapIndex heap;
        size_t pageSize;

        auto alignedSize = getPageAlignedSizeRequired(pStart, size, &heap, &pageSize);

        if (!useStartAddressHint && !isVirtualMemoryGranularityAligned(size)) {
            return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
        }

        if ((alignedSize < size) || (alignedSize > std::numeric_limits<size_t>::max() - pageSize)) {
            return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
        }

        if (useStartAddressHint) {
            requiredStartAddress = alignUp(requiredStartAddress, pageSize);
        }

        addressRange = this->driverHandle->getMemoryManager()->reserveGpuAddressOnRootDevices(requiredStartAddress, alignedSize + pageSize, this->driverHandle->rootDeviceIndices, reservedOnRootDeviceIndices, heap, pageSize);

        if (addressRange.address == 0) {
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        reservationBase = addressRange.address;
        reservationTotalSize = addressRange.size;

        addressRange.address = alignUp(addressRange.address, pageSize);
        addressRange.size = alignedSize;
    }

    NEO::VirtualMemoryReservation *virtualMemoryReservation = new NEO::VirtualMemoryReservation;
    virtualMemoryReservation->virtualAddressRange = addressRange;
    virtualMemoryReservation->isSvmReservation = reserveOnSvmHeap;
    virtualMemoryReservation->rootDeviceIndices = std::move(reservedOnRootDeviceIndices);
    virtualMemoryReservation->flags.readWrite = false;
    virtualMemoryReservation->flags.readOnly = false;
    virtualMemoryReservation->flags.noAccess = true;
    virtualMemoryReservation->reservationSize = size;
    virtualMemoryReservation->reservationBase = reservationBase;
    virtualMemoryReservation->reservationTotalSize = reservationTotalSize;
    virtualMemoryReservation->foldPrefixSize = foldHeadroom;
    virtualMemoryReservation->foldHeadroomSize = foldHeadroom;
    auto lock = this->driverHandle->getMemoryManager()->lockVirtualMemoryReservationMap();
    this->driverHandle->getMemoryManager()->getVirtualMemoryReservationMap().emplace(reinterpret_cast<void *>(virtualMemoryReservation->virtualAddressRange.address), virtualMemoryReservation);
    *pptr = reinterpret_cast<void *>(virtualMemoryReservation->virtualAddressRange.address);
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::freeVirtualMem(const void *ptr,
                                    size_t size) {
    ze_result_t result = ZE_RESULT_ERROR_INVALID_ARGUMENT;
    size_t reservedRangeSize = 0u;
    {
        auto memManager = this->driverHandle->getMemoryManager();
        // Keeps destroyPhysicalMem from freeing GMMs that the parked mappings released below borrow.
        auto lockPhysical = memManager->lockPhysicalMemoryAllocationMap();
        // Held across the whole teardown so another thread cannot observe a reservation being freed.
        auto lock = memManager->lockVirtualMemoryReservationMap();
        auto &reservationMap = memManager->getVirtualMemoryReservationMap();
        auto it = reservationMap.find(const_cast<void *>(ptr));
        if (it != reservationMap.end()) {
            NEO::VirtualMemoryReservation *virtualMemoryReservation = it->second;
            if (virtualMemoryReservation->reservationSize != size) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }

            // Unmap inline rather than via unMapVirtualMem, which would re-take the non-recursive lock.
            const uint64_t rangeStart = castToUint64(ptr);
            const uint64_t rangeEnd = rangeStart + virtualMemoryReservation->virtualAddressRange.size;
            if (!this->unMapPhysicalMemoryMappingsLocked(virtualMemoryReservation, rangeStart, rangeEnd)) {
                return ZE_RESULT_ERROR_UNKNOWN;
            }
            memManager->releaseParkedPhysicalMemoryMappings(rangeStart, rangeEnd);

            const size_t claimedBelowReservation = virtualMemoryReservation->foldPrefixSize - std::min(virtualMemoryReservation->foldPrefixSize, virtualMemoryReservation->foldHeadroomSize);
            if (claimedBelowReservation > 0u) {
                const uint64_t claimedBase = virtualMemoryReservation->virtualAddressRange.address - virtualMemoryReservation->foldPrefixSize;
                memManager->freeCpuAddress({claimedBase, claimedBelowReservation});
            }
            reservedRangeSize = virtualMemoryReservation->virtualAddressRange.size;
            NEO::AddressRange addressRange{virtualMemoryReservation->reservationBase, virtualMemoryReservation->reservationTotalSize};
            if (virtualMemoryReservation->isSvmReservation) {
                memManager->freeCpuAddress(addressRange);
            } else {
                memManager->freeGpuAddressOnRootDevices(addressRange, virtualMemoryReservation->rootDeviceIndices);
            }
            reservationMap.erase(it);
            delete virtualMemoryReservation;
            result = ZE_RESULT_SUCCESS;
        }
    }

    // Release range transports exported from this reservation outside the reservation-map lock to avoid
    // holding it across the internal-handle close ioctls.
    if (result == ZE_RESULT_SUCCESS) {
        this->releaseIpcRangeTransportsInRange(ptr, reservedRangeSize);
    }

    return result;
}

size_t Context::getPageAlignedSizeRequired(const void *pStart, size_t size, NEO::HeapIndex *heapRequired, size_t *pageSizeRequired) {
    [[maybe_unused]] NEO::HeapIndex heap;

    auto pageSize = this->driverHandle->getMemoryManager()->selectAlignmentAndHeap(reinterpret_cast<uint64_t>(pStart), size, &heap);

    if (heapRequired) {
        *heapRequired = heap;
    }

    if (pageSizeRequired) {
        *pageSizeRequired = pageSize;
    }
    // Given a size larger than the pageSize, then round the size up to the next pageSize alignment if unaligned
    if (size > pageSize) {
        if (size % pageSize > 0) {
            return ((size + pageSize - 1) & ~(pageSize - 1));
        } else {
            return size;
        }
    }
    return pageSize;
}

bool Context::isVirtualMemoryGranularityAligned(size_t value) {
    return (value != 0u) && isAligned(value, this->driverHandle->getMemoryManager()->getVirtualMemoryGranularity(value));
}

ze_result_t Context::validateVirtualMemoryRange(const void *ptr, size_t size) {
    const size_t granularity = this->driverHandle->getMemoryManager()->getVirtualMemoryGranularity(size);
    if ((size == 0u) || !isAligned(size, granularity)) {
        return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
    }
    if (!isAligned(castToUint64(ptr), granularity)) {
        return ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::queryVirtualMemPageSizeWithStartAddress(ze_device_handle_t hDevice,
                                                             const void *pStart,
                                                             size_t size,
                                                             size_t *pagesize) {
    // Retrieve the page size and heap required for this allocation size requested.
    getPageAlignedSizeRequired(pStart, size, nullptr, pagesize);
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::queryVirtualMemPageSize(ze_device_handle_t hDevice,
                                             size_t size,
                                             size_t *pagesize) {
    return queryVirtualMemPageSizeWithStartAddress(hDevice, nullptr, size, pagesize);
}

ze_result_t Context::createPhysicalMem(ze_device_handle_t hDevice,
                                       ze_physical_mem_desc_t *desc,
                                       ze_physical_mem_handle_t *phPhysicalMemory) {

    auto device = Device::fromHandle(hDevice);

    StructuresLookupTable lookupTable = {};
    auto parseResult = prepareL0StructuresLookupTable(lookupTable, desc->pNext);
    if (parseResult != ZE_RESULT_SUCCESS) {
        return parseResult;
    }

    if (!isFabricAccessRequestSupported(lookupTable.ipcHandleTypeFlags, (desc->flags & ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST) == 0)) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    bool importMemory = false;
    int importFd = -1;
    if (desc->pNext) {
        const ze_base_desc_t *extendedDesc = reinterpret_cast<const ze_base_desc_t *>(desc->pNext);
        if (extendedDesc->stype == ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_DESC) {
            const ze_external_memory_export_desc_t *exportDesc =
                reinterpret_cast<const ze_external_memory_export_desc_t *>(extendedDesc);
            if (!(exportDesc->flags & ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF) &&
                !(exportDesc->flags & ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_FD)) {
                return ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION;
            }
        } else if (extendedDesc->stype == ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD) {
            const ze_external_memory_import_fd_t *importDesc =
                reinterpret_cast<const ze_external_memory_import_fd_t *>(extendedDesc);
            if (!(importDesc->flags & ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF) &&
                !(importDesc->flags & ZE_EXTERNAL_MEMORY_TYPE_FLAG_OPAQUE_FD)) {
                return ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION;
            }
            importMemory = true;
            importFd = importDesc->fd;
        } else if (extendedDesc->stype != ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC) {
            // ZE_STRUCTURE_TYPE_IPC_MEM_HANDLE_TYPE_EXT_DESC is handled by prepareL0StructuresLookupTable
            return ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION;
        }
    }

    bool isPhysicalDeviceMem = true;
    auto allocType = NEO::AllocationType::unknown;
    NEO::Device *neoDevice = nullptr;
    uint32_t rootDeviceIndex = 0;
    NEO::DeviceBitfield deviceBitfield{};

    if ((desc->flags & ZE_PHYSICAL_MEM_FLAG_ALLOCATE_ON_HOST) != 0) {
        if (!isAligned<MemoryConstants::pageSize>(desc->size)) {
            return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
        }
        isPhysicalDeviceMem = false;
        allocType = NEO::AllocationType::bufferHostMemory;
        rootDeviceIndex = this->rootDeviceIndices.at(0);
        deviceBitfield = this->deviceBitfields.at(rootDeviceIndex);
    } else {
        if (!this->isVirtualMemoryGranularityAligned(desc->size)) {
            return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
        }
        neoDevice = device->getNEODevice();
        allocType = NEO::AllocationType::buffer;
        rootDeviceIndex = neoDevice->getRootDeviceIndex();
        deviceBitfield = neoDevice->getDeviceBitfield();
    }

    NEO::AllocationProperties properties{rootDeviceIndex, true, desc->size, allocType, false, false, deviceBitfield};
    properties.flags.forceSystemMemory = !isPhysicalDeviceMem;
    properties.flags.isUSMHostAllocation = !isPhysicalDeviceMem;
    properties.flags.isHostInaccessibleAllocation = isPhysicalDeviceMem;

    NEO::GraphicsAllocation *allocation = nullptr;

    if (importMemory) {
        NEO::MemoryManager::OsHandleData osHandleData{static_cast<uint64_t>(importFd)};
        allocation = this->driverHandle->getMemoryManager()->createPhysicalGraphicsMemoryFromSharedHandle(osHandleData, properties);
    } else {
        properties.flags.shareable = true;
        allocation = this->driverHandle->getMemoryManager()->allocatePhysicalGraphicsMemory(properties);
    }

    if (!allocation) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    NEO::PhysicalMemoryAllocation *physicalMemoryAllocation = new NEO::PhysicalMemoryAllocation;
    physicalMemoryAllocation->allocation = allocation;
    physicalMemoryAllocation->device = neoDevice;
    physicalMemoryAllocation->ipcHandleTypeFlags = lookupTable.ipcHandleTypeFlags;
    auto lock = this->driverHandle->getMemoryManager()->lockPhysicalMemoryAllocationMap();
    this->driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().emplace(reinterpret_cast<void *>(allocation), physicalMemoryAllocation);
    *phPhysicalMemory = reinterpret_cast<ze_physical_mem_handle_t>(allocation);
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::getPhysicalMemProperties(ze_physical_mem_handle_t hPhysicalMemory,
                                              ze_physical_mem_properties_t *pMemProperties) {
    auto lock = this->driverHandle->getMemoryManager()->lockPhysicalMemoryAllocationMap();
    auto it = this->driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().find(static_cast<void *>(hPhysicalMemory));
    if (it == this->driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().end()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    auto allocationNode = it->second;
    auto allocation = allocationNode->allocation;

    pMemProperties->size = allocation->getUnderlyingBufferSize();

    if (pMemProperties->pNext) {
        ze_base_properties_t *extendedProperties =
            reinterpret_cast<ze_base_properties_t *>(pMemProperties->pNext);
        if (extendedProperties->stype == ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_FD) {
            ze_external_memory_export_fd_t *extendedMemoryExportProperties =
                reinterpret_cast<ze_external_memory_export_fd_t *>(extendedProperties);
            auto memoryManager = this->driverHandle->getMemoryManager();
            const bool fabricAccessible = (allocationNode->ipcHandleTypeFlags & ZE_IPC_MEM_HANDLE_TYPE_FLAG_FABRIC_ACCESSIBLE) &&
                                          !memoryManager->isReservedHandleDataExportUnsupported(allocation->getRootDeviceIndex());
            uint8_t reservedHandleDataStorage[sizeof(IpcOpaqueMemoryData::reservedHandleData)] = {0};
            // Shares the tracked handle with zeMemGetIpcHandle on this physical memory, so it takes the same memory type.
            const auto memoryType = getIpcMemoryType(getPhysicalMemoryType(*allocation), 0u);
            const IpcHandleExportData exportData{
                .alloc = allocation,
                .ptrAddress = castToUint64(hPhysicalMemory),
                .memoryType = static_cast<uint8_t>(memoryType),
                .reservedHandleData = fabricAccessible ? reservedHandleDataStorage : nullptr};
            // The export is tracked like an IPC handle, so destroyPhysicalMem or zeMemPutIpcHandle closes the fd.
            ze_ipc_mem_handle_t ipcHandle{};
            auto result = this->exportIpcHandle(exportData, nullptr, ipcHandle);
            if (result != ZE_RESULT_SUCCESS) {
                return result;
            }
            extendedMemoryExportProperties->fd = static_cast<int>(this->getIpcHandleKey(ipcHandle));
        } else {
            return ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION;
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::destroyPhysicalMem(ze_physical_mem_handle_t hPhysicalMemory) {
    std::map<void *, NEO::PhysicalMemoryAllocation *>::iterator it;
    auto lock = this->driverHandle->getMemoryManager()->lockPhysicalMemoryAllocationMap();
    it = this->driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().find(static_cast<void *>(hPhysicalMemory));
    if (it != this->driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().end()) {
        NEO::PhysicalMemoryAllocation *allocationNode = it->second;
        this->releaseIpcHandlesOfAllocation(allocationNode->allocation);
        this->driverHandle->getMemoryManager()->freeGraphicsMemory(allocationNode->allocation);
        this->driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().erase(it);
        delete allocationNode;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::mapVirtualMem(const void *ptr,
                                   size_t size,
                                   ze_physical_mem_handle_t hPhysicalMemory,
                                   size_t offset,
                                   ze_memory_access_attribute_t access) {
    std::map<void *, NEO::PhysicalMemoryAllocation *>::iterator physicalIt;
    NEO::PhysicalMemoryAllocation *allocationNode = nullptr;

    auto lockPhysical = this->driverHandle->getMemoryManager()->lockPhysicalMemoryAllocationMap();
    physicalIt = this->driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().find(static_cast<void *>(hPhysicalMemory));
    if (physicalIt != this->driverHandle->getMemoryManager()->getPhysicalMemoryAllocationMap().end()) {
        allocationNode = physicalIt->second;
    } else {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    const ze_result_t rangeResult = this->validateVirtualMemoryRange(ptr, size);
    if (rangeResult != ZE_RESULT_SUCCESS) {
        return rangeResult;
    }

    if (offset) {
        if (!this->isVirtualMemoryGranularityAligned(offset)) {
            return ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT;
        }

        // offset + size must stay within the physical allocation, otherwise the bind
        // would run past the physical BO. Checked overflow-safe against the size.
        const size_t physicalSize = allocationNode->allocation->getUnderlyingBufferSize();
        if ((offset > physicalSize) || ((physicalSize - offset) < size)) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    }

    NEO::VirtualMemoryReservation *virtualMemoryReservation = nullptr;
    auto lockVirtual = this->driverHandle->getMemoryManager()->lockVirtualMemoryReservationMap();

    // Without vm_bind one GEM handle can only be softpinned at a single VA, so a device physical
    // handle may hold at most one mapping.
    if (allocationNode->allocation->getAllocationType() == NEO::AllocationType::buffer &&
        !this->driverHandle->getMemoryManager()->supportsPhysicalDeviceMemoryMultiMapping(allocationNode->allocation->getRootDeviceIndex())) {
        for (const auto &reservationPair : this->driverHandle->getMemoryManager()->getVirtualMemoryReservationMap()) {
            for (const auto &mappedPair : reservationPair.second->mappedAllocations) {
                if (mappedPair.second->physicalHandle == static_cast<void *>(hPhysicalMemory)) {
                    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "%s",
                                 "Mapping the same physical device memory to more than one virtual address is unsupported when vm_bind is not available. Returning ZE_RESULT_ERROR_UNSUPPORTED_FEATURE.\n");
                    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
                }
            }
        }
    }

    NEO::MemoryFlags mappingFlags = {};
    virtualMemoryReservation = findSupportedVirtualReservation(ptr, size);
    if (virtualMemoryReservation) {
        mappingFlags = virtualMemoryReservation->flags;
        switch (access) {
        case ZE_MEMORY_ACCESS_ATTRIBUTE_NONE:
            mappingFlags.readOnly = false;
            mappingFlags.noAccess = true;
            mappingFlags.readWrite = false;
            break;
        case ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE:
            mappingFlags.readOnly = false;
            mappingFlags.noAccess = false;
            mappingFlags.readWrite = true;
            break;
        case ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY:
            mappingFlags.readWrite = false;
            mappingFlags.noAccess = false;
            mappingFlags.readOnly = true;
            break;
        default:
            return ZE_RESULT_ERROR_INVALID_ENUMERATION;
        }
        virtualMemoryReservation->flags = mappingFlags;
        if (virtualMemoryReservation->mappedAllocations.size() > 0) {
            std::map<void *, NEO::MemoryMappedRange *>::iterator physicalMapIt;
            physicalMapIt = virtualMemoryReservation->mappedAllocations.find(const_cast<void *>(ptr));
            if (physicalMapIt != virtualMemoryReservation->mappedAllocations.end()) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        }
    } else {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto maxRootDeviceIndex = allocationNode->allocation->getRootDeviceIndex();
    for (const auto contextRootDeviceIndex : this->rootDeviceIndices) {
        maxRootDeviceIndex = std::max(maxRootDeviceIndex, contextRootDeviceIndex);
    }
    if (allocationNode->allocation->getAllocationType() == NEO::AllocationType::buffer) {
        auto rootDeviceIndex = allocationNode->allocation->getRootDeviceIndex();
        NEO::SvmAllocationData allocData(maxRootDeviceIndex);
        if (!this->driverHandle->getMemoryManager()->mapPhysicalDeviceMemoryToVirtualMemory(allocData.gpuAllocations, allocationNode->allocation, reinterpret_cast<uint64_t>(ptr), size, &mappingFlags, offset)) {
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        auto mappedAllocation = allocData.gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
        allocData.cpuAllocation = nullptr;
        allocData.device = allocationNode->device;
        allocData.size = size;
        allocData.pageSizeForAlignment = MemoryConstants::pageSize64k;
        allocData.setAllocId(++this->driverHandle->svmAllocsManager->allocationsCounter);
        allocData.memoryType = InternalMemoryType::reservedDeviceMemory;
        allocData.virtualReservationData = virtualMemoryReservation;
        allocData.ipcHandleTypeFlags = allocationNode->ipcHandleTypeFlags;
        allocData.mappedPhysicalOffset = offset;
        // This makes the mapping available across all engines and tiles of the root device before zeVirtualMemMap returns.
        // With vm_bind it establishes the binding; without vm_bind it adds the mapping to the
        // persistent residency set.
        NEO::MemoryOperationsHandler *memoryOperationsIface = allocationNode->device->getRootDeviceEnvironment().memoryOperationsInterface.get();
        auto success = memoryOperationsIface->makeResident(allocationNode->device->getRootDevice(), std::span<NEO::GraphicsAllocation *>(&mappedAllocation, 1), false, true);
        ze_result_t res = changeMemoryOperationStatusToL0ResultType(success);
        if (res == ZE_RESULT_SUCCESS) {
            mappedAllocation->setUserManagedResidency(true);
            allocData.gpuAllocations.setStorageOwnerRootDeviceIndex(rootDeviceIndex);
            res = this->mapPhysicalDeviceMemoryToPeers(allocData.gpuAllocations, *allocationNode, *virtualMemoryReservation, castToUint64(ptr), size, offset, mappingFlags);
        }
        if (res != ZE_RESULT_SUCCESS) {
            NEO::OsContext *osContext = &allocationNode->device->getDefaultEngine().commandStreamReceiver->getOsContext();
            this->driverHandle->getMemoryManager()->unMapPhysicalDeviceMemoryFromVirtualMemory(allocData.gpuAllocations, mappedAllocation, castToUint64(ptr), size, osContext);
            return res;
        }
        NEO::MemoryMappedRange *mappedRange = new NEO::MemoryMappedRange;
        mappedRange->ptr = ptr;
        mappedRange->size = size;
        mappedRange->mappedAllocation = *allocationNode;
        mappedRange->mappedAllocation.allocation = mappedAllocation;
        mappedRange->physicalHandle = static_cast<void *>(hPhysicalMemory);
        mappedRange->mappedPhysicalOffset = offset;
        mappedRange->flags = mappingFlags;
        virtualMemoryReservation->mappedAllocations.emplace(const_cast<void *>(ptr), mappedRange);
        virtualMemoryReservation->largestMappedRangeSize = std::max(virtualMemoryReservation->largestMappedRangeSize, size);
        this->driverHandle->getSvmAllocsManager()->insertSVMAlloc(allocData);
        return ZE_RESULT_SUCCESS;
    } else {
        NEO::SvmAllocationData allocData(maxRootDeviceIndex);
        auto memoryManager = this->driverHandle->getMemoryManager();
        const size_t previousFoldPrefix = virtualMemoryReservation->foldPrefixSize;
        if ((offset != 0u) && memoryManager->isPhysicalHostMemoryOffsetFoldRequired(allocationNode->allocation->getRootDeviceIndex())) {
            // Object byte 0 lands at (ptr - offset); anywhere but the base reaches back over a mapped window.
            if (castToUint64(ptr) != virtualMemoryReservation->virtualAddressRange.address) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
            if (offset > previousFoldPrefix) {
                if (!memoryManager->reserveExactCpuAddress(castToUint64(ptr) - offset, offset - previousFoldPrefix)) {
                    return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
                }
                virtualMemoryReservation->foldPrefixSize = offset;
            }
        }
        if (!memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, allocData.gpuAllocations, allocationNode->allocation, castToUint64(ptr), size, offset, virtualMemoryReservation->isSvmReservation)) {
            if (virtualMemoryReservation->foldPrefixSize != previousFoldPrefix) {
                const uint64_t claimedBase = castToUint64(ptr) - virtualMemoryReservation->foldPrefixSize;
                memoryManager->freeCpuAddress({claimedBase, virtualMemoryReservation->foldPrefixSize - previousFoldPrefix});
                virtualMemoryReservation->foldPrefixSize = previousFoldPrefix;
            }
            return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
        }
        const ze_result_t res = this->makePhysicalHostMemoryMappingResident(allocData.gpuAllocations, allocationNode->allocation->getRootDeviceIndex(), *virtualMemoryReservation);
        if (res != ZE_RESULT_SUCCESS) {
            memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(allocData.gpuAllocations, allocData.gpuAllocations.getGraphicsAllocation(allocationNode->allocation->getRootDeviceIndex()), castToUint64(ptr), size, virtualMemoryReservation->isSvmReservation);
            return res;
        }
        allocData.cpuAllocation = nullptr;
        allocData.device = nullptr;
        allocData.size = size;
        allocData.pageSizeForAlignment = MemoryConstants::pageSize2M;
        allocData.setAllocId(++this->driverHandle->svmAllocsManager->allocationsCounter);
        allocData.memoryType = InternalMemoryType::reservedHostMemory;
        allocData.virtualReservationData = virtualMemoryReservation;
        allocData.ipcHandleTypeFlags = allocationNode->ipcHandleTypeFlags;
        allocData.mappedPhysicalOffset = offset;
        NEO::MemoryMappedRange *mappedRange = new NEO::MemoryMappedRange;
        mappedRange->ptr = ptr;
        mappedRange->size = size;
        mappedRange->mappedAllocation = *allocationNode;
        mappedRange->mappedAllocation.allocation = allocData.gpuAllocations.getGraphicsAllocation(allocationNode->allocation->getRootDeviceIndex());
        mappedRange->physicalHandle = static_cast<void *>(hPhysicalMemory);
        mappedRange->mappedPhysicalOffset = offset;
        mappedRange->flags = mappingFlags;
        virtualMemoryReservation->mappedAllocations.emplace(const_cast<void *>(ptr), mappedRange);
        virtualMemoryReservation->largestMappedRangeSize = std::max(virtualMemoryReservation->largestMappedRangeSize, size);
        this->driverHandle->getSvmAllocsManager()->insertSVMAlloc(allocData);
        return ZE_RESULT_SUCCESS;
    }
}

ze_result_t Context::makePhysicalHostMemoryMappingResident(const NEO::MultiGraphicsAllocation &gpuAllocations, uint32_t ownerRootDeviceIndex, const NEO::VirtualMemoryReservation &reservation) {
    for (auto mappedAllocation : gpuAllocations.getGraphicsAllocations()) {
        if (mappedAllocation == nullptr) {
            continue;
        }
        const auto rootDeviceIndex = mappedAllocation->getRootDeviceIndex();
        const bool isRangeReserved = rootDeviceIndex == ownerRootDeviceIndex || reservation.isSvmReservation ||
                                     std::find(reservation.rootDeviceIndices.begin(), reservation.rootDeviceIndices.end(), rootDeviceIndex) != reservation.rootDeviceIndices.end();
        // Without vm_bind one GEM handle cannot be resident at several VAs, so residency stays with the command lists.
        if (!isRangeReserved || !this->driverHandle->getMemoryManager()->supportsPhysicalDeviceMemoryMultiMapping(rootDeviceIndex)) {
            continue;
        }
        const auto rootDevice = Device::fromHandle(this->devices.at(rootDeviceIndex))->getNEODevice()->getRootDevice();
        const auto status = rootDevice->getRootDeviceEnvironment().memoryOperationsInterface->makeResident(rootDevice, std::span<NEO::GraphicsAllocation *>(&mappedAllocation, 1), false, true);
        if (status != NEO::MemoryOperationsStatus::success) {
            return changeMemoryOperationStatusToL0ResultType(status);
        }
        mappedAllocation->setUserManagedResidency(true);
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::mapPhysicalDeviceMemoryToPeers(NEO::MultiGraphicsAllocation &gpuAllocations, const NEO::PhysicalMemoryAllocation &physicalAllocation, const NEO::VirtualMemoryReservation &reservation, uint64_t gpuRange, size_t size, size_t offset, const NEO::MemoryFlags &mappingFlags) {
    const auto ownerRootDeviceIndex = physicalAllocation.allocation->getRootDeviceIndex();
    const auto isRangeReservedOnRootDevice = [&reservation](uint32_t rootDeviceIndex) {
        return reservation.isSvmReservation || std::find(reservation.rootDeviceIndices.begin(), reservation.rootDeviceIndices.end(), rootDeviceIndex) != reservation.rootDeviceIndices.end();
    };
    RootDeviceIndicesContainer peerRootDeviceIndices;
    for (const auto rootDeviceIndex : this->rootDeviceIndices) {
        if (rootDeviceIndex == ownerRootDeviceIndex || !isRangeReservedOnRootDevice(rootDeviceIndex)) {
            continue;
        }
        const auto peerDevice = Device::fromHandle(this->devices.at(rootDeviceIndex))->getNEODevice()->getRootDevice();
        // A compact page table block that maps local memory cannot also map memory imported from another device.
        if (!peerDevice->getHardwareInfo().caps.compactPageTableForLocalMemory && peerDevice->canAccessPeer(physicalAllocation.device)) {
            peerRootDeviceIndices.pushUnique(rootDeviceIndex);
        }
    }
    if (peerRootDeviceIndices.size() == 0u) {
        return ZE_RESULT_SUCCESS;
    }

    if (!this->driverHandle->getMemoryManager()->mapPhysicalDeviceMemoryToPeerVirtualMemory(peerRootDeviceIndices, gpuAllocations, physicalAllocation.allocation, gpuRange, size, &mappingFlags, offset)) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    for (const auto rootDeviceIndex : peerRootDeviceIndices) {
        auto peerAllocation = gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
        if (peerAllocation == nullptr) {
            continue;
        }
        const auto peerDevice = Device::fromHandle(this->devices.at(rootDeviceIndex))->getNEODevice()->getRootDevice();
        const auto status = peerDevice->getRootDeviceEnvironment().memoryOperationsInterface->makeResident(peerDevice, std::span<NEO::GraphicsAllocation *>(&peerAllocation, 1), false, true);
        if (status != NEO::MemoryOperationsStatus::success) {
            return changeMemoryOperationStatusToL0ResultType(status);
        }
        peerAllocation->setUserManagedResidency(true);
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::unMapVirtualMem(const void *ptr, size_t size) {
    const ze_result_t rangeResult = this->validateVirtualMemoryRange(ptr, size);
    if (rangeResult != ZE_RESULT_SUCCESS) {
        return rangeResult;
    }

    auto memManager = this->driverHandle->getMemoryManager();
    auto lockVirtual = memManager->lockVirtualMemoryReservationMap();

    const uint64_t rangeStart = castToUint64(ptr);
    const uint64_t rangeEnd = rangeStart + size;

    auto &reservationMap = memManager->getVirtualMemoryReservationMap();

    auto getReservationBounds = [&]() {
        auto reservationBegin = reservationMap.lower_bound(const_cast<void *>(ptr));

        if (reservationBegin != reservationMap.begin()) {
            auto prev = std::prev(reservationBegin);
            const uint64_t prevEnd = castToUint64(prev->first) + prev->second->virtualAddressRange.size;
            if (prevEnd > rangeStart) {
                reservationBegin = prev;
            }
        }

        auto reservationEnd = std::find_if_not(
            reservationBegin,
            reservationMap.end(),
            [&](auto &reservation) { return castToUint64(reservation.first) < rangeEnd; });

        return std::pair{reservationBegin, reservationEnd};
    };

    bool anyFailed = false;
    auto [reservationBegin, reservationEnd] = getReservationBounds();

    std::for_each(reservationBegin, reservationEnd, [&](auto &reservation) {
        if (!this->unMapPhysicalMemoryMappingsLocked(reservation.second, rangeStart, rangeEnd)) {
            anyFailed = true;
        }
    });

    return anyFailed ? ZE_RESULT_ERROR_UNKNOWN : ZE_RESULT_SUCCESS;
}

bool Context::unMapPhysicalMemoryMappingsLocked(NEO::VirtualMemoryReservation *virtualMemoryReservation, uint64_t rangeStart, uint64_t rangeEnd) {
    auto memManager = this->driverHandle->getMemoryManager();
    NEO::SVMAllocsManager *svmAllocsManager = this->driverHandle->getSvmAllocsManager();
    auto &mappedAllocations = virtualMemoryReservation->mappedAllocations;

    bool anyFailed = false;
    auto mapBeginIt = mappedAllocations.lower_bound(reinterpret_cast<void *>(rangeStart));
    auto mapEndIt = std::find_if_not(
        mapBeginIt,
        mappedAllocations.end(),
        [&](auto &alloc) { return castToUint64(alloc.first) < rangeEnd; });

    for (auto &it = mapBeginIt; it != mapEndIt;) {
        auto &alloc = *it;
        const uint64_t mappingVa = castToUint64(alloc.first);
        const size_t mappingSize = alloc.second->size;
        const uint64_t mappingEnd = mappingVa + mappingSize;

        if (mappingEnd > rangeEnd) {
            ++it;
            continue;
        }

        NEO::PhysicalMemoryAllocation *physicalAllocation = &alloc.second->mappedAllocation;
        auto allocation = physicalAllocation->allocation;
        NEO::SvmAllocationData *allocData = svmAllocsManager->getSVMAlloc(
            reinterpret_cast<void *>(allocation->getGpuAddress()));
        DEBUG_BREAK_IF(allocData == nullptr);

        for (auto gpuAllocation : allocData->gpuAllocations.getGraphicsAllocations()) {
            if (gpuAllocation) {
                this->releaseIpcHandlesOfAllocation(gpuAllocation);
            }
        }
        this->freePeerAllocationsFromAll(reinterpret_cast<void *>(allocData->gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress()), false);

        bool retVal = false;
        if (allocation->getAllocationType() == NEO::AllocationType::buffer) {
            NEO::MultiGraphicsAllocation gpuAllocations = allocData->gpuAllocations;
            svmAllocsManager->removeSVMAlloc(*allocData);
            NEO::OsContext *osContext = &physicalAllocation->device->getDefaultEngine().commandStreamReceiver->getOsContext();
            retVal = memManager->unMapPhysicalDeviceMemoryFromVirtualMemory(
                gpuAllocations, allocation, mappingVa, mappingSize, osContext);
        } else {
            NEO::MultiGraphicsAllocation gpuAllocations = allocData->gpuAllocations;
            svmAllocsManager->removeSVMAlloc(*allocData);
            retVal = memManager->unMapPhysicalHostMemoryFromVirtualMemory(
                gpuAllocations, allocation, mappingVa, mappingSize, virtualMemoryReservation->isSvmReservation);
        }

        if (!retVal) {
            anyFailed = true;
        }

        delete alloc.second;
        it = mappedAllocations.erase(it);
    }

    return !anyFailed;
}

ze_result_t Context::setVirtualMemAccessAttribute(const void *ptr,
                                                  size_t size,
                                                  ze_memory_access_attribute_t access) {
    NEO::VirtualMemoryReservation *virtualMemoryReservation = nullptr;
    auto lockVirtual = this->driverHandle->getMemoryManager()->lockVirtualMemoryReservationMap();
    virtualMemoryReservation = findSupportedVirtualReservation(ptr, size);
    if (!virtualMemoryReservation) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto applyAccessAttribute = [access](NEO::MemoryFlags &flags) {
        switch (access) {
        case ZE_MEMORY_ACCESS_ATTRIBUTE_NONE:
            flags.readOnly = false;
            flags.noAccess = true;
            flags.readWrite = false;
            return true;
        case ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE:
            flags.readOnly = false;
            flags.noAccess = false;
            flags.readWrite = true;
            return true;
        case ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY:
            flags.readWrite = false;
            flags.noAccess = false;
            flags.readOnly = true;
            return true;
        default:
            return false;
        }
    };

    // Each mapping in the range is updated on its own, with its own offset and size. The mapping
    // allocation is kept, as kernels and command lists may already reference it.
    struct MappingToUpdate {
        const void *ptr;
        NEO::MemoryMappedRange *mappedRange;
        NEO::MemoryFlags previousFlags;
        NEO::MemoryFlags newFlags;
        NEO::MultiGraphicsAllocation *allocationsToReapplyAccess;
    };
    auto memoryManager = this->driverHandle->getMemoryManager();
    StackVec<MappingToUpdate, 4> mappingsToUpdate;
    const uint64_t rangeStart = castToUint64(ptr);
    const uint64_t rangeEnd = rangeStart + size;
    auto &mappedAllocations = virtualMemoryReservation->mappedAllocations;
    const uint64_t firstCandidateMappingStart = rangeStart - std::min<uint64_t>(rangeStart, virtualMemoryReservation->largestMappedRangeSize);
    const auto candidatesEnd = mappedAllocations.lower_bound(addrToPtr(rangeEnd));
    for (auto mappingIt = mappedAllocations.lower_bound(addrToPtr(firstCandidateMappingStart)); mappingIt != candidatesEnd; ++mappingIt) {
        auto &[mappedPtr, mappedRange] = *mappingIt;
        const uint64_t mappingStart = castToUint64(mappedPtr);
        const uint64_t mappingEnd = mappingStart + mappedRange->size;
        if (mappingEnd <= rangeStart) {
            continue;
        }
        NEO::MemoryFlags newFlags = mappedRange->flags;
        if (!applyAccessAttribute(newFlags)) {
            return ZE_RESULT_ERROR_INVALID_ENUMERATION;
        }
        if (newFlags == mappedRange->flags) {
            continue;
        }
        const bool reapplyAccessFlags = memoryManager->appliesVirtualMemoryAccessFlags(*mappedRange->mappedAllocation.allocation);
        if (!memoryManager->allowsPeerImportOfVirtualMemory(*mappedRange->mappedAllocation.allocation, newFlags) && !this->driverHandle->getPeerAllocationsFn()(mappedPtr).empty()) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "%s",
                         "Restricting the access of a virtual memory mapping that a peer device has imported is unsupported. Returning ZE_RESULT_ERROR_UNSUPPORTED_FEATURE.\n");
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        // A fragment of a mapping cannot be remapped on its own; without a remap only the recorded flags change.
        if (reapplyAccessFlags && (mappingStart < rangeStart || mappingEnd > rangeEnd)) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        NEO::MultiGraphicsAllocation *allocationsToReapplyAccess = nullptr;
        if (reapplyAccessFlags) {
            auto allocData = this->driverHandle->getSvmAllocsManager()->getSVMAlloc(mappedPtr);
            UNRECOVERABLE_IF(allocData == nullptr);
            allocationsToReapplyAccess = &allocData->gpuAllocations;
        }
        mappingsToUpdate.push_back({mappedPtr, mappedRange, mappedRange->flags, newFlags, allocationsToReapplyAccess});
    }

    auto updateMappingAccess = [&](const MappingToUpdate &mapping, const NEO::MemoryFlags &flags) {
        if (mapping.allocationsToReapplyAccess == nullptr) {
            return true;
        }
        for (auto allocation : mapping.allocationsToReapplyAccess->getGraphicsAllocations()) {
            if (allocation != nullptr && memoryManager->appliesVirtualMemoryAccessFlags(*allocation) &&
                !memoryManager->updatePhysicalDeviceMemoryMappingAccess(*allocation, castToUint64(mapping.ptr), &flags, static_cast<size_t>(mapping.mappedRange->mappedPhysicalOffset))) {
                return false;
            }
        }
        return true;
    };
    auto restoreMappingAccess = [&](const MappingToUpdate &mapping) {
        if (updateMappingAccess(mapping, mapping.previousFlags)) {
            mapping.mappedRange->flags = mapping.previousFlags;
            return;
        }
        const uint64_t mappingStart = castToUint64(mapping.ptr);
        const uint64_t mappingEnd = mappingStart + mapping.mappedRange->size;
        this->unMapPhysicalMemoryMappingsLocked(virtualMemoryReservation, mappingStart, mappingEnd);
        virtualMemoryReservation->flags.readWrite = false;
        virtualMemoryReservation->flags.readOnly = false;
        virtualMemoryReservation->flags.noAccess = true;
    };

    for (size_t mappingIndex = 0; mappingIndex < mappingsToUpdate.size(); mappingIndex++) {
        auto &mapping = mappingsToUpdate[mappingIndex];
        if (!updateMappingAccess(mapping, mapping.newFlags)) {
            for (size_t restoreIndex = 0; restoreIndex <= mappingIndex; restoreIndex++) {
                restoreMappingAccess(mappingsToUpdate[restoreIndex]);
            }
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        mapping.mappedRange->flags = mapping.newFlags;
    }

    NEO::MemoryFlags newReservationFlags = virtualMemoryReservation->flags;
    if (!applyAccessAttribute(newReservationFlags)) {
        return ZE_RESULT_ERROR_INVALID_ENUMERATION;
    }
    virtualMemoryReservation->flags = newReservationFlags;
    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::getVirtualMemAccessAttribute(const void *ptr,
                                                  size_t size,
                                                  ze_memory_access_attribute_t *access,
                                                  size_t *outSize) {
    NEO::VirtualMemoryReservation *virtualMemoryReservation = nullptr;
    auto lockVirtual = this->driverHandle->getMemoryManager()->lockVirtualMemoryReservationMap();
    virtualMemoryReservation = findSupportedVirtualReservation(ptr, size);
    if (virtualMemoryReservation) {
        // mappedAllocations is keyed by each mapping's base, so the mapping containing ptr is resolved
        // by walking back one entry. outSize stops at the next mapping, whose attributes may differ.
        const NEO::MemoryFlags *flags = &virtualMemoryReservation->flags;
        const uint64_t address = castToUint64(ptr);
        auto &mappedAllocations = virtualMemoryReservation->mappedAllocations;
        auto nextMappingIt = mappedAllocations.upper_bound(const_cast<void *>(ptr));
        uint64_t rangeEnd = virtualMemoryReservation->virtualAddressRange.address + virtualMemoryReservation->virtualAddressRange.size;
        if (nextMappingIt != mappedAllocations.end()) {
            rangeEnd = castToUint64(nextMappingIt->first);
        }
        if (nextMappingIt != mappedAllocations.begin()) {
            auto containingIt = std::prev(nextMappingIt);
            const uint64_t mappingEnd = castToUint64(containingIt->first) + containingIt->second->size;
            if (address < mappingEnd) {
                flags = &containingIt->second->flags;
                rangeEnd = mappingEnd;
            }
        }
        *outSize = static_cast<size_t>(rangeEnd - address);
        if (flags->readWrite) {
            *access = ZE_MEMORY_ACCESS_ATTRIBUTE_READWRITE;
        } else if (flags->readOnly) {
            *access = ZE_MEMORY_ACCESS_ATTRIBUTE_READONLY;
        } else {
            *access = ZE_MEMORY_ACCESS_ATTRIBUTE_NONE;
        }
        return ZE_RESULT_SUCCESS;
    } else {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
}

ze_result_t Context::createEventPool(const ze_event_pool_desc_t *desc,
                                     uint32_t numDevices,
                                     ze_device_handle_t *phDevices,
                                     ze_event_pool_handle_t *phEventPool) {
    ze_result_t result;
    EventPool *eventPool = EventPool::create(this->driverHandle, this, numDevices, phDevices, desc, result);

    if (eventPool == nullptr) {
        return result;
    }

    *phEventPool = eventPool->toHandle();

    return ZE_RESULT_SUCCESS;
}

ze_result_t Context::createImage(ze_device_handle_t hDevice,
                                 const ze_image_desc_t *desc,
                                 ze_image_handle_t *phImage) {
    return L0::Device::fromHandle(hDevice)->createImage(desc, phImage);
}

bool Context::isAllocationSuitableForCompression(const StructuresLookupTable &structuresLookupTable, Device &device, size_t allocSize) {
    auto &hwInfo = device.getHwInfo();
    auto &gfxCoreHelper = device.getGfxCoreHelper();
    auto neoDevice = device.getNEODevice();
    auto &l0GfxCoreHelper = neoDevice->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();

    if (!NEO::CompressionSelector::isUsmCompressionAllowed() || !l0GfxCoreHelper.usmCompressionSupported(hwInfo) ||
        !gfxCoreHelper.isBufferSizeSuitableForCompression(allocSize) || structuresLookupTable.uncompressedHint) {
        return false;
    }

    return structuresLookupTable.compressedHint;
}

ze_result_t Context::getPitchFor2dImage(
    ze_device_handle_t hDevice,
    size_t imageWidth,
    size_t imageHeight,
    unsigned int elementSizeInBytes,
    size_t *rowPitch) {

    return Image::getPitchFor2dImage(hDevice, imageWidth, imageHeight, elementSizeInBytes, rowPitch);
}

template <typename IpcDataT>
void Context::setIPCHandleData(const IpcHandleExportData &exportData, IpcDataT &ipcData) {
    std::map<uint64_t, IpcHandleTracking *>::iterator ipcHandleIterator;

    const uint64_t handle = exportData.handle;
    uint64_t ptrAddress = exportData.ptrAddress;
    ipcData = {};
    if constexpr (std::is_same_v<IpcDataT, IpcMemoryData>) {
        ipcData.handle = handle;
        ipcData.type = exportData.memoryType;
    }
    if constexpr (std::is_same_v<IpcDataT, IpcOpaqueMemoryData>) {
        const IpcHandleType handleType = this->settings.handleType;
        ipcData.memoryType = exportData.memoryType;
        ipcData.processId = NEO::SysCalls::getCurrentProcessId();
        ipcData.type = handleType;
        if (handleType == IpcHandleType::ntHandle) {
            ipcData.handle.reserved = handle;
            ipcData.opaqueHandle.reserved = handle;
        } else if (handleType == IpcHandleType::fdHandle) {
            // For fdHandle, we store the handle as an int
            ipcData.handle.fd = static_cast<int>(handle);
            ipcData.opaqueHandle.fd = static_cast<int>(handle);
        }
        ipcData.compressedMemory = exportData.alloc->isCompressionEnabled();
        memset(ipcData.reservedHandleData, 0, sizeof(IpcOpaqueMemoryData::reservedHandleData));
        if (exportData.reservedHandleData) {
            std::memcpy(ipcData.reservedHandleData, exportData.reservedHandleData, sizeof(IpcOpaqueMemoryData::reservedHandleData));
        }
    }

    if (exportData.usmPool) {
        ipcData.poolOffset = exportData.usmPool->getOffsetInPool(addrToPtr(ptrAddress));
        ptrAddress = exportData.usmPool->getPoolAddress();
    } else if (exportData.physicalOffset != 0) {
        ipcData.poolOffset = exportData.physicalOffset;
    }

    auto lock = this->driverHandle->lockIPCHandleMap();
    ipcHandleIterator = this->driverHandle->getIPCHandleMap().find(handle);
    if (ipcHandleIterator != this->driverHandle->getIPCHandleMap().end()) {
        ipcHandleIterator->second->refcnt += 1;
    } else {
        IpcHandleTracking *handleTracking = new IpcHandleTracking;
        handleTracking->alloc = exportData.alloc;
        handleTracking->handleId = exportData.handleId;
        handleTracking->refcnt = 1;
        handleTracking->ptr = ptrAddress;
        handleTracking->pooled = exportData.usmPool != nullptr;
        handleTracking->handleData = ipcData;
        this->driverHandle->getIPCHandleMap().emplace(handle, handleTracking);

        if constexpr (std::is_same_v<IpcDataT, IpcOpaqueMemoryData>) {
            handleTracking->hasReservedHandleData = exportData.reservedHandleData != nullptr;
            registerIpcHandleWithServer(handle);
        }
    }
}

std::once_flag Context::opaqueHandleResourcesOnceFlag;

void Context::initOpaqueHandleResources() {
    std::call_once(Context::opaqueHandleResourcesOnceFlag, [this]() {
        initOpaqueHandleResourcesImpl();
    });
}

uint8_t Context::isWddmOpaqueHandleSupported(IpcHandleType *handleType) {
    *handleType = IpcHandleType::ntHandle;
    return OpaqueHandlingType::nthandle;
}

template void Context::setIPCHandleData<IpcMemoryData>(const IpcHandleExportData &, IpcMemoryData &);
template void Context::setIPCHandleData<IpcOpaqueMemoryData>(const IpcHandleExportData &, IpcOpaqueMemoryData &);
} // namespace L0
