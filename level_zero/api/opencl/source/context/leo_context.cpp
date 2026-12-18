/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/context/leo_context.h"

#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/engine_group_types.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/unified_memory_manager.h"

#include "level_zero/api/opencl/extensions/public/cl_ext_private.h"
#include "level_zero/api/opencl/source/event/regular_events_manager.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_info_writer.h"
#include "level_zero/api/opencl/source/helpers/leo_property_list.h"
#include "level_zero/api/opencl/source/helpers/leo_surface_formats.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/image/image.h"
#include <level_zero/ze_api.h>

#include <algorithm>
#include <ranges>
#include <set>

namespace NEO {
namespace LEO {

Context::Context(const cl_context_properties *properties, ze_context_handle_t contextHandle, cl_uint numDevices, const cl_device_id *devices, bool externalHandle) : contextHandle(contextHandle), externalHandle(externalHandle) {
    this->clDevices.reserve(numDevices);
    for (uint32_t i = 0; i < numDevices; ++i) {
        this->clDevices.push_back(NEO::LEO::castToObject<ClDevice>(devices[i]));
        this->rootDeviceIndices.pushUnique(this->clDevices.back()->getRootDeviceIndex());
    }

    for (const auto &rootDeviceIndex : this->rootDeviceIndices) {
        DeviceBitfield deviceBitfield{};
        for (const auto clDevice : this->clDevices) {
            if (clDevice->getRootDeviceIndex() == rootDeviceIndex) {
                deviceBitfield |= clDevice->getDevice().getDeviceBitfield();
            }
        }
        this->deviceBitfields.emplace(rootDeviceIndex, deviceBitfield);
    }

    this->storeProperties(properties);

    std::vector<ze_device_handle_t> l0Devices;
    l0Devices.reserve(this->clDevices.size());
    for (auto *clDevice : this->clDevices) {
        l0Devices.push_back(clDevice->getL0Handle());
    }
    this->regularEventsManager = std::make_unique<RegularEventsManager>(contextHandle, std::move(l0Devices));

    if (!this->clDevices.empty()) {
        this->platform = this->clDevices[0]->getPlatform();
        this->platform->incActiveContextCount();
    }
}

Context::~Context() {
    this->destroyPendingImageHandles();

    for (auto &[rootDeviceIndex, cmdList] : this->internalComputeCmdLists) {
        zeCommandListDestroy(cmdList);
    }
    for (auto &[rootDeviceIndex, cmdList] : this->internalCopyCmdLists) {
        zeCommandListDestroy(cmdList);
    }

    this->regularEventsManager.reset();

    if (!externalHandle && this->contextHandle) {
        zeContextDestroy(this->contextHandle);
    }

    for (auto callback : std::ranges::reverse_view(callbacks)) {
        callback.first(this, callback.second);
    }

    if (this->platform) {
        this->platform->decActiveContextCount();
    }
}

void Context::destroyImageHandles(std::vector<ze_image_handle_t> &&imageHandles, MemObj *parentMemObj) {
    this->destroyCompletedImageHandles();

    PendingImageDestroy pendingImageDestroy{std::move(imageHandles), parentMemObj};
    if (!this->areImageHandlesInUse(pendingImageDestroy.imageHandles)) {
        destroyImageHandlesNow(pendingImageDestroy);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(this->pendingImageDestroysMtx);
        if (this->getReference() != 0) {
            this->pendingImageDestroys.push_back(std::move(pendingImageDestroy));
            this->numPendingImageDestroys = this->pendingImageDestroys.size();
            return;
        }
    }
    this->waitAndDestroyImageHandles(pendingImageDestroy);
}

void Context::destroyCompletedImageHandles() {
    if (!this->hasPendingImageDestroys()) {
        return;
    }

    std::vector<PendingImageDestroy> completedImageDestroys;
    {
        std::lock_guard<std::mutex> lock(this->pendingImageDestroysMtx);
        const auto firstInUse = std::stable_partition(this->pendingImageDestroys.begin(), this->pendingImageDestroys.end(), [this](const PendingImageDestroy &pendingImageDestroy) {
            return !this->areImageHandlesInUse(pendingImageDestroy.imageHandles);
        });
        completedImageDestroys.assign(std::make_move_iterator(this->pendingImageDestroys.begin()), std::make_move_iterator(firstInUse));
        this->pendingImageDestroys.erase(this->pendingImageDestroys.begin(), firstInUse);
        this->numPendingImageDestroys = this->pendingImageDestroys.size();
    }

    for (const auto &completedImageDestroy : completedImageDestroys) {
        destroyImageHandlesNow(completedImageDestroy);
    }
}

void Context::destroyPendingImageHandles() {
    std::vector<PendingImageDestroy> imageDestroys;
    {
        std::lock_guard<std::mutex> lock(this->pendingImageDestroysMtx);
        imageDestroys.swap(this->pendingImageDestroys);
        this->numPendingImageDestroys = 0u;
    }

    for (const auto &imageDestroy : imageDestroys) {
        this->waitAndDestroyImageHandles(imageDestroy);
    }
}

bool Context::areImageHandlesInUse(const std::vector<ze_image_handle_t> &imageHandles) const {
    auto memoryManager = this->getClDevice()->getDevice().getMemoryManager();
    return std::ranges::any_of(imageHandles, [memoryManager](ze_image_handle_t imageHandle) {
        auto allocation = L0::Image::fromHandle(imageHandle)->getAllocation();
        return allocation != nullptr && memoryManager->allocInUse(*allocation);
    });
}

void Context::waitForImageHandlesCompletion(const std::vector<ze_image_handle_t> &imageHandles) const {
    auto memoryManager = this->getClDevice()->getDevice().getMemoryManager();
    for (const auto imageHandle : imageHandles) {
        auto allocation = L0::Image::fromHandle(imageHandle)->getAllocation();
        if (allocation != nullptr) {
            memoryManager->waitForEnginesCompletion(*allocation);
        }
    }
}

void Context::waitAndDestroyImageHandles(const PendingImageDestroy &pendingImageDestroy) const {
    if (!this->isTerminated()) {
        this->waitForImageHandlesCompletion(pendingImageDestroy.imageHandles);
    }
    destroyImageHandlesNow(pendingImageDestroy);
}

void Context::destroyImageHandlesNow(const PendingImageDestroy &pendingImageDestroy) {
    for (const auto imageHandle : pendingImageDestroy.imageHandles) {
        UNRECOVERABLE_IF(zeImageDestroy(imageHandle) != ZE_RESULT_SUCCESS);
    }
    // Must follow zeImageDestroy above - the parent owns the storage backing this image.
    if (pendingImageDestroy.parentMemObj) {
        pendingImageDestroy.parentMemObj->decRefInternal();
    }
}

namespace InternalCmdListFunctions {
CreateImmediateFunc createImmediate = static_cast<CreateImmediateFunc>(&L0::CommandList::createImmediate);
} // namespace InternalCmdListFunctions

ze_result_t Context::getInternalCopyCmdList(uint32_t rootDeviceIndex, ze_command_list_handle_t &cmdList) {
    return obtainInternalCmdList(this->internalCopyCmdLists, rootDeviceIndex, ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT | ZE_COMMAND_QUEUE_FLAG_IN_ORDER, NEO::EngineGroupType::copy, cmdList);
}

ze_result_t Context::getInternalComputeCmdList(uint32_t rootDeviceIndex, ze_command_list_handle_t &cmdList) {
    return obtainInternalCmdList(this->internalComputeCmdLists, rootDeviceIndex, 0, NEO::EngineGroupType::compute, cmdList);
}

ze_result_t Context::obtainInternalCmdList(std::map<uint32_t, ze_command_list_handle_t> &internalCmdLists, uint32_t rootDeviceIndex, ze_command_queue_flags_t cmdListFlags, NEO::EngineGroupType engineGroupType, ze_command_list_handle_t &cmdList) {
    std::lock_guard<std::mutex> lock(this->internalCmdListsCreationMtx);

    auto internalCmdListIt = internalCmdLists.find(rootDeviceIndex);
    if (internalCmdListIt != internalCmdLists.end()) {
        cmdList = internalCmdListIt->second;
        return ZE_RESULT_SUCCESS;
    }

    auto clDevice = getClDeviceByRootDeviceIndex(rootDeviceIndex);
    UNRECOVERABLE_IF(clDevice == nullptr);

    ze_command_queue_desc_t cmdListDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC,
                                           nullptr,
                                           0,
                                           0,
                                           cmdListFlags,
                                           ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS,
                                           ZE_COMMAND_QUEUE_PRIORITY_NORMAL};
    const auto internalUsage = true;
    auto resultValue = ZE_RESULT_SUCCESS;
    auto createdCmdList = InternalCmdListFunctions::createImmediate(clDevice->getL0Object(), &cmdListDesc, internalUsage, engineGroupType, resultValue);
    if (resultValue != ZE_RESULT_SUCCESS) {
        return resultValue;
    }
    createdCmdList->setCmdListContext(this->contextHandle);

    internalCmdLists.emplace(rootDeviceIndex, createdCmdList->toHandle());
    cmdList = createdCmdList->toHandle();
    return ZE_RESULT_SUCCESS;
}

cl_int Context::initialize() {
    sharingFunctions.resize(SharingType::MAX_SHARING_VALUE);

    auto sharingBuilder = sharingFactory.build();
    auto properties = this->contextProperties.data();

    std::set<cl_context_properties> parsedProperties{};

    if (properties != nullptr) {
        while (*properties != 0) {
            auto propertyType = properties[0];
            auto propertyValue = properties[1];
            properties += 2;

            auto insertRet = parsedProperties.insert(propertyType);
            if (!insertRet.second) {
                return CL_INVALID_PROPERTY;
            }

            switch (propertyType) {
            case CL_CONTEXT_PLATFORM: {
                auto pPlatform = NEO::LEO::castToObject<NEO::LEO::Platform>(reinterpret_cast<cl_platform_id>(propertyValue));
                if (!pPlatform) {
                    return CL_INVALID_PLATFORM;
                }
                break;
            }
            case CL_CONTEXT_SHOW_DIAGNOSTICS_INTEL:
            case CL_CONTEXT_L0_HANDLE_INTEL:
                break;
            case CL_CONTEXT_INTEROP_USER_SYNC:
                if (propertyValue != CL_FALSE && propertyValue != CL_TRUE) {
                    return CL_INVALID_PROPERTY;
                }
                this->setInteropUserSyncEnabled(propertyValue > 0);
                break;
            default: {
                if (sharingBuilder->processProperties(propertyType, propertyValue)) {
                    break;
                }
                return CL_INVALID_PROPERTY;
            }
            }
        }
    }

    cl_int errcodeRet = CL_SUCCESS;
    sharingBuilder->finalizeProperties(*this, errcodeRet);

    return errcodeRet;
}

cl_int Context::getInfo(cl_context_info paramName, size_t paramValueSize,
                        void *paramValue, size_t *paramValueSizeRet) {
    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);

    switch (paramName) {
    case CL_CONTEXT_DEVICES: {
        const std::vector<cl_device_id> devIDs(clDevices.begin(), clDevices.end());
        return infoWriter.writeBytes(devIDs.data(), devIDs.size() * sizeof(cl_device_id));
    }

    case CL_CONTEXT_NUM_DEVICES:
        return infoWriter.writeValue(static_cast<cl_uint>(clDevices.size()));

    case CL_CONTEXT_PROPERTIES:
        return infoWriter.writeBytes(this->contextProperties.data(), this->contextProperties.size() * sizeof(cl_context_properties));

    case CL_CONTEXT_REFERENCE_COUNT:
        return infoWriter.writeValue(static_cast<cl_uint>(this->getReference()));

    case CL_CONTEXT_L0_HANDLE_INTEL:
        return infoWriter.writeValue(this->contextHandle);

    default: {
        size_t valueSize = GetInfo::invalidSourceSize;
        const void *pValue = this->getOsContextInfo(paramName, &valueSize);
        return infoWriter.writeBytes(pValue, valueSize);
    }
    }
}

cl_int Context::getMemAllocInfo(const void *ptr,
                                cl_mem_info_intel paramName,
                                size_t paramValueSize,
                                void *paramValue,
                                size_t *paramValueSizeRet) {
    cl_int memAllocType = CL_MEM_TYPE_UNKNOWN_INTEL;
    void *basePtr = nullptr;
    size_t allocSize = 0u;
    cl_mem_alloc_flags_intel allocFlags = 0u;

    ze_memory_allocation_properties_t memoryProperties{};
    ze_device_handle_t l0Device = nullptr;

    switch (paramName) {
    case CL_MEM_ALLOC_TYPE_INTEL:
    case CL_MEM_ALLOC_DEVICE_INTEL: {
        auto status = zeMemGetAllocProperties(this->getL0ContextHandle(), ptr, &memoryProperties, &l0Device);
        if (ZE_RESULT_SUCCESS != status) {
            return L0ToClResultMapper(status);
        }
    } break;

    case CL_MEM_ALLOC_BASE_PTR_INTEL:
    case CL_MEM_ALLOC_SIZE_INTEL: {
        if (ZE_RESULT_SUCCESS != zeMemGetAddressRange(this->getL0ContextHandle(), ptr, &basePtr, &allocSize)) {
            basePtr = nullptr;
            allocSize = 0u;
        }
    } break;

    case CL_MEM_ALLOC_FLAGS_INTEL: {
        auto *svmAllocsManager = this->getSvmAllocsManager();
        if (svmAllocsManager) {
            auto *allocData = svmAllocsManager->getSVMAlloc(ptr);
            if (allocData) {
                const auto &storedAllocFlags = allocData->allocationFlagsProperty.allocFlags;
                allocFlags = (storedAllocFlags.allocWriteCombined ? CL_MEM_ALLOC_WRITE_COMBINED_INTEL : 0u) |
                             (storedAllocFlags.usmInitialPlacementGpu ? CL_MEM_ALLOC_INITIAL_PLACEMENT_DEVICE_INTEL : 0u) |
                             (storedAllocFlags.usmInitialPlacementCpu ? CL_MEM_ALLOC_INITIAL_PLACEMENT_HOST_INTEL : 0u);
            }
        }
    } break;
    }

    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);

    switch (paramName) {
    case CL_MEM_ALLOC_TYPE_INTEL:
        if (ZE_MEMORY_TYPE_HOST == memoryProperties.type) {
            memAllocType = CL_MEM_TYPE_HOST_INTEL;
        } else if (ZE_MEMORY_TYPE_DEVICE == memoryProperties.type) {
            memAllocType = CL_MEM_TYPE_DEVICE_INTEL;
        } else if (ZE_MEMORY_TYPE_SHARED == memoryProperties.type) {
            memAllocType = CL_MEM_TYPE_SHARED_INTEL;
        }
        return infoWriter.writeValue(memAllocType);

    case CL_MEM_ALLOC_DEVICE_INTEL:
        return infoWriter.writeValue<cl_device_id>(this->findClDevice(l0Device));

    case CL_MEM_ALLOC_BASE_PTR_INTEL:
        return infoWriter.writeBytes(&basePtr, sizeof(uint64_t));

    case CL_MEM_ALLOC_SIZE_INTEL:
        return infoWriter.writeValue(allocSize);

    case CL_MEM_ALLOC_FLAGS_INTEL:
        return infoWriter.writeValue(allocFlags);

    default:
        return CL_INVALID_VALUE;
    }
}

ClDevice *Context::findClDevice(ze_device_handle_t l0Device) const {
    for (auto device : this->clDevices) {
        if (l0Device == device->getL0Handle()) {
            return device;
        }
    }
    return nullptr;
}

ClDevice *Context::getClDeviceByRootDeviceIndex(uint32_t rootDeviceIndex) const {
    for (auto device : this->clDevices) {
        if (rootDeviceIndex == device->getRootDeviceIndex()) {
            return device;
        }
    }
    return nullptr;
}

cl_int Context::getSupportedImageFormats(
    cl_mem_flags flags,
    cl_mem_object_type imageType,
    cl_uint numEntries,
    cl_image_format *imageFormats,
    cl_uint *numImageFormatsReturned) {
    size_t numImageFormats = 0;

    const bool nv12ExtensionEnabled = getClDevice()->getDeviceInfo().nv12Extension;
    const bool packedYuvExtensionEnabled = getClDevice()->getDeviceInfo().packedYuvExtension;

    auto appendImageFormats = [&](std::span<const ClSurfaceFormatInfo> formats) {
        if (imageFormats) {
            size_t offset = numImageFormats;
            for (size_t i = 0; i < formats.size() && offset < numEntries; ++i) {
                imageFormats[offset++] = formats[i].oclImageFormat;
            }
        }
        numImageFormats += formats.size();
    };

    if (flags & CL_MEM_READ_ONLY) {
        appendImageFormats(SurfaceFormats::readOnly());
        if (SurfaceFormats::isImage2d(imageType) && nv12ExtensionEnabled) {
            appendImageFormats(SurfaceFormats::planarYuv());
        }
        if (SurfaceFormats::isImage2dOr2dArray(imageType)) {
            appendImageFormats(SurfaceFormats::readOnlyDepth());
        }
        if (SurfaceFormats::isImage2d(imageType) && packedYuvExtensionEnabled) {
            appendImageFormats(SurfaceFormats::packedYuv());
        }
    } else if (flags & CL_MEM_WRITE_ONLY) {
        appendImageFormats(SurfaceFormats::writeOnly());
        if (SurfaceFormats::isImage2dOr2dArray(imageType)) {
            appendImageFormats(SurfaceFormats::readWriteDepth());
        }
    } else if (nv12ExtensionEnabled && (flags & CL_MEM_NO_ACCESS_INTEL)) {
        appendImageFormats(SurfaceFormats::readOnly());
        if (SurfaceFormats::isImage2d(imageType)) {
            appendImageFormats(SurfaceFormats::planarYuv());
        }
    } else {
        appendImageFormats(SurfaceFormats::readWrite());
        if (SurfaceFormats::isImage2dOr2dArray(imageType)) {
            appendImageFormats(SurfaceFormats::readWriteDepth());
        }
    }
    if (numImageFormatsReturned) {
        *numImageFormatsReturned = static_cast<cl_uint>(numImageFormats);
    }
    return CL_SUCCESS;
}

ze_event_handle_t Context::obtainRegularEvent(bool timestamp, bool deferCacheFlushToHostSync) {
    auto event = this->regularEventsManager->obtainEvent(timestamp);
    if (event != nullptr) {
        L0::Event::fromHandle(event)->setCacheFlushDeferredToHostSync(deferCacheFlushToHostSync);
    }
    return event;
}

void Context::returnRegularEvent(ze_event_handle_t event, bool timestamp) {
    this->regularEventsManager->returnEvent(event, timestamp);
}

void Context::returnUnsubmittedRegularEvent(ze_event_handle_t event, bool timestamp) {
    this->regularEventsManager->returnUnsubmittedEvent(event, timestamp);
}

void Context::storeProperties(const cl_context_properties *properties) {
    this->contextProperties = copyPropertyList(properties);
}

L0::Context *Context::getL0Object() const { return L0::Context::fromHandle(this->contextHandle); }

SVMAllocsManager *Context::getSvmAllocsManager() const { return this->getL0Object()->getDriverHandle()->getSvmAllocsManager(); }

bool Context::isDeviceAssociated(const ClDevice &clDevice) const {
    return std::ranges::find(this->clDevices, &clDevice) != this->clDevices.end();
}

} // namespace LEO
} // namespace NEO
