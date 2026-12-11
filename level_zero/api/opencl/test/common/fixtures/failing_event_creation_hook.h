/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/test/common/helpers/variable_backup.h"

#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"

#include "CL/cl.h"
#include "gtest/gtest.h"

#include <functional>
#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

struct FailingEventCreationHook {
    using EnqueueWithEvent = std::function<cl_int(cl_event *)>;

    static void expectEachEnqueueFailsWithOutOfResourcesAndNoEvent(const std::vector<EnqueueWithEvent> &enqueues) {
        FailingEventCreationHook hook;
        for (size_t i = 0; i < enqueues.size(); i++) {
            cl_event outEvent = nullptr;
            EXPECT_EQ(CL_OUT_OF_RESOURCES, enqueues[i](&outEvent)) << "enqueue index " << i;
            EXPECT_EQ(nullptr, outEvent) << "enqueue index " << i;
        }
    }

    static ze_result_t ZE_APICALL failingCounterBasedCreate(ze_context_handle_t, ze_device_handle_t, const ze_event_counter_based_desc_t *, ze_event_handle_t *) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    static ze_result_t ZE_APICALL failingPoolCreate(ze_context_handle_t, const ze_event_pool_desc_t *, uint32_t, ze_device_handle_t *, ze_event_pool_handle_t *) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    static ze_result_t ZE_APICALL failingEventCreate(ze_event_pool_handle_t, const ze_event_desc_t *, ze_event_handle_t *) {
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    VariableBackup<decltype(NEO::LEO::zeEventCounterBasedCreate)> counterBasedCreateBackup{&NEO::LEO::zeEventCounterBasedCreate, &failingCounterBasedCreate};
    VariableBackup<decltype(NEO::LEO::zeEventPoolCreate)> poolCreateBackup{&NEO::LEO::zeEventPoolCreate, &failingPoolCreate};
    VariableBackup<decltype(NEO::LEO::zeEventCreate)> eventCreateBackup{&NEO::LEO::zeEventCreate, &failingEventCreate};
};

} // namespace ult
} // namespace LEO
} // namespace NEO
