/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/sharings/leo_sharing.h"

#include "CL/cl.h"

#include <cstdint>
#include <limits>

namespace NEO {
namespace LEO {
class MemObj;

namespace ult {

struct MockSharingHandler : public SharingHandler {
    using SharingHandler::acquireCount;

    int synchronizeHandler(UpdateData &updateData) override {
        synchronizeHandlerCalled++;
        if (overrideSynchronizeHandler) {
            return synchronizeHandlerResult;
        }
        return SharingHandler::synchronizeHandler(updateData);
    }

    int validateUpdateData(UpdateData &updateData) override {
        validateUpdateDataCalled++;
        rootDeviceIndexSeenByValidate = updateData.rootDeviceIndex;
        memObjectSeenByValidate = updateData.memObject;
        sharedHandleSeenByValidate = updateData.sharedHandle;
        return validateUpdateDataResult;
    }

    void synchronizeObject(UpdateData &updateData) override {
        synchronizeObjectCalled++;
        rootDeviceIndexSeenBySynchronize = updateData.rootDeviceIndex;
        memObjectSeenBySynchronize = updateData.memObject;
        updateData.synchronizationStatus = synchronizationStatusToSet;
    }

    void resolveGraphicsAllocationChange(osHandle currentSharedHandle, UpdateData *updateData) override {
        resolveGraphicsAllocationChangeCalled++;
        sharedHandleSeenByResolve = currentSharedHandle;
        statusSeenByResolve = updateData->synchronizationStatus;
    }

    void releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) override {
        releaseResourceCalled++;
        memObjectSeenByRelease = memObject;
        rootDeviceIndexSeenByRelease = rootDeviceIndex;
    }

    uint32_t synchronizeHandlerCalled = 0u;
    uint32_t validateUpdateDataCalled = 0u;
    uint32_t synchronizeObjectCalled = 0u;
    uint32_t resolveGraphicsAllocationChangeCalled = 0u;
    uint32_t releaseResourceCalled = 0u;

    int validateUpdateDataResult = CL_SUCCESS;
    int synchronizeHandlerResult = CL_SUCCESS;
    bool overrideSynchronizeHandler = false;
    SynchronizeStatus synchronizationStatusToSet = SynchronizeStatus::ACQUIRE_SUCCESFUL;
    SynchronizeStatus statusSeenByResolve = SynchronizeStatus::SHARED_OBJECT_NOT_CHANGED;

    MemObj *memObjectSeenByValidate = nullptr;
    MemObj *memObjectSeenBySynchronize = nullptr;
    MemObj *memObjectSeenByRelease = nullptr;
    uint32_t rootDeviceIndexSeenByValidate = std::numeric_limits<uint32_t>::max();
    uint32_t rootDeviceIndexSeenBySynchronize = std::numeric_limits<uint32_t>::max();
    uint32_t rootDeviceIndexSeenByRelease = std::numeric_limits<uint32_t>::max();
    osHandle sharedHandleSeenByValidate = 0u;
    osHandle sharedHandleSeenByResolve = 0u;
};

} // namespace ult
} // namespace LEO
} // namespace NEO
