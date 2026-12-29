/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/api/opencl/source/api/leo_cl_types.h"
#include "level_zero/api/opencl/source/event/leo_async_events_handler.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include <level_zero/ze_api.h>

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace NEO {
namespace LEO {

class ClDevice;
class Platform;

template <>
struct OpenCLObjectMapper<_cl_platform_id> {
    using DerivedType = Platform;
};

class Platform : public BaseObject<_cl_platform_id> {
  public:
    static constexpr cl_ulong objectMagic = 0x8873ACDEF2342133LL;
    static inline std::mutex platformsMutex;

    explicit Platform(ze_driver_handle_t driverHandle);
    ~Platform() override;

    cl_int getInfo(cl_platform_info paramName,
                   size_t paramValueSize,
                   void *paramValue,
                   size_t *paramValueSizeRet);

    const std::vector<std::unique_ptr<ClDevice>> &getDevices() const { return this->clDevices; }
    AsyncEventsHandler &getAsyncEventsHandler() const { return *this->asyncEventsHandler; }

    void tryNotifyGtpinInit();

    void incActiveContextCount();
    void decActiveContextCount();

  protected:
    std::mutex activeContextCountMutex;
    uint32_t activeContextCount = 0u;
    std::unique_ptr<AsyncEventsHandler> asyncEventsHandler = std::make_unique<AsyncEventsHandler>();
    std::vector<std::unique_ptr<ClDevice>> clDevices;
    std::string name = "Intel(R) OpenCL Graphics";
    std::once_flag gtpinInitOnce;
    ze_driver_handle_t driverHandle = nullptr;
};

static_assert(NEO::NonCopyableAndNonMovable<BaseObject<_cl_platform_id>>);
static_assert(NEO::NonCopyableAndNonMovable<Platform>);

extern std::vector<std::unique_ptr<Platform>> *platformsImpl;

extern bool platformsInitAttempted;

bool isLeoExposedDriver(ze_driver_handle_t driverHandle);

} // namespace LEO
} // namespace NEO
