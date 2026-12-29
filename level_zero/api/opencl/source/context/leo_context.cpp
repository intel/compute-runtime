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
#include <span>

namespace NEO {
namespace LEO {

namespace {

template <typename Value, typename Projection>
ClDevice *findClDeviceBy(const std::vector<ClDevice *> &clDevices, const Value &value, Projection projection) {
    const auto clDeviceIt = std::ranges::find(clDevices, value, projection);
    return clDeviceIt != clDevices.end() ? *clDeviceIt : nullptr;
}

cl_int getClMemAllocType(ze_memory_type_t memoryType) {
    switch (memoryType) {
    case ZE_MEMORY_TYPE_HOST:
        return CL_MEM_TYPE_HOST_INTEL;
    case ZE_MEMORY_TYPE_DEVICE:
        return CL_MEM_TYPE_DEVICE_INTEL;
    case ZE_MEMORY_TYPE_SHARED:
        return CL_MEM_TYPE_SHARED_INTEL;
    default:
        return CL_MEM_TYPE_UNKNOWN_INTEL;
    }
}

cl_mem_alloc_flags_intel getClMemAllocFlags(SVMAllocsManager &svmAllocsManager, const void *ptr) {
    const auto allocData = svmAllocsManager.getSVMAlloc(ptr);
    if (allocData == nullptr) {
        return 0u;
    }
    const auto &allocFlags = allocData->allocationFlagsProperty.allocFlags;
    return (allocFlags.allocWriteCombined ? CL_MEM_ALLOC_WRITE_COMBINED_INTEL : 0u) |
           (allocFlags.usmInitialPlacementGpu ? CL_MEM_ALLOC_INITIAL_PLACEMENT_DEVICE_INTEL : 0u) |
           (allocFlags.usmInitialPlacementCpu ? CL_MEM_ALLOC_INITIAL_PLACEMENT_HOST_INTEL : 0u);
}

} // namespace

Context::Context(const cl_context_properties *properties, ze_context_handle_t contextHandle, cl_uint numDevices, const cl_device_id *devices, bool externalHandle)
    : sharingFunctions(SharingType::MAX_SHARING_VALUE), contextProperties(copyPropertyList(properties)), contextHandle(contextHandle), externalHandle(externalHandle) {
    std::vector<ze_device_handle_t> l0Devices;
    l0Devices.reserve(numDevices);
    this->clDevices.reserve(numDevices);
    for (const auto device : std::span(devices, numDevices)) {
        auto clDevice = castToObject<ClDevice>(device);
        const auto rootDeviceIndex = clDevice->getRootDeviceIndex();
        this->clDevices.push_back(clDevice);
        this->rootDeviceIndices.pushUnique(rootDeviceIndex);
        this->deviceBitfields[rootDeviceIndex] |= clDevice->getDevice().getDeviceBitfield();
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

    for (const auto *internalCmdLists : {&this->internalComputeCmdLists, &this->internalCopyCmdLists}) {
        for (const auto cmdList : std::views::values(*internalCmdLists)) {
            zeCommandListDestroy(cmdList);
        }
    }

    this->regularEventsManager.reset();

    if (!this->externalHandle && this->contextHandle) {
        zeContextDestroy(this->contextHandle);
    }

    for (const auto &[callback, userData] : std::views::reverse(this->callbacks)) {
        callback(this, userData);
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
    return this->obtainInternalCmdList(this->internalCopyCmdLists, rootDeviceIndex, ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT | ZE_COMMAND_QUEUE_FLAG_IN_ORDER, NEO::EngineGroupType::copy, cmdList);
}

ze_result_t Context::getInternalComputeCmdList(uint32_t rootDeviceIndex, ze_command_list_handle_t &cmdList) {
    return this->obtainInternalCmdList(this->internalComputeCmdLists, rootDeviceIndex, 0, NEO::EngineGroupType::compute, cmdList);
}

ze_result_t Context::obtainInternalCmdList(std::map<uint32_t, ze_command_list_handle_t> &internalCmdLists, uint32_t rootDeviceIndex, ze_command_queue_flags_t cmdListFlags, NEO::EngineGroupType engineGroupType, ze_command_list_handle_t &cmdList) {
    std::lock_guard<std::mutex> lock(this->internalCmdListsCreationMtx);

    if (const auto internalCmdListIt = internalCmdLists.find(rootDeviceIndex); internalCmdListIt != internalCmdLists.end()) {
        cmdList = internalCmdListIt->second;
        return ZE_RESULT_SUCCESS;
    }

    const auto clDevice = this->getClDeviceByRootDeviceIndex(rootDeviceIndex);
    UNRECOVERABLE_IF(clDevice == nullptr);

    const ze_command_queue_desc_t cmdListDesc = {.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC,
                                                 .flags = cmdListFlags,
                                                 .mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS,
                                                 .priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL};
    constexpr bool internalUsage = true;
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
    auto sharingBuilder = sharingFactory.build();
    std::set<cl_context_properties> parsedProperties{};

    for (auto properties = this->contextProperties.data(); properties != nullptr && *properties != 0; properties += 2) {
        auto propertyType = properties[0];
        auto propertyValue = properties[1];

        if (!parsedProperties.insert(propertyType).second) {
            return CL_INVALID_PROPERTY;
        }

        switch (propertyType) {
        case CL_CONTEXT_PLATFORM:
            if (castToObject<Platform>(reinterpret_cast<cl_platform_id>(propertyValue)) == nullptr) {
                return CL_INVALID_PLATFORM;
            }
            break;
        case CL_CONTEXT_SHOW_DIAGNOSTICS_INTEL:
        case CL_CONTEXT_L0_HANDLE_INTEL:
            break;
        case CL_CONTEXT_INTEROP_USER_SYNC:
            if (propertyValue != CL_FALSE && propertyValue != CL_TRUE) {
                return CL_INVALID_PROPERTY;
            }
            this->setInteropUserSyncEnabled(propertyValue == CL_TRUE);
            break;
        default:
            if (!sharingBuilder->processProperties(propertyType, propertyValue)) {
                return CL_INVALID_PROPERTY;
            }
            break;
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
        const std::vector<cl_device_id> deviceIds(this->clDevices.begin(), this->clDevices.end());
        return infoWriter.writeBytes(deviceIds.data(), deviceIds.size() * sizeof(cl_device_id));
    }

    case CL_CONTEXT_NUM_DEVICES:
        return infoWriter.writeValue(static_cast<cl_uint>(this->clDevices.size()));

    case CL_CONTEXT_PROPERTIES:
        return infoWriter.writeBytes(this->contextProperties.data(), this->contextProperties.size() * sizeof(cl_context_properties));

    case CL_CONTEXT_REFERENCE_COUNT:
        return infoWriter.writeValue(static_cast<cl_uint>(this->getReference()));

    case CL_CONTEXT_L0_HANDLE_INTEL:
        return infoWriter.writeValue(this->contextHandle);

    default: {
        size_t valueSize = GetInfo::invalidSourceSize;
        const auto value = this->getOsContextInfo(paramName, valueSize);
        return infoWriter.writeBytes(value, valueSize);
    }
    }
}

cl_int Context::getMemAllocInfo(const void *ptr,
                                cl_mem_info_intel paramName,
                                size_t paramValueSize,
                                void *paramValue,
                                size_t *paramValueSizeRet) {
    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);

    switch (paramName) {
    case CL_MEM_ALLOC_TYPE_INTEL:
    case CL_MEM_ALLOC_DEVICE_INTEL: {
        ze_memory_allocation_properties_t memoryProperties{};
        ze_device_handle_t l0Device = nullptr;
        if (const auto status = zeMemGetAllocProperties(this->contextHandle, ptr, &memoryProperties, &l0Device); status != ZE_RESULT_SUCCESS) {
            return L0ToClResultMapper(status);
        }
        if (paramName == CL_MEM_ALLOC_TYPE_INTEL) {
            return infoWriter.writeValue(getClMemAllocType(memoryProperties.type));
        }
        return infoWriter.writeValue<cl_device_id>(this->findClDevice(l0Device));
    }

    case CL_MEM_ALLOC_BASE_PTR_INTEL:
    case CL_MEM_ALLOC_SIZE_INTEL: {
        void *basePtr = nullptr;
        size_t allocSize = 0u;
        if (zeMemGetAddressRange(this->contextHandle, ptr, &basePtr, &allocSize) != ZE_RESULT_SUCCESS) {
            basePtr = nullptr;
            allocSize = 0u;
        }
        if (paramName == CL_MEM_ALLOC_BASE_PTR_INTEL) {
            return infoWriter.writeBytes(&basePtr, sizeof(uint64_t));
        }
        return infoWriter.writeValue(allocSize);
    }

    case CL_MEM_ALLOC_FLAGS_INTEL:
        return infoWriter.writeValue(getClMemAllocFlags(*this->getSvmAllocsManager(), ptr));

    default:
        return CL_INVALID_VALUE;
    }
}

ClDevice *Context::findClDevice(ze_device_handle_t l0Device) const {
    return findClDeviceBy(this->clDevices, l0Device, &ClDevice::getL0Handle);
}

ClDevice *Context::getClDeviceByRootDeviceIndex(uint32_t rootDeviceIndex) const {
    return findClDeviceBy(this->clDevices, rootDeviceIndex, &ClDevice::getRootDeviceIndex);
}

cl_int Context::getSupportedImageFormats(
    cl_mem_flags flags,
    cl_mem_object_type imageType,
    cl_uint numEntries,
    cl_image_format *imageFormats,
    cl_uint *numImageFormatsReturned) {
    size_t numImageFormats = 0;

    const auto &deviceInfo = this->getClDevice()->getDeviceInfo();
    const bool nv12ExtensionEnabled = deviceInfo.nv12Extension;
    const bool packedYuvExtensionEnabled = deviceInfo.packedYuvExtension;

    auto appendImageFormats = [&](std::span<const ClSurfaceFormatInfo> formats) {
        if (imageFormats != nullptr && numImageFormats < numEntries) {
            const auto numFormatsToCopy = std::min<size_t>(formats.size(), numEntries - numImageFormats);
            std::ranges::transform(formats.first(numFormatsToCopy), imageFormats + numImageFormats, &ClSurfaceFormatInfo::oclImageFormat);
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

L0::Context *Context::getL0Object() const { return L0::Context::fromHandle(this->contextHandle); }

SVMAllocsManager *Context::getSvmAllocsManager() const { return this->getL0Object()->getDriverHandle()->getSvmAllocsManager(); }

bool Context::isDeviceAssociated(const ClDevice &clDevice) const {
    return std::ranges::find(this->clDevices, &clDevice) != this->clDevices.end();
}

} // namespace LEO
} // namespace NEO
