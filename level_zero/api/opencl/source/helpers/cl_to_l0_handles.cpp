/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/helpers/cl_to_l0_handles.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"

namespace NEO {
namespace LEO {

namespace ConvertTo {
ze_device_handle_t zeDeviceHandle(cl_device_id device) {
    auto clDevice = castToObject<ClDevice>(device);
    return clDevice != nullptr ? clDevice->getL0Handle() : nullptr;
}
} // namespace ConvertTo

} // namespace LEO
} // namespace NEO
