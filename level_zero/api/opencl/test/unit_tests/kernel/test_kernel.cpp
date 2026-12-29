/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/extensions/public/cl_ext_private.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/kernel/leo_kernel.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/program/leo_program.h"
#include "level_zero/api/opencl/source/sampler/leo_sampler.h"
#include "level_zero/api/opencl/test/common/fixtures/kernel_image_arg.h"
#include "level_zero/api/opencl/test/common/fixtures/mock_l0_sampler.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/test/unit_tests/mocks/mock_kernel.h"
#include "level_zero/core/test/unit_tests/mocks/mock_module.h"
#include <level_zero/ze_api.h>

#include <CL/cl_ext.h>

#include <array>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

TEST(KernelIndirectAccessFlagToL0Tests, givenDeviceAccessFlagWhenConvertToL0ThenReturnsDeviceFlag) {
    EXPECT_EQ(ZE_KERNEL_INDIRECT_ACCESS_FLAG_DEVICE, Kernel::indirectAccessFlagToL0(CL_KERNEL_EXEC_INFO_INDIRECT_DEVICE_ACCESS_INTEL));
}

TEST(KernelIndirectAccessFlagToL0Tests, givenHostAccessFlagWhenConvertToL0ThenReturnsHostFlag) {
    EXPECT_EQ(ZE_KERNEL_INDIRECT_ACCESS_FLAG_HOST, Kernel::indirectAccessFlagToL0(CL_KERNEL_EXEC_INFO_INDIRECT_HOST_ACCESS_INTEL));
}

TEST(KernelIndirectAccessFlagToL0Tests, givenSharedAccessFlagWhenConvertToL0ThenReturnsSharedFlag) {
    EXPECT_EQ(ZE_KERNEL_INDIRECT_ACCESS_FLAG_SHARED, Kernel::indirectAccessFlagToL0(CL_KERNEL_EXEC_INFO_INDIRECT_SHARED_ACCESS_INTEL));
}

TEST(KernelSchedulingHintToL0Tests, givenRoundRobinPolicyWhenConvertToL0ThenReturnsRoundRobinFlag) {
    EXPECT_EQ(ZE_SCHEDULING_HINT_EXP_FLAG_ROUND_ROBIN, Kernel::schedulingHintToL0(CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_ROUND_ROBIN_INTEL));
}

TEST(KernelSchedulingHintToL0Tests, givenOldestFirstPolicyWhenConvertToL0ThenReturnsOldestFirstFlag) {
    EXPECT_EQ(ZE_SCHEDULING_HINT_EXP_FLAG_OLDEST_FIRST, Kernel::schedulingHintToL0(CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_OLDEST_FIRST_INTEL));
}

TEST(KernelSchedulingHintToL0Tests, givenStallBasedRoundRobinPolicyWhenConvertToL0ThenReturnsStallBasedFlag) {
    EXPECT_EQ(ZE_SCHEDULING_HINT_EXP_FLAG_STALL_BASED_ROUND_ROBIN, Kernel::schedulingHintToL0(CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_STALL_BASED_ROUND_ROBIN_INTEL));
}

TEST(KernelSchedulingHintToL0Tests, givenAfterDependencyRoundRobinPolicyWhenConvertToL0ThenReturnsStallBasedFlag) {
    EXPECT_EQ(ZE_SCHEDULING_HINT_EXP_FLAG_STALL_BASED_ROUND_ROBIN, Kernel::schedulingHintToL0(CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_AFTER_DEPENDENCY_ROUND_ROBIN_INTEL));
}

TEST(KernelSchedulingHintToL0Tests, givenUnknownPolicyWhenConvertToL0ThenReturnsStallBasedFlag) {
    EXPECT_EQ(ZE_SCHEDULING_HINT_EXP_FLAG_STALL_BASED_ROUND_ROBIN, Kernel::schedulingHintToL0(0xDEADu));
    EXPECT_EQ(ZE_SCHEDULING_HINT_EXP_FLAG_STALL_BASED_ROUND_ROBIN, Kernel::schedulingHintToL0(0u));
}

struct MockL0KernelForLeoKernel : public L0::ult::Mock<L0::KernelImp> {
    using L0::ult::Mock<L0::KernelImp>::Mock;

    ze_result_t destroy() override {
        destroyCalled++;
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t setArgumentValue(uint32_t argIndex, size_t argSize, const void *pArgValue) override {
        setArgumentValueCalled++;
        lastArgIndex = argIndex;
        lastArgSize = argSize;
        lastArgValue.clear();
        if (pArgValue != nullptr) {
            const auto bytes = static_cast<const uint8_t *>(pArgValue);
            lastArgValue.assign(bytes, bytes + argSize);
        }
        return setArgumentValueResult;
    }

    ze_result_t setIndirectAccess(ze_kernel_indirect_access_flags_t flags) override {
        setIndirectAccessCalled++;
        lastIndirectAccessFlags = flags;
        return setIndirectAccessResult;
    }

    ze_result_t setSchedulingHintExp(ze_scheduling_hint_exp_desc_t *pHint) override {
        setSchedulingHintExpCalled++;
        lastHint = *pHint;
        return setSchedulingHintExpResult;
    }

    ze_result_t getProperties(ze_kernel_properties_t *pKernelProperties) override {
        auto pNext = pKernelProperties->pNext;
        *pKernelProperties = kernelProperties;
        pKernelProperties->pNext = pNext;
        while (pNext) {
            auto extendedProperties = static_cast<ze_base_properties_t *>(pNext);
            if (extendedProperties->stype == ZE_STRUCTURE_TYPE_KERNEL_MAX_GROUP_SIZE_EXT_PROPERTIES) {
                static_cast<ze_kernel_max_group_size_properties_ext_t *>(pNext)->maxGroupSize = maxGroupSize;
            } else if (extendedProperties->stype == ZE_STRUCTURE_TYPE_KERNEL_PREFERRED_GROUP_SIZE_PROPERTIES) {
                static_cast<ze_kernel_preferred_group_size_properties_t *>(pNext)->preferredMultiple = preferredMultiple;
            }
            pNext = extendedProperties->pNext;
        }
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t setGroupSize(uint32_t groupSizeX, uint32_t groupSizeY, uint32_t groupSizeZ) override {
        setGroupSizeCalled++;
        lastGroupSize = {groupSizeX, groupSizeY, groupSizeZ};
        return setGroupSizeResult;
    }

    uint32_t destroyCalled = 0u;
    uint32_t setArgumentValueCalled = 0u;
    uint32_t setIndirectAccessCalled = 0u;
    uint32_t setSchedulingHintExpCalled = 0u;
    uint32_t setGroupSizeCalled = 0u;

    ze_result_t setArgumentValueResult = ZE_RESULT_SUCCESS;
    ze_result_t setIndirectAccessResult = ZE_RESULT_SUCCESS;
    ze_result_t setSchedulingHintExpResult = ZE_RESULT_SUCCESS;
    ze_result_t setGroupSizeResult = ZE_RESULT_SUCCESS;

    uint32_t lastArgIndex = std::numeric_limits<uint32_t>::max();
    size_t lastArgSize = 0u;
    std::vector<uint8_t> lastArgValue{};
    ze_kernel_indirect_access_flags_t lastIndirectAccessFlags = 0u;
    ze_scheduling_hint_exp_desc_t lastHint{};

    ze_kernel_properties_t kernelProperties{ZE_STRUCTURE_TYPE_KERNEL_PROPERTIES};
    uint32_t maxGroupSize = 0u;
    uint32_t preferredMultiple = 0u;
    std::array<uint32_t, 3> lastGroupSize{};
};

struct LeoKernelFixture : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        context = std::make_unique<Context>(nullptr, nullptr, 1, &clDeviceId, true);
        program = std::make_unique<Program>(context.get());
    }

    void TearDown() override {
        kernel.reset();
        l0Kernels.clear();
        program.reset();
        context.reset();
        Test<OclFixture>::TearDown();
    }

    MockL0KernelForLeoKernel *addL0Kernel(size_t numArgs) {
        l0Kernels.push_back(std::make_unique<MockL0KernelForLeoKernel>(clDevice->getDevice().getGmmHelper()));
        l0Kernels.back()->privateState.kernelArgHandlers.resize(numArgs);
        return l0Kernels.back().get();
    }

    Kernel *createKernel(size_t numArgs = 2u, uint32_t numDevices = 1u) {
        std::map<uint32_t, ze_kernel_handle_t> kernelHandles{};
        for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < numDevices; rootDeviceIndex++) {
            kernelHandles[rootDeviceIndex] = addL0Kernel(numArgs)->toHandle();
        }
        kernel = std::make_unique<Kernel>(std::move(kernelHandles), program.get());
        return kernel.get();
    }

    ClDevice *clDevice = nullptr;
    std::unique_ptr<Context> context;
    std::unique_ptr<Program> program;
    std::vector<std::unique_ptr<MockL0KernelForLeoKernel>> l0Kernels{};
    std::unique_ptr<Kernel> kernel{};
};

TEST_F(LeoKernelFixture, givenL0KernelWithArgHandlersWhenKernelIsCreatedThenArgCountMatches) {
    auto kernel = createKernel(3u);
    EXPECT_EQ(3u, kernel->getNumArgs());
}

TEST_F(LeoKernelFixture, givenKernelWithoutArgsWhenCheckingAllArgsSetThenReturnsTrue) {
    auto kernel = createKernel(0u);

    EXPECT_EQ(0u, kernel->getNumArgs());
    EXPECT_TRUE(kernel->areAllArgsSet());
}

TEST_F(LeoKernelFixture, givenNoArgsMarkedWhenCheckingAllArgsSetThenReturnsFalse) {
    auto kernel = createKernel(2u);
    EXPECT_FALSE(kernel->areAllArgsSet());
}

TEST_F(LeoKernelFixture, givenOnlySomeArgsMarkedWhenCheckingAllArgsSetThenReturnsFalse) {
    auto kernel = createKernel(3u);

    kernel->markArgAsSet(0);
    EXPECT_FALSE(kernel->areAllArgsSet());
    kernel->markArgAsSet(2);
    EXPECT_FALSE(kernel->areAllArgsSet());
}

TEST_F(LeoKernelFixture, givenEveryArgMarkedWhenCheckingAllArgsSetThenReturnsTrue) {
    auto kernel = createKernel(3u);

    for (cl_uint argIndex = 0; argIndex < 3u; argIndex++) {
        kernel->markArgAsSet(argIndex);
    }
    EXPECT_TRUE(kernel->areAllArgsSet());
}

TEST_F(LeoKernelFixture, givenSameArgMarkedTwiceWhenCheckingAllArgsSetThenTheOtherArgIsStillMissing) {
    auto kernel = createKernel(2u);

    kernel->markArgAsSet(1);
    kernel->markArgAsSet(1);
    EXPECT_FALSE(kernel->areAllArgsSet());

    kernel->markArgAsSet(0);
    EXPECT_TRUE(kernel->areAllArgsSet());
}

TEST_F(LeoKernelFixture, givenSingleDeviceKernelWhenQueryingHandlesThenTheOnlyHandleIsReturned) {
    auto kernel = createKernel(1u);

    EXPECT_EQ(l0Kernels[0]->toHandle(), kernel->getL0Handle());
    EXPECT_EQ(l0Kernels[0]->toHandle(), kernel->getL0Handle(0));
    EXPECT_EQ(l0Kernels[0].get(), kernel->getL0Object());
}

TEST_F(LeoKernelFixture, givenMultiDeviceKernelWhenQueryingHandleByRootDeviceIndexThenMatchingHandleIsReturned) {
    auto kernel = createKernel(1u, 3u);

    EXPECT_EQ(l0Kernels[0]->toHandle(), kernel->getL0Handle(0));
    EXPECT_EQ(l0Kernels[1]->toHandle(), kernel->getL0Handle(1));
    EXPECT_EQ(l0Kernels[2]->toHandle(), kernel->getL0Handle(2));
    EXPECT_EQ(l0Kernels[1].get(), kernel->getL0Object(1));
}

TEST_F(LeoKernelFixture, givenMultiDeviceKernelWhenQueryingUnknownRootDeviceIndexThenFirstHandleIsReturned) {
    auto kernel = createKernel(1u, 2u);

    EXPECT_EQ(l0Kernels[0]->toHandle(), kernel->getL0Handle(42));
    EXPECT_EQ(l0Kernels[0]->toHandle(), kernel->getL0Handle());
    EXPECT_EQ(l0Kernels[0].get(), kernel->getL0Object(42));
}

TEST_F(LeoKernelFixture, givenMultiDeviceKernelWhenSettingArgumentValueThenEveryL0KernelReceivesIt) {
    auto kernel = createKernel(1u, 3u);
    uint64_t argValue = 0x1234567890ABCDEFull;

    EXPECT_EQ(CL_SUCCESS, kernel->setArgumentValue(0, sizeof(argValue), &argValue));

    for (const auto &l0Kernel : l0Kernels) {
        EXPECT_EQ(1u, l0Kernel->setArgumentValueCalled);
        EXPECT_EQ(0u, l0Kernel->lastArgIndex);
        EXPECT_EQ(sizeof(argValue), l0Kernel->lastArgSize);
        ASSERT_EQ(sizeof(argValue), l0Kernel->lastArgValue.size());
        EXPECT_EQ(argValue, *reinterpret_cast<uint64_t *>(l0Kernel->lastArgValue.data()));
    }
}

TEST_F(LeoKernelFixture, givenOneFailingL0KernelWhenSettingArgumentValueThenTheFailureIsReportedAndAllAreStillCalled) {
    auto kernel = createKernel(1u, 3u);
    l0Kernels[1]->setArgumentValueResult = ZE_RESULT_ERROR_INVALID_KERNEL_ARGUMENT_SIZE;
    uint32_t argValue = 0x42u;

    EXPECT_EQ(CL_INVALID_ARG_SIZE, kernel->setArgumentValue(0, sizeof(argValue), &argValue));

    for (const auto &l0Kernel : l0Kernels) {
        EXPECT_EQ(1u, l0Kernel->setArgumentValueCalled);
    }
}

TEST_F(LeoKernelFixture, givenNullArgValueWhenSettingArgumentValueThenItIsForwardedAsIs) {
    auto kernel = createKernel(1u);

    EXPECT_EQ(CL_SUCCESS, kernel->setArgumentValue(0, 8u, nullptr));
    EXPECT_EQ(1u, l0Kernels[0]->setArgumentValueCalled);
    EXPECT_EQ(8u, l0Kernels[0]->lastArgSize);
    EXPECT_TRUE(l0Kernels[0]->lastArgValue.empty());
}

struct LeoKernelHandleArgumentTests : public LeoKernelFixture {
    std::unique_ptr<Image> createImage(ze_image_handle_t defaultHandle, ze_image_handle_t secondDeviceHandle) {
        MemoryProperties properties{};
        cl_image_format format{CL_R, CL_UNORM_INT8};
        auto image = std::make_unique<Image>(context.get(), properties, CL_MEM_READ_WRITE, defaultHandle, nullptr, nullptr, true, format, nullptr);
        image->addPerDeviceHandle(1u, secondDeviceHandle);
        return image;
    }

    std::unique_ptr<Sampler> createSampler() {
        std::map<uint32_t, ze_sampler_handle_t> samplerHandles{};
        for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < 2u; rootDeviceIndex++) {
            l0Samplers.push_back(std::make_unique<MockL0Sampler>(ZE_SAMPLER_ADDRESS_MODE_NONE, ZE_SAMPLER_FILTER_MODE_NEAREST, false));
            samplerHandles[rootDeviceIndex] = l0Samplers.back()->toHandle();
        }
        return std::make_unique<Sampler>(context.get(), std::move(samplerHandles), SamplerDesc{}, std::vector<cl_sampler_properties>{});
    }

    template <typename HandleT>
    void expectHandleArgument(const MockL0KernelForLeoKernel &l0Kernel, uint32_t argIndex, HandleT expectedHandle) const {
        EXPECT_EQ(1u, l0Kernel.setArgumentValueCalled);
        EXPECT_EQ(argIndex, l0Kernel.lastArgIndex);
        ASSERT_EQ(sizeof(expectedHandle), l0Kernel.lastArgValue.size());
        HandleT actualHandle{};
        std::memcpy(&actualHandle, l0Kernel.lastArgValue.data(), sizeof(actualHandle));
        EXPECT_EQ(expectedHandle, actualHandle);
    }

    std::vector<std::unique_ptr<MockL0Sampler>> l0Samplers{};
};

TEST_F(LeoKernelHandleArgumentTests, givenMultiDeviceKernelWhenSettingImageArgumentThenEveryL0KernelGetsItsDeviceImageHandleAndImageIsTracked) {
    auto kernel = createKernel(2u, 2u);
    const auto firstDeviceHandle = reinterpret_cast<ze_image_handle_t>(0x1000u);
    const auto secondDeviceHandle = reinterpret_cast<ze_image_handle_t>(0x2000u);
    auto image = createImage(firstDeviceHandle, secondDeviceHandle);

    EXPECT_EQ(CL_SUCCESS, kernel->setImageArgument(1u, *image));

    expectHandleArgument(*l0Kernels[0], 1u, firstDeviceHandle);
    expectHandleArgument(*l0Kernels[1], 1u, secondDeviceHandle);
    EXPECT_EQ(image.get(), getKernelImageArg(*kernel, 1u));
}

TEST_F(LeoKernelHandleArgumentTests, givenMultiDeviceKernelWhenSettingSamplerArgumentThenEveryL0KernelGetsItsDeviceSamplerHandle) {
    auto kernel = createKernel(2u, 2u);
    auto sampler = createSampler();

    EXPECT_EQ(CL_SUCCESS, kernel->setSamplerArgument(0u, *sampler));

    expectHandleArgument(*l0Kernels[0], 0u, l0Samplers[0]->toHandle());
    expectHandleArgument(*l0Kernels[1], 0u, l0Samplers[1]->toHandle());
}

TEST_F(LeoKernelHandleArgumentTests, givenOneFailingL0KernelWhenSettingImageAndSamplerArgumentsThenTheFailureIsReportedAndAllAreStillCalled) {
    auto kernel = createKernel(1u, 2u);
    l0Kernels[0]->setArgumentValueResult = ZE_RESULT_ERROR_INVALID_KERNEL_ARGUMENT_SIZE;
    auto image = createImage(reinterpret_cast<ze_image_handle_t>(0x1000u), reinterpret_cast<ze_image_handle_t>(0x2000u));
    auto sampler = createSampler();

    EXPECT_EQ(CL_INVALID_ARG_SIZE, kernel->setImageArgument(0u, *image));
    EXPECT_EQ(CL_INVALID_ARG_SIZE, kernel->setSamplerArgument(0u, *sampler));

    for (const auto &l0Kernel : l0Kernels) {
        EXPECT_EQ(2u, l0Kernel->setArgumentValueCalled);
    }
}

TEST_F(LeoKernelFixture, givenNewKernelThenExecutionTypeIsDefault) {
    auto kernel = createKernel();
    EXPECT_EQ(NEO::KernelExecutionType::defaultType, kernel->getExecutionType());
}

TEST_F(LeoKernelFixture, givenConcurrentTypeWhenSettingExecutionTypeThenItIsStored) {
    auto kernel = createKernel();

    EXPECT_EQ(CL_SUCCESS, kernel->setKernelExecutionType(CL_KERNEL_EXEC_INFO_CONCURRENT_TYPE_INTEL));
    EXPECT_EQ(NEO::KernelExecutionType::concurrent, kernel->getExecutionType());
}

TEST_F(LeoKernelFixture, givenDefaultTypeWhenSettingExecutionTypeBackThenItIsRestored) {
    auto kernel = createKernel();
    ASSERT_EQ(CL_SUCCESS, kernel->setKernelExecutionType(CL_KERNEL_EXEC_INFO_CONCURRENT_TYPE_INTEL));

    EXPECT_EQ(CL_SUCCESS, kernel->setKernelExecutionType(CL_KERNEL_EXEC_INFO_DEFAULT_TYPE_INTEL));
    EXPECT_EQ(NEO::KernelExecutionType::defaultType, kernel->getExecutionType());
}

TEST_F(LeoKernelFixture, givenUnknownTypeWhenSettingExecutionTypeThenReturnsInvalidValueAndTypeIsUnchanged) {
    auto kernel = createKernel();
    ASSERT_EQ(CL_SUCCESS, kernel->setKernelExecutionType(CL_KERNEL_EXEC_INFO_CONCURRENT_TYPE_INTEL));

    EXPECT_EQ(CL_INVALID_VALUE, kernel->setKernelExecutionType(0xDEADu));
    EXPECT_EQ(NEO::KernelExecutionType::concurrent, kernel->getExecutionType());
}

TEST_F(LeoKernelFixture, givenIndirectAccessDisabledWhenSettingItThenL0IsNotCalled) {
    auto kernel = createKernel(1u, 2u);

    EXPECT_EQ(CL_SUCCESS, kernel->setIndirectAccess(CL_KERNEL_EXEC_INFO_INDIRECT_DEVICE_ACCESS_INTEL, CL_FALSE));

    for (const auto &l0Kernel : l0Kernels) {
        EXPECT_EQ(0u, l0Kernel->setIndirectAccessCalled);
    }
}

TEST_F(LeoKernelFixture, givenIndirectAccessEnabledWhenSettingItThenEveryL0KernelGetsTheMappedFlag) {
    auto kernel = createKernel(1u, 2u);

    EXPECT_EQ(CL_SUCCESS, kernel->setIndirectAccess(CL_KERNEL_EXEC_INFO_INDIRECT_HOST_ACCESS_INTEL, CL_TRUE));

    for (const auto &l0Kernel : l0Kernels) {
        EXPECT_EQ(1u, l0Kernel->setIndirectAccessCalled);
        EXPECT_EQ(static_cast<ze_kernel_indirect_access_flags_t>(ZE_KERNEL_INDIRECT_ACCESS_FLAG_HOST), l0Kernel->lastIndirectAccessFlags);
    }
}

TEST_F(LeoKernelFixture, givenFailingL0KernelWhenSettingIndirectAccessThenTheFailureIsReported) {
    auto kernel = createKernel(1u, 2u);
    l0Kernels[1]->setIndirectAccessResult = ZE_RESULT_ERROR_UNINITIALIZED;

    EXPECT_NE(CL_SUCCESS, kernel->setIndirectAccess(CL_KERNEL_EXEC_INFO_INDIRECT_SHARED_ACCESS_INTEL, CL_TRUE));
    EXPECT_EQ(1u, l0Kernels[0]->setIndirectAccessCalled);
    EXPECT_EQ(1u, l0Kernels[1]->setIndirectAccessCalled);
}

TEST_F(LeoKernelFixture, givenThreadArbitrationPolicyWhenSettingItThenEveryL0KernelGetsAFullyInitializedHint) {
    auto kernel = createKernel(1u, 2u);

    EXPECT_EQ(CL_SUCCESS, kernel->setThreadArbitrationPolicy(CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_OLDEST_FIRST_INTEL));

    for (const auto &l0Kernel : l0Kernels) {
        EXPECT_EQ(1u, l0Kernel->setSchedulingHintExpCalled);
        EXPECT_EQ(ZE_STRUCTURE_TYPE_SCHEDULING_HINT_EXP_DESC, l0Kernel->lastHint.stype);
        EXPECT_EQ(nullptr, l0Kernel->lastHint.pNext);
        EXPECT_EQ(static_cast<ze_scheduling_hint_exp_flags_t>(ZE_SCHEDULING_HINT_EXP_FLAG_OLDEST_FIRST), l0Kernel->lastHint.flags);
    }
}

TEST_F(LeoKernelFixture, givenFailingL0KernelWhenSettingThreadArbitrationPolicyThenTheFailureIsReported) {
    auto kernel = createKernel(1u, 2u);
    l0Kernels[0]->setSchedulingHintExpResult = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;

    EXPECT_NE(CL_SUCCESS, kernel->setThreadArbitrationPolicy(CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_ROUND_ROBIN_INTEL));
    EXPECT_EQ(1u, l0Kernels[0]->setSchedulingHintExpCalled);
    EXPECT_EQ(1u, l0Kernels[1]->setSchedulingHintExpCalled);
}

TEST_F(LeoKernelFixture, givenNewKernelThenNoImageArgsAreTracked) {
    auto kernel = createKernel();
    EXPECT_TRUE(kernel->getImageArgs().empty());
}

TEST_F(LeoKernelFixture, givenImageArgWhenSetThenItIsTrackedUnderItsIndex) {
    auto kernel = createKernel();
    auto fakeImage = reinterpret_cast<Image *>(0x1234u);

    kernel->setImageArg(1, fakeImage);

    ASSERT_EQ(1u, kernel->getImageArgs().size());
    EXPECT_EQ(fakeImage, getKernelImageArg(*kernel, 1));
}

TEST_F(LeoKernelFixture, givenImageArgWhenOverwrittenThenTheNewestValueIsTracked) {
    auto kernel = createKernel();
    auto firstImage = reinterpret_cast<Image *>(0x1234u);
    auto secondImage = reinterpret_cast<Image *>(0x5678u);

    kernel->setImageArg(0, firstImage);
    kernel->setImageArg(0, secondImage);

    ASSERT_EQ(1u, kernel->getImageArgs().size());
    EXPECT_EQ(secondImage, getKernelImageArg(*kernel, 0));
}

TEST_F(LeoKernelFixture, givenSeveralImageArgsWhenClearingOneThenTheOthersAreKept) {
    auto kernel = createKernel();
    auto firstImage = reinterpret_cast<Image *>(0x1234u);
    auto secondImage = reinterpret_cast<Image *>(0x5678u);

    kernel->setImageArg(0, firstImage);
    kernel->setImageArg(1, secondImage);
    kernel->clearImageArg(0);

    ASSERT_EQ(1u, kernel->getImageArgs().size());
    EXPECT_EQ(nullptr, getKernelImageArg(*kernel, 0));
    EXPECT_EQ(secondImage, getKernelImageArg(*kernel, 1));
}

TEST_F(LeoKernelFixture, givenNoImageArgWhenClearingItThenNothingHappens) {
    auto kernel = createKernel();
    kernel->setImageArg(0, reinterpret_cast<Image *>(0x1234u));

    kernel->clearImageArg(5);

    EXPECT_EQ(1u, kernel->getImageArgs().size());
}

TEST_F(LeoKernelFixture, givenImageArgsSetOutOfOrderWhenIteratingThenTheyAreOrderedByArgIndex) {
    auto kernel = createKernel(4u);
    auto firstImage = reinterpret_cast<Image *>(0x1234u);
    auto secondImage = reinterpret_cast<Image *>(0x5678u);
    auto thirdImage = reinterpret_cast<Image *>(0x9abcu);

    kernel->setImageArg(3, thirdImage);
    kernel->setImageArg(0, firstImage);
    kernel->setImageArg(2, secondImage);

    const Kernel::ImageArgs expectedImageArgs = {{0u, firstImage}, {2u, secondImage}, {3u, thirdImage}};
    EXPECT_EQ(expectedImageArgs, kernel->getImageArgs());
    EXPECT_EQ(nullptr, getKernelImageArg(*kernel, 1));

    kernel->clearImageArg(1);
    kernel->clearImageArg(2);

    const Kernel::ImageArgs remainingImageArgs = {{0u, firstImage}, {3u, thirdImage}};
    EXPECT_EQ(remainingImageArgs, kernel->getImageArgs());
    EXPECT_EQ(nullptr, getKernelImageArg(*kernel, 2));
}

TEST_F(LeoKernelFixture, givenArgsAndImageArgsSetWhenKernelIsClonedThenClonedKernelHasTheSameArgState) {
    L0::ult::Mock<L0::ult::Module> l0Module(clDevice->getL0Object(), nullptr);
    addL0Kernel(2u)->setModule(&l0Module);
    std::map<uint32_t, ze_kernel_handle_t> kernelHandles{{0u, l0Kernels.back()->toHandle()}};
    kernel = std::make_unique<Kernel>(std::move(kernelHandles), program.get());
    auto fakeImage = reinterpret_cast<Image *>(0x1234u);
    kernel->markArgAsSet(0);
    kernel->setImageArg(1, fakeImage);

    auto clonedKernel = std::make_unique<Kernel>(kernel.get());
    EXPECT_FALSE(clonedKernel->areAllArgsSet());
    EXPECT_EQ(fakeImage, getKernelImageArg(*clonedKernel, 1));

    clonedKernel->markArgAsSet(1);
    EXPECT_TRUE(clonedKernel->areAllArgsSet());
    EXPECT_FALSE(kernel->areAllArgsSet());

    clonedKernel.reset();
    kernel.reset();
}

TEST_F(LeoKernelFixture, givenNewKernelThenItIsNotUsingSharedObjArgs) {
    auto kernel = createKernel();
    EXPECT_FALSE(kernel->isUsingSharedObjArgs());
}

TEST_F(LeoKernelFixture, givenNullSuggestedWorkGroupCountWhenQueryingMaxConcurrentWorkGroupCountThenReturnsInvalidValue) {
    auto kernel = createKernel();
    size_t localWorkSize[] = {8, 1, 1};

    EXPECT_EQ(CL_INVALID_VALUE, kernel->getMaxConcurrentWorkGroupCount(1, localWorkSize, nullptr));
}

TEST_F(LeoKernelFixture, givenInvalidWorkDimensionWhenQueryingMaxConcurrentWorkGroupCountThenReturnsInvalidWorkDimension) {
    auto kernel = createKernel();
    size_t localWorkSize[] = {8, 1, 1};
    size_t workGroupCount = 0;

    EXPECT_EQ(CL_INVALID_WORK_DIMENSION, kernel->getMaxConcurrentWorkGroupCount(0, localWorkSize, &workGroupCount));
    EXPECT_EQ(CL_INVALID_WORK_DIMENSION, kernel->getMaxConcurrentWorkGroupCount(4, localWorkSize, &workGroupCount));
}

TEST_F(LeoKernelFixture, givenNullLocalWorkSizeWhenQueryingMaxConcurrentWorkGroupCountThenReturnsInvalidWorkGroupSize) {
    auto kernel = createKernel();
    size_t workGroupCount = 0;

    EXPECT_EQ(CL_INVALID_WORK_GROUP_SIZE, kernel->getMaxConcurrentWorkGroupCount(1, nullptr, &workGroupCount));
}

TEST_F(LeoKernelFixture, givenZeroedLocalWorkSizeDimensionWhenQueryingMaxConcurrentWorkGroupCountThenReturnsInvalidWorkGroupSize) {
    auto kernel = createKernel();
    size_t workGroupCount = 0;

    size_t firstDimensionZeroed[] = {0, 8, 8};
    EXPECT_EQ(CL_INVALID_WORK_GROUP_SIZE, kernel->getMaxConcurrentWorkGroupCount(3, firstDimensionZeroed, &workGroupCount));

    size_t lastDimensionZeroed[] = {8, 8, 0};
    EXPECT_EQ(CL_INVALID_WORK_GROUP_SIZE, kernel->getMaxConcurrentWorkGroupCount(3, lastDimensionZeroed, &workGroupCount));
}

TEST_F(LeoKernelFixture, givenNullSuggestedWorkGroupCountAndInvalidWorkDimensionWhenQueryingMaxConcurrentWorkGroupCountThenNullOutputIsReportedFirst) {
    auto kernel = createKernel();
    size_t localWorkSize[] = {8, 1, 1};

    EXPECT_EQ(CL_INVALID_VALUE, kernel->getMaxConcurrentWorkGroupCount(0, localWorkSize, nullptr));
}

TEST_F(LeoKernelFixture, givenInvalidWorkDimensionAndNullLocalWorkSizeWhenQueryingMaxConcurrentWorkGroupCountThenWorkDimensionIsReportedFirst) {
    auto kernel = createKernel();
    size_t workGroupCount = 0;

    EXPECT_EQ(CL_INVALID_WORK_DIMENSION, kernel->getMaxConcurrentWorkGroupCount(4, nullptr, &workGroupCount));
}

TEST_F(LeoKernelFixture, givenKernelWhenCreatedAndDestroyedThenProgramInternalReferenceIsBalanced) {
    const auto refCountBefore = program->getRefInternalCount();

    createKernel();
    EXPECT_EQ(refCountBefore + 1, program->getRefInternalCount());

    kernel.reset();
    EXPECT_EQ(refCountBefore, program->getRefInternalCount());
}

TEST_F(LeoKernelFixture, givenMultiDeviceKernelWhenDestroyedThenEveryL0KernelIsDestroyed) {
    createKernel(1u, 3u);

    kernel.reset();

    for (const auto &l0Kernel : l0Kernels) {
        EXPECT_EQ(1u, l0Kernel->destroyCalled);
    }
}

TEST_F(LeoKernelFixture, givenKernelWhenQueryingContextThenTheProgramContextIsReturned) {
    auto kernel = createKernel();
    EXPECT_EQ(context.get(), kernel->getContext());
    EXPECT_EQ(program->getContext(), kernel->getContext());
}

TEST_F(LeoKernelFixture, givenNewKernelThenReferenceCountIsOne) {
    auto kernel = createKernel();
    EXPECT_EQ(1, kernel->getReference());
}

TEST_F(LeoKernelFixture, givenKernelWhenTakingOwnershipTwiceFromTheSameThreadThenItIsRecursive) {
    auto kernel = createKernel();

    auto firstLock = kernel->takeOwnership();
    auto secondLock = kernel->takeOwnership();
    EXPECT_TRUE(firstLock.owns_lock());
    EXPECT_TRUE(secondLock.owns_lock());
}

TEST_F(LeoKernelFixture, givenKernelWhenCastFromHandleThenObjectIsRecovered) {
    auto kernel = createKernel();

    cl_kernel clKernel = kernel;
    EXPECT_EQ(kernel, castToObject<Kernel>(clKernel));
    EXPECT_EQ(static_cast<cl_ulong>(Kernel::objectMagic), kernel->getMagic() & Kernel::maskMagic);
}

TEST_F(LeoKernelFixture, givenIsaAllocatedInL0ImmutableDataWhenQueryingBinaryGpuAddressThenDecanonizedIsaAddressWithOffsetIsReturned) {
    auto kernel = createKernel();
    auto &immutableData = l0Kernels[0]->immutableData;
    ASSERT_EQ(nullptr, immutableData.getKernelInfo()->getGraphicsAllocation());

    auto gmmHelper = clDevice->getL0Object()->getNEODevice()->getGmmHelper();
    const uint64_t isaGpuAddress = gmmHelper->canonize(0x123450000ull);
    const size_t isaOffset = 0x40u;
    immutableData.isaGraphicsAllocation->setGpuPtr(isaGpuAddress);
    immutableData.setIsaSubAllocationOffset(isaOffset);

    uint64_t gpuAddress = 0u;
    size_t sizeRet = 0u;
    auto retVal = kernel->getInfo(CL_KERNEL_BINARY_GPU_ADDRESS_INTEL, sizeof(gpuAddress), &gpuAddress, &sizeRet);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(sizeof(gpuAddress), sizeRet);
    EXPECT_EQ(gmmHelper->decanonize(isaGpuAddress + isaOffset), gpuAddress);
}

struct LeoKernelAttachedToProgramTests : public LeoKernelFixture {
    void createIlProgram() {
        ASSERT_EQ(CL_SUCCESS, program->createFromBinaryOrIl(clDevice, sizeof(spirv), reinterpret_cast<const unsigned char *>(spirv)));
    }

    cl_int compileProgram() {
        return program->compile(nullptr, 0u, nullptr, nullptr, nullptr, nullptr);
    }

    const uint32_t spirv[4] = {0x07230203, 0x00010000, 0u, 0u};
};

TEST_F(LeoKernelAttachedToProgramTests, givenKernelAttachedToProgramWhenCompilingProgramThenInvalidOperationIsReturnedUntilKernelIsReleased) {
    createIlProgram();
    createKernel();

    EXPECT_EQ(CL_INVALID_OPERATION, compileProgram());

    kernel.reset();
    EXPECT_EQ(CL_SUCCESS, compileProgram());
}

TEST_F(LeoKernelAttachedToProgramTests, givenClonedKernelWhenSourceKernelIsReleasedThenProgramCannotBeCompiledUntilClonedKernelIsReleased) {
    createIlProgram();
    L0::ult::Mock<L0::ult::Module> l0Module(clDevice->getL0Object(), nullptr);
    addL0Kernel(0u)->setModule(&l0Module);
    std::map<uint32_t, ze_kernel_handle_t> kernelHandles{{0u, l0Kernels.back()->toHandle()}};
    kernel = std::make_unique<Kernel>(std::move(kernelHandles), program.get());
    auto clonedKernel = std::make_unique<Kernel>(kernel.get());

    kernel.release()->release();
    EXPECT_EQ(CL_INVALID_OPERATION, compileProgram());

    clonedKernel.reset();
    EXPECT_EQ(CL_SUCCESS, compileProgram());
}

struct LeoKernelQueryFixture : public LeoKernelFixture {
    void SetUp() override {
        LeoKernelFixture::SetUp();
        createKernel();
        l0Kernel = l0Kernels[0].get();
        l0Kernel->info.kernelDescriptor.kernelAttributes.simdSize = simdSize;
        l0Kernel->maxGroupSize = maxGroupSize;
    }

    cl_int getSubGroupInfo(cl_kernel_sub_group_info paramName, size_t inputValueSize, const void *inputValue,
                           size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet) {
        return clGetKernelSubGroupInfo(kernel.get(), clDevice, paramName, inputValueSize, inputValue, paramValueSize, paramValue, paramValueSizeRet);
    }

    static constexpr uint32_t simdSize = 16u;
    static constexpr uint32_t maxGroupSize = 256u;
    MockL0KernelForLeoKernel *l0Kernel = nullptr;
};

TEST_F(LeoKernelQueryFixture, givenL0KernelPropertiesWhenQueryingWorkGroupInfoThenEachQueryReturnsItsL0Value) {
    l0Kernel->maxGroupSize = 512u;
    l0Kernel->preferredMultiple = 32u;
    l0Kernel->kernelProperties.requiredGroupSizeX = 8u;
    l0Kernel->kernelProperties.requiredGroupSizeY = 4u;
    l0Kernel->kernelProperties.requiredGroupSizeZ = 2u;
    l0Kernel->kernelProperties.localMemSize = 1024u;
    l0Kernel->kernelProperties.privateMemSize = 2048u;
    l0Kernel->kernelProperties.spillMemSize = 4096u;

    size_t workGroupSize = 0u;
    size_t sizeRet = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetKernelWorkGroupInfo(kernel.get(), clDevice, CL_KERNEL_WORK_GROUP_SIZE, sizeof(workGroupSize), &workGroupSize, &sizeRet));
    EXPECT_EQ(512u, workGroupSize);
    EXPECT_EQ(sizeof(size_t), sizeRet);

    size_t compileWorkGroupSize[3] = {};
    EXPECT_EQ(CL_SUCCESS, clGetKernelWorkGroupInfo(kernel.get(), clDevice, CL_KERNEL_COMPILE_WORK_GROUP_SIZE, sizeof(compileWorkGroupSize), compileWorkGroupSize, &sizeRet));
    EXPECT_EQ(8u, compileWorkGroupSize[0]);
    EXPECT_EQ(4u, compileWorkGroupSize[1]);
    EXPECT_EQ(2u, compileWorkGroupSize[2]);
    EXPECT_EQ(sizeof(compileWorkGroupSize), sizeRet);

    size_t preferredMultiple = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetKernelWorkGroupInfo(kernel.get(), clDevice, CL_KERNEL_PREFERRED_WORK_GROUP_SIZE_MULTIPLE, sizeof(preferredMultiple), &preferredMultiple, nullptr));
    EXPECT_EQ(32u, preferredMultiple);

    cl_ulong memSize = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetKernelWorkGroupInfo(kernel.get(), clDevice, CL_KERNEL_LOCAL_MEM_SIZE, sizeof(memSize), &memSize, &sizeRet));
    EXPECT_EQ(1024u, memSize);
    EXPECT_EQ(sizeof(cl_ulong), sizeRet);
    EXPECT_EQ(CL_SUCCESS, clGetKernelWorkGroupInfo(kernel.get(), clDevice, CL_KERNEL_PRIVATE_MEM_SIZE, sizeof(memSize), &memSize, nullptr));
    EXPECT_EQ(2048u, memSize);
    EXPECT_EQ(CL_SUCCESS, clGetKernelWorkGroupInfo(kernel.get(), clDevice, CL_KERNEL_SPILL_MEM_SIZE_INTEL, sizeof(memSize), &memSize, nullptr));
    EXPECT_EQ(4096u, memSize);
}

TEST_F(LeoKernelQueryFixture, givenKernelDescriptorWhenQueryingThreadAndRegisterCountThenDescriptorValuesAreReturned) {
    l0Kernel->info.kernelDescriptor.kernelAttributes.numThreadsRequired = 7u;
    l0Kernel->info.kernelDescriptor.kernelAttributes.numGrfRequired = 256u;

    uint32_t threadCount = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetKernelWorkGroupInfo(kernel.get(), clDevice, CL_KERNEL_EU_THREAD_COUNT_INTEL, sizeof(threadCount), &threadCount, nullptr));
    EXPECT_EQ(7u, threadCount);

    cl_uint registerCount = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetKernelWorkGroupInfo(kernel.get(), clDevice, CL_KERNEL_REGISTER_COUNT_INTEL, sizeof(registerCount), &registerCount, nullptr));
    EXPECT_EQ(256u, registerCount);
}

TEST_F(LeoKernelQueryFixture, givenNullDeviceOnSingleDeviceContextWhenQueryingWorkGroupSizeThenContextDeviceValueIsReturned) {
    size_t workGroupSize = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetKernelWorkGroupInfo(kernel.get(), nullptr, CL_KERNEL_WORK_GROUP_SIZE, sizeof(workGroupSize), &workGroupSize, nullptr));
    EXPECT_EQ(maxGroupSize, workGroupSize);
}

TEST_F(LeoKernelQueryFixture, givenTooSmallParamValueWhenQueryingWorkGroupInfoThenInvalidValueIsReturnedAndOutputsAreUntouched) {
    uint32_t tooSmall = 0xCDCDu;
    size_t sizeRet = 0xABu;
    EXPECT_EQ(CL_INVALID_VALUE, clGetKernelWorkGroupInfo(kernel.get(), clDevice, CL_KERNEL_WORK_GROUP_SIZE, sizeof(tooSmall), &tooSmall, &sizeRet));
    EXPECT_EQ(0xCDCDu, tooSmall);
    EXPECT_EQ(0xABu, sizeRet);
}

TEST_F(LeoKernelQueryFixture, givenUnknownParamNameWhenQueryingWorkGroupInfoThenInvalidValueIsReturned) {
    size_t value = 0u;
    EXPECT_EQ(CL_INVALID_VALUE, clGetKernelWorkGroupInfo(kernel.get(), clDevice, 0xFFFFu, sizeof(value), &value, nullptr));
}

TEST_F(LeoKernelQueryFixture, givenL0SubGroupPropertiesWhenQueryingSubGroupInfoThenEachQueryReturnsItsL0Value) {
    l0Kernel->kernelProperties.maxNumSubgroups = 37u;
    l0Kernel->kernelProperties.requiredNumSubGroups = 3u;
    l0Kernel->kernelProperties.requiredSubgroupSize = 32u;

    size_t value = 0u;
    size_t sizeRet = 0u;
    EXPECT_EQ(CL_SUCCESS, getSubGroupInfo(CL_KERNEL_MAX_NUM_SUB_GROUPS, 0u, nullptr, sizeof(value), &value, &sizeRet));
    EXPECT_EQ(37u, value);
    EXPECT_EQ(sizeof(size_t), sizeRet);
    EXPECT_EQ(CL_SUCCESS, getSubGroupInfo(CL_KERNEL_COMPILE_NUM_SUB_GROUPS, 0u, nullptr, sizeof(value), &value, nullptr));
    EXPECT_EQ(3u, value);
    EXPECT_EQ(CL_SUCCESS, getSubGroupInfo(CL_KERNEL_COMPILE_SUB_GROUP_SIZE_INTEL, 0u, nullptr, sizeof(value), &value, nullptr));
    EXPECT_EQ(32u, value);

    const size_t localSize[1] = {64u};
    EXPECT_EQ(CL_SUCCESS, getSubGroupInfo(CL_KERNEL_MAX_SUB_GROUP_SIZE_FOR_NDRANGE_KHR, sizeof(localSize), localSize, sizeof(value), &value, nullptr));
    EXPECT_EQ(simdSize, value);
}

TEST_F(LeoKernelQueryFixture, givenLocalSizeWhenQueryingSubGroupCountForNdrangeThenPartialSubGroupIsCounted) {
    struct {
        std::vector<size_t> localSize;
        size_t expectedSubGroupCount;
    } cases[] = {{{8u, 4u, 2u}, 4u}, {{33u}, 3u}, {{3u, 5u}, 1u}, {{std::numeric_limits<size_t>::max()}, std::numeric_limits<size_t>::max() / simdSize + 1u}};
    for (const auto &testCase : cases) {
        size_t subGroupCount = 0u;
        EXPECT_EQ(CL_SUCCESS, getSubGroupInfo(CL_KERNEL_SUB_GROUP_COUNT_FOR_NDRANGE_KHR, testCase.localSize.size() * sizeof(size_t), testCase.localSize.data(), sizeof(subGroupCount), &subGroupCount, nullptr));
        EXPECT_EQ(testCase.expectedSubGroupCount, subGroupCount);
    }
}

TEST_F(LeoKernelQueryFixture, givenSubGroupCountWhenQueryingLocalSizeForEachDimensionCountThenFirstDimensionHoldsSizeAndOthersAreOne) {
    const size_t subGroupCount = 4u;
    for (size_t numDimensions = 1u; numDimensions <= 3u; numDimensions++) {
        size_t localSize[3] = {0xFFu, 0xFFu, 0xFFu};
        size_t sizeRet = 0u;
        EXPECT_EQ(CL_SUCCESS, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(subGroupCount), &subGroupCount, numDimensions * sizeof(size_t), localSize, &sizeRet));
        EXPECT_EQ(numDimensions * sizeof(size_t), sizeRet);
        EXPECT_EQ(subGroupCount * simdSize, localSize[0]);
        for (size_t dim = 1u; dim < 3u; dim++) {
            EXPECT_EQ(dim < numDimensions ? 1u : 0xFFu, localSize[dim]) << "dimensions: " << numDimensions << " dim: " << dim;
        }
    }
}

TEST_F(LeoKernelQueryFixture, givenSubGroupCountExceedingMaxWorkGroupSizeWhenQueryingLocalSizeThenAllDimensionsAreZero) {
    const size_t subGroupCount = maxGroupSize / simdSize + 1u;
    size_t localSize[3] = {0xFFu, 0xFFu, 0xFFu};
    EXPECT_EQ(CL_SUCCESS, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(subGroupCount), &subGroupCount, sizeof(localSize), localSize, nullptr));
    EXPECT_EQ(0u, localSize[0]);
    EXPECT_EQ(0u, localSize[1]);
    EXPECT_EQ(0u, localSize[2]);
}

TEST_F(LeoKernelQueryFixture, givenRequiredWorkGroupSizeWhenQueryingLocalSizeForMoreSubGroupsThanItFitsThenZeroIsReturned) {
    auto &requiredWorkgroupSize = l0Kernel->info.kernelDescriptor.kernelAttributes.requiredWorkgroupSize;
    requiredWorkgroupSize[0] = 32u;
    requiredWorkgroupSize[1] = 1u;
    requiredWorkgroupSize[2] = 1u;

    size_t localSize = 0xFFu;
    const size_t fittingSubGroupCount = 2u;
    EXPECT_EQ(CL_SUCCESS, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(fittingSubGroupCount), &fittingSubGroupCount, sizeof(localSize), &localSize, nullptr));
    EXPECT_EQ(32u, localSize);

    const size_t exceedingSubGroupCount = 3u;
    EXPECT_EQ(CL_SUCCESS, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(exceedingSubGroupCount), &exceedingSubGroupCount, sizeof(localSize), &localSize, nullptr));
    EXPECT_EQ(0u, localSize);
}

TEST_F(LeoKernelQueryFixture, givenNullOrWrongSizeInputValueWhenQueryingLocalSizeForSubGroupCountThenInvalidValueIsReturned) {
    const size_t subGroupCount = 1u;
    size_t localSize = 0xFFu;
    EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(subGroupCount), nullptr, sizeof(localSize), &localSize, nullptr));
    EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, 0u, &subGroupCount, sizeof(localSize), &localSize, nullptr));
    EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, 2 * sizeof(subGroupCount), &subGroupCount, sizeof(localSize), &localSize, nullptr));
    EXPECT_EQ(CL_INVALID_VALUE, clGetKernelWorkGroupInfo(kernel.get(), clDevice, CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(localSize), &localSize, nullptr));
    EXPECT_EQ(0xFFu, localSize);
}

TEST_F(LeoKernelQueryFixture, givenInvalidOutputWhenQueryingLocalSizeForSubGroupCountThenInvalidValueIsReturned) {
    const size_t subGroupCount = 1u;
    size_t localSize[4] = {};
    EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(subGroupCount), &subGroupCount, sizeof(size_t), nullptr, nullptr));
    EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(subGroupCount), &subGroupCount, sizeof(size_t) + 1u, localSize, nullptr));
    EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(subGroupCount), &subGroupCount, 0u, localSize, nullptr));
    EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(subGroupCount), &subGroupCount, sizeof(localSize), localSize, nullptr));
}

TEST_F(LeoKernelQueryFixture, givenNullDeviceWhenQueryingNdrangeDependentSubGroupInfoThenInvalidDeviceIsReturned) {
    const size_t localSize[1] = {64u};
    const size_t subGroupCount = 1u;
    size_t value = 0u;
    EXPECT_EQ(CL_INVALID_DEVICE, clGetKernelSubGroupInfo(kernel.get(), nullptr, CL_KERNEL_SUB_GROUP_COUNT_FOR_NDRANGE_KHR, sizeof(localSize), localSize, sizeof(value), &value, nullptr));
    EXPECT_EQ(CL_INVALID_DEVICE, clGetKernelSubGroupInfo(kernel.get(), nullptr, CL_KERNEL_MAX_SUB_GROUP_SIZE_FOR_NDRANGE_KHR, sizeof(localSize), localSize, sizeof(value), &value, nullptr));
    EXPECT_EQ(CL_INVALID_DEVICE, clGetKernelSubGroupInfo(kernel.get(), nullptr, CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT, sizeof(subGroupCount), &subGroupCount, sizeof(value), &value, nullptr));
}

TEST_F(LeoKernelQueryFixture, givenInvalidLocalSizeInputWhenQueryingNdrangeSubGroupInfoThenInvalidValueIsReturned) {
    const size_t localSize[4] = {16u, 1u, 1u, 1u};
    size_t value = 0xFFu;
    for (auto paramName : {CL_KERNEL_SUB_GROUP_COUNT_FOR_NDRANGE_KHR, CL_KERNEL_MAX_SUB_GROUP_SIZE_FOR_NDRANGE_KHR}) {
        EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(paramName, sizeof(size_t), nullptr, sizeof(value), &value, nullptr));
        EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(paramName, sizeof(size_t) + 1u, localSize, sizeof(value), &value, nullptr));
        EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(paramName, 0u, localSize, sizeof(value), &value, nullptr));
        EXPECT_EQ(CL_INVALID_VALUE, getSubGroupInfo(paramName, sizeof(localSize), localSize, sizeof(value), &value, nullptr));
    }
    EXPECT_EQ(0xFFu, value);
}

TEST_F(LeoKernelQueryFixture, givenKernelMetadataWhenQueryingKernelInfoThenEachQueryReturnsItsValue) {
    auto &kernelMetadata = l0Kernel->info.kernelDescriptor.kernelMetadata;
    kernelMetadata.kernelName = "leoKernel";
    kernelMetadata.kernelLanguageAttributes = "reqd_work_group_size(8,4,2)";
    l0Kernel->info.kernelDescriptor.payloadMappings.explicitArgs.resize(5);
    const uint8_t kernelHeap[] = {0xDE, 0xAD, 0xBE, 0xEF};
    l0Kernel->info.heapInfo.pKernelHeap = kernelHeap;
    l0Kernel->info.heapInfo.kernelHeapSize = sizeof(kernelHeap);
    char name[16] = {};
    size_t sizeRet = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetKernelInfo(kernel.get(), CL_KERNEL_FUNCTION_NAME, sizeof(name), name, &sizeRet));
    EXPECT_STREQ("leoKernel", name);
    EXPECT_EQ(sizeof("leoKernel"), sizeRet);

    char attributes[32] = {};
    EXPECT_EQ(CL_SUCCESS, clGetKernelInfo(kernel.get(), CL_KERNEL_ATTRIBUTES, sizeof(attributes), attributes, nullptr));
    EXPECT_STREQ("reqd_work_group_size(8,4,2)", attributes);

    cl_uint numArgs = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetKernelInfo(kernel.get(), CL_KERNEL_NUM_ARGS, sizeof(numArgs), &numArgs, nullptr));
    EXPECT_EQ(5u, numArgs);

    cl_context queriedContext = nullptr;
    EXPECT_EQ(CL_SUCCESS, clGetKernelInfo(kernel.get(), CL_KERNEL_CONTEXT, sizeof(queriedContext), &queriedContext, nullptr));
    EXPECT_EQ(static_cast<cl_context>(context.get()), queriedContext);

    cl_program queriedProgram = nullptr;
    EXPECT_EQ(CL_SUCCESS, clGetKernelInfo(kernel.get(), CL_KERNEL_PROGRAM, sizeof(queriedProgram), &queriedProgram, nullptr));
    EXPECT_EQ(static_cast<cl_program>(program.get()), queriedProgram);

    uint8_t binary[sizeof(kernelHeap)] = {};
    EXPECT_EQ(CL_SUCCESS, clGetKernelInfo(kernel.get(), CL_KERNEL_BINARY_PROGRAM_INTEL, sizeof(binary), binary, &sizeRet));
    EXPECT_EQ(sizeof(kernelHeap), sizeRet);
    EXPECT_EQ(0, memcmp(kernelHeap, binary, sizeof(kernelHeap)));
}

TEST_F(LeoKernelQueryFixture, givenRetainedKernelWhenQueryingReferenceCountThenApiReferencesAreCounted) {
    EXPECT_EQ(CL_SUCCESS, clRetainKernel(kernel.get()));

    cl_uint referenceCount = 0u;
    EXPECT_EQ(CL_SUCCESS, clGetKernelInfo(kernel.get(), CL_KERNEL_REFERENCE_COUNT, sizeof(referenceCount), &referenceCount, nullptr));
    EXPECT_EQ(2u, referenceCount);

    EXPECT_EQ(CL_SUCCESS, clReleaseKernel(kernel.get()));
    EXPECT_EQ(CL_SUCCESS, clGetKernelInfo(kernel.get(), CL_KERNEL_REFERENCE_COUNT, sizeof(referenceCount), &referenceCount, nullptr));
    EXPECT_EQ(1u, referenceCount);
}

TEST_F(LeoKernelQueryFixture, givenUnknownParamNameWhenQueryingKernelInfoThenInvalidValueIsReturned) {
    cl_uint value = 0u;
    EXPECT_EQ(CL_INVALID_VALUE, clGetKernelInfo(kernel.get(), 0xFFFFu, sizeof(value), &value, nullptr));
}

struct LeoKernelArgInfoFixture : public LeoKernelQueryFixture {
    void SetUp() override {
        LeoKernelQueryFixture::SetUp();
        l0Module = std::make_unique<L0::ult::Mock<L0::ult::Module>>(clDevice->getL0Object(), nullptr);
        l0Kernel->setModule(l0Module.get());

        auto &kernelDescriptor = l0Kernel->info.kernelDescriptor;
        kernelDescriptor.payloadMappings.explicitArgs.resize(2);
        auto &bufferTraits = kernelDescriptor.payloadMappings.explicitArgs[0].getTraits();
        bufferTraits.addressQualifier = NEO::KernelArgMetadata::AddrConstant;
        bufferTraits.accessQualifier = NEO::KernelArgMetadata::AccessNone;
        bufferTraits.typeQualifiers.constQual = true;
        bufferTraits.typeQualifiers.restrictQual = true;
        auto &imageTraits = kernelDescriptor.payloadMappings.explicitArgs[1].getTraits();
        imageTraits.addressQualifier = NEO::KernelArgMetadata::AddrGlobal;
        imageTraits.accessQualifier = NEO::KernelArgMetadata::AccessWriteOnly;
        imageTraits.typeQualifiers.volatileQual = true;

        kernelDescriptor.explicitArgsExtendedMetadata.resize(2);
        kernelDescriptor.explicitArgsExtendedMetadata[0].argName = "coefficients";
        kernelDescriptor.explicitArgsExtendedMetadata[0].type = "float4*";
        kernelDescriptor.explicitArgsExtendedMetadata[1].argName = "output";
        kernelDescriptor.explicitArgsExtendedMetadata[1].type = "image2d_t";
    }

    void TearDown() override {
        kernel.reset();
        l0Kernels.clear();
        l0Module.reset();
        LeoKernelQueryFixture::TearDown();
    }

    std::unique_ptr<L0::ult::Mock<L0::ult::Module>> l0Module;
};

TEST_F(LeoKernelArgInfoFixture, givenArgMetadataWhenQueryingArgInfoThenQualifiersAndNamesOfThatArgAreReturned) {
    struct {
        cl_kernel_arg_address_qualifier addressQualifier;
        cl_kernel_arg_access_qualifier accessQualifier;
        cl_kernel_arg_type_qualifier typeQualifier;
        const char *name;
        const char *typeName;
    } expectedArgs[] = {{CL_KERNEL_ARG_ADDRESS_CONSTANT, CL_KERNEL_ARG_ACCESS_NONE, CL_KERNEL_ARG_TYPE_CONST | CL_KERNEL_ARG_TYPE_RESTRICT, "coefficients", "float4*"},
                        {CL_KERNEL_ARG_ADDRESS_GLOBAL, CL_KERNEL_ARG_ACCESS_WRITE_ONLY, CL_KERNEL_ARG_TYPE_VOLATILE, "output", "image2d_t"}};

    for (cl_uint argIndex = 0u; argIndex < 2u; argIndex++) {
        const auto &expected = expectedArgs[argIndex];
        cl_kernel_arg_address_qualifier addressQualifier = 0u;
        cl_kernel_arg_access_qualifier accessQualifier = 0u;
        cl_kernel_arg_type_qualifier typeQualifier = 0u;
        char text[16] = {};
        size_t sizeRet = 0u;

        EXPECT_EQ(CL_SUCCESS, clGetKernelArgInfo(kernel.get(), argIndex, CL_KERNEL_ARG_ADDRESS_QUALIFIER, sizeof(addressQualifier), &addressQualifier, &sizeRet));
        EXPECT_EQ(expected.addressQualifier, addressQualifier);
        EXPECT_EQ(sizeof(addressQualifier), sizeRet);
        EXPECT_EQ(CL_SUCCESS, clGetKernelArgInfo(kernel.get(), argIndex, CL_KERNEL_ARG_ACCESS_QUALIFIER, sizeof(accessQualifier), &accessQualifier, nullptr));
        EXPECT_EQ(expected.accessQualifier, accessQualifier);
        EXPECT_EQ(CL_SUCCESS, clGetKernelArgInfo(kernel.get(), argIndex, CL_KERNEL_ARG_TYPE_QUALIFIER, sizeof(typeQualifier), &typeQualifier, nullptr));
        EXPECT_EQ(expected.typeQualifier, typeQualifier);
        EXPECT_EQ(CL_SUCCESS, clGetKernelArgInfo(kernel.get(), argIndex, CL_KERNEL_ARG_NAME, sizeof(text), text, &sizeRet));
        EXPECT_STREQ(expected.name, text);
        EXPECT_EQ(strlen(expected.name) + 1, sizeRet);
        EXPECT_EQ(CL_SUCCESS, clGetKernelArgInfo(kernel.get(), argIndex, CL_KERNEL_ARG_TYPE_NAME, sizeof(text), text, nullptr));
        EXPECT_STREQ(expected.typeName, text);
    }
}

TEST_F(LeoKernelArgInfoFixture, givenArgIndexBeyondArgCountWhenQueryingArgInfoThenInvalidArgIndexIsReturned) {
    cl_kernel_arg_address_qualifier addressQualifier = 0u;
    EXPECT_EQ(CL_INVALID_ARG_INDEX, clGetKernelArgInfo(kernel.get(), 2u, CL_KERNEL_ARG_ADDRESS_QUALIFIER, sizeof(addressQualifier), &addressQualifier, nullptr));
}

TEST_F(LeoKernelArgInfoFixture, givenUnknownParamNameWhenQueryingArgInfoThenInvalidValueIsReturned) {
    cl_uint value = 0u;
    EXPECT_EQ(CL_INVALID_VALUE, clGetKernelArgInfo(kernel.get(), 0u, 0xFFFFu, sizeof(value), &value, nullptr));
}

struct LeoKernelDispatchSetupFixture : public LeoKernelFixture {
    void SetUp() override {
        LeoKernelFixture::SetUp();
        createKernel(0u);
        l0Kernel = l0Kernels[0].get();
    }

    cl_int setupDispatch(cl_uint workDim, const size_t *globalWorkOffset, const size_t *globalWorkSize, const size_t *localWorkSize) {
        return kernel->setupDispatch(*clDevice, workDim, globalWorkOffset, globalWorkSize, localWorkSize, groupCount, nullptr);
    }

    std::array<uint32_t, 3> getGlobalOffset() {
        auto offsets = l0Kernel->getGlobalOffsets();
        return {offsets[0], offsets[1], offsets[2]};
    }

    std::array<uint32_t, 3> getGroupCount() const {
        return {groupCount.groupCountX, groupCount.groupCountY, groupCount.groupCountZ};
    }

    MockL0KernelForLeoKernel *l0Kernel = nullptr;
    ze_group_count_t groupCount{};
};

TEST_F(LeoKernelDispatchSetupFixture, givenWorkDimOffsetAndSizesWhenSettingUpDispatchThenL0KernelGetsOffsetGroupSizeAndGroupCountOfTheUsedDimensionsOnly) {
    const size_t globalWorkOffset[3] = {1u, 2u, 77u};
    const size_t globalWorkSize[3] = {64u, 32u, 8u};
    const size_t localWorkSize[3] = {8u, 4u, 2u};
    struct {
        const size_t *globalWorkOffset;
        std::array<uint32_t, 3> expectedOffset;
        std::array<uint32_t, 3> expectedGroupSize;
        std::array<uint32_t, 3> expectedGroupCount;
        cl_uint workDim;
    } cases[] = {{globalWorkOffset, {1u, 2u, 77u}, {8u, 4u, 2u}, {8u, 8u, 4u}, 3u},
                 {globalWorkOffset, {1u, 2u, 0u}, {8u, 4u, 1u}, {8u, 8u, 1u}, 2u},
                 {globalWorkOffset, {1u, 0u, 0u}, {8u, 1u, 1u}, {8u, 1u, 1u}, 1u},
                 {nullptr, {0u, 0u, 0u}, {8u, 4u, 2u}, {8u, 8u, 4u}, 3u}};
    for (const auto &testCase : cases) {
        EXPECT_EQ(CL_SUCCESS, setupDispatch(testCase.workDim, testCase.globalWorkOffset, globalWorkSize, localWorkSize));
        EXPECT_EQ(testCase.expectedOffset, getGlobalOffset()) << "workDim: " << testCase.workDim;
        EXPECT_EQ(testCase.expectedGroupSize, l0Kernel->lastGroupSize) << "workDim: " << testCase.workDim;
        EXPECT_EQ(testCase.expectedGroupCount, getGroupCount()) << "workDim: " << testCase.workDim;
    }
}

TEST_F(LeoKernelDispatchSetupFixture, givenRequiredWorkGroupSizeAndNoLocalSizeWhenSettingUpDispatchThenRequiredSizeOfTheUsedDimensionsIsSet) {
    auto &requiredWorkgroupSize = l0Kernel->descriptor.kernelAttributes.requiredWorkgroupSize;
    requiredWorkgroupSize[0] = 16u;
    requiredWorkgroupSize[1] = 2u;
    requiredWorkgroupSize[2] = 4u;
    const size_t globalWorkSize[3] = {64u, 8u, 8u};

    EXPECT_EQ(CL_SUCCESS, setupDispatch(3u, nullptr, globalWorkSize, nullptr));
    EXPECT_EQ((std::array<uint32_t, 3>{16u, 2u, 4u}), l0Kernel->lastGroupSize);
    EXPECT_EQ((std::array<uint32_t, 3>{4u, 4u, 2u}), getGroupCount());

    requiredWorkgroupSize[2] = 1u;
    EXPECT_EQ(CL_SUCCESS, setupDispatch(2u, nullptr, globalWorkSize, nullptr));
    EXPECT_EQ((std::array<uint32_t, 3>{16u, 2u, 1u}), l0Kernel->lastGroupSize);
    EXPECT_EQ((std::array<uint32_t, 3>{4u, 4u, 1u}), getGroupCount());
}

TEST_F(LeoKernelDispatchSetupFixture, givenL0RejectingGroupSizeWhenSettingUpDispatchThenInvalidWorkGroupSizeIsReturned) {
    l0Kernel->setGroupSizeResult = ZE_RESULT_ERROR_INVALID_GROUP_SIZE_DIMENSION;
    const size_t globalWorkSize[3] = {16u, 16u, 16u};
    const size_t localWorkSize[3] = {4u, 4u, 4u};

    EXPECT_EQ(CL_INVALID_WORK_GROUP_SIZE, setupDispatch(3u, nullptr, globalWorkSize, localWorkSize));
    EXPECT_EQ(1u, l0Kernel->setGroupSizeCalled);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
