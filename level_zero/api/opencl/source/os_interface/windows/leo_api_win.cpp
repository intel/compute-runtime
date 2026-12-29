/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/windows/wddm/wddm.h"

#include "level_zero/api/opencl/source/api/leo_dispatch.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_buffer.h"
#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_surface.h"
#include "level_zero/api/opencl/source/sharings/d3d/leo_d3d_texture.h"

#include <type_traits>
#include <vector>

using namespace NEO::LEO;

NEO::LEO::ClDevice *pickDeviceWithAdapterLuid(NEO::LEO::Platform *platform, LUID adapterLuid) {
    NEO::LEO::ClDevice *deviceToReturn = nullptr;
    for (int i = 0; i < std::ssize(platform->getDevices()); ++i) {
        auto device = platform->getDevices()[i].get();
        if (device->getDevice().getRootDeviceEnvironment().osInterface->getDriverModel()->as<NEO::Wddm>()->verifyAdapterLuid(adapterLuid)) {
            deviceToReturn = device;
            break;
        }
    }
    return deviceToReturn;
}

void NEO::LEO::MemObj::getOsSpecificMemObjectInfo(const cl_mem_info &paramName, size_t *srcParamSize, void **srcParam) {
    switch (paramName) {
    case CL_MEM_D3D10_RESOURCE_KHR:
        *srcParamSize = sizeof(ID3D10Resource *);
        *srcParam = static_cast<D3DSharing<D3DTypesHelper::D3D10> *>(peekSharingHandler())->getResourceHandler();
        break;
    case CL_MEM_D3D11_RESOURCE_KHR:
        *srcParamSize = sizeof(ID3D11Resource *);
        *srcParam = static_cast<D3DSharing<D3DTypesHelper::D3D11> *>(peekSharingHandler())->getResourceHandler();
        break;
    case CL_MEM_DX9_MEDIA_SURFACE_INFO_KHR:
        *srcParamSize = sizeof(cl_dx9_surface_info_khr);
        *srcParam = &static_cast<D3DSurface *>(peekSharingHandler())->getSurfaceInfo();
        break;
    case CL_MEM_DX9_MEDIA_ADAPTER_TYPE_KHR:
        *srcParamSize = sizeof(cl_dx9_media_adapter_type_khr);
        *srcParam = &static_cast<D3DSurface *>(peekSharingHandler())->getAdapterType();
        break;
    case CL_MEM_DX9_RESOURCE_INTEL:
        *srcParamSize = sizeof(IDirect3DSurface9 *);
        *srcParam = &static_cast<D3DSurface *>(peekSharingHandler())->getSurfaceInfo().resource;
        break;
    case CL_MEM_DX9_SHARED_HANDLE_INTEL:
        *srcParamSize = sizeof(HANDLE);
        *srcParam = &static_cast<D3DSurface *>(peekSharingHandler())->getSurfaceInfo().shared_handle;
        break;
    }
}

void NEO::LEO::Image::getOsSpecificImageInfo(const cl_mem_info &paramName, size_t *srcParamSize, void **srcParam) {
    switch (paramName) {
    case CL_IMAGE_D3D10_SUBRESOURCE_KHR:
        *srcParamSize = sizeof(unsigned int);
        *srcParam = &static_cast<D3DSharing<D3DTypesHelper::D3D10> *>(peekSharingHandler())->getSubresource();
        break;
    case CL_IMAGE_D3D11_SUBRESOURCE_KHR:
        *srcParamSize = sizeof(unsigned int);
        *srcParam = &static_cast<D3DSharing<D3DTypesHelper::D3D11> *>(peekSharingHandler())->getSubresource();
        break;
    case CL_IMAGE_DX9_MEDIA_PLANE_KHR:
    case CL_IMAGE_DX9_PLANE_INTEL:
        *srcParamSize = sizeof(cl_uint);
        *srcParam = &static_cast<D3DSurface *>(peekSharingHandler())->getPlane();
        break;
    }
}

const void *NEO::LEO::Context::getOsContextInfo(cl_context_info paramName, size_t &srcParamSize) const {
    switch (paramName) {
    case CL_CONTEXT_D3D10_PREFER_SHARED_RESOURCES_KHR:
    case CL_CONTEXT_D3D11_PREFER_SHARED_RESOURCES_KHR:
        srcParamSize = sizeof(cl_bool);
        return &this->preferD3dSharedResources;
    default:
        break;
    }
    return nullptr;
}

namespace {

template <typename D3D>
struct D3DApiTraits;

template <>
struct D3DApiTraits<D3DTypesHelper::D3D10> {
    static constexpr cl_uint deviceSource = CL_D3D10_DEVICE_KHR;
    static constexpr cl_uint dxgiAdapterSource = CL_D3D10_DXGI_ADAPTER_KHR;
    static constexpr cl_uint preferredDevices = CL_PREFERRED_DEVICES_FOR_D3D10_KHR;
    static constexpr cl_uint allDevices = CL_ALL_DEVICES_FOR_D3D10_KHR;
    static constexpr cl_int invalidResource = CL_INVALID_D3D10_RESOURCE_KHR;
    static constexpr cl_int resourceAlreadyAcquired = CL_D3D10_RESOURCE_ALREADY_ACQUIRED_KHR;
    static constexpr cl_int resourceNotAcquired = CL_D3D10_RESOURCE_NOT_ACQUIRED_KHR;
};

template <>
struct D3DApiTraits<D3DTypesHelper::D3D11> {
    static constexpr cl_uint deviceSource = CL_D3D11_DEVICE_KHR;
    static constexpr cl_uint dxgiAdapterSource = CL_D3D11_DXGI_ADAPTER_KHR;
    static constexpr cl_uint preferredDevices = CL_PREFERRED_DEVICES_FOR_D3D11_KHR;
    static constexpr cl_uint allDevices = CL_ALL_DEVICES_FOR_D3D11_KHR;
    static constexpr cl_int invalidResource = CL_INVALID_D3D11_RESOURCE_KHR;
    static constexpr cl_int resourceAlreadyAcquired = CL_D3D11_RESOURCE_ALREADY_ACQUIRED_KHR;
    static constexpr cl_int resourceNotAcquired = CL_D3D11_RESOURCE_NOT_ACQUIRED_KHR;
};

template <typename D3D>
cl_int getDeviceIDsFromD3D(cl_platform_id platform, cl_uint d3dDeviceSource, void *d3dObject, cl_uint d3dDeviceSet,
                           cl_device_id *devices, cl_uint *numDevices) {
    using Traits = D3DApiTraits<D3D>;
    using D3DSharingFcns = D3DSharingFunctions<D3D>;

    auto [retVal, platformInternal] = NEO::LEO::validateAndCast(std::make_tuple(platform));
    if (retVal != CL_SUCCESS) {
        return retVal;
    }

    const auto getDxgiDesc = NEO::debugManager.injectFcn ? reinterpret_cast<typename D3DSharingFcns::GetDxgiDescFcn>(NEO::debugManager.injectFcn)
                                                         : &D3DSharingFcns::getDxgiDesc;

    typename D3D::D3DDevice *d3dDevice = nullptr;
    IDXGIAdapter *dxgiAdapter = nullptr;
    if (d3dDeviceSource == Traits::deviceSource) {
        d3dDevice = static_cast<typename D3D::D3DDevice *>(d3dObject);
    } else if (d3dDeviceSource == Traits::dxgiAdapterSource) {
        dxgiAdapter = static_cast<IDXGIAdapter *>(d3dObject);
    } else {
        GetInfoHelper::set(numDevices, 0u);
        return CL_INVALID_VALUE;
    }

    DXGI_ADAPTER_DESC dxgiDesc = {{0}};
    getDxgiDesc(&dxgiDesc, dxgiAdapter, d3dDevice);
    if (dxgiDesc.VendorId != INTEL_VENDOR_ID) {
        GetInfoHelper::set(numDevices, 0u);
        return CL_DEVICE_NOT_FOUND;
    }

    cl_uint localNumDevices = 0;
    if (d3dDeviceSet == Traits::preferredDevices || d3dDeviceSet == Traits::allDevices) {
        if (auto device = pickDeviceWithAdapterLuid(platformInternal, dxgiDesc.AdapterLuid)) {
            GetInfoHelper::set(devices, static_cast<cl_device_id>(device));
            localNumDevices = 1;
        } else {
            retVal = CL_DEVICE_NOT_FOUND;
        }
    } else {
        retVal = CL_INVALID_VALUE;
    }

    GetInfoHelper::set(numDevices, localNumDevices);
    return retVal;
}

template <typename D3D, typename D3DObject, typename CreateFunction>
cl_mem createFromD3DResource(cl_context context, D3DObject *resource, cl_uint subresource, cl_int *errcodeRet, CreateFunction &&create) {
    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);

    auto [retVal, ctx] = NEO::LEO::validateAndCast(std::make_tuple(context));
    if (retVal != CL_SUCCESS) {
        err.set(retVal);
        return nullptr;
    }

    if (ctx->getSharing<D3DSharingFunctions<D3D>>()->isTracked(resource, subresource)) {
        err.set(D3DApiTraits<D3D>::invalidResource);
        return nullptr;
    }
    return create(ctx);
}

template <typename D3D>
cl_int enqueueAcquireD3DObjects(cl_command_queue commandQueue, cl_uint numObjects, const cl_mem *memObjects,
                                cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event, cl_command_type commandType) {
    auto [retVal, cmdQ] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue),
                                                    std::make_tuple(MemObjList{memObjects, numObjects}, EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) {
        return retVal;
    }

    if constexpr (!std::is_same_v<D3D, D3DTypesHelper::D3D9>) {
        for (cl_uint object = 0; object < numObjects; object++) {
            if (NEO::LEO::castToObject<NEO::LEO::MemObj>(memObjects[object])->acquireCount >= 1) {
                return D3DApiTraits<D3D>::resourceAlreadyAcquired;
            }
        }
    }

    return cmdQ->enqueueAcquireSharedObjects(numObjects, memObjects, numEventsInWaitList, eventWaitList, event, commandType);
}

template <typename D3D>
cl_int enqueueReleaseD3DObjects(cl_command_queue commandQueue, cl_uint numObjects, const cl_mem *memObjects,
                                cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event, cl_command_type commandType) {
    auto [retVal, cmdQ] = NEO::LEO::validateAndCast(std::make_tuple(commandQueue),
                                                    std::make_tuple(MemObjList{memObjects, numObjects}, EventWaitList{eventWaitList, numEventsInWaitList}));
    if (retVal != CL_SUCCESS) {
        return retVal;
    }

    for (cl_uint object = 0; object < numObjects; object++) {
        auto memObject = NEO::LEO::castToObject<NEO::LEO::MemObj>(memObjects[object]);
        if constexpr (!std::is_same_v<D3D, D3DTypesHelper::D3D9>) {
            if (memObject->acquireCount == 0) {
                return D3DApiTraits<D3D>::resourceNotAcquired;
            }
        }
        if (!static_cast<D3DSharing<D3D> *>(memObject->peekSharingHandler())->isSharedResource()) {
            clFinish(commandQueue);
            break;
        }
    }

    auto ret = cmdQ->enqueueReleaseSharedObjects(numObjects, memObjects, numEventsInWaitList, eventWaitList, event, commandType);

    if (!cmdQ->getContext()->getInteropUserSyncEnabled()) {
        clFinish(commandQueue);
    }

    return ret;
}

template <typename Formats>
void copyFormats(const Formats &supportedFormats, cl_uint numEntries, D3DFORMAT *dx9Formats, cl_uint *numImageFormats) {
    cl_uint i = 0;
    for (const auto &format : supportedFormats) {
        if (i >= numEntries) {
            break;
        }
        if constexpr (std::is_same_v<Formats, std::vector<D3DFORMAT>>) {
            dx9Formats[i++] = format;
        } else {
            dx9Formats[i++] = format.first;
        }
    }
    *numImageFormats = static_cast<cl_uint>(supportedFormats.size());
}

} // namespace

cl_int CL_API_CALL clGetDeviceIDsFromDX9INTEL(cl_platform_id platform, cl_dx9_device_source_intel dx9DeviceSource, void *dx9Object,
                                              cl_dx9_device_set_intel dx9DeviceSet, cl_uint numEntries, cl_device_id *devices, cl_uint *numDevices) {
    auto [retVal, platformInternal] = NEO::LEO::validateAndCast(std::make_tuple(platform));
    if (retVal != CL_SUCCESS) {
        return retVal;
    }

    cl_device_id device = platformInternal->getDevices()[0].get();

    GetInfoHelper::set(devices, device);
    GetInfoHelper::set(numDevices, 1u);

    return CL_SUCCESS;
}

cl_mem CL_API_CALL clCreateFromDX9MediaSurfaceINTEL(cl_context context, cl_mem_flags flags, IDirect3DSurface9 *resource,
                                                    HANDLE sharedHandle, UINT plane, cl_int *errcodeRet) {
    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);

    cl_mem_flags validFlags = CL_MEM_READ_WRITE | CL_MEM_WRITE_ONLY | CL_MEM_READ_ONLY;
    if ((flags & (~validFlags)) != 0) {
        err.set(CL_INVALID_VALUE);
        return nullptr;
    }
    if (!resource) {
        err.set(CL_INVALID_DX9_RESOURCE_INTEL);
        return nullptr;
    }

    auto [retVal, ctx] = NEO::LEO::validateAndCast(std::make_tuple(context));
    if (retVal != CL_SUCCESS) {
        err.set(retVal);
        return nullptr;
    }

    cl_dx9_surface_info_khr surfaceInfo = {resource, sharedHandle};
    return D3DSurface::create(ctx, &surfaceInfo, flags, 0, plane, errcodeRet);
}

cl_int CL_API_CALL clEnqueueAcquireDX9ObjectsINTEL(cl_command_queue commandQueue, cl_uint numObjects, const cl_mem *memObjects,
                                                   cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event) {
    return enqueueAcquireD3DObjects<D3DTypesHelper::D3D9>(commandQueue, numObjects, memObjects, numEventsInWaitList, eventWaitList, event,
                                                          CL_COMMAND_ACQUIRE_DX9_OBJECTS_INTEL);
}

cl_int CL_API_CALL clEnqueueReleaseDX9ObjectsINTEL(cl_command_queue commandQueue, cl_uint numObjects, cl_mem *memObjects,
                                                   cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event) {
    return enqueueReleaseD3DObjects<D3DTypesHelper::D3D9>(commandQueue, numObjects, memObjects, numEventsInWaitList, eventWaitList, event,
                                                          CL_COMMAND_RELEASE_DX9_OBJECTS_INTEL);
}

cl_int CL_API_CALL clGetDeviceIDsFromDX9MediaAdapterKHR(cl_platform_id platform, cl_uint numMediaAdapters,
                                                        cl_dx9_media_adapter_type_khr *mediaAdapterType, void *mediaAdapters,
                                                        cl_dx9_media_adapter_set_khr mediaAdapterSet, cl_uint numEntries,
                                                        cl_device_id *devices, cl_uint *numDevices) {
    return clGetDeviceIDsFromDX9INTEL(platform, 0, nullptr, 0, numEntries, devices, numDevices);
}

cl_mem CL_API_CALL clCreateFromDX9MediaSurfaceKHR(cl_context context, cl_mem_flags flags, cl_dx9_media_adapter_type_khr adapterType,
                                                  void *surfaceInfo, cl_uint plane, cl_int *errcodeRet) {
    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);
    auto [retVal, ctx] = NEO::LEO::validateAndCast(std::make_tuple(context));
    if (retVal != CL_SUCCESS) {
        err.set(retVal);
        return nullptr;
    }

    return D3DSurface::create(ctx, static_cast<cl_dx9_surface_info_khr *>(surfaceInfo), flags, adapterType, plane, errcodeRet);
}

cl_int CL_API_CALL clEnqueueAcquireDX9MediaSurfacesKHR(cl_command_queue commandQueue, cl_uint numObjects, const cl_mem *memObjects,
                                                       cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event) {
    return enqueueAcquireD3DObjects<D3DTypesHelper::D3D9>(commandQueue, numObjects, memObjects, numEventsInWaitList, eventWaitList, event,
                                                          CL_COMMAND_ACQUIRE_DX9_MEDIA_SURFACES_KHR);
}

cl_int CL_API_CALL clEnqueueReleaseDX9MediaSurfacesKHR(cl_command_queue commandQueue, cl_uint numObjects, const cl_mem *memObjects,
                                                       cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event) {
    return enqueueReleaseD3DObjects<D3DTypesHelper::D3D9>(commandQueue, numObjects, memObjects, numEventsInWaitList, eventWaitList, event,
                                                          CL_COMMAND_RELEASE_DX9_MEDIA_SURFACES_KHR);
}

cl_int CL_API_CALL clGetDeviceIDsFromD3D10KHR(cl_platform_id platform, cl_d3d10_device_source_khr d3dDeviceSource,
                                              void *d3dObject, cl_d3d10_device_set_khr d3dDeviceSet, cl_uint numEntries,
                                              cl_device_id *devices, cl_uint *numDevices) {
    return getDeviceIDsFromD3D<D3DTypesHelper::D3D10>(platform, d3dDeviceSource, d3dObject, d3dDeviceSet, devices, numDevices);
}

cl_mem CL_API_CALL clCreateFromD3D10BufferKHR(cl_context context, cl_mem_flags flags, ID3D10Buffer *resource, cl_int *errcodeRet) {
    return createFromD3DResource<D3DTypesHelper::D3D10>(context, resource, 0, errcodeRet, [&](auto *ctx) {
        return D3DBuffer<D3DTypesHelper::D3D10>::create(ctx, resource, flags, errcodeRet);
    });
}

cl_mem CL_API_CALL clCreateFromD3D10Texture2DKHR(cl_context context, cl_mem_flags flags, ID3D10Texture2D *resource,
                                                 UINT subresource, cl_int *errcodeRet) {
    return createFromD3DResource<D3DTypesHelper::D3D10>(context, resource, subresource, errcodeRet, [&](auto *ctx) {
        return D3DTexture<D3DTypesHelper::D3D10>::create2d(ctx, resource, flags, subresource, errcodeRet);
    });
}

cl_mem CL_API_CALL clCreateFromD3D10Texture3DKHR(cl_context context, cl_mem_flags flags, ID3D10Texture3D *resource,
                                                 UINT subresource, cl_int *errcodeRet) {
    return createFromD3DResource<D3DTypesHelper::D3D10>(context, resource, subresource, errcodeRet, [&](auto *ctx) {
        return D3DTexture<D3DTypesHelper::D3D10>::create3d(ctx, resource, flags, subresource, errcodeRet);
    });
}

cl_int CL_API_CALL clEnqueueAcquireD3D10ObjectsKHR(cl_command_queue commandQueue, cl_uint numObjects, const cl_mem *memObjects,
                                                   cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event) {
    return enqueueAcquireD3DObjects<D3DTypesHelper::D3D10>(commandQueue, numObjects, memObjects, numEventsInWaitList, eventWaitList, event,
                                                           CL_COMMAND_ACQUIRE_D3D10_OBJECTS_KHR);
}

cl_int CL_API_CALL clEnqueueReleaseD3D10ObjectsKHR(cl_command_queue commandQueue, cl_uint numObjects, const cl_mem *memObjects,
                                                   cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event) {
    return enqueueReleaseD3DObjects<D3DTypesHelper::D3D10>(commandQueue, numObjects, memObjects, numEventsInWaitList, eventWaitList, event,
                                                           CL_COMMAND_RELEASE_D3D10_OBJECTS_KHR);
}

cl_int CL_API_CALL clGetDeviceIDsFromD3D11KHR(cl_platform_id platform, cl_d3d11_device_source_khr d3dDeviceSource,
                                              void *d3dObject, cl_d3d11_device_set_khr d3dDeviceSet,
                                              cl_uint numEntries, cl_device_id *devices, cl_uint *numDevices) {
    return getDeviceIDsFromD3D<D3DTypesHelper::D3D11>(platform, d3dDeviceSource, d3dObject, d3dDeviceSet, devices, numDevices);
}

cl_mem CL_API_CALL clCreateFromD3D11BufferKHR(cl_context context, cl_mem_flags flags, ID3D11Buffer *resource, cl_int *errcodeRet) {
    return createFromD3DResource<D3DTypesHelper::D3D11>(context, resource, 0, errcodeRet, [&](auto *ctx) {
        return D3DBuffer<D3DTypesHelper::D3D11>::create(ctx, resource, flags, errcodeRet);
    });
}

cl_mem CL_API_CALL clCreateFromD3D11Texture2DKHR(cl_context context, cl_mem_flags flags, ID3D11Texture2D *resource,
                                                 UINT subresource, cl_int *errcodeRet) {
    return createFromD3DResource<D3DTypesHelper::D3D11>(context, resource, subresource, errcodeRet, [&](auto *ctx) {
        return D3DTexture<D3DTypesHelper::D3D11>::create2d(ctx, resource, flags, subresource, errcodeRet);
    });
}

cl_mem CL_API_CALL clCreateFromD3D11Texture3DKHR(cl_context context, cl_mem_flags flags, ID3D11Texture3D *resource,
                                                 UINT subresource, cl_int *errcodeRet) {
    return createFromD3DResource<D3DTypesHelper::D3D11>(context, resource, subresource, errcodeRet, [&](auto *ctx) {
        return D3DTexture<D3DTypesHelper::D3D11>::create3d(ctx, resource, flags, subresource, errcodeRet);
    });
}

cl_int CL_API_CALL clEnqueueAcquireD3D11ObjectsKHR(cl_command_queue commandQueue, cl_uint numObjects, const cl_mem *memObjects,
                                                   cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event) {
    return enqueueAcquireD3DObjects<D3DTypesHelper::D3D11>(commandQueue, numObjects, memObjects, numEventsInWaitList, eventWaitList, event,
                                                           CL_COMMAND_ACQUIRE_D3D11_OBJECTS_KHR);
}

cl_int CL_API_CALL clEnqueueReleaseD3D11ObjectsKHR(cl_command_queue commandQueue, cl_uint numObjects, const cl_mem *memObjects,
                                                   cl_uint numEventsInWaitList, const cl_event *eventWaitList, cl_event *event) {
    return enqueueReleaseD3DObjects<D3DTypesHelper::D3D11>(commandQueue, numObjects, memObjects, numEventsInWaitList, eventWaitList, event,
                                                           CL_COMMAND_RELEASE_D3D11_OBJECTS_KHR);
}

cl_int CL_API_CALL clGetSupportedDX9MediaSurfaceFormatsINTEL(cl_context context, cl_mem_flags flags,
                                                             cl_mem_object_type imageType, cl_uint plane,
                                                             cl_uint numEntries, D3DFORMAT *dx9Formats,
                                                             cl_uint *numImageFormats) {
    auto [retVal, pContext] = NEO::LEO::validateAndCast(std::make_tuple(context));
    if (retVal != CL_SUCCESS) {
        return retVal;
    }

    if ((imageType != CL_MEM_OBJECT_BUFFER) && (imageType != CL_MEM_OBJECT_IMAGE2D) && (imageType != CL_MEM_OBJECT_IMAGE3D)) {
        return CL_INVALID_VALUE;
    }

    if (((flags & CL_MEM_READ_WRITE) == 0) && ((flags & CL_MEM_WRITE_ONLY) == 0) && ((flags & CL_MEM_READ_ONLY) == 0)) {
        return CL_INVALID_VALUE;
    }

    switch (plane) {
    case 0:
        copyFormats(D3DSurface::D3DtoClFormatConversions, numEntries, dx9Formats, numImageFormats);
        break;
    case 1:
        copyFormats(D3DSurface::D3DPlane1Formats, numEntries, dx9Formats, numImageFormats);
        break;
    case 2:
        copyFormats(D3DSurface::D3DPlane2Formats, numEntries, dx9Formats, numImageFormats);
        break;
    default:
        *numImageFormats = 0;
    }

    return CL_SUCCESS;
}

cl_int CL_API_CALL clGetSupportedD3D10TextureFormatsINTEL(cl_context context, cl_mem_flags flags,
                                                          cl_mem_object_type imageType,
                                                          cl_uint numEntries, DXGI_FORMAT *formats, cl_uint *numTextureFormats) {
    return getSupportedDXTextureFormats<D3DTypesHelper::D3D10>(context, imageType, 0, numEntries, formats, numTextureFormats);
}

cl_int CL_API_CALL clGetSupportedD3D11TextureFormatsINTEL(cl_context context, cl_mem_flags flags,
                                                          cl_mem_object_type imageType, cl_uint plane,
                                                          cl_uint numEntries, DXGI_FORMAT *formats, cl_uint *numTextureFormats) {
    return getSupportedDXTextureFormats<D3DTypesHelper::D3D11>(context, imageType, plane, numEntries, formats, numTextureFormats);
}
