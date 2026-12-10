/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/bit_helpers.h"
#include "shared/source/helpers/memory_properties_flags.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj.h"
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj_helper.h"
#include "level_zero/api/opencl/source/sharings/unified/leo_unified_sharing_types.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"

#include "CL/cl_ext.h"

namespace NEO {
namespace LEO {

MemoryProperties ClMemoryPropertiesHelper::createMemoryProperties(cl_mem_flags flags, cl_mem_flags_intel flagsIntel,
                                                                  cl_mem_alloc_flags_intel allocflags, const Device *pDevice) {
    MemoryProperties memoryProperties;
    const cl_mem_flags anyFlags = flags | flagsIntel;

    memoryProperties.flags.readWrite = isValueSet(flags, CL_MEM_READ_WRITE);
    memoryProperties.flags.writeOnly = isValueSet(flags, CL_MEM_WRITE_ONLY);
    memoryProperties.flags.readOnly = isValueSet(flags, CL_MEM_READ_ONLY);
    memoryProperties.flags.useHostPtr = isValueSet(flags, CL_MEM_USE_HOST_PTR);
    memoryProperties.flags.allocHostPtr = isValueSet(flags, CL_MEM_ALLOC_HOST_PTR);
    memoryProperties.flags.copyHostPtr = isValueSet(flags, CL_MEM_COPY_HOST_PTR);
    memoryProperties.flags.hostWriteOnly = isValueSet(flags, CL_MEM_HOST_WRITE_ONLY);
    memoryProperties.flags.hostReadOnly = isValueSet(flags, CL_MEM_HOST_READ_ONLY);
    memoryProperties.flags.hostNoAccess = isValueSet(flags, CL_MEM_HOST_NO_ACCESS);
    memoryProperties.flags.kernelReadAndWrite = isValueSet(flags, CL_MEM_KERNEL_READ_AND_WRITE);
    memoryProperties.flags.forceLinearStorage = isValueSet(anyFlags, CL_MEM_FORCE_LINEAR_STORAGE_INTEL);
    memoryProperties.flags.accessFlagsUnrestricted = isValueSet(flags, CL_MEM_ACCESS_FLAGS_UNRESTRICTED_INTEL);
    memoryProperties.flags.noAccess = isValueSet(flags, CL_MEM_NO_ACCESS_INTEL);
    memoryProperties.flags.allowUnrestrictedSize = isValueSet(anyFlags, CL_MEM_ALLOW_UNRESTRICTED_SIZE_INTEL) ||
                                                   debugManager.flags.AllowUnrestrictedSize.get();
    memoryProperties.flags.locallyUncachedResource = isValueSet(flagsIntel, CL_MEM_LOCALLY_UNCACHED_RESOURCE);
    memoryProperties.flags.locallyUncachedInSurfaceState = isValueSet(flagsIntel, CL_MEM_LOCALLY_UNCACHED_SURFACE_STATE_RESOURCE);
    memoryProperties.flags.forceHostMemory = isValueSet(flags, CL_MEM_FORCE_HOST_MEMORY_INTEL);
    memoryProperties.flags.resource48Bit = isValueSet(flagsIntel, CL_MEM_48BIT_RESOURCE_INTEL);
    memoryProperties.flags.compressedHint = isValueSet(anyFlags, CL_MEM_COMPRESSED_HINT_INTEL);
    memoryProperties.flags.uncompressedHint = isValueSet(anyFlags, CL_MEM_UNCOMPRESSED_HINT_INTEL);
    memoryProperties.allocFlags.allocWriteCombined = isValueSet(allocflags, CL_MEM_ALLOC_WRITE_COMBINED_INTEL);
    memoryProperties.allocFlags.usmInitialPlacementGpu = isValueSet(allocflags, CL_MEM_ALLOC_INITIAL_PLACEMENT_DEVICE_INTEL);
    memoryProperties.allocFlags.usmInitialPlacementCpu = isValueSet(allocflags, CL_MEM_ALLOC_INITIAL_PLACEMENT_HOST_INTEL);
    memoryProperties.pDevice = pDevice;

    return memoryProperties;
}

bool ClMemoryPropertiesHelper::parseMemoryProperties(const cl_mem_properties_intel *properties, MemoryProperties &memoryProperties,
                                                     cl_mem_flags &flags, cl_mem_flags_intel &flagsIntel,
                                                     cl_mem_alloc_flags_intel &allocflags, ObjType objectType, Context &context) {
    NEO::Device *pDevice = L0::Device::fromHandle(context.getL0Object()->getDevices().begin()->second)->getNEODevice();
    uint64_t handle = 0;
    uint64_t handleType = 0;
    uintptr_t hostptr = 0;
    std::vector<NEO::Device *> devices;

    if (properties != nullptr) {
        size_t i = 0;
        while (properties[i] != 0) {
            const auto propertyName = properties[i];

            if (MemObj::isHandleListProperty(propertyName)) {
                if ((propertyName == CL_IMAGE_L0_HANDLE_INTEL) && (objectType != ObjType::image)) {
                    return false;
                }
                const auto listEnd = MemObj::getHandleListEnd(properties, i);
                if (propertyName == CL_MEM_DEVICE_HANDLE_LIST_KHR) {
                    for (auto entry = i + 1; entry < listEnd; entry++) {
                        auto pClDevice = castToObject<ClDevice>(reinterpret_cast<cl_device_id>(properties[entry]));
                        if ((pClDevice == nullptr) || !context.isDeviceAssociated(*pClDevice)) {
                            return false;
                        }
                        devices.push_back(&pClDevice->getDevice());
                    }
                }
                i = listEnd + 1;
                continue;
            }

            switch (propertyName) {
            case CL_MEM_FLAGS:
                flags |= static_cast<cl_mem_flags>(properties[i + 1]);
                break;
            case CL_MEM_FLAGS_INTEL:
                flagsIntel |= static_cast<cl_mem_flags_intel>(properties[i + 1]);
                break;
            case CL_MEM_ALLOC_FLAGS_INTEL:
                allocflags |= static_cast<cl_mem_alloc_flags_intel>(properties[i + 1]);
                break;
            case CL_MEM_ALLOC_USE_HOST_PTR_INTEL:
                hostptr = static_cast<uintptr_t>(properties[i + 1]);
                break;
            case CL_MEM_L0_HANDLE_INTEL:
                if (objectType != ObjType::buffer) {
                    return false;
                }
                break;
            case CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR:
            case CL_EXTERNAL_MEMORY_HANDLE_OPAQUE_WIN32_KHR:
                if (objectType != ObjType::buffer) {
                    return false;
                }
                handle = static_cast<uint64_t>(properties[i + 1]);
                handleType = static_cast<uint64_t>((propertyName == CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR) ? UnifiedSharingHandleType::linuxFd
                                                                                                           : UnifiedSharingHandleType::win32Nt);
                break;
            case CL_MEM_DEVICE_ID_INTEL_DEPRECATED:
            case CL_MEM_DEVICE_ID_INTEL:
                break;
            default:
                return false;
            }
            i += 2;
        }
    }

    memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(flags, flagsIntel, allocflags, pDevice);
    memoryProperties.handleType = handleType;
    memoryProperties.handle = handle;
    memoryProperties.hostptr = hostptr;
    memoryProperties.associatedDevices = std::move(devices);

    switch (objectType) {
    case ObjType::buffer:
        return isFieldValid(flags, MemObjHelper::validFlagsForBuffer) &&
               isFieldValid(flagsIntel, MemObjHelper::validFlagsForBufferIntel);
    case ObjType::image:
        return isFieldValid(flags, MemObjHelper::validFlagsForImage) &&
               isFieldValid(flagsIntel, MemObjHelper::validFlagsForImageIntel);
    default:
        return true;
    }
}

} // namespace LEO
} // namespace NEO
