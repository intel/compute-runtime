/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/device/device.h"

#include "level_zero/api/opencl/source/api/leo_cl_types.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device_info.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include <level_zero/ze_api.h>

namespace L0 {
struct Device;
} // namespace L0

namespace NEO {
class DriverInfo;

namespace LEO {

class Platform;

template <>
struct OpenCLObjectMapper<_cl_device_id> {
    typedef class ClDevice DerivedType;
};

class ClDevice : public BaseObject<_cl_device_id> {
  public:
    static const cl_ulong objectMagic = 0x8055832341AC8D08LL;

    ClDevice(cl_platform_id platform, ze_device_handle_t deviceHandle) : platform(platform), deviceHandle(deviceHandle) { this->initializeCaps(); };
    ClDevice() = delete;

    cl_int getDeviceInfo(cl_device_info paramName,
                         size_t paramValueSize,
                         void *paramValue,
                         size_t *paramValueSizeRet);
    cl_int getPeerInfo(const ClDevice &peer,
                       cl_device_peer_info_intel paramName,
                       size_t paramValueSize,
                       void *paramValue,
                       size_t *paramValueSizeRet) const;
    static bool isPeerAccessExtensionSupported();

    bool getDeviceInfoForImage(cl_device_info paramName,
                               const void *&src,
                               size_t &srcSize,
                               size_t &retSize);
    void getDeviceInfoExtra(cl_device_info paramName,
                            ClDeviceInfoParam &param,
                            const void *&src,
                            size_t &srcSize,
                            size_t &retSize);

    template <cl_device_info param>
    void getCap(const void *&src,
                size_t &size,
                size_t &retSize);

    template <cl_device_info param>
    void getStr(const void *&src,
                size_t &size,
                size_t &retSize);

    bool getDeviceAndHostTimer(uint64_t *deviceTimestamp, uint64_t *hostTimestamp) const { return getDevice().getDeviceAndHostTimer(deviceTimestamp, hostTimestamp); }
    bool getHostTimer(uint64_t *hostTimestamp) const { return getDevice().getHostTimer(hostTimestamp); }
    Device &getDevice() const noexcept;
    const HardwareInfo &getHardwareInfo() const { return getDevice().getHardwareInfo(); };
    uint32_t getRootDeviceIndex() const { return getDevice().getRootDeviceIndex(); };
    double getPlatformHostTimerResolution() const { return getDevice().getPlatformHostTimerResolution(); };
    const DeviceInfo &getSharedDeviceInfo() const { return getDevice().getDeviceInfo(); };
    const ClDeviceInfo &getDeviceInfo() const { return deviceInfo; }
    const std::vector<cl_name_version> &getExtensionsWithVersion();
    bool getIsSubdevice() const { return getDevice().isSubDevice(); };

    ze_device_handle_t getL0Handle() const { return this->deviceHandle; }
    L0::Device *getL0Object() const;
    Platform *getPlatform() const;

  protected:
    const RootDeviceEnvironment &getRootDeviceEnvironment() const { return getDevice().getRootDeviceEnvironment(); };
    uint32_t getNumGenericSubDevices() const { return getDevice().getNumGenericSubDevices(); };
    const CompilerProductHelper &getCompilerProductHelper() const { return getDevice().getCompilerProductHelper(); };
    MemoryManager *getMemoryManager() const { return getDevice().getMemoryManager(); };
    NEO::DriverInfo *getDriverInfo();

    bool isPciBusInfoValid() const;

    static cl_command_queue_capabilities_intel getQueueFamilyCapabilities(EngineGroupType type);
    static void getQueueFamilyName(char *outputName, EngineGroupType type);

    void initializeCaps();
    void initializeOsSpecificCaps();
    void initializeExtensionsWithVersion();
    void initializeOpenclCAllVersions();
    void initializeILsWithVersion();
    void initializeSpirvQueries();
    void initializeSpirvQueriesOnce();
    void setupFp64Flags();

    cl_platform_id platform{};

    ClDeviceInfo deviceInfo{};
    std::string name{};
    std::string driverVersion{};

    std::string deviceExtensions{};
    std::once_flag initializeExtensionsWithVersionOnce{};
    std::once_flag spirvQueriesInitialized{};
    std::vector<unsigned int> simultaneousInterops{};

    ze_device_handle_t deviceHandle = nullptr;
};

static_assert(NEO::NonCopyableAndNonMovable<ClDevice>);

} // namespace LEO
} // namespace NEO
