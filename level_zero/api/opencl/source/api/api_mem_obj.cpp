/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/helpers/string.h"
#include "shared/source/memory_manager/memory_manager.h"

#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/cl_to_l0_handles.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include "level_zero/api/opencl/source/helpers/leo_surface_formats.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj_helper.h"
#include "level_zero/api/opencl/source/sharings/unified/leo_unified_buffer.h"
#include "level_zero/api/opencl/source/sharings/unified/leo_unified_sharing_types.h"
#include "level_zero/api/opencl/source/tracing/leo_tracing_notify.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/image/image_format_desc_helper.h"
#include "level_zero/core/source/image/image_imp.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"
#include <level_zero/ze_api.h>

#include "CL/cl.h"

#include <algorithm>

namespace NEO {
namespace LEO {

extern "C" {

cl_mem CL_API_CALL clCreateBuffer(cl_context context,
                                  cl_mem_flags flags,
                                  size_t size,
                                  void *hostPtr,
                                  cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateBuffer, &context, &flags, &size, &hostPtr, &errcodeRet);
    return tracingScope.exit(clCreateBufferWithProperties(context, nullptr, flags, size, hostPtr, errcodeRet));
}

cl_mem CL_API_CALL clCreateBufferWithProperties(cl_context context,
                                                const cl_mem_properties *properties,
                                                cl_mem_flags flags,
                                                size_t size,
                                                void *hostPtr,
                                                cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateBufferWithProperties, &context, &properties, &flags, &size, &hostPtr, &errcodeRet);
    NEO::LEO::MemoryProperties memoryProperties{};
    cl_mem_flags_intel flagsIntel = 0;
    cl_mem_alloc_flags_intel allocflags = 0;
    auto [retVal, pContext] = NEO::LEO::validateAndCast(std::make_tuple(context));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        if (errcodeRet) {
            *errcodeRet = retVal;
        }
        return tracingScope.exit(nullptr);
    }
    if ((false == NEO::LEO::ClMemoryPropertiesHelper::parseMemoryProperties(properties, memoryProperties, flags, flagsIntel, allocflags,
                                                                            NEO::LEO::ClMemoryPropertiesHelper::ObjType::buffer, *pContext))) {
        if (errcodeRet) {
            *errcodeRet = CL_INVALID_VALUE;
        }
        return tracingScope.exit(nullptr);
    }

    bool inputMemObjFound = false;
    auto inputMemObjHandle = NEO::LEO::MemObj::getMemObjProperties<uintptr_t>(properties, CL_MEM_L0_HANDLE_INTEL, &inputMemObjFound);

    if (memoryProperties.handleType) {
        retVal = CL_INVALID_PROPERTY;
        cl_mem tracingRetVal = nullptr;
        NEO::LEO::UnifiedSharingMemoryDescription extMem{};
        const auto &clDevices = pContext->getClDevices();
        const bool sizeAboveEveryDeviceLimit = std::all_of(clDevices.begin(), clDevices.end(), [size](const auto *clDevice) {
            return size > clDevice->getSharedDeviceInfo().maxMemAllocSize;
        });
        const auto externalMemoryHandleCount = NEO::LEO::MemObj::getMemObjHandleList(properties, CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR).size() +
                                               NEO::LEO::MemObj::getMemObjHandleList(properties, CL_EXTERNAL_MEMORY_HANDLE_OPAQUE_WIN32_KHR).size();
        if (externalMemoryHandleCount > 1) {
            retVal = CL_INVALID_PROPERTY;
        } else if (memoryProperties.flags.useHostPtr || memoryProperties.flags.allocHostPtr || memoryProperties.flags.copyHostPtr) {
            retVal = CL_INVALID_VALUE;
        } else if (hostPtr != nullptr) {
            retVal = CL_INVALID_HOST_PTR;
        } else if (size == 0 || (!memoryProperties.flags.allowUnrestrictedSize && sizeAboveEveryDeviceLimit)) {
            retVal = CL_INVALID_BUFFER_SIZE;
        } else if (!inputMemObjFound && NEO::LEO::Buffer::validateHandleType(memoryProperties, extMem)) {
            extMem.handle = reinterpret_cast<void *>(memoryProperties.handle);
            extMem.size = size;
            auto importDevice = NEO::LEO::UnifiedBuffer::selectExternalMemoryImportDevice(pContext, memoryProperties);
            auto buffer = NEO::LEO::UnifiedBuffer::importExternalMemoryBuffer(pContext, memoryProperties, flags, extMem, importDevice, &retVal);
            if (buffer) {
                buffer->storeProperties(properties);
                tracingRetVal = buffer;
            }
        }
        if (errcodeRet) {
            *errcodeRet = retVal;
        }
        return tracingScope.exit(tracingRetVal);
    }

    void *ptr = nullptr;
    void *cpuPtr = nullptr;
    ze_result_t ret = ZE_RESULT_SUCCESS;

    bool copyFromHostPtr = memoryProperties.flags.copyHostPtr || memoryProperties.flags.useHostPtr;
    bool hostMemoryAllocated = false;
    bool usesSvm = false;
    bool zeroCopy = false;

    if (inputMemObjFound) {
        ptr = reinterpret_cast<void *>(inputMemObjHandle);
    } else {
        ze_memory_compression_hints_ext_desc_t compressionHints{ZE_STRUCTURE_TYPE_MEMORY_COMPRESSION_HINTS_EXT_DESC, nullptr};
        if (memoryProperties.flags.compressedHint) {
            compressionHints.flags = ZE_MEMORY_COMPRESSION_HINTS_EXT_FLAG_COMPRESSED;
        } else if (memoryProperties.flags.uncompressedHint) {
            compressionHints.flags = ZE_MEMORY_COMPRESSION_HINTS_EXT_FLAG_UNCOMPRESSED;
        }

        const bool preferHostMemory = memoryProperties.flags.forceHostMemory ||
                                      (debugManager.flags.LeoBufferMemory.get() == 1);
        const bool isDiscrete = pContext->getL0Object()->getDriverHandle()->getMemoryManager()->isLocalMemorySupported(pContext->getClDevice()->getRootDeviceIndex());
        const bool useHostMemory = preferHostMemory ||
                                   (memoryProperties.flags.useHostPtr && !isDiscrete && debugManager.flags.LeoBufferMemory.get() != 0);

        auto allocData = pContext->getSvmAllocsManager()->getSVMAlloc(hostPtr);
        bool copyFromHostUsm = false;
        if (memoryProperties.flags.useHostPtr && allocData) {
            auto rootDeviceIndex = pContext->getClDevice()->getRootDeviceIndex();
            auto allocationEndAddress = allocData->gpuAllocations.getGraphicsAllocation(rootDeviceIndex)->getGpuAddress() + allocData->size;
            auto bufferEndAddress = castToUint64(hostPtr) + size;

            if ((size > allocData->size) || (bufferEndAddress > allocationEndAddress)) {
                ret = ZE_RESULT_ERROR_INVALID_SIZE;
            } else if (isDiscrete && allocData->memoryType == InternalMemoryType::hostUnifiedMemory) {
                copyFromHostUsm = true;
            } else {
                usesSvm = true;
                ptr = cpuPtr = hostPtr;
                copyFromHostPtr = false;
            }
        }
        if (ret == ZE_RESULT_SUCCESS && !usesSvm) {
            ptr = copyFromHostUsm ? nullptr : NEO::LEO::Buffer::tryImportUserPtr(pContext, hostPtr, size, memoryProperties, useHostMemory);
            if (nullptr != ptr) {
                copyFromHostPtr = false;
                zeroCopy = true;
            } else {
                hostMemoryAllocated = useHostMemory;
                if (hostMemoryAllocated) {
                    ze_host_mem_alloc_desc_t hostAllocDesc{ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC, nullptr, 0};
                    ret = zeMemAllocHost(pContext->getL0ContextHandle(), &hostAllocDesc, size, 0, &ptr);
                    cpuPtr = ptr;
                } else {
                    ze_device_mem_alloc_desc_t deviceAllocDesc{ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC, compressionHints.flags ? &compressionHints : nullptr, 0, 0};
                    if (pContext->isSingleDeviceContext()) {
                        ret = zeMemAllocDevice(pContext->getL0ContextHandle(), &deviceAllocDesc, size, 0, pContext->getL0Object()->getDevices().begin()->second, &ptr);
                    } else {
                        ze_host_mem_alloc_desc_t sharedHostDesc{ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC, nullptr, 0};
                        ret = zeMemAllocShared(pContext->getL0ContextHandle(), &deviceAllocDesc, &sharedHostDesc, size, 0, nullptr, &ptr);
                    }
                }
            }
        }
    }

    if (memoryProperties.flags.useHostPtr) {
        cpuPtr = hostPtr;
    }

    ze_command_list_handle_t internalCopyCmdList = nullptr;
    if (ret == ZE_RESULT_SUCCESS && copyFromHostPtr && !hostMemoryAllocated) {
        ret = pContext->getInternalCopyCmdList(internalCopyCmdList);
        if (ret != ZE_RESULT_SUCCESS && !inputMemObjFound) {
            zeMemFree(pContext->getL0ContextHandle(), ptr);
        }
    }

    if (errcodeRet) {
        *errcodeRet = L0ToClResultMapper(ret);
    }

    if (ret != ZE_RESULT_SUCCESS) {
        return tracingScope.exit(nullptr);
    }

    if (copyFromHostPtr && hostMemoryAllocated) {
        memcpy_s(ptr, size, hostPtr, size);
    } else if (copyFromHostPtr) {
        {
            auto lock = pContext->lockInternalCopy();
            zeCommandListAppendMemoryCopy(internalCopyCmdList,
                                          ptr,
                                          hostPtr,
                                          size,
                                          nullptr,
                                          0,
                                          nullptr);
        }
        zeCommandListHostSynchronize(internalCopyCmdList, std::numeric_limits<uint64_t>::max());
    }
    auto buffer = new NEO::LEO::Buffer(pContext, memoryProperties, flags, ptr, cpuPtr, size, inputMemObjFound);
    buffer->storeProperties(properties);
    buffer->setUsesSvm(usesSvm);
    buffer->setZeroCopy(zeroCopy);
    return tracingScope.exit(buffer);
}

cl_mem CL_API_CALL clCreateBufferWithPropertiesINTEL(cl_context context,
                                                     const cl_mem_properties_intel *properties,
                                                     cl_mem_flags flags,
                                                     size_t size,
                                                     void *hostPtr,
                                                     cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateBufferWithPropertiesINTEL, &context, &properties, &flags, &size, &hostPtr, &errcodeRet);
    return tracingScope.exit(clCreateBufferWithProperties(context, properties, flags, size, hostPtr, errcodeRet));
}

cl_mem CL_API_CALL clCreateSubBuffer(cl_mem buffer,
                                     cl_mem_flags flags,
                                     cl_buffer_create_type bufferCreateType,
                                     const void *bufferCreateInfo,
                                     cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateSubBuffer, &buffer, &flags, &bufferCreateType, &bufferCreateInfo, &errcodeRet);
    auto [ret, parentBuffer] = NEO::LEO::validateAndCast(std::make_tuple(NEO::LEO::BufferObj{buffer}));
    const cl_buffer_region *region = reinterpret_cast<const cl_buffer_region *>(bufferCreateInfo);
    NEO::LEO::Buffer *subBuffer = nullptr;
    if (ret == CL_SUCCESS && CL_SUCCESS == (ret = parentBuffer->validateSubBufferRegion(region))) {
        cl_mem_flags_intel emptyFlagsIntel = 0;
        subBuffer = parentBuffer->createSubBuffer(flags, emptyFlagsIntel, region);
    }
    if (errcodeRet) {
        *errcodeRet = ret;
    }
    return tracingScope.exit(subBuffer);
}

cl_mem CL_API_CALL clCreateImage(cl_context context,
                                 cl_mem_flags flags,
                                 const cl_image_format *imageFormat,
                                 const cl_image_desc *imageDesc,
                                 void *hostPtr,
                                 cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateImage, &context, &flags, &imageFormat, &imageDesc, &hostPtr, &errcodeRet);
    return tracingScope.exit(clCreateImageWithProperties(context, nullptr, flags, imageFormat, imageDesc, hostPtr, errcodeRet));
}

cl_mem CL_API_CALL clCreateImageWithProperties(cl_context context,
                                               const cl_mem_properties *properties,
                                               cl_mem_flags flags,
                                               const cl_image_format *imageFormat,
                                               const cl_image_desc *imageDesc,
                                               void *hostPtr,
                                               cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateImageWithProperties, &context, &properties, &flags, &imageFormat, &imageDesc, &hostPtr, &errcodeRet);
    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);

    auto [retVal, pContext] = NEO::LEO::validateAndCast(std::make_tuple(context));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        err.set(retVal);
        return tracingScope.exit(nullptr);
    }

    if (!pContext->getClDevice()->getHardwareInfo().capabilityTable.supportsImages) {
        err.set(CL_INVALID_OPERATION);
        return tracingScope.exit(nullptr);
    }

    if (imageDesc == nullptr) [[unlikely]] {
        err.set(CL_INVALID_IMAGE_DESCRIPTOR);
        return tracingScope.exit(nullptr);
    }

    NEO::LEO::MemoryProperties memoryProperties{};
    cl_mem_flags_intel flagsIntel = 0;
    cl_mem_flags_intel emptyFlagsIntel = 0;
    cl_mem_alloc_flags_intel allocflags = 0;
    if ((false == NEO::LEO::ClMemoryPropertiesHelper::parseMemoryProperties(nullptr, memoryProperties, flags, emptyFlagsIntel, allocflags,
                                                                            NEO::LEO::ClMemoryPropertiesHelper::ObjType::image, *pContext)) ||
        (false == NEO::MemObjHelper::validateMemoryPropertiesForImage(memoryProperties, flags, emptyFlagsIntel, imageDesc->mem_object,
                                                                      *pContext))) [[unlikely]] {
        err.set(CL_INVALID_VALUE);
        return tracingScope.exit(nullptr);
    }

    if ((false == NEO::LEO::ClMemoryPropertiesHelper::parseMemoryProperties(properties, memoryProperties, flags, flagsIntel, allocflags,
                                                                            NEO::LEO::ClMemoryPropertiesHelper::ObjType::image, *pContext)) ||
        (false == NEO::MemObjHelper::validateMemoryPropertiesForImage(memoryProperties, flags, flagsIntel, imageDesc->mem_object,
                                                                      *pContext))) [[unlikely]] {
        err.set(CL_INVALID_PROPERTY);
        return tracingScope.exit(nullptr);
    }

    const bool isHostPtrUsed = (hostPtr != nullptr);
    const bool areHostPtrFlagsUsed = memoryProperties.flags.copyHostPtr || memoryProperties.flags.useHostPtr;
    if (isHostPtrUsed != areHostPtrFlagsUsed) [[unlikely]] {
        err.set(CL_INVALID_HOST_PTR);
        return tracingScope.exit(nullptr);
    }

    const auto formatResult = NEO::LEO::validateImageFormat(imageFormat);
    if (formatResult != CL_SUCCESS) [[unlikely]] {
        err.set(formatResult);
        return tracingScope.exit(nullptr);
    }

    ze_image_handle_t imageHandle{};
    std::map<uint32_t, ze_image_handle_t> extraImageHandles{};
    ze_result_t ret = ZE_RESULT_SUCCESS;
    ze_image_desc_t l0imageDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};
    cl_image_format resolvedFormat{};

    bool inputMemObjFound = false;
    auto inputImageHandles = NEO::LEO::MemObj::getMemObjHandleList(properties, CL_IMAGE_L0_HANDLE_INTEL, &inputMemObjFound);

    if (inputMemObjFound && (inputImageHandles.size() != pContext->getRootDeviceIndices().size())) [[unlikely]] {
        err.set(CL_INVALID_PROPERTY);
        return tracingScope.exit(nullptr);
    }

    if (!inputMemObjFound && imageDesc->mem_object == nullptr) {
        const auto validationResult = NEO::LEO::validateStandaloneImageDescriptor(*pContext->getClDevice(),
                                                                                  memoryProperties,
                                                                                  flags,
                                                                                  imageFormat,
                                                                                  imageDesc,
                                                                                  hostPtr);
        if (validationResult != CL_SUCCESS) [[unlikely]] {
            err.set(validationResult);
            return tracingScope.exit(nullptr);
        }
    }

    if (inputMemObjFound) {
        const auto &rootDeviceIndices = pContext->getRootDeviceIndices();
        for (const auto inputImageHandle : inputImageHandles) {
            const auto handle = reinterpret_cast<ze_image_handle_t>(inputImageHandle);
            if (handle == nullptr) [[unlikely]] {
                err.set(CL_INVALID_PROPERTY);
                return tracingScope.exit(nullptr);
            }
            const auto rootDeviceIndex = L0::Image::fromHandle(handle)->getDevice()->getRootDeviceIndex();
            if (std::find(rootDeviceIndices.begin(), rootDeviceIndices.end(), rootDeviceIndex) == rootDeviceIndices.end() ||
                extraImageHandles.contains(rootDeviceIndex)) [[unlikely]] {
                err.set(CL_INVALID_PROPERTY);
                return tracingScope.exit(nullptr);
            }
            extraImageHandles[rootDeviceIndex] = handle;
        }

        auto primaryImage = extraImageHandles.extract(rootDeviceIndices[0]);
        imageHandle = primaryImage.mapped();
        auto l0Image = static_cast<L0::ImageImp *>(L0::Image::fromHandle(imageHandle));
        l0imageDesc = l0Image->getImageDesc();
        resolvedFormat.image_channel_data_type = L0::getClChannelDataType(l0imageDesc.format);
        resolvedFormat.image_channel_order = L0::getClChannelOrder(l0imageDesc.format, l0Image->isSrgb());
    } else {
        auto parentMemObj = NEO::LEO::castToObject<NEO::LEO::MemObj>(imageDesc->mem_object);
        auto device = pContext->getL0Object()->getDevices().begin()->second;

        if ((imageDesc->image_type == CL_MEM_OBJECT_IMAGE1D_BUFFER) && ((parentMemObj == nullptr) || !parentMemObj->isBuffer())) [[unlikely]] {
            err.set(CL_INVALID_IMAGE_DESCRIPTOR);
            return tracingScope.exit(nullptr);
        }

        if (parentMemObj && parentMemObj->isImage()) {
            auto parentImage = static_cast<NEO::LEO::Image *>(parentMemObj);
            const uint32_t planeIndex = static_cast<uint32_t>(imageDesc->image_depth);
            if (planeIndex > 1) [[unlikely]] {
                err.set(CL_INVALID_IMAGE_DESCRIPTOR);
                return tracingScope.exit(nullptr);
            }

            const auto &parentImgDesc = parentImage->getL0Object()->getImageInfo().imgDesc;
            l0imageDesc.type = ZE_IMAGE_TYPE_2D;
            l0imageDesc.width = static_cast<uint32_t>(parentImgDesc.imageWidth);
            l0imageDesc.height = static_cast<uint32_t>(parentImgDesc.imageHeight);
            l0imageDesc.depth = 1;

            NEO::LEO::Image::clToL0ImageFormat(l0imageDesc.format, imageFormat->image_channel_order, imageFormat->image_channel_data_type);

            ze_image_view_planar_ext_desc_t planarDesc{ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXT_DESC};
            planarDesc.planeIndex = planeIndex;
            planarDesc.pNext = l0imageDesc.pNext;
            l0imageDesc.pNext = &planarDesc;

            ze_srgb_ext_desc_t srgbExtDesc{ZE_STRUCTURE_TYPE_SRGB_EXT_DESC, l0imageDesc.pNext, NEO::LEO::Image::isSRGB(imageFormat->image_channel_order)};
            l0imageDesc.pNext = &srgbExtDesc;

            ret = zeImageViewCreateExp(pContext->getL0ContextHandle(), device, &l0imageDesc, parentImage->getL0Handle(), &imageHandle);

            resolvedFormat = *imageFormat;
        } else {
            l0imageDesc.miplevels = imageDesc->num_mip_levels;
            l0imageDesc.width = static_cast<uint32_t>(imageDesc->image_width);
            l0imageDesc.height = static_cast<uint32_t>(NEO::LEO::SurfaceFormats::getImageHeight(*imageDesc));
            l0imageDesc.depth = static_cast<uint32_t>(NEO::LEO::SurfaceFormats::getImageDepth(*imageDesc));
            l0imageDesc.arraylevels = static_cast<uint32_t>(NEO::LEO::SurfaceFormats::getImageArraySize(*imageDesc));

            l0imageDesc.type = NEO::LEO::Image::clToL0ImageType(imageDesc->image_type);
            NEO::LEO::Image::clToL0ImageFormat(l0imageDesc.format, imageFormat->image_channel_order, imageFormat->image_channel_data_type);

            if (imageDesc->image_type == CL_MEM_OBJECT_IMAGE1D_BUFFER) {
                const auto effectiveFlags = NEO::LEO::Buffer::inheritFlags(flags, parentMemObj->getFlags());
                const auto surfaceFormat = NEO::LEO::Image::getSurfaceFormatFromTable(effectiveFlags, imageFormat);
                if (surfaceFormat == nullptr) [[unlikely]] {
                    err.set(CL_IMAGE_FORMAT_NOT_SUPPORTED);
                    return tracingScope.exit(nullptr);
                }
                // Level Zero takes the width of a buffer image in bytes, OpenCL in pixels.
                l0imageDesc.width = imageDesc->image_width * surfaceFormat->surfaceFormat.imageElementSizeInBytes;
            }

            ze_srgb_ext_desc_t srgbExtDesc{ZE_STRUCTURE_TYPE_SRGB_EXT_DESC, l0imageDesc.pNext, NEO::LEO::Image::isSRGB(imageFormat->image_channel_order)};
            l0imageDesc.pNext = &srgbExtDesc;

            ze_image_pitched_exp_desc_t imageFromBuffer{ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC};

            if (parentMemObj && parentMemObj->isBuffer()) {
                imageFromBuffer.ptr = static_cast<NEO::LEO::Buffer *>(parentMemObj)->getUsmPtr();
                imageFromBuffer.pNext = l0imageDesc.pNext;
                l0imageDesc.pNext = &imageFromBuffer;
            }

            const size_t effectiveRowPitch = NEO::LEO::Image::getRowPitchForImageFromBuffer(flags, imageFormat, imageDesc);

            ze_custom_pitch_exp_desc_t customPitchDesc{ZE_STRUCTURE_TYPE_CUSTOM_PITCH_EXP_DESC};
            if (parentMemObj && parentMemObj->isBuffer() && (effectiveRowPitch != 0 || imageDesc->image_slice_pitch != 0) &&
                imageDesc->image_type != CL_MEM_OBJECT_IMAGE1D_BUFFER) {
                customPitchDesc.rowPitch = effectiveRowPitch;
                customPitchDesc.slicePitch = imageDesc->image_slice_pitch;
                customPitchDesc.pNext = l0imageDesc.pNext;
                l0imageDesc.pNext = &customPitchDesc;
            }

            L0::ze_depth_stencil_format_ext_desc_t depthStencilDesc{};
            if (imageFormat->image_channel_order == CL_DEPTH_STENCIL) {
                if (imageFormat->image_channel_data_type == CL_UNORM_INT24) {
                    depthStencilDesc.format = L0::ZE_DEPTH_STENCIL_FORMAT_D24_UNORM_S8_UINT;
                } else {
                    depthStencilDesc.format = L0::ZE_DEPTH_STENCIL_FORMAT_D32_FLOAT_S8X24_UINT;
                }
                depthStencilDesc.pNext = l0imageDesc.pNext;
                l0imageDesc.pNext = &depthStencilDesc;
            }

            ret = zeImageCreate(pContext->getL0ContextHandle(),
                                device,
                                &l0imageDesc,
                                &imageHandle);
            if (ret != ZE_RESULT_SUCCESS && pContext->hasPendingImageDestroys()) {
                pContext->destroyCompletedImageHandles();
                ret = zeImageCreate(pContext->getL0ContextHandle(),
                                    device,
                                    &l0imageDesc,
                                    &imageHandle);
            }

            if (ret == ZE_RESULT_SUCCESS && !pContext->isSingleDeviceContext()) {
                const auto primaryRootDeviceIndex = pContext->getL0Object()->getDevices().begin()->first;
                for (auto clDevice : pContext->getClDevices()) {
                    const auto extraRootDeviceIndex = clDevice->getRootDeviceIndex();
                    if (extraRootDeviceIndex == primaryRootDeviceIndex || extraImageHandles.contains(extraRootDeviceIndex)) {
                        continue;
                    }
                    ze_image_handle_t extraImageHandle{};
                    if (zeImageCreate(pContext->getL0ContextHandle(), clDevice->getL0Handle(), &l0imageDesc, &extraImageHandle) == ZE_RESULT_SUCCESS) {
                        extraImageHandles[extraRootDeviceIndex] = extraImageHandle;
                    }
                }
            }

            resolvedFormat = *imageFormat;
        }
    }

    if (ret != ZE_RESULT_SUCCESS) [[unlikely]] {
        err.set(L0ToClResultMapper(ret));
        return tracingScope.exit(nullptr);
    }

    void *cpuPtr = nullptr;
    if (memoryProperties.flags.useHostPtr) {
        cpuPtr = hostPtr;
    }

    ze_command_list_handle_t internalCopyCmdList = nullptr;
    if (memoryProperties.flags.copyHostPtr || memoryProperties.flags.useHostPtr) {
        ret = pContext->getInternalCopyCmdList(internalCopyCmdList);
    }

    if (internalCopyCmdList != nullptr) {
        {
            auto lock = pContext->lockInternalCopy();
            if (NEO::LEO::isNV12Image(imageFormat)) {
                auto device = pContext->getL0Object()->getDevices().begin()->second;
                const auto l0ContextHandle = pContext->getL0ContextHandle();
                const uint32_t nv12Width = static_cast<uint32_t>(l0imageDesc.width);
                const uint32_t nv12Height = l0imageDesc.height;
                const uint32_t rowPitch = imageDesc->image_row_pitch != 0 ? static_cast<uint32_t>(imageDesc->image_row_pitch) : nv12Width;

                auto writePlane = [&](uint32_t planeIndex, cl_channel_order channelOrder, uint32_t planeWidth, uint32_t planeHeight, const void *planePtr) {
                    ze_image_desc_t planeDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};
                    planeDesc.type = ZE_IMAGE_TYPE_2D;
                    planeDesc.width = planeWidth;
                    planeDesc.height = planeHeight;
                    planeDesc.depth = 1;
                    NEO::LEO::Image::clToL0ImageFormat(planeDesc.format, channelOrder, CL_UNORM_INT8);

                    ze_image_view_planar_ext_desc_t planarDesc{ZE_STRUCTURE_TYPE_IMAGE_VIEW_PLANAR_EXT_DESC};
                    planarDesc.planeIndex = planeIndex;
                    planeDesc.pNext = &planarDesc;

                    ze_image_handle_t planeHandle{};
                    if (zeImageViewCreateExp(l0ContextHandle, device, &planeDesc, imageHandle, &planeHandle) == ZE_RESULT_SUCCESS) {
                        ze_image_region_t planeRegion{0u, 0u, 0u, planeWidth, planeHeight, 1u};
                        ret = zeCommandListAppendImageCopyFromMemoryExt(internalCopyCmdList, planeHandle, planePtr, &planeRegion, rowPitch, 0, nullptr, 0, nullptr);
                        zeImageDestroy(planeHandle);
                    }
                };

                writePlane(0, CL_R, nv12Width, nv12Height, hostPtr);
                writePlane(1, CL_RG, nv12Width / 2, nv12Height / 2, ptrOffset(hostPtr, static_cast<size_t>(rowPitch) * nv12Height));
            } else {
                uint32_t regionHeight = std::max(l0imageDesc.height, 1u);
                uint32_t regionDepth = std::max(l0imageDesc.depth, 1u);
                if (l0imageDesc.type == ZE_IMAGE_TYPE_1DARRAY) {
                    regionHeight = std::max(l0imageDesc.arraylevels, 1u);
                } else if (l0imageDesc.type == ZE_IMAGE_TYPE_2DARRAY) {
                    regionDepth = std::max(l0imageDesc.arraylevels, 1u);
                }
                ze_image_region_t region{0u, 0u, 0u, static_cast<uint32_t>(l0imageDesc.width),
                                         regionHeight, regionDepth};
                ret = zeCommandListAppendImageCopyFromMemoryExt(internalCopyCmdList,
                                                                imageHandle,
                                                                hostPtr,
                                                                &region,
                                                                static_cast<uint32_t>(imageDesc->image_row_pitch),
                                                                static_cast<uint32_t>(imageDesc->image_slice_pitch),
                                                                nullptr, 0, nullptr);
            }
        }
        zeCommandListHostSynchronize(internalCopyCmdList, std::numeric_limits<uint64_t>::max());
    }

    if (ret != ZE_RESULT_SUCCESS) [[unlikely]] {
        if (!inputMemObjFound) {
            if (imageHandle) {
                zeImageDestroy(imageHandle);
            }
            for (auto &extraImageHandle : extraImageHandles) {
                zeImageDestroy(extraImageHandle.second);
            }
        }
        err.set(L0ToClResultMapper(ret));
        return tracingScope.exit(nullptr);
    }

    cl_mem associatedMemObject = inputMemObjFound ? nullptr : imageDesc->mem_object;
    auto image = new NEO::LEO::Image(pContext, memoryProperties, flags, imageHandle, cpuPtr, nullptr, inputMemObjFound, resolvedFormat, associatedMemObject);
    image->setOwnerRootDeviceIndex(inputMemObjFound ? pContext->getRootDeviceIndices()[0]
                                                    : pContext->getL0Object()->getDevices().begin()->first);
    for (auto &[extraRootDeviceIndex, extraImageHandle] : extraImageHandles) {
        image->addPerDeviceHandle(extraRootDeviceIndex, extraImageHandle);
    }
    image->storeProperties(properties);
    image->setHostPtrRowPitch(imageDesc->image_row_pitch);
    image->setHostPtrSlicePitch(imageDesc->image_slice_pitch);

    return tracingScope.exit(image);
}

cl_mem CL_API_CALL clCreateImageWithPropertiesINTEL(cl_context context,
                                                    const cl_mem_properties_intel *properties,
                                                    cl_mem_flags flags,
                                                    const cl_image_format *imageFormat,
                                                    const cl_image_desc *imageDesc,
                                                    void *hostPtr,
                                                    cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateImageWithPropertiesINTEL, &context, &properties, &flags, &imageFormat, &imageDesc, &hostPtr, &errcodeRet);
    return tracingScope.exit(clCreateImageWithProperties(context, properties, flags, imageFormat, imageDesc, hostPtr, errcodeRet));
}

// deprecated OpenCL 1.1
cl_mem CL_API_CALL clCreateImage2D(cl_context context,
                                   cl_mem_flags flags,
                                   const cl_image_format *imageFormat,
                                   size_t imageWidth,
                                   size_t imageHeight,
                                   size_t imageRowPitch,
                                   void *hostPtr,
                                   cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateImage2D, &context, &flags, &imageFormat, &imageWidth, &imageHeight, &imageRowPitch, &hostPtr, &errcodeRet);
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE2D;
    imageDesc.image_width = imageWidth;
    imageDesc.image_height = imageHeight;
    imageDesc.image_row_pitch = imageRowPitch;
    return tracingScope.exit(clCreateImageWithProperties(context, nullptr, flags, imageFormat, &imageDesc, hostPtr, errcodeRet));
}

// deprecated OpenCL 1.1
cl_mem CL_API_CALL clCreateImage3D(cl_context context,
                                   cl_mem_flags flags,
                                   const cl_image_format *imageFormat,
                                   size_t imageWidth,
                                   size_t imageHeight,
                                   size_t imageDepth,
                                   size_t imageRowPitch,
                                   size_t imageSlicePitch,
                                   void *hostPtr,
                                   cl_int *errcodeRet) {
    TRACING_ENTER(ClCreateImage3D, &context, &flags, &imageFormat, &imageWidth, &imageHeight, &imageDepth, &imageRowPitch, &imageSlicePitch, &hostPtr, &errcodeRet);
    cl_image_desc imageDesc{};
    imageDesc.image_type = CL_MEM_OBJECT_IMAGE3D;
    imageDesc.image_width = imageWidth;
    imageDesc.image_height = imageHeight;
    imageDesc.image_depth = imageDepth;
    imageDesc.image_row_pitch = imageRowPitch;
    imageDesc.image_slice_pitch = imageSlicePitch;
    return tracingScope.exit(clCreateImageWithProperties(context, nullptr, flags, imageFormat, &imageDesc, hostPtr, errcodeRet));
}

cl_int CL_API_CALL clRetainMemObject(cl_mem memobj) {
    TRACING_ENTER(ClRetainMemObject, &memobj);
    auto [retVal, pMemObj] = NEO::LEO::validateAndCast(std::make_tuple(memobj));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    pMemObj->incRefApi();
    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clReleaseMemObject(cl_mem memobj) {
    TRACING_ENTER(ClReleaseMemObject, &memobj);
    auto [retVal, pMemObj] = NEO::LEO::validateAndCast(std::make_tuple(memobj));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    pMemObj->decRefApi();
    return tracingScope.exit(CL_SUCCESS);
}

cl_int CL_API_CALL clGetSupportedImageFormats(cl_context context,
                                              cl_mem_flags flags,
                                              cl_mem_object_type imageType,
                                              cl_uint numEntries,
                                              cl_image_format *imageFormats,
                                              cl_uint *numImageFormats) {
    TRACING_ENTER(ClGetSupportedImageFormats, &context, &flags, &imageType, &numEntries, &imageFormats, &numImageFormats);
    auto [retVal, pContext] = NEO::LEO::validateAndCast(std::make_tuple(context));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    cl_int tracingRetVal = CL_SUCCESS;
    if (pContext->getClDevice()->getHardwareInfo().capabilityTable.supportsImages) {
        tracingRetVal = pContext->getSupportedImageFormats(flags,
                                                           imageType,
                                                           numEntries,
                                                           imageFormats,
                                                           numImageFormats);
    } else if (numImageFormats) {
        *numImageFormats = 0u;
    }
    return tracingScope.exit(tracingRetVal);
}

cl_int CL_API_CALL clGetMemObjectInfo(cl_mem memobj,
                                      cl_mem_info paramName,
                                      size_t paramValueSize,
                                      void *paramValue,
                                      size_t *paramValueSizeRet) {
    TRACING_ENTER(ClGetMemObjectInfo, &memobj, &paramName, &paramValueSize, &paramValue, &paramValueSizeRet);
    auto [retVal, pMemObj] = NEO::LEO::validateAndCast(std::make_tuple(memobj));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(pMemObj->getMemObjectInfo(paramName, paramValueSize, paramValue, paramValueSizeRet));
}

cl_int CL_API_CALL clGetImageInfo(cl_mem image,
                                  cl_image_info paramName,
                                  size_t paramValueSize,
                                  void *paramValue,
                                  size_t *paramValueSizeRet) {
    TRACING_ENTER(ClGetImageInfo, &image, &paramName, &paramValueSize, &paramValue, &paramValueSizeRet);
    auto [retVal, pImage] = NEO::LEO::validateAndCast(std::make_tuple(NEO::LEO::ImageObj{image}));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    return tracingScope.exit(pImage->getImageInfo(paramName, paramValueSize, paramValue, paramValueSizeRet));
}

cl_int CL_API_CALL clGetImageParamsINTEL(cl_context context,
                                         const cl_image_format *imageFormat,
                                         const cl_image_desc *imageDesc,
                                         size_t *imageRowPitch,
                                         size_t *imageSlicePitch) {
    TRACING_ENTER(ClGetImageParamsINTEL, &context, &imageFormat, &imageDesc, &imageRowPitch, &imageSlicePitch);
    return tracingScope.exit(CL_INVALID_OPERATION);
}

cl_int CL_API_CALL clSetMemObjectDestructorCallback(cl_mem memobj,
                                                    void(CL_CALLBACK *funcNotify)(cl_mem, void *),
                                                    void *userData) {
    TRACING_ENTER(ClSetMemObjectDestructorCallback, &memobj, &funcNotify, &userData);
    auto [retVal, pMemObj] = NEO::LEO::validateAndCast(std::make_tuple(memobj), std::make_tuple(reinterpret_cast<void *>(funcNotify)));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return tracingScope.exit(retVal);
    }

    pMemObj->addCallback(funcNotify, userData);
    return tracingScope.exit(CL_SUCCESS);
}

cl_mem CL_API_CALL clCreatePipe(cl_context context,
                                cl_mem_flags flags,
                                cl_uint pipePacketSize,
                                cl_uint pipeMaxPackets,
                                const cl_pipe_properties *properties,
                                cl_int *errcodeRet) {
    TRACING_ENTER(ClCreatePipe, &context, &flags, &pipePacketSize, &pipeMaxPackets, &properties, &errcodeRet);
    ErrorCodeHelper err(errcodeRet, CL_INVALID_OPERATION);
    return tracingScope.exit(nullptr);
}

cl_int CL_API_CALL clGetPipeInfo(cl_mem pipe,
                                 cl_pipe_info paramName,
                                 size_t paramValueSize,
                                 void *paramValue,
                                 size_t *paramValueSizeRet) {
    TRACING_ENTER(ClGetPipeInfo, &pipe, &paramName, &paramValueSize, &paramValue, &paramValueSizeRet);
    return tracingScope.exit(CL_INVALID_MEM_OBJECT);
}

} // extern "C"

} // namespace LEO
} // namespace NEO
