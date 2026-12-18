/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/constants.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/windows/mock_sys_calls.h"

#include "level_zero/sysman/test/unit_tests/sources/memory/windows/mock_memory.h"
#include "level_zero/zes_intel_gpu_sysman.h"

#include <cstdint>
#include <cstring>

namespace L0 {
namespace Sysman {
namespace ult {

class SysmanDeviceMemoryIntegratedFixture : public SysmanDeviceMemoryFixture {
  protected:
    void SetUp() override {
        sysmanHwInfo.capabilityTable.isIntegratedDevice = true;
        SysmanDeviceMemoryFixture::SetUp();
    }
};

TEST_F(SysmanDeviceMemoryFixture, DISABLED_GivenComponentCountZeroWhenEnumeratingMemoryModulesWithLocalMemorySupportThenValidCountIsReturnedAndVerifySysmanPowerGetCallSucceeds) {
    setLocalSupportedAndReinit(true);

    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, memoryHandleComponentCount);
}

TEST_F(SysmanDeviceMemoryFixture, DISABLED_GivenInvalidComponentCountWhenEnumeratingMemoryModulesWithLocalMemorySupportThenValidCountIsReturnedAndVerifySysmanPowerGetCallSucceeds) {
    setLocalSupportedAndReinit(true);

    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, memoryHandleComponentCount);

    count = count + 1;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, memoryHandleComponentCount);
}

TEST_F(SysmanDeviceMemoryFixture, DISABLED_GivenComponentCountZeroWhenEnumeratingMemoryModulesWithLocalMemorySupportThenValidPowerHandlesIsReturned) {
    setLocalSupportedAndReinit(true);

    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, memoryHandleComponentCount);

    std::vector<zes_mem_handle_t> handles(count, nullptr);
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
    for (auto handle : handles) {
        EXPECT_NE(handle, nullptr);
    }
}

TEST_F(SysmanDeviceMemoryFixture, DISABLED_GivenComponentCountZeroWhenEnumeratingMemoryModulesWithNoLocalMemorySupportThenZeroCountIsReturnedAndVerifySysmanPowerGetCallSucceeds) {
    setLocalSupportedAndReinit(false);

    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, memoryHandleComponentCount);
}

TEST_F(SysmanDeviceMemoryFixture, DISABLED_GivenValidMemoryHandleWhenCallingGettingPropertiesWithLocalMemoryThenCallSucceeds) {
    pKmdSysManager->mockMemoryLocation = KmdSysman::MemoryLocationsType::DeviceMemory;
    setLocalSupportedAndReinit(true);

    auto handles = getMemoryHandles(memoryHandleComponentCount);

    for (auto handle : handles) {
        zes_mem_properties_t properties = {};

        ze_result_t result = zesMemoryGetProperties(handle, &properties);

        EXPECT_EQ(result, ZE_RESULT_SUCCESS);
        EXPECT_EQ(properties.type, ZES_MEM_TYPE_GDDR6);
        EXPECT_EQ(properties.location, ZES_MEM_LOC_DEVICE);
        EXPECT_FALSE(properties.onSubdevice);
        EXPECT_EQ(properties.subdeviceId, 0u);
        EXPECT_EQ(properties.physicalSize, pKmdSysManager->mockMemoryPhysicalSize);
        EXPECT_EQ(static_cast<uint32_t>(properties.numChannels), pKmdSysManager->mockMemoryChannels);
        EXPECT_EQ(static_cast<uint32_t>(properties.busWidth), pKmdSysManager->mockMemoryBus);
    }
}

TEST_F(SysmanDeviceMemoryFixture, GivenValidMemoryHandleWhenCallingGettingPropertiesThenCallSucceeds) {
    pKmdSysManager->mockMemoryDomains = 1;
    clearMemHandleListAndReinit();

    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, 1u);

    std::vector<zes_mem_handle_t> handles(count, nullptr);
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);

    for (auto handle : handles) {
        EXPECT_NE(handle, nullptr);
        zes_mem_properties_t properties{};
        EXPECT_EQ(zesMemoryGetProperties(handle, &properties), ZE_RESULT_SUCCESS);
        EXPECT_FALSE(properties.onSubdevice);
        EXPECT_EQ(properties.subdeviceId, 0u);
        EXPECT_EQ(properties.type, ZES_MEM_TYPE_GDDR6);
        EXPECT_EQ(properties.location, ZES_MEM_LOC_DEVICE);
        EXPECT_EQ(properties.physicalSize, pKmdSysManager->mockMemoryPhysicalSize);
        EXPECT_EQ(static_cast<uint32_t>(properties.numChannels), pKmdSysManager->mockMemoryChannels);
        EXPECT_EQ(static_cast<uint32_t>(properties.busWidth), pKmdSysManager->mockMemoryBus);
    }
}

TEST_F(SysmanDeviceMemoryFixture, GivenDiscreteDeviceAndKmdReportsLpddr5xMemoryTypeWhenGettingPropertiesThenLpddr5xTypeIsReturned) {
    pSysmanDeviceImp->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = false;
    pKmdSysManager->mockMemoryType = KmdSysman::MemoryType::LPDDR5X;
    auto pWddmMemoryImp = std::make_unique<WddmMemoryImp>(pOsSysman, false, 0);

    zes_mem_properties_t properties{};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmMemoryImp->getProperties(&properties));
    EXPECT_EQ(ZES_MEM_TYPE_LPDDR5X, properties.type);
}

TEST_F(SysmanDeviceMemoryFixture, GivenIntegratedDeviceWhenGettingPropertiesThenPhysicalSizeIsInstalledSystemMemory) {
    VariableBackup<ULONGLONG> installedMemoryBackup(&NEO::SysCalls::physicallyInstalledSystemMemoryInKilobytes, 12345678u);
    pSysmanDeviceImp->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    auto pWddmMemoryImp = std::make_unique<WddmMemoryImp>(pOsSysman, false, 0);

    zes_mem_properties_t properties{};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmMemoryImp->getProperties(&properties));
    EXPECT_EQ(ZES_MEM_LOC_SYSTEM, properties.location);
    EXPECT_EQ(12345678u * MemoryConstants::kiloByte, properties.physicalSize);
}

TEST_F(SysmanDeviceMemoryFixture, GivenIntegratedDeviceAndInstalledSystemMemoryQueryFailsWhenGettingPropertiesThenPhysicalSizeIsZero) {
    VariableBackup<BOOL> installedMemoryRetValBackup(&NEO::SysCalls::getPhysicallyInstalledSystemMemoryRetVal, FALSE);
    pSysmanDeviceImp->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = true;
    auto pWddmMemoryImp = std::make_unique<WddmMemoryImp>(pOsSysman, false, 0);

    zes_mem_properties_t properties{};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmMemoryImp->getProperties(&properties));
    EXPECT_EQ(ZES_MEM_LOC_SYSTEM, properties.location);
    EXPECT_EQ(0u, properties.physicalSize);
}

TEST_F(SysmanDeviceMemoryFixture, GivenValidOsMemoryObjectWhenGettingExtensionPropertiesThenUnsupportedFeatureIsReturnedForNonNullPNextAndSuccessOtherwise) {
    std::unique_ptr<WddmMemoryImp> pWddmMemoryImp = std::make_unique<WddmMemoryImp>(pOsSysman, false, 0);
    zes_mem_bandwidth_t extension{};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmMemoryImp->getExtensionProperties(&extension));
    EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmMemoryImp->getExtensionProperties(nullptr));
}

constexpr uint32_t mockSamsungVendorId = 0x01u;
constexpr uint32_t mockMicronVendorId = 0xFFu;

class SysmanDeviceMemoryVendorInfoFixture : public SysmanDeviceMemoryFixture {
  protected:
    std::unique_ptr<WddmMemoryImp> createMemoryImpWithVendorId(uint32_t vendorId, ze_result_t vendorIdResult) {
        auto pMockSysmanProductHelper = std::make_unique<MockSysmanProductHelperMemory>();
        pMockSysmanProductHelper->mockMemoryVendorId = vendorId;
        pMockSysmanProductHelper->mockMemoryVendorIdResult = vendorIdResult;
        pWddmSysmanImp->pSysmanProductHelper = std::move(pMockSysmanProductHelper);
        return std::make_unique<WddmMemoryImp>(pOsSysman, false, 0);
    }
};

TEST_F(SysmanDeviceMemoryVendorInfoFixture, GivenProductHelperReturnsKnownVendorIdWhenGettingVendorInfoExtensionPropertiesThenVendorIdAndNameAreReturned) {
    auto pWddmMemoryImp = createMemoryImpWithVendorId(mockSamsungVendorId, ZE_RESULT_SUCCESS);

    zes_memory_vendor_info_ext_properties_t vendorInfo = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmMemoryImp->getExtensionProperties(&vendorInfo));
    EXPECT_EQ(mockSamsungVendorId, vendorInfo.vendorId);
    EXPECT_STREQ("Samsung", vendorInfo.vendorName);
    EXPECT_EQ(std::strlen("Samsung"), vendorInfo.length);
}

TEST_F(SysmanDeviceMemoryVendorInfoFixture, GivenProductHelperFailsToGetVendorIdWhenGettingVendorInfoExtensionPropertiesThenVendorIdIsZeroAndNameIsEmpty) {
    auto pWddmMemoryImp = createMemoryImpWithVendorId(mockSamsungVendorId, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);

    zes_memory_vendor_info_ext_properties_t vendorInfo = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
    std::strncpy(vendorInfo.vendorName, "unexpected", ZES_MEMORY_VENDOR_NAME_EXT_SIZE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmMemoryImp->getExtensionProperties(&vendorInfo));
    EXPECT_EQ(0u, vendorInfo.vendorId);
    EXPECT_STREQ("", vendorInfo.vendorName);
    EXPECT_EQ(0u, vendorInfo.length);
}

TEST_F(SysmanDeviceMemoryVendorInfoFixture, GivenVendorInfoFollowedByUnsupportedExtensionWhenGettingExtensionPropertiesThenVendorInfoIsFilledAndUnsupportedFeatureIsReturned) {
    auto pWddmMemoryImp = createMemoryImpWithVendorId(mockMicronVendorId, ZE_RESULT_SUCCESS);

    zes_base_properties_t unsupportedProperties = {ZES_STRUCTURE_TYPE_MEM_PROPERTIES};
    zes_memory_vendor_info_ext_properties_t vendorInfo = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
    vendorInfo.pNext = &unsupportedProperties;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pWddmMemoryImp->getExtensionProperties(&vendorInfo));
    EXPECT_EQ(mockMicronVendorId, vendorInfo.vendorId);
    EXPECT_STREQ("Micron", vendorInfo.vendorName);
}

TEST_F(SysmanDeviceMemoryVendorInfoFixture, GivenVendorInfoFollowedByBandwidthSamplePropertiesWhenGettingExtensionPropertiesThenSuccessIsReturnedAndSamplePropertiesAreZero) {
    auto pWddmMemoryImp = createMemoryImpWithVendorId(mockMicronVendorId, ZE_RESULT_SUCCESS);

    zes_mem_bandwidth_sample_properties_t sampleProperties = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_PROPERTIES};
    sampleProperties.sampleSize = 1;
    sampleProperties.minSampleIntervalUs = 1;
    sampleProperties.maxSampleIntervalUs = 1;
    zes_memory_vendor_info_ext_properties_t vendorInfo = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
    vendorInfo.pNext = &sampleProperties;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmMemoryImp->getExtensionProperties(&vendorInfo));
    EXPECT_EQ(mockMicronVendorId, vendorInfo.vendorId);
    EXPECT_EQ(0u, sampleProperties.sampleSize);
    EXPECT_EQ(0u, sampleProperties.minSampleIntervalUs);
    EXPECT_EQ(0u, sampleProperties.maxSampleIntervalUs);
}

TEST_F(SysmanDeviceMemoryFixture, GivenValidMemoryHandleWhenCallingMemoryBandwidthSampleApisThenUnsupportedFeatureIsReturned) {
    pKmdSysManager->mockMemoryDomains = 1;
    clearMemHandleListAndReinit();

    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, 1u);
    std::vector<zes_mem_handle_t> handles(count, nullptr);
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);

    zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT};
    uint8_t sample[64] = {};
    for (auto handle : handles) {
        ASSERT_NE(nullptr, handle);
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesMemoryBandwidthSampleGet(handle, sizeof(sample), sample));
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesMemoryBandwidthSampleCalculate(handle, sizeof(sample), sample, sample, &bandwidth));
    }
}

TEST_F(SysmanDeviceMemoryFixture, DISABLED_GivenValidMemoryHandleWhenGettingStateThenCallSucceeds) {
    setLocalSupportedAndReinit(true);
    auto handles = getMemoryHandles(memoryHandleComponentCount);

    for (auto handle : handles) {
        zes_mem_state_t state;

        ze_result_t result = zesMemoryGetState(handle, &state);

        EXPECT_EQ(result, ZE_RESULT_SUCCESS);
        EXPECT_EQ(state.health, ZES_MEM_HEALTH_OK);
        EXPECT_GT(state.size, 0u);
        EXPECT_GT(state.free, 0u);
    }
}

TEST_F(SysmanDeviceMemoryFixture, GivenValidMemoryHandleWhenGettingStateThenCallSucceedsAndProperSizeIsReturned) {
    auto handles = getMemoryHandles(memoryHandleComponentCount);
    pKmdSysManager->mockMemoryCurrentTotalAllocableMem = 4294813695;

    for (auto handle : handles) {
        zes_mem_state_t state;

        ze_result_t result = zesMemoryGetState(handle, &state);

        EXPECT_EQ(result, ZE_RESULT_SUCCESS);
        EXPECT_EQ(state.health, ZES_MEM_HEALTH_OK);
        EXPECT_EQ(state.size, pKmdSysManager->mockMemoryCurrentTotalAllocableMem);
    }
}

TEST_F(SysmanDeviceMemoryFixture, GivenValidOsMemoryObjectWhenGettingMemoryBandWidthThenCallSucceeds) {
    std::unique_ptr<SysmanProductHelper> pSysmanProductHelper = std::make_unique<MockSysmanProductHelperMemory>();
    std::swap(pWddmSysmanImp->pSysmanProductHelper, pSysmanProductHelper);
    std::unique_ptr<WddmMemoryImp> pWddmMemoryImp = std::make_unique<WddmMemoryImp>(pOsSysman, false, 0);
    zes_mem_bandwidth_t mockedBandwidth = {
        mockMemoryCurrentBandwidthRead,
        mockMemoryCurrentBandwidthWrite,
        mockMemoryMaxBandwidth, mockMemoryBandwidthTimestamp};
    zes_mem_bandwidth_t bandwidth = mockedBandwidth;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pWddmMemoryImp->getBandwidth(&bandwidth));
    EXPECT_EQ(mockMemoryCurrentBandwidthRead, bandwidth.readCounter);
    EXPECT_EQ(mockMemoryCurrentBandwidthWrite, bandwidth.writeCounter);
    EXPECT_EQ(mockMemoryMaxBandwidth, bandwidth.maxBandwidth);
    EXPECT_EQ(mockMemoryBandwidthTimestamp, bandwidth.timestamp);
}

TEST_F(SysmanDeviceMemoryIntegratedFixture, GivenValidMemoryHandleWhenGettingStateThenSizeFromKmdIsReturned) {
    pKmdSysManager->mockMemoryDomains = 1;
    clearMemHandleListAndReinit();

    auto handles = getMemoryHandles(1u);
    for (auto handle : handles) {
        ASSERT_NE(handle, nullptr);
        zes_mem_state_t state{};
        EXPECT_EQ(zesMemoryGetState(handle, &state), ZE_RESULT_SUCCESS);
        EXPECT_EQ(state.health, ZES_MEM_HEALTH_OK);
        EXPECT_EQ(state.size, pKmdSysManager->mockMemoryCurrentTotalAllocableMem);
    }
}

TEST_F(SysmanDeviceMemoryFixture, GivenMockedComponentCountZeroWhenEnumeratingMemoryModulesThenZeroCountIsReturned) {
    pKmdSysManager->mockMemoryDomains = 0;
    clearMemHandleListAndReinit();

    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(count, 0u);
}

TEST_F(SysmanDeviceMemoryIntegratedFixture, GivenMockedComponentCountZeroWhenEnumeratingMemoryModulesThenExpectNonZeroCountAndValidHandlesForIntegratedPlatforms) {
    pKmdSysManager->mockMemoryDomains = 0;
    clearMemHandleListAndReinit();

    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);

    EXPECT_EQ(count, 1u);
    std::vector<zes_mem_handle_t> handles(count, nullptr);
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
    for (auto handle : handles) {
        EXPECT_NE(handle, nullptr);
    }
}

TEST_F(SysmanDeviceMemoryIntegratedFixture, GivenMockedComponentCountZeroWhenEnumeratingMemoryModulesThenExpectNonZeroCountAndValidPropertiesForIntegratedPlatforms) {
    pKmdSysManager->mockMemoryDomains = 0;
    clearMemHandleListAndReinit();

    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);

    EXPECT_EQ(count, 1u);
    std::vector<zes_mem_handle_t> handles(count, nullptr);
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
    for (auto handle : handles) {
        EXPECT_NE(handle, nullptr);
        zes_mem_properties_t properties{};
        EXPECT_EQ(zesMemoryGetProperties(handle, &properties), ZE_RESULT_SUCCESS);

        EXPECT_EQ(properties.location, ZES_MEM_LOC_SYSTEM);
        EXPECT_FALSE(properties.onSubdevice);
        EXPECT_EQ(properties.subdeviceId, 0u);
        EXPECT_EQ(properties.physicalSize, NEO::SysCalls::physicallyInstalledSystemMemoryInKilobytes * MemoryConstants::kiloByte);
        EXPECT_EQ(properties.numChannels, -1);
        EXPECT_EQ(properties.busWidth, -1);
    }
}

TEST_F(SysmanDeviceMemoryIntegratedFixture, GivenMockedComponentCountZeroWhenEnumeratingMemoryModulesThenExpectNonZeroCountAndGetBandwidthNotSupportedForIntegratedPlatforms) {
    pKmdSysManager->mockMemoryDomains = 0;
    clearMemHandleListAndReinit();

    uint32_t count = 0;
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, nullptr), ZE_RESULT_SUCCESS);

    EXPECT_EQ(count, 1u);
    std::vector<zes_mem_handle_t> handles(count, nullptr);
    EXPECT_EQ(zesDeviceEnumMemoryModules(pSysmanDevice->toHandle(), &count, handles.data()), ZE_RESULT_SUCCESS);
    for (auto handle : handles) {
        EXPECT_NE(handle, nullptr);
        zes_mem_bandwidth_t bandwidth{};
        EXPECT_EQ(zesMemoryGetBandwidth(handle, &bandwidth), ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
    }
}

} // namespace ult
} // namespace Sysman
} // namespace L0
