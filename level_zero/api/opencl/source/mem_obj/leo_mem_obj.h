/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/api/leo_cl_types.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/mem_obj/leo_map_operations_handler.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing.h"
#include <level_zero/ze_api.h>

#include "CL/cl.h"

#include <atomic>
#include <memory>
#include <vector>

namespace NEO {
class GraphicsAllocation;

namespace LEO {

class MemObj;

template <>
struct OpenCLObjectMapper<_cl_mem> {
    using DerivedType = MemObj;
};

class MemObj : public BaseObject<_cl_mem> {
  public:
    static constexpr cl_ulong maskMagic = 0xFFFFFFFFFFFFFF00LL;
    static constexpr cl_ulong objectMagic = 0xAB2212340CACDD00LL;

    using CallbackT = void(CL_CALLBACK *)(cl_mem, void *);

    enum class MemObjType {
        buffer,
        image,
    };

    MemObj(Context *context, const MemoryProperties &properties, cl_mem_flags flags, void *cpuPtr, bool externalHandle, MemObjType memObjType);
    MemObj() = delete;
    ~MemObj() override;

    virtual cl_int getMemObjectInfo(cl_mem_info paramName,
                                    size_t paramValueSize,
                                    void *paramValue,
                                    size_t *paramValueSizeRet);

    void getOsSpecificMemObjectInfo(const cl_mem_info &paramName, size_t *srcParamSize, void **srcParam);

    void storeProperties(const cl_mem_properties *properties);
    void addCallback(CallbackT callback, void *userData) {
        auto lock = this->takeOwnership();
        this->callbacks.emplace_back(callback, userData);
    }

    cl_mem_flags getFlags() const { return this->flags; };
    void *getCpuPtr() const { return this->cpuPtr; }

    bool isImage() const { return this->memObjType == MemObjType::image; }
    bool isBuffer() const { return this->memObjType == MemObjType::buffer; }
    Context *getContext() const { return this->context; };

    MapOperationsHandler &getMapOperationsHandler() { return this->mapOperationHandler; }

    virtual cl_mem_object_type getClObjectType() const = 0;
    virtual size_t getApiSize() const = 0;
    virtual GraphicsAllocation *getGraphicsAllocation(uint32_t rootDeviceIndex) = 0;

    std::shared_ptr<SharingHandler> &getSharingHandler() { return sharingHandler; };
    SharingHandler *peekSharingHandler() const { return sharingHandler.get(); };
    void setSharingHandler(SharingHandler *sharingHandler) { this->sharingHandler.reset(sharingHandler); };
    void setParentSharingHandler(std::shared_ptr<SharingHandler> &handler) { sharingHandler = handler; };
    bool mapMemObjFlagsInvalid(cl_map_flags mapFlags) const;
    bool readMemObjFlagsInvalid() const;
    bool writeMemObjFlagsInvalid() const;

    std::atomic<unsigned int> acquireCount{0};

  protected:
    void setAssociatedMemObject(MemObj *parent);
    void freeUsmMemory(void *ptr) const;
    cl_int allocateMapStorage(size_t size, bool relaxedSizeLimits);

    ze_driver_memory_free_policy_ext_flags_t getFreePolicy() const {
        const bool waitForGpuCompletion = this->properties.flags.useHostPtr || false == this->callbacks.empty();
        return waitForGpuCompletion ? ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_BLOCKING_FREE
                                    : ZE_DRIVER_MEMORY_FREE_POLICY_EXT_FLAG_DEFER_FREE;
    }

    MapOperationsHandler mapOperationHandler{};
    std::vector<std::pair<CallbackT, void *>> callbacks{};

    MemoryProperties properties{};

    cl_mem_flags flags = 0;
    std::vector<cl_mem_properties> propertiesVector;

    std::shared_ptr<SharingHandler> sharingHandler;

    Context *context = nullptr;
    void *cpuPtr = nullptr;
    MemObj *associatedMemObject = nullptr;
    const bool externalHandle = false;
    bool ownsCpuPtr = false;
    const MemObjType memObjType;
};

} // namespace LEO
} // namespace NEO
