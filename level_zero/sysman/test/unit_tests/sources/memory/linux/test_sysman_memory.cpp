/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/linux/mock_ioctl_helper.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/common/test_macros/test_checks_shared.h"

#include "level_zero/sysman/source/device/sysman_device_imp.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper_hw.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/memory/linux/mock_memory.h"
#include "level_zero/sysman/test/unit_tests/sources/shared/linux/kmd_interface/mock_sysman_kmd_interface_i915.h"
#include "level_zero/zes_intel_gpu_sysman.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <cstring>

namespace L0 {
namespace Sysman {
namespace ult {

static const uint32_t memoryHandleComponentCount = 1u;
constexpr uint64_t mockCpuVisibleSizeRegionOne = 256 * MemoryConstants::megaByte;
constexpr uint64_t mockCpuVisibleUsedRegionOne = 64 * MemoryConstants::megaByte;
constexpr uint64_t mockCpuVisibleSizeRegionFour = 512 * MemoryConstants::megaByte;
constexpr uint64_t mockCpuVisibleUsedRegionFour = 128 * MemoryConstants::megaByte;

class SysmanMemoryMockIoctlHelper : public NEO::MockIoctlHelper {

  public:
    using NEO::MockIoctlHelper::MockIoctlHelper;
    bool returnEmptyMemoryInfo = false;
    bool returnCpuVisibleMemoryInfo = false;
    int32_t mockErrorNumber = 0;

    std::unique_ptr<MemoryInfo> createMemoryInfo() override {
        if (returnEmptyMemoryInfo) {
            errno = mockErrorNumber;
            return {};
        }
        auto memoryInfo = NEO::MockIoctlHelper::createMemoryInfo();
        if (!returnCpuVisibleMemoryInfo) {
            return memoryInfo;
        }
        auto regionInfo = memoryInfo->getDrmRegionInfos();
        regionInfo[1].cpuVisibleSize = mockCpuVisibleSizeRegionOne;
        regionInfo[1].cpuVisibleUsed = mockCpuVisibleUsedRegionOne;
        regionInfo[2].cpuVisibleSize = mockCpuVisibleSizeRegionFour;
        regionInfo[2].cpuVisibleUsed = mockCpuVisibleUsedRegionFour;
        return std::make_unique<MemoryInfo>(regionInfo, this->drm);
    }
};

class SysmanDeviceMemoryFixture : public SysmanDeviceFixture {
  protected:
    L0::Sysman::SysmanDevice *device = nullptr;
    DebugManagerStateRestore restorer;

    std::vector<zes_mem_handle_t> getMemoryHandles(uint32_t count) {
        std::vector<zes_mem_handle_t> handles(count, nullptr);
        EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
        return handles;
    }

    void setLocalSupportedAndReinit(bool supported) {
        debugManager.flags.EnableLocalMemory.set(supported == true ? 1 : 0);
        pSysmanDeviceImp->pMemoryHandleContext->handleList.clear();
        pSysmanDeviceImp->pMemoryHandleContext->init(pOsSysman->getSubDeviceCount());
    }
};

class SysmanDeviceMemoryFixtureI915 : public SysmanDeviceMemoryFixture {
  protected:
    MockMemoryNeoDrm *pDrm = nullptr;

    void SetUp() override {
        debugManager.flags.EnableLocalMemory.set(1);
        SysmanDeviceFixture::SetUp();
        device = pSysmanDeviceImp;
        auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
        pSysmanDeviceImp->pMemoryHandleContext->handleList.clear();
        pLinuxSysmanImp->pSysmanProductHelper = std::move(pSysmanProductHelper);
        pDrm = new MockMemoryNeoDrm(const_cast<NEO::RootDeviceEnvironment &>(pSysmanDeviceImp->getRootDeviceEnvironment()));
        auto &osInterface = pSysmanDeviceImp->getRootDeviceEnvironment().osInterface;
        osInterface->setDriverModel(std::unique_ptr<MockMemoryNeoDrm>(pDrm));
        pDrm->setMemoryType(NEO::DeviceBlobConstants::MemoryType::hbm2e);
        pDrm->ioctlHelper = static_cast<std::unique_ptr<NEO::IoctlHelper>>(std::make_unique<SysmanMemoryMockIoctlHelper>(*pDrm));
    }

    void TearDown() override {
        SysmanDeviceFixture::TearDown();
    }
};

class SysmanDiscreteDeviceMemoryFixtureI915 : public SysmanDeviceMemoryFixtureI915 {
  protected:
    void SetUp() override {
        sysmanHwInfo.capabilityTable.isIntegratedDevice = false;
        SysmanDeviceMemoryFixtureI915::SetUp();
    }
};

class SysmanIntegratedDeviceMemoryFixtureI915 : public SysmanDeviceMemoryFixtureI915 {
  protected:
    void SetUp() override {
        sysmanHwInfo.capabilityTable.isIntegratedDevice = true;
        SysmanDeviceMemoryFixtureI915::SetUp();
    }
};

using SysmanCriDeviceMemoryFixtureI915 = SysmanPlatformFixture<SysmanDeviceMemoryFixtureI915, IGFX_CRI>;

TEST_F(SysmanDiscreteDeviceMemoryFixtureI915, GivenComponentCountZeroWhenEnumeratingMemoryModulesWithNoLocalMemorySupportThenZeroCountIsReturned) {
    setLocalSupportedAndReinit(false);
    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, 0u);
}

TEST_F(SysmanIntegratedDeviceMemoryFixtureI915, GivenComponentCountZeroWhenEnumeratingMemoryModulesThenOneModuleIsReturned) {
    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, 1u);
}

TEST_F(SysmanDiscreteDeviceMemoryFixtureI915, GivenInvalidComponentCountWhenEnumeratingMemoryModulesWithNoLocalMemorySupportThenZeroCountIsReturned) {
    setLocalSupportedAndReinit(false);
    uint32_t count = 1;
    EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, 0u);
}

TEST_F(SysmanIntegratedDeviceMemoryFixtureI915, GivenInvalidComponentCountWhenEnumeratingMemoryModulesThenOneModuleIsReturned) {
    uint32_t count = 2;
    EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, 1u);
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenComponentCountZeroWhenEnumeratingMemoryModulesThenValidCountIsReturned) {
    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, memoryHandleComponentCount);
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenInvalidComponentCountWhenEnumeratingMemoryModulesThenValidCountIsReturned) {
    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, memoryHandleComponentCount);

    count = count + 1;
    EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, memoryHandleComponentCount);
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenComponentCountZeroWhenEnumeratingMemoryModulesThenValidHandlesAreReturned) {
    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, memoryHandleComponentCount);

    std::vector<zes_mem_handle_t> handles(count, nullptr);
    EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
    for (auto handle : handles) {
        EXPECT_NE(handle, nullptr);
    }
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenValidMemoryHandleWhenCallingMemoryGetStateAndFwUtilInterfaceIsAbsentThenMemoryHealthWillBeUnknown) {
    VariableBackup<L0::Sysman::FirmwareUtil *> backup(&pLinuxSysmanImp->pFwUtilInterface);
    pLinuxSysmanImp->pFwUtilInterface = nullptr;
    VariableBackup<decltype(NEO::SysCalls::readFuncCalled)> readCalledBackup{&NEO::SysCalls::readFuncCalled, 0u};
    VariableBackup<decltype(NEO::SysCalls::sysCallsRead)> mockRead(&NEO::SysCalls::sysCallsRead, [](int fd, void *buf, size_t count) -> ssize_t {
        if (++NEO::SysCalls::readFuncCalled == 1) {
            constexpr std::string_view content = "MemFree: 1000 kB\nMemAvailable: 2000 kB\n";
            auto size = std::min(count, content.size());
            memcpy(buf, content.data(), size);
            return static_cast<ssize_t>(size);
        }
        return 0;
    });
    auto pLinuxMemoryImp = std::make_unique<PublicLinuxMemoryImp>(pOsSysman, true, 0);
    zes_mem_state_t state = {};
    ze_result_t result = pLinuxMemoryImp->getState(&state);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(state.health, ZES_MEM_HEALTH_UNKNOWN);
}

TEST_F(SysmanDiscreteDeviceMemoryFixtureI915, GivenValidMemoryHandleWhenCallingZesSysmanMemoryGetStateAndIoctlReturnedErrorThenApiReturnsError) {
    auto ioctlHelper = static_cast<SysmanMemoryMockIoctlHelper *>(pDrm->ioctlHelper.get());
    ioctlHelper->returnEmptyMemoryInfo = true;
    ioctlHelper->mockErrorNumber = EBUSY;
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_state_t state = {};

        ze_result_t result = zesMemoryGetState(handle, &state);

        EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);
        EXPECT_EQ(state.size, 0u);
        EXPECT_EQ(state.free, 0u);
    }
}

TEST_F(SysmanDiscreteDeviceMemoryFixtureI915, GivenValidMemoryHandleWhenCallingZesSysmanMemoryGetStateAndDeviceIsNotAvailableThenDeviceLostErrorIsReturned) {
    auto ioctlHelper = static_cast<SysmanMemoryMockIoctlHelper *>(pDrm->ioctlHelper.get());
    ioctlHelper->returnEmptyMemoryInfo = true;
    ioctlHelper->mockErrorNumber = ENODEV;
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_state_t state = {};

        ze_result_t result = zesMemoryGetState(handle, &state);

        EXPECT_EQ(result, ZE_RESULT_ERROR_DEVICE_LOST);
        EXPECT_EQ(state.size, 0u);
        EXPECT_EQ(state.free, 0u);
        errno = 0;
    }
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenMemoryVendorIdExtensionWhenCallingZesMemoryGetPropertiesAndVendorIdIsNotSupportedThenZeroVendorIdAndSuccessIsReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_properties_t properties = {};
        zes_memory_vendor_info_ext_properties_t vendorIdProperties = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
        vendorIdProperties.vendorId = 0xADu;
        vendorIdProperties.length = 0xBEEFu;
        std::strncpy(vendorIdProperties.vendorName, "unexpected", ZES_MEMORY_VENDOR_NAME_EXT_SIZE);
        properties.pNext = &vendorIdProperties;

        EXPECT_EQ(zesMemoryGetProperties(handle, &properties), ZE_RESULT_SUCCESS);
        EXPECT_EQ(properties.pNext, &vendorIdProperties);
        EXPECT_EQ(vendorIdProperties.vendorId, 0u);
        EXPECT_EQ(vendorIdProperties.length, 0u);
        EXPECT_STREQ(vendorIdProperties.vendorName, "");
    }
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenMemoryHandleOfUnsupportedProductWhenCallingMemoryBandwidthSampleApisThenUnsupportedFeatureIsReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    zes_intel_mem_bandwidth_exp_t bandwidthExp = {ZES_INTEL_STRUCTURE_TYPE_MEM_BANDWIDTH_EXP, nullptr, 1u, 2u, 3u};
    uint8_t sample[64] = {};
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesMemoryBandwidthSampleGet(handle, sizeof(sample), sample));
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesMemoryBandwidthSampleCalculate(handle, sizeof(sample), sample, sample, &bandwidth));
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesIntelMemoryBandwidthSampleGetExp(handle, sizeof(sample), sample));
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesIntelMemoryBandwidthSampleCalculateExp(handle, sizeof(sample), sample, sample, &bandwidthExp));
    }
}

TEST_F(SysmanCriDeviceMemoryFixtureI915, GivenMemoryBandwidthSamplePropertiesWhenCallingZesMemoryGetPropertiesThenSampleSizeAndSampleIntervalsAreReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_properties_t properties = {};
        zes_mem_bandwidth_sample_properties_t sampleProperties = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_PROPERTIES};
        properties.pNext = &sampleProperties;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesMemoryGetProperties(handle, &properties));
        EXPECT_EQ(properties.pNext, &sampleProperties);
        EXPECT_GT(sampleProperties.sampleSize, 0u);
        EXPECT_EQ(0u, sampleProperties.minSampleIntervalUs);
        EXPECT_EQ(2500000u, sampleProperties.maxSampleIntervalUs);
    }
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenMemoryBandwidthSamplePropertiesAndUnsupportedProductWhenCallingZesMemoryGetPropertiesThenSuccessAndZeroSampleSizeAreReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_properties_t properties = {};
        zes_mem_bandwidth_sample_properties_t sampleProperties = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_PROPERTIES, nullptr, 1u, 1u, 1u};
        properties.pNext = &sampleProperties;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesMemoryGetProperties(handle, &properties));
        EXPECT_EQ(0u, sampleProperties.sampleSize);
        EXPECT_EQ(0u, sampleProperties.minSampleIntervalUs);
        EXPECT_EQ(0u, sampleProperties.maxSampleIntervalUs);
    }
}

TEST_F(SysmanCriDeviceMemoryFixtureI915, GivenMemoryHandleAndTooSmallSampleWhenCallingMemoryBandwidthSampleApisThenInvalidSizeIsReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    zes_intel_mem_bandwidth_exp_t bandwidthExp = {ZES_INTEL_STRUCTURE_TYPE_MEM_BANDWIDTH_EXP, nullptr, 1u, 2u, 3u};
    uint8_t sample[1] = {};
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE, zesMemoryBandwidthSampleGet(handle, sizeof(sample), sample));
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE, zesMemoryBandwidthSampleCalculate(handle, sizeof(sample), sample, sample, &bandwidth));
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE, zesIntelMemoryBandwidthSampleGetExp(handle, sizeof(sample), sample));
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE, zesIntelMemoryBandwidthSampleCalculateExp(handle, sizeof(sample), sample, sample, &bandwidthExp));
        EXPECT_EQ(1u, bandwidthExp.readBandwidth);
        EXPECT_EQ(2u, bandwidthExp.writeBandwidth);
        EXPECT_EQ(3u, bandwidthExp.intervalUs);
    }
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenMemoryVendorIdExtensionAndVendorIdIsKnownWhenCallingZesMemoryGetPropertiesThenVendorNameIsReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);

    static uint32_t mockVendorId = 0;
    struct MockSysmanProductHelperMemoryVendorId : L0::Sysman::SysmanProductHelperHw<IGFX_UNKNOWN> {
        ze_result_t getMemoryVendorId(L0::Sysman::LinuxSysmanImp *pLinuxSysmanImp, uint32_t *pVendorId) override {
            *pVendorId = mockVendorId;
            return ZE_RESULT_SUCCESS;
        }
    };
    std::unique_ptr<SysmanProductHelper> pSysmanProductHelper = std::make_unique<MockSysmanProductHelperMemoryVendorId>();
    std::swap(pLinuxSysmanImp->pSysmanProductHelper, pSysmanProductHelper);

    const std::vector<std::pair<uint32_t, std::string>> knownVendors = {
        {mockSamsungMemoryVendorIdValue, "Samsung"},
        {mockCxmtMemoryVendorIdValue, "CXMT"},
        {mockCxshMemoryVendorIdValue, "CXSH"},
        {mockMicronMemoryVendorIdValue, "Micron"},
    };

    for (const auto &[vendorId, vendorName] : knownVendors) {
        mockVendorId = vendorId;
        for (auto handle : handles) {
            ASSERT_NE(nullptr, handle);
            zes_mem_properties_t properties = {};
            zes_memory_vendor_info_ext_properties_t vendorIdProperties = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
            properties.pNext = &vendorIdProperties;

            EXPECT_EQ(zesMemoryGetProperties(handle, &properties), ZE_RESULT_SUCCESS);
            EXPECT_EQ(properties.pNext, &vendorIdProperties);
            EXPECT_EQ(vendorIdProperties.vendorId, vendorId);
            EXPECT_STREQ(vendorIdProperties.vendorName, vendorName.c_str());
            EXPECT_EQ(vendorIdProperties.length, static_cast<uint16_t>(vendorName.length()));
        }
    }
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenMemoryVendorIdExtensionAndVendorIdIsUnknownWhenCallingZesMemoryGetPropertiesThenVendorNameIsNotReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);

    struct MockSysmanProductHelperMemoryVendorId : L0::Sysman::SysmanProductHelperHw<IGFX_UNKNOWN> {
        ze_result_t getMemoryVendorId(L0::Sysman::LinuxSysmanImp *pLinuxSysmanImp, uint32_t *pVendorId) override {
            *pVendorId = mockMemoryVendorIdValue;
            return ZE_RESULT_SUCCESS;
        }
    };
    std::unique_ptr<SysmanProductHelper> pSysmanProductHelper = std::make_unique<MockSysmanProductHelperMemoryVendorId>();
    std::swap(pLinuxSysmanImp->pSysmanProductHelper, pSysmanProductHelper);

    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_properties_t properties = {};
        zes_memory_vendor_info_ext_properties_t vendorIdProperties = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
        vendorIdProperties.length = 0xBEEFu;
        std::strncpy(vendorIdProperties.vendorName, "unexpected", ZES_MEMORY_VENDOR_NAME_EXT_SIZE);
        properties.pNext = &vendorIdProperties;

        EXPECT_EQ(zesMemoryGetProperties(handle, &properties), ZE_RESULT_SUCCESS);
        EXPECT_EQ(vendorIdProperties.vendorId, mockMemoryVendorIdValue);
        EXPECT_EQ(vendorIdProperties.length, 0u);
        EXPECT_STREQ(vendorIdProperties.vendorName, "");
    }
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenUnsupportedExtensionStypeWhenCallingZesMemoryGetPropertiesThenExtensionIsIgnoredAndSuccessIsReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_properties_t properties = {};
        zes_memory_vendor_info_ext_properties_t vendorIdProperties = {ZES_STRUCTURE_TYPE_FORCE_UINT32};
        vendorIdProperties.vendorId = 0xADu;
        vendorIdProperties.length = 0xBEEFu;
        std::strncpy(vendorIdProperties.vendorName, "untouched", ZES_MEMORY_VENDOR_NAME_EXT_SIZE);
        properties.pNext = &vendorIdProperties;

        EXPECT_EQ(zesMemoryGetProperties(handle, &properties), ZE_RESULT_SUCCESS);
        EXPECT_EQ(vendorIdProperties.vendorId, 0xADu);
        EXPECT_EQ(vendorIdProperties.length, 0xBEEFu);
        EXPECT_STREQ(vendorIdProperties.vendorName, "untouched");
    }
}

TEST_F(SysmanDiscreteDeviceMemoryFixtureI915, GivenCpuVisibleExtensionWhenCallingZesMemoryGetStateThenCpuVisibleSizeAndUsedAreReturned) {
    auto ioctlHelper = static_cast<SysmanMemoryMockIoctlHelper *>(pDrm->ioctlHelper.get());
    ioctlHelper->returnCpuVisibleMemoryInfo = true;
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_intel_mem_cpu_visible_exp_state_t cpuVisibleState = {};
        cpuVisibleState.stype = ZES_INTEL_STRUCTURE_TYPE_MEMORY_CPU_VISIBLE_EXP_STATE;
        zes_mem_state_t state = {};
        state.pNext = &cpuVisibleState;

        EXPECT_EQ(zesMemoryGetState(handle, &state), ZE_RESULT_SUCCESS);
        EXPECT_EQ(state.pNext, &cpuVisibleState);
        EXPECT_EQ(state.size, NEO::probedSizeRegionOne);
        EXPECT_EQ(state.free, NEO::unallocatedSizeRegionOne);
        EXPECT_EQ(cpuVisibleState.cpuVisibleSize, mockCpuVisibleSizeRegionOne);
        EXPECT_EQ(cpuVisibleState.cpuVisibleUsed, mockCpuVisibleUsedRegionOne);
    }
}

TEST_F(SysmanDiscreteDeviceMemoryFixtureI915, GivenCpuVisibleExtensionWhenCallingGetStateForSubdeviceThenCpuVisibleValuesOfSubdeviceRegionAreReturned) {
    auto ioctlHelper = static_cast<SysmanMemoryMockIoctlHelper *>(pDrm->ioctlHelper.get());
    ioctlHelper->returnCpuVisibleMemoryInfo = true;
    auto pLinuxMemoryImp = std::make_unique<PublicLinuxMemoryImp>(pOsSysman, true, 1);

    zes_intel_mem_cpu_visible_exp_state_t cpuVisibleState = {};
    cpuVisibleState.stype = ZES_INTEL_STRUCTURE_TYPE_MEMORY_CPU_VISIBLE_EXP_STATE;
    zes_mem_state_t state = {};
    state.pNext = &cpuVisibleState;

    EXPECT_EQ(pLinuxMemoryImp->getState(&state), ZE_RESULT_SUCCESS);
    EXPECT_EQ(state.size, NEO::probedSizeRegionFour);
    EXPECT_EQ(state.free, NEO::unallocatedSizeRegionFour);
    EXPECT_EQ(cpuVisibleState.cpuVisibleSize, mockCpuVisibleSizeRegionFour);
    EXPECT_EQ(cpuVisibleState.cpuVisibleUsed, mockCpuVisibleUsedRegionFour);
}

TEST_F(SysmanDiscreteDeviceMemoryFixtureI915, GivenUnsupportedExtensionStypeWhenCallingZesMemoryGetStateThenInvalidArgumentIsReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_base_state_t unsupportedState = {};
        unsupportedState.stype = ZES_STRUCTURE_TYPE_MEM_STATE;
        zes_intel_mem_cpu_visible_exp_state_t cpuVisibleState = {};
        cpuVisibleState.stype = ZES_INTEL_STRUCTURE_TYPE_MEMORY_CPU_VISIBLE_EXP_STATE;
        cpuVisibleState.pNext = &unsupportedState;
        zes_mem_state_t state = {};
        state.pNext = &cpuVisibleState;

        EXPECT_EQ(zesMemoryGetState(handle, &state), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    }
}

TEST_F(SysmanDiscreteDeviceMemoryFixtureI915, GivenCpuVisibleExtensionAndMemoryInfoCreationFailsWhenCallingZesMemoryGetStateThenCpuVisibleValuesAreZero) {
    auto ioctlHelper = static_cast<SysmanMemoryMockIoctlHelper *>(pDrm->ioctlHelper.get());
    ioctlHelper->returnEmptyMemoryInfo = true;
    ioctlHelper->mockErrorNumber = EBUSY;
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_intel_mem_cpu_visible_exp_state_t cpuVisibleState = {};
        cpuVisibleState.stype = ZES_INTEL_STRUCTURE_TYPE_MEMORY_CPU_VISIBLE_EXP_STATE;
        cpuVisibleState.cpuVisibleSize = 0xDEADu;
        cpuVisibleState.cpuVisibleUsed = 0xBEEFu;
        zes_mem_state_t state = {};
        state.pNext = &cpuVisibleState;

        EXPECT_EQ(zesMemoryGetState(handle, &state), ZE_RESULT_ERROR_UNKNOWN);
        EXPECT_EQ(cpuVisibleState.cpuVisibleSize, 0u);
        EXPECT_EQ(cpuVisibleState.cpuVisibleUsed, 0u);
    }
    errno = 0;
}

class MockBandwidthSampleMemory : public L0::Sysman::Memory {
  public:
    ze_result_t memoryGetProperties(zes_mem_properties_t *pProperties) override { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; }
    ze_result_t memoryGetBandwidth(zes_mem_bandwidth_t *pBandwidth) override { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; }
    ze_result_t memoryGetState(zes_mem_state_t *pState) override { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; }
    ze_result_t memoryGetBandwidthSample(size_t sampleSize, void *pSample) override { return ZE_RESULT_SUCCESS; }
    ze_result_t memoryCalculateBandwidthFromSamples(size_t sampleSize, const void *pSampleStart, const void *pSampleEnd, zes_mem_bandwidth_sample_result_t *pBandwidth) override {
        pBandwidth->readBandwidth = 100u;
        pBandwidth->writeBandwidth = 200u;
        pBandwidth->intervalUs = 300u;
        return ZE_RESULT_SUCCESS;
    }
};

TEST_F(SysmanDeviceMemoryFixture, GivenSampleCalculationSucceedsWhenCallingIntelMemoryBandwidthSampleCalculateExpThenBandwidthIsReturned) {
    MockBandwidthSampleMemory memory;
    uint8_t sample[64] = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesIntelMemoryBandwidthSampleGetExp(memory.toHandle(), sizeof(sample), sample));

    zes_intel_mem_bandwidth_exp_t bandwidth = {ZES_INTEL_STRUCTURE_TYPE_MEM_BANDWIDTH_EXP};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesIntelMemoryBandwidthSampleCalculateExp(memory.toHandle(), sizeof(sample), sample, sample, &bandwidth));
    EXPECT_EQ(100u, bandwidth.readBandwidth);
    EXPECT_EQ(200u, bandwidth.writeBandwidth);
    EXPECT_EQ(300u, bandwidth.intervalUs);
}

class SysmanIntegratedMultiDeviceMemoryFixture : public SysmanMultiDeviceFixture {
  protected:
    MockMemoryNeoDrm *pDrm = nullptr;
    L0::Sysman::SysmanDevice *device = nullptr;
    MockMemorySysFsAccessInterface *pSysfsAccess = nullptr;
    MockSysmanKmdInterfacePrelim *pSysmanKmdInterface = nullptr;
    MockMemoryFsAccessInterface *pFsAccess = nullptr;

    void SetUp() override {
        debugManager.flags.EnableLocalMemory.set(1);
        sysmanHwInfo.capabilityTable.isIntegratedDevice = true;
        SysmanMultiDeviceFixture::SetUp();

        pSysmanKmdInterface = new MockSysmanKmdInterfacePrelim(pLinuxSysmanImp->getSysmanProductHelper());
        pSysfsAccess = new MockMemorySysFsAccessInterface();
        pFsAccess = new MockMemoryFsAccessInterface();
        pSysmanKmdInterface->pSysfsAccess.reset(pSysfsAccess);
        pSysmanKmdInterface->pFsAccess.reset(pFsAccess);
        pLinuxSysmanImp->pSysmanKmdInterface.reset(pSysmanKmdInterface);
        pLinuxSysmanImp->pSysfsAccess = pLinuxSysmanImp->pSysmanKmdInterface->getSysFsAccess();
        pLinuxSysmanImp->pFsAccess = pLinuxSysmanImp->pSysmanKmdInterface->getFsAccess();
        pDrm = new MockMemoryNeoDrm(const_cast<NEO::RootDeviceEnvironment &>(pSysmanDeviceImp->getRootDeviceEnvironment()));
        pDrm->ioctlHelper = static_cast<std::unique_ptr<NEO::IoctlHelper>>(std::make_unique<NEO::MockIoctlHelper>(*pDrm));
        auto &osInterface = pSysmanDeviceImp->getRootDeviceEnvironment().osInterface;
        osInterface->setDriverModel(std::unique_ptr<MockMemoryNeoDrm>(pDrm));
        pSysmanDeviceImp->pMemoryHandleContext->handleList.clear();
        device = pSysmanDeviceImp;
    }

    void TearDown() override {
        SysmanMultiDeviceFixture::TearDown();
    }

    std::vector<zes_mem_handle_t> getMemoryHandles(uint32_t count) {
        std::vector<zes_mem_handle_t> handles(count, nullptr);
        EXPECT_EQ(zesDeviceEnumMemoryModules(device->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
        return handles;
    }
};

TEST_F(SysmanIntegratedMultiDeviceMemoryFixture, GivenMemFreeAndMemAvailableMissingInMemInfoWhenCallingGetStateThenFreeAndSizeValuesAreZero) {
    pFsAccess->customMemInfo = {
        "Buffers: 158772 kB",
        "Cached: 11744244 kB"};
    auto handles = getMemoryHandles(pOsSysman->getSubDeviceCount());
    zes_mem_state_t state = {};
    ze_result_t result = zesMemoryGetState(handles[0], &state);

    EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(state.free, 0u);
    EXPECT_EQ(state.size, 0u);
}

TEST_F(SysmanIntegratedMultiDeviceMemoryFixture, GivenMemInfoWithoutColonSeparatorWhenCallingGetStateThenFreeAndSizeValuesAreZero) {
    pFsAccess->customMemInfo = {
        "Buffers 158772 kB",
        "Cached 11744244 kB"};
    auto handles = getMemoryHandles(pOsSysman->getSubDeviceCount());
    zes_mem_state_t state = {};
    ze_result_t result = zesMemoryGetState(handles[0], &state);

    EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(state.free, 0u);
    EXPECT_EQ(state.size, 0u);
}

TEST_F(SysmanIntegratedMultiDeviceMemoryFixture, GivenMemInfoIsEmptyWhenCallingGetStateThenFreeAndSizeValuesAreZero) {
    pFsAccess->customMemInfo = {""};
    auto handles = getMemoryHandles(pOsSysman->getSubDeviceCount());
    zes_mem_state_t state = {};
    ze_result_t result = zesMemoryGetState(handles[0], &state);

    EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(state.free, 0u);
    EXPECT_EQ(state.size, 0u);
}

TEST_F(SysmanIntegratedMultiDeviceMemoryFixture, GivenIntegratedDeviceAndCpuVisibleExtensionWhenCallingGetStateThenCpuVisibleValuesAreZero) {
    auto handles = getMemoryHandles(pOsSysman->getSubDeviceCount());
    zes_intel_mem_cpu_visible_exp_state_t cpuVisibleState = {};
    cpuVisibleState.stype = ZES_INTEL_STRUCTURE_TYPE_MEMORY_CPU_VISIBLE_EXP_STATE;
    cpuVisibleState.cpuVisibleSize = 0xDEADu;
    cpuVisibleState.cpuVisibleUsed = 0xBEEFu;
    zes_mem_state_t state = {};
    state.pNext = &cpuVisibleState;

    EXPECT_EQ(zesMemoryGetState(handles[0], &state), ZE_RESULT_SUCCESS);
    EXPECT_EQ(cpuVisibleState.cpuVisibleSize, 0u);
    EXPECT_EQ(cpuVisibleState.cpuVisibleUsed, 0u);
}

TEST_F(SysmanIntegratedMultiDeviceMemoryFixture, GivenIntegratedDeviceAndUnsupportedExtensionStypeWhenCallingGetStateThenInvalidArgumentIsReturned) {
    auto handles = getMemoryHandles(pOsSysman->getSubDeviceCount());
    zes_base_state_t unsupportedState = {};
    unsupportedState.stype = ZES_STRUCTURE_TYPE_MEM_STATE;
    zes_mem_state_t state = {};
    state.pNext = &unsupportedState;

    EXPECT_EQ(zesMemoryGetState(handles[0], &state), ZE_RESULT_ERROR_INVALID_ARGUMENT);
}

TEST_F(SysmanCriDeviceMemoryFixtureI915, GivenMemoryBandwidthSamplePropertiesExtensionWhenCallingZesMemoryGetPropertiesThenSampleSizeAndMaxSampleIntervalAreReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_properties_t properties = {};
        zes_intel_mem_bandwidth_sample_properties_exp_t sampleProperties = {ZES_INTEL_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_PROPERTIES_EXP};
        properties.pNext = &sampleProperties;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesMemoryGetProperties(handle, &properties));
        EXPECT_EQ(properties.pNext, &sampleProperties);
        EXPECT_GT(sampleProperties.sampleSize, 0u);
        EXPECT_DOUBLE_EQ(sampleProperties.maxSampleInterval, 2.5);
    }
}

TEST_F(SysmanDeviceMemoryFixtureI915, GivenMemoryBandwidthSamplePropertiesExtensionAndUnsupportedProductWhenCallingZesMemoryGetPropertiesThenUnsupportedFeatureIsReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        zes_mem_properties_t properties = {};
        zes_intel_mem_bandwidth_sample_properties_exp_t sampleProperties = {ZES_INTEL_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_PROPERTIES_EXP};
        properties.pNext = &sampleProperties;
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesMemoryGetProperties(handle, &properties));
    }
}

} // namespace ult
} // namespace Sysman
} // namespace L0
