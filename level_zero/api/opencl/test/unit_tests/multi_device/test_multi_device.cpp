/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/constants.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/event/leo_event.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/source/program/leo_program.h"
#include "level_zero/api/opencl/test/common/fixtures/capturing_context.h"
#include "level_zero/api/opencl/test/common/fixtures/white_box_event.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"
#include "level_zero/core/test/unit_tests/mocks/mock_module.h"

#include "CL/cl.h"
#include "CL/cl_ext.h"

#include <limits>
#include <memory>
#include <set>
#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

struct MultiDeviceOclFixture : public L0::ult::MultiDeviceFixture {
    void setUp() {
        L0::ult::MultiDeviceFixture::setUp();
        platform = std::make_unique<Platform>(driverHandle->toHandle());
    }

    void tearDown() {
        platform.reset();
        L0::ult::MultiDeviceFixture::tearDown();
    }

    std::vector<cl_device_id> getClDeviceIds() {
        std::vector<cl_device_id> devices;
        for (auto &clDevice : platform->getDevices()) {
            devices.push_back(clDevice.get());
        }
        return devices;
    }

    std::unique_ptr<Platform> platform;
};

using LeoMultiDevicePlatformTests = Test<MultiDeviceOclFixture>;

TEST_F(LeoMultiDevicePlatformTests, givenMultiRootDeviceDriverWhenCreatingPlatformThenAllRootDevicesAreExposed) {
    EXPECT_EQ(numRootDevices, static_cast<uint32_t>(platform->getDevices().size()));
}

TEST_F(LeoMultiDevicePlatformTests, givenMultiRootDeviceDriverWhenCreatingPlatformThenEachDeviceIsDistinctRootDevice) {
    std::set<uint32_t> rootDeviceIndices;
    for (auto &clDevice : platform->getDevices()) {
        EXPECT_FALSE(clDevice->getIsSubdevice());
        rootDeviceIndices.insert(clDevice->getRootDeviceIndex());
    }
    EXPECT_EQ(numRootDevices, static_cast<uint32_t>(rootDeviceIndices.size()));
}

TEST_F(LeoMultiDevicePlatformTests, givenMultiDevicePlatformWhenClGetDeviceIDsThenAllRootDevicesAreReturned) {
    cl_uint numDevices = 0;
    auto retVal = clGetDeviceIDs(platform.get(), CL_DEVICE_TYPE_GPU, 0, nullptr, &numDevices);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(numRootDevices, numDevices);

    std::vector<cl_device_id> devices(numDevices, nullptr);
    retVal = clGetDeviceIDs(platform.get(), CL_DEVICE_TYPE_GPU, numDevices, devices.data(), nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    for (auto device : devices) {
        EXPECT_NE(nullptr, device);
    }
}

TEST_F(LeoMultiDevicePlatformTests, givenDeviceTypeBitfieldContainingGpuWhenClGetDeviceIDsThenAllRootDevicesAreReturned) {
    const cl_device_type deviceTypes[] = {
        CL_DEVICE_TYPE_CPU | CL_DEVICE_TYPE_GPU | CL_DEVICE_TYPE_ACCELERATOR,
        CL_DEVICE_TYPE_GPU | CL_DEVICE_TYPE_DEFAULT,
        CL_DEVICE_TYPE_ALL};

    auto expectedDevices = getClDeviceIds();
    ASSERT_EQ(numRootDevices, static_cast<uint32_t>(expectedDevices.size()));

    for (auto deviceType : deviceTypes) {
        cl_uint numDevices = 0;
        auto retVal = clGetDeviceIDs(platform.get(), deviceType, 0, nullptr, &numDevices);
        EXPECT_EQ(CL_SUCCESS, retVal);
        EXPECT_EQ(numRootDevices, numDevices);

        std::vector<cl_device_id> devices(numRootDevices, nullptr);
        retVal = clGetDeviceIDs(platform.get(), deviceType, numRootDevices, devices.data(), nullptr);
        EXPECT_EQ(CL_SUCCESS, retVal);
        EXPECT_EQ(expectedDevices, devices);
    }
}

TEST_F(LeoMultiDevicePlatformTests, givenDeviceTypeDefaultOnlyWhenClGetDeviceIDsThenOnlyDefaultDeviceIsReturned) {
    ASSERT_GT(numRootDevices, 1u);
    auto dummyDevice = reinterpret_cast<cl_device_id>(0x1357);

    const cl_device_type deviceTypes[] = {
        CL_DEVICE_TYPE_DEFAULT,
        CL_DEVICE_TYPE_CPU | CL_DEVICE_TYPE_DEFAULT};

    for (auto deviceType : deviceTypes) {
        cl_uint numDevices = 0;
        std::vector<cl_device_id> devices(numRootDevices, dummyDevice);

        auto retVal = clGetDeviceIDs(platform.get(), deviceType, numRootDevices, devices.data(), &numDevices);
        EXPECT_EQ(CL_SUCCESS, retVal);
        EXPECT_EQ(1u, numDevices);
        EXPECT_EQ(platform->getDevices()[0].get(), devices[0]);
        for (auto i = 1u; i < numRootDevices; i++) {
            EXPECT_EQ(dummyDevice, devices[i]);
        }
    }
}

using LeoMultiDeviceContextTests = Test<MultiDeviceOclFixture>;

TEST_F(LeoMultiDeviceContextTests, givenMultipleDevicesWhenCreatingContextThenItIsNotSingleDeviceAndGroupsAllRootDevices) {
    auto clDevices = getClDeviceIds();
    Context clContext(nullptr, nullptr, static_cast<cl_uint>(clDevices.size()), clDevices.data(), true);

    EXPECT_FALSE(clContext.isSingleDeviceContext());
    EXPECT_EQ(clDevices.size(), clContext.getClDevices().size());
    EXPECT_EQ(numRootDevices, static_cast<uint32_t>(clContext.getRootDeviceIndices().size()));
    EXPECT_EQ(numRootDevices, static_cast<uint32_t>(clContext.getDeviceBitfields().size()));
}

TEST_F(LeoMultiDeviceContextTests, givenMultiDeviceContextWhenGettingClDeviceByRootDeviceIndexThenMatchingDeviceIsReturned) {
    auto clDevices = getClDeviceIds();
    Context clContext(nullptr, nullptr, static_cast<cl_uint>(clDevices.size()), clDevices.data(), true);

    for (auto clDeviceId : clDevices) {
        auto clDevice = castToObject<ClDevice>(clDeviceId);
        EXPECT_EQ(clDevice, clContext.getClDeviceByRootDeviceIndex(clDevice->getRootDeviceIndex()));
    }
    EXPECT_EQ(nullptr, clContext.getClDeviceByRootDeviceIndex(std::numeric_limits<uint32_t>::max()));
}

TEST_F(LeoMultiDeviceContextTests, givenDeviceOutsideProgramContextOrNullDeviceWhenGetProgramBuildInfoThenInvalidDeviceIsReturned) {
    auto clDevices = getClDeviceIds();
    ASSERT_GT(clDevices.size(), 1u);
    cl_int errcode = CL_SUCCESS;
    auto clContext = clCreateContext(nullptr, 1u, clDevices.data(), nullptr, nullptr, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);
    const char *source = "kernel void foo() {}";
    auto program = clCreateProgramWithSource(clContext, 1, &source, nullptr, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);

    cl_build_status buildStatus = CL_BUILD_ERROR;
    EXPECT_EQ(CL_SUCCESS, clGetProgramBuildInfo(program, clDevices[0], CL_PROGRAM_BUILD_STATUS, sizeof(buildStatus), &buildStatus, nullptr));
    EXPECT_EQ(CL_BUILD_NONE, buildStatus);
    EXPECT_EQ(CL_INVALID_DEVICE, clGetProgramBuildInfo(program, clDevices[1], CL_PROGRAM_BUILD_STATUS, sizeof(buildStatus), &buildStatus, nullptr));
    EXPECT_EQ(CL_INVALID_DEVICE, clGetProgramBuildInfo(program, nullptr, CL_PROGRAM_BUILD_STATUS, sizeof(buildStatus), &buildStatus, nullptr));

    clReleaseProgram(program);
    clReleaseContext(clContext);
}

struct FailOnSecondDeviceModuleCreate {
    static ze_result_t ZE_APICALL moduleCreate(ze_context_handle_t, ze_device_handle_t, const ze_module_desc_t *, ze_module_handle_t *phModule, ze_module_build_log_handle_t *phBuildLog) {
        *phBuildLog = nullptr;
        if (0u == createCalls++) {
            *phModule = firstModule->toHandle();
            return ZE_RESULT_SUCCESS;
        }
        *phModule = nullptr;
        return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    }

    static inline uint32_t createCalls = 0u;
    static inline L0::Module *firstModule = nullptr;
};

TEST_F(LeoMultiDeviceContextTests, givenModuleBuildFailingOnSecondDeviceWhenBuildProgramThenModuleOfFirstDeviceIsReleased) {
    auto clDevices = getClDeviceIds();
    ASSERT_GT(clDevices.size(), 1u);
    cl_int errcode = CL_SUCCESS;
    auto clContext = clCreateContext(nullptr, 2u, clDevices.data(), nullptr, nullptr, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);
    const char *source = "kernel void foo() {}";
    auto program = clCreateProgramWithSource(clContext, 1, &source, nullptr, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);

    L0::ult::Mock<L0::ult::Module> firstModule(driverHandle->devices[0], nullptr);
    VariableBackup<L0::Module *> firstModuleBackup(&FailOnSecondDeviceModuleCreate::firstModule, &firstModule);
    VariableBackup<uint32_t> createCallsBackup(&FailOnSecondDeviceModuleCreate::createCalls, 0u);
    VariableBackup<decltype(NEO::LEO::zeModuleCreate)> moduleCreateBackup(&NEO::LEO::zeModuleCreate, &FailOnSecondDeviceModuleCreate::moduleCreate);

    EXPECT_EQ(CL_BUILD_PROGRAM_FAILURE, clBuildProgram(program, 0, nullptr, nullptr, nullptr, nullptr));
    EXPECT_EQ(2u, FailOnSecondDeviceModuleCreate::createCalls);
    EXPECT_EQ(1u, firstModule.destroyCalled);
    EXPECT_TRUE(castToObject<Program>(program)->getModuleHandles().empty());

    clReleaseProgram(program);
    clReleaseContext(clContext);
}

TEST_F(LeoMultiDeviceContextTests, givenSingleDeviceWhenCreatingContextThenItIsSingleDeviceContextWithThatDeviceAsDefault) {
    auto clDevices = getClDeviceIds();
    Context clContext(nullptr, nullptr, 1u, clDevices.data(), true);

    EXPECT_TRUE(clContext.isSingleDeviceContext());
    EXPECT_EQ(1u, clContext.getRootDeviceIndices().size());
    EXPECT_EQ(clContext.getClDevices()[0]->getRootDeviceIndex(), clContext.getDefaultRootDeviceIndex());
}

TEST_F(LeoMultiDevicePlatformTests, givenDeviceListNamingNonDefaultDeviceWhenCreatingExternalMemoryBufferThenHandleIsImportedOnListedDevice) {
    auto clDeviceIds = getClDeviceIds();
    ASSERT_LE(2u, clDeviceIds.size());
    auto listedDevice = castToObject<ClDevice>(clDeviceIds[1]);
    const cl_mem_properties externalMemoryHandleKey = listedDevice->getDeviceInfo().externalMemorySharing;
    auto capturingContext = std::make_unique<CapturingContext>(driverHandle.get(), castToObject<ClDevice>(clDeviceIds[0])->getL0Handle());
    uint64_t importTarget = 0u;
    capturingContext->allocDeviceMemPtr = &importTarget;
    auto context = std::make_unique<Context>(nullptr, capturingContext->toHandle(), 2, clDeviceIds.data(), true);
    cl_mem_properties properties[] = {externalMemoryHandleKey, 0x10,
                                      CL_MEM_DEVICE_HANDLE_LIST_KHR, reinterpret_cast<cl_mem_properties>(clDeviceIds[1]), CL_MEM_DEVICE_HANDLE_LIST_END_KHR,
                                      0};
    cl_int errcode = CL_INVALID_VALUE;

    auto buffer = clCreateBufferWithProperties(context.get(), properties, CL_MEM_READ_WRITE, 64u, nullptr, &errcode);

    ASSERT_EQ(CL_SUCCESS, errcode);
    ASSERT_EQ(1u, capturingContext->allocDeviceMemArgs.count());
    EXPECT_EQ(listedDevice->getL0Handle(), capturingContext->allocDeviceMemArgs[0].hDevice);
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoMultiDevicePlatformTests, givenSizeAboveDefaultDeviceLimitOnlyWhenCreatingExternalMemoryBufferOnListedDeviceThenHandleIsImported) {
    auto clDeviceIds = getClDeviceIds();
    ASSERT_LE(2u, clDeviceIds.size());
    auto listedDevice = castToObject<ClDevice>(clDeviceIds[1]);
    const cl_mem_properties externalMemoryHandleKey = listedDevice->getDeviceInfo().externalMemorySharing;
    const size_t size = 128u;
    static_cast<NEO::MockDevice &>(castToObject<ClDevice>(clDeviceIds[0])->getDevice()).deviceInfo.maxMemAllocSize = size - 1u;
    ASSERT_LE(size, listedDevice->getSharedDeviceInfo().maxMemAllocSize);
    auto capturingContext = std::make_unique<CapturingContext>(driverHandle.get(), castToObject<ClDevice>(clDeviceIds[0])->getL0Handle());
    uint64_t importTarget = 0u;
    capturingContext->allocDeviceMemPtr = &importTarget;
    auto context = std::make_unique<Context>(nullptr, capturingContext->toHandle(), 2, clDeviceIds.data(), true);
    cl_mem_properties properties[] = {externalMemoryHandleKey, 0x10,
                                      CL_MEM_DEVICE_HANDLE_LIST_KHR, reinterpret_cast<cl_mem_properties>(clDeviceIds[1]), CL_MEM_DEVICE_HANDLE_LIST_END_KHR,
                                      0};
    cl_int errcode = CL_INVALID_VALUE;

    auto buffer = clCreateBufferWithProperties(context.get(), properties, CL_MEM_READ_WRITE, size, nullptr, &errcode);

    ASSERT_EQ(CL_SUCCESS, errcode);
    ASSERT_EQ(1u, capturingContext->allocDeviceMemArgs.count());
    EXPECT_EQ(listedDevice->getL0Handle(), capturingContext->allocDeviceMemArgs[0].hDevice);
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(buffer));
}

TEST_F(LeoMultiDevicePlatformTests, givenDeviceHandleListWithDeviceOutsideContextWhenParsingMemoryPropertiesThenReturnsFalse) {
    auto clDeviceIds = getClDeviceIds();
    ASSERT_LE(2u, clDeviceIds.size());
    auto leoContext = std::make_unique<Context>(nullptr, context->toHandle(), 1, clDeviceIds.data(), true);
    cl_mem_properties_intel properties[] = {CL_MEM_DEVICE_HANDLE_LIST_KHR, reinterpret_cast<cl_mem_properties_intel>(clDeviceIds[1]),
                                            CL_MEM_DEVICE_HANDLE_LIST_END_KHR, 0};
    MemoryProperties memoryProperties{};
    cl_mem_flags flags = 0;
    cl_mem_flags_intel flagsIntel = 0;
    cl_mem_alloc_flags_intel allocFlags = 0;

    EXPECT_FALSE(ClMemoryPropertiesHelper::parseMemoryProperties(properties, memoryProperties, flags, flagsIntel, allocFlags,
                                                                 ClMemoryPropertiesHelper::ObjType::buffer, *leoContext));
}

TEST_F(LeoMultiDevicePlatformTests, givenDeviceOutsideContextWhenClSharedMemAllocIntelThenInvalidDeviceIsReturned) {
    auto clDeviceIds = getClDeviceIds();
    ASSERT_LE(2u, clDeviceIds.size());
    auto leoContext = std::make_unique<Context>(nullptr, context->toHandle(), 1, clDeviceIds.data(), true);
    cl_int retVal = CL_SUCCESS;

    auto ptr = clSharedMemAllocINTEL(leoContext.get(), clDeviceIds[1], nullptr, MemoryConstants::pageSize, 0, &retVal);
    EXPECT_EQ(CL_INVALID_DEVICE, retVal);
    EXPECT_EQ(nullptr, ptr);
}

using LeoMultiDevicePeerInfoTests = Test<MultiDeviceOclFixture>;

struct PeerInfoResult {
    cl_int retVal;
    cl_bool access;
    cl_bool atomics;
};

PeerInfoResult queryAccessAndAtomics(cl_device_id device, cl_device_id peerDevice) {
    PeerInfoResult result{CL_SUCCESS, CL_FALSE, CL_FALSE};
    auto clDevice = castToObject<ClDevice>(device);
    auto clPeerDevice = castToObject<ClDevice>(peerDevice);
    auto accessRetVal = clDevice->getPeerInfo(*clPeerDevice, CL_DEVICE_PEER_ACCESS_SUPPORTED_INTEL, sizeof(cl_bool), &result.access, nullptr);
    auto atomicsRetVal = clDevice->getPeerInfo(*clPeerDevice, CL_DEVICE_PEER_ATOMICS_SUPPORTED_INTEL, sizeof(cl_bool), &result.atomics, nullptr);
    result.retVal = (accessRetVal != CL_SUCCESS) ? accessRetVal : atomicsRetVal;
    return result;
}

TEST_F(LeoMultiDevicePeerInfoTests, givenPeerAccessForcedOnAndNoFabricWhenQueryingCrossRootPairThenAccessIsSupportedAndAtomicsAreNot) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(1);
    auto clDevices = getClDeviceIds();
    ASSERT_LE(2u, clDevices.size());

    for (size_t i = 0; i < clDevices.size(); i++) {
        for (size_t j = 0; j < clDevices.size(); j++) {
            if (i == j) {
                continue;
            }
            auto result = queryAccessAndAtomics(clDevices[i], clDevices[j]);
            EXPECT_EQ(CL_SUCCESS, result.retVal);
            EXPECT_EQ(static_cast<cl_bool>(CL_TRUE), result.access) << i << " -> " << j;
            EXPECT_EQ(static_cast<cl_bool>(CL_FALSE), result.atomics) << i << " -> " << j;
        }
    }
}

TEST_F(LeoMultiDevicePeerInfoTests, givenPeerAccessForcedOffWhenQueryingCrossRootPairThenNeitherAccessNorAtomicsAreSupported) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(0);
    auto clDevices = getClDeviceIds();
    ASSERT_LE(2u, clDevices.size());

    auto result = queryAccessAndAtomics(clDevices[0], clDevices[1]);
    EXPECT_EQ(CL_SUCCESS, result.retVal);
    EXPECT_EQ(static_cast<cl_bool>(CL_FALSE), result.access);
    EXPECT_EQ(static_cast<cl_bool>(CL_FALSE), result.atomics);

    result = queryAccessAndAtomics(clDevices[1], clDevices[0]);
    EXPECT_EQ(CL_SUCCESS, result.retVal);
    EXPECT_EQ(static_cast<cl_bool>(CL_FALSE), result.access);
    EXPECT_EQ(static_cast<cl_bool>(CL_FALSE), result.atomics);
}

TEST_F(LeoMultiDevicePeerInfoTests, givenPeerAccessForcedOffWhenQueryingDeviceAgainstItselfThenAccessAndAtomicsAreSupported) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceZeDeviceCanAccessPerReturnValue.set(0);

    for (auto clDevice : getClDeviceIds()) {
        auto result = queryAccessAndAtomics(clDevice, clDevice);
        EXPECT_EQ(CL_SUCCESS, result.retVal);
        EXPECT_EQ(static_cast<cl_bool>(CL_TRUE), result.access);
        EXPECT_EQ(static_cast<cl_bool>(CL_TRUE), result.atomics);
    }
}

TEST_F(LeoMultiDevicePeerInfoTests, givenInvalidParamNameOrSizeWhenQueryingPeerInfoThenInvalidValueIsReturned) {
    auto device = castToObject<ClDevice>(getClDeviceIds()[0]);
    auto peerDevice = castToObject<ClDevice>(getClDeviceIds()[1]);
    cl_bool value = CL_FALSE;
    size_t retSize = 0;

    EXPECT_EQ(CL_INVALID_VALUE, device->getPeerInfo(*peerDevice, CL_DEVICE_TYPE, sizeof(value), &value, &retSize));
    EXPECT_EQ(0u, retSize);
    EXPECT_EQ(CL_INVALID_VALUE, device->getPeerInfo(*peerDevice, CL_DEVICE_PEER_ACCESS_SUPPORTED_INTEL, sizeof(value) - 1, &value, &retSize));
    EXPECT_EQ(0u, retSize);
}

TEST_F(LeoMultiDevicePeerInfoTests, givenNullValueWhenQueryingPeerInfoThenOnlySizeIsReturned) {
    auto device = castToObject<ClDevice>(getClDeviceIds()[0]);
    auto peerDevice = castToObject<ClDevice>(getClDeviceIds()[1]);
    size_t retSize = 0;

    EXPECT_EQ(CL_SUCCESS, device->getPeerInfo(*peerDevice, CL_DEVICE_PEER_ATOMICS_SUPPORTED_INTEL, 0, nullptr, &retSize));
    EXPECT_EQ(sizeof(cl_bool), retSize);
}

struct P2PPropertiesStub {
    static ze_result_t getP2PProperties(ze_device_handle_t hDevice, ze_device_handle_t hPeerDevice, ze_device_p2p_properties_t *pP2PProperties) {
        calls++;
        device = hDevice;
        peerDevice = hPeerDevice;
        stypeOnEntry = pP2PProperties->stype;
        flagsOnEntry = pP2PProperties->flags;
        pNextOnEntry = pP2PProperties->pNext;
        return result;
    }

    static inline uint32_t calls = 0;
    static inline ze_device_handle_t device = nullptr;
    static inline ze_device_handle_t peerDevice = nullptr;
    static inline ze_structure_type_t stypeOnEntry = ZE_STRUCTURE_TYPE_FORCE_UINT32;
    static inline ze_device_p2p_property_flags_t flagsOnEntry = 0;
    static inline void *pNextOnEntry = nullptr;
    static inline ze_result_t result = ZE_RESULT_SUCCESS;
};

TEST_F(LeoMultiDevicePeerInfoTests, givenLevelZeroQueryFailsWhenQueryingPeerInfoThenBothHandlesAreForwardedAndResultIsConverted) {
    VariableBackup<decltype(LEO::zeDeviceGetP2PProperties)> entryBackup{&LEO::zeDeviceGetP2PProperties, &P2PPropertiesStub::getP2PProperties};
    VariableBackup<uint32_t> callsBackup{&P2PPropertiesStub::calls, 0u};
    VariableBackup<ze_result_t> resultBackup{&P2PPropertiesStub::result, ZE_RESULT_ERROR_DEVICE_LOST};
    auto device = castToObject<ClDevice>(getClDeviceIds()[0]);
    auto peerDevice = castToObject<ClDevice>(getClDeviceIds()[1]);
    cl_bool value = CL_FALSE;

    EXPECT_EQ(CL_DEVICE_NOT_AVAILABLE, device->getPeerInfo(*peerDevice, CL_DEVICE_PEER_ACCESS_SUPPORTED_INTEL, sizeof(value), &value, nullptr));
    EXPECT_EQ(1u, P2PPropertiesStub::calls);
    EXPECT_EQ(device->getL0Handle(), P2PPropertiesStub::device);
    EXPECT_EQ(peerDevice->getL0Handle(), P2PPropertiesStub::peerDevice);
    EXPECT_EQ(ZE_STRUCTURE_TYPE_DEVICE_P2P_PROPERTIES, P2PPropertiesStub::stypeOnEntry);
    EXPECT_EQ(0u, P2PPropertiesStub::flagsOnEntry);
    EXPECT_EQ(nullptr, P2PPropertiesStub::pNextOnEntry);
}

TEST_F(LeoMultiDevicePeerInfoTests, givenNullOrInvalidDeviceWhenQueryingPeerInfoThenInvalidDeviceIsReturned) {
    auto clDevices = getClDeviceIds();
    cl_bool value = CL_FALSE;
    auto invalidDevice = reinterpret_cast<cl_device_id>(platform.get());

    EXPECT_EQ(CL_INVALID_DEVICE, clGetDevicePeerInfoINTEL(nullptr, clDevices[0], CL_DEVICE_PEER_ACCESS_SUPPORTED_INTEL, sizeof(value), &value, nullptr));
    EXPECT_EQ(CL_INVALID_DEVICE, clGetDevicePeerInfoINTEL(clDevices[0], nullptr, CL_DEVICE_PEER_ACCESS_SUPPORTED_INTEL, sizeof(value), &value, nullptr));
    EXPECT_EQ(CL_INVALID_DEVICE, clGetDevicePeerInfoINTEL(invalidDevice, clDevices[0], CL_DEVICE_PEER_ACCESS_SUPPORTED_INTEL, sizeof(value), &value, nullptr));
    EXPECT_EQ(CL_INVALID_DEVICE, clGetDevicePeerInfoINTEL(clDevices[0], invalidDevice, CL_DEVICE_PEER_ACCESS_SUPPORTED_INTEL, sizeof(value), &value, nullptr));
}

TEST_F(LeoMultiDevicePeerInfoTests, givenTwoDevicesWhenQueryingPeerInfoThroughApiThenDeviceAndPeerAreForwardedInOrder) {
    VariableBackup<decltype(LEO::zeDeviceGetP2PProperties)> entryBackup{&LEO::zeDeviceGetP2PProperties, &P2PPropertiesStub::getP2PProperties};
    VariableBackup<uint32_t> callsBackup{&P2PPropertiesStub::calls, 0u};
    VariableBackup<ze_result_t> resultBackup{&P2PPropertiesStub::result, ZE_RESULT_SUCCESS};
    auto clDevices = getClDeviceIds();
    cl_bool value = CL_FALSE;

    EXPECT_EQ(CL_SUCCESS, clGetDevicePeerInfoINTEL(clDevices[1], clDevices[0], CL_DEVICE_PEER_ACCESS_SUPPORTED_INTEL, sizeof(value), &value, nullptr));
    EXPECT_EQ(1u, P2PPropertiesStub::calls);
    EXPECT_EQ(castToObject<ClDevice>(clDevices[1])->getL0Handle(), P2PPropertiesStub::device);
    EXPECT_EQ(castToObject<ClDevice>(clDevices[0])->getL0Handle(), P2PPropertiesStub::peerDevice);
}

TEST_F(LeoMultiDevicePlatformTests, givenDeferCacheFlushKeyWhenCreatingOutOfOrderQueueEventThenCacheFlushIsDeferredOnlyInSingleRootDeviceContext) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ExperimentalLeoDeferCacheFlushForOutOfOrderEvents.set(1);
    debugManager.flags.AllowDcFlush.set(1);
    auto allDevices = getClDeviceIds();
    ASSERT_GT(allDevices.size(), 1u);

    for (const cl_uint numDevices : {1u, static_cast<cl_uint>(allDevices.size())}) {
        cl_int errcode = CL_SUCCESS;
        auto clContext = clCreateContext(nullptr, numDevices, allDevices.data(), nullptr, nullptr, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        cl_queue_properties props[] = {CL_QUEUE_PROPERTIES, CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 0};
        auto queue = clCreateCommandQueueWithProperties(clContext, allDevices[0], props, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);

        auto event = new WhiteBoxEvent(CL_COMMAND_MARKER, castToObject<CommandQueue>(queue));
        EXPECT_EQ(numDevices == 1u, L0::Event::fromHandle(event->getL0Handle())->isCacheFlushDeferredToHostSync());

        clReleaseEvent(event);
        clReleaseCommandQueue(queue);
        clReleaseContext(clContext);
    }
}

} // namespace ult
} // namespace LEO
} // namespace NEO
