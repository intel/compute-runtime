/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj.h"

#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/bit_helpers.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/get_info.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_info_writer.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"

#include <ranges>

namespace NEO {
namespace LEO {

MemObj::MemObj(Context *context, MemoryProperties &properties, cl_mem_flags flags, void *cpuPtr, bool externalHandle, MemObj::MemObjType memObjType) : properties(properties), flags(flags), context(context), cpuPtr(cpuPtr), externalHandle(externalHandle), memObjType(memObjType) {
    context->incRefInternal();
}

MemObj::~MemObj() {
    if (cpuPtr && !properties.flags.useHostPtr && !this->isSubBuffer()) {
        this->freeUsmMemory(cpuPtr);
    }
    for (auto callback : std::ranges::reverse_view(callbacks)) {
        callback.first(this, callback.second);
    }
    context->decRefInternal();
}

void MemObj::freeUsmMemory(void *ptr) const {
    ze_memory_free_ext_desc_t freeDesc{ZE_STRUCTURE_TYPE_MEMORY_FREE_EXT_DESC, nullptr, this->getFreePolicy()};
    [[maybe_unused]] auto freeResult = zeMemFreeExt(this->context->getL0ContextHandle(), &freeDesc, ptr);
    DEBUG_BREAK_IF(ZE_RESULT_SUCCESS != freeResult);
}

void MemObj::setAssociatedMemObject(MemObj *parent) {
    this->associatedMemObject = parent;
    parent->incRefInternal();
    this->setParentSharingHandler(parent->getSharingHandler());
}

cl_int MemObj::getMemObjectInfo(cl_mem_info paramName,
                                size_t paramValueSize,
                                void *paramValue,
                                size_t *paramValueSizeRet) {
    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);

    switch (paramName) {
    case CL_MEM_TYPE:
        return infoWriter.writeValue(this->getClObjectType());

    case CL_MEM_FLAGS:
        return infoWriter.writeValue(this->flags);

    case CL_MEM_SIZE:
        return infoWriter.writeValue(this->getApiSize());

    case CL_MEM_HOST_PTR:
        return infoWriter.writeValue(this->properties.flags.useHostPtr ? this->cpuPtr : nullptr);

    case CL_MEM_CONTEXT:
        return infoWriter.writeValue<cl_context>(this->context);

    case CL_MEM_USES_SVM_POINTER:
        return infoWriter.writeValue(static_cast<cl_bool>(this->usesSvm));

    case CL_MEM_OFFSET:
        return infoWriter.writeValue(this->offset);

    case CL_MEM_ASSOCIATED_MEMOBJECT:
        return infoWriter.writeValue(static_cast<cl_mem>(this->associatedMemObject));

    case CL_MEM_MAP_COUNT:
        return infoWriter.writeValue(static_cast<cl_uint>(this->mapOperationHandler.size()));

    case CL_MEM_REFERENCE_COUNT:
        return infoWriter.writeValue(static_cast<cl_uint>(this->getReference()));

    case CL_MEM_ALLOCATION_HANDLE_INTEL:
        return CL_INVALID_VALUE;

    case CL_MEM_USES_COMPRESSION_INTEL:
        return infoWriter.writeValue(static_cast<cl_bool>(this->isCompressionEnabled()));

    case CL_MEM_PROPERTIES:
        return infoWriter.writeBytes(this->propertiesVector.data(), this->propertiesVector.size() * sizeof(cl_mem_properties));

    case CL_MEM_L0_HANDLE_INTEL:
        if (false == this->isBuffer()) {
            return CL_INVALID_VALUE;
        }
        return infoWriter.writeValue(static_cast<Buffer *>(this)->getUsmPtr());

    default: {
        size_t srcParamSize = GetInfo::invalidSourceSize;
        void *srcParam = nullptr;
        this->getOsSpecificMemObjectInfo(paramName, &srcParamSize, &srcParam);
        return infoWriter.writeBytes(srcParam, srcParamSize);
    }
    }
}

void MemObj::storeProperties(const cl_mem_properties *properties) {
    if (properties) {
        size_t terminatorIndex = 0;
        while (properties[terminatorIndex] != 0) {
            terminatorIndex = getNextPropertyIndex(properties, terminatorIndex);
        }
        this->propertiesVector.assign(properties, properties + terminatorIndex + 1);
    }
}

bool MemObj::readMemObjFlagsInvalid() const {
    return isValueSet(flags, CL_MEM_HOST_WRITE_ONLY) || isValueSet(flags, CL_MEM_HOST_NO_ACCESS);
}

bool MemObj::writeMemObjFlagsInvalid() const {
    return isValueSet(flags, CL_MEM_HOST_READ_ONLY) || isValueSet(flags, CL_MEM_HOST_NO_ACCESS);
}

bool MemObj::mapMemObjFlagsInvalid(cl_map_flags mapFlags) const {
    return (writeMemObjFlagsInvalid() && (isValueSet(mapFlags, CL_MAP_WRITE_INVALIDATE_REGION) || isValueSet(mapFlags, CL_MAP_WRITE))) ||
           (readMemObjFlagsInvalid() && (isValueSet(mapFlags, CL_MAP_READ)));
}

} // namespace LEO
} // namespace NEO
