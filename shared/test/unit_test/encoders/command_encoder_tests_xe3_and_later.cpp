/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"
#include "shared/source/os_interface/product_helper_hw.h"
#include "shared/test/common/cmd_parse/gen_cmd_parse.h"
#include "shared/test/common/helpers/raii_product_helper.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/unit_test/fixtures/command_container_fixture.h"
#include "shared/test/unit_test/mocks/mock_dispatch_kernel_encoder_interface.h"

using namespace NEO;

template <typename FamilyType>
static std::vector<std::pair<uint32_t, uint32_t>> getSupportedNumGrfsForIdd(const RootDeviceEnvironment &rootDeviceEnvironment) {
    const auto iddRegistersPerThreadForNumGrfs = UnitTestHelper<FamilyType>::getIddRegistersPerThreadForNumGrfs();
    const auto &productHelper = rootDeviceEnvironment.getHelper<ProductHelper>();

    std::vector<std::pair<uint32_t, uint32_t>> supportedNumGrfsForIdd;
    for (const auto supportedNumGrf : productHelper.getSupportedNumGrfs(rootDeviceEnvironment.getReleaseHelper())) {
        auto value = iddRegistersPerThreadForNumGrfs.find(supportedNumGrf);
        EXPECT_NE(iddRegistersPerThreadForNumGrfs.end(), value) << supportedNumGrf;
        if (value != iddRegistersPerThreadForNumGrfs.end()) {
            supportedNumGrfsForIdd.push_back(*value);
        }
    }

    return supportedNumGrfsForIdd;
}

using CommandEncoderGrfTestXe3AndLater = ::testing::Test;

HWTEST2_F(CommandEncoderGrfTestXe3AndLater, givenGrfSizeWhenProgrammingIddThenSetCorrectNumRegistersPerThread, IsAtLeastXe3Core) {
    using InterfaceDescriptorType = typename FamilyType::DefaultWalkerType::InterfaceDescriptorType;

    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &rootDeviceEnvironment = *mockExecutionEnvironment.rootDeviceEnvironments[0];

    auto idd = FamilyType::template getInitInterfaceDescriptor<InterfaceDescriptorType>();
    size_t emptyValue = 0;

    for (const auto &[numGrf, valueForIdd] : getSupportedNumGrfsForIdd<FamilyType>(rootDeviceEnvironment)) {
        EncodeDispatchKernel<FamilyType>::setGrfInfo(&idd, numGrf, emptyValue, emptyValue, rootDeviceEnvironment);

        EXPECT_EQ(valueForIdd, static_cast<uint32_t>(idd.getRegistersPerThread())) << numGrf;
    }

    EXPECT_THROW(EncodeDispatchKernel<FamilyType>::setGrfInfo(&idd, 1024, emptyValue, emptyValue, rootDeviceEnvironment),
                 std::exception);
}

HWTEST2_F(CommandEncoderGrfTestXe3AndLater, givenAllProgrammableGrfsSupportedWhenProgrammingIddThenGrfCountIsRoundedUpToNextProgrammableValue, IsAtLeastXe3Core) {
    struct ProductHelperWithAllProgrammableGrfs : public NEO::ProductHelperHw<IGFX_UNKNOWN> {
        const SupportedNumGrfs getSupportedNumGrfs(const NEO::ReleaseHelper &releaseHelper) const override {
            SupportedNumGrfs supportedNumGrfs;
            for (const auto &value : UnitTestHelper<FamilyType>::getIddRegistersPerThreadForNumGrfs()) {
                supportedNumGrfs.push_back(value.first);
            }
            return supportedNumGrfs;
        }
    };

    using InterfaceDescriptorType = typename FamilyType::DefaultWalkerType::InterfaceDescriptorType;

    MockExecutionEnvironment mockExecutionEnvironment{};
    RAIIProductHelperFactory<ProductHelperWithAllProgrammableGrfs> productHelperBackup{*mockExecutionEnvironment.rootDeviceEnvironments[0]};
    const auto &rootDeviceEnvironment = *mockExecutionEnvironment.rootDeviceEnvironments[0];

    auto idd = FamilyType::template getInitInterfaceDescriptor<InterfaceDescriptorType>();
    size_t emptyValue = 0;

    uint32_t previousNumGrf = 0u;
    for (const auto &[numGrf, valueForIdd] : UnitTestHelper<FamilyType>::getIddRegistersPerThreadForNumGrfs()) {
        for (const auto grfCount : {previousNumGrf + 1, numGrf}) {
            EncodeDispatchKernel<FamilyType>::setGrfInfo(&idd, grfCount, emptyValue, emptyValue, rootDeviceEnvironment);

            EXPECT_EQ(valueForIdd, static_cast<uint32_t>(idd.getRegistersPerThread())) << grfCount;
        }
        previousNumGrf = numGrf;
    }
}

HWTEST2_F(CommandEncoderGrfTestXe3AndLater, givenProductHelperWithInvalidGrfNumbersWhenProgrammingIddThenErrorIsThrown, IsAtLeastXe3Core) {
    struct ProductHelperWithInvalidGrfNumbers : public NEO::ProductHelperHw<IGFX_UNKNOWN> {
        const SupportedNumGrfs getSupportedNumGrfs(const NEO::ReleaseHelper &releaseHelper) const override {
            return invalidGrfs;
        }
        SupportedNumGrfs invalidGrfs = {127u, 255u};
    };

    using InterfaceDescriptorType = typename FamilyType::DefaultWalkerType::InterfaceDescriptorType;

    MockExecutionEnvironment mockExecutionEnvironment{};
    RAIIProductHelperFactory<ProductHelperWithInvalidGrfNumbers> productHelperBackup{*mockExecutionEnvironment.rootDeviceEnvironments[0]};
    const auto &rootDeviceEnvironment = *mockExecutionEnvironment.rootDeviceEnvironments[0];

    auto idd = FamilyType::template getInitInterfaceDescriptor<InterfaceDescriptorType>();
    size_t emptyValue = 0;

    for (const auto numGrf : {128u, 256u}) {
        EXPECT_THROW(EncodeDispatchKernel<FamilyType>::setGrfInfo(&idd, numGrf, emptyValue, emptyValue, rootDeviceEnvironment),
                     std::exception);
    }
}

using CommandEncodeStatesGrfTestXe3AndLater = Test<CommandEncodeStatesFixture>;

HWTEST2_F(CommandEncodeStatesGrfTestXe3AndLater, whenEncodeDispatchKernelThenCorrectGrfInfoIsProgrammedInInterfaceDescriptorData, IsAtLeastXe3Core) {
    using DefaultWalkerType = typename FamilyType::DefaultWalkerType;

    constexpr uint32_t dims[] = {1, 1, 1};
    constexpr bool requiresUncachedMocs = false;

    for (const auto &[numGrf, valueForIdd] : getSupportedNumGrfsForIdd<FamilyType>(pDevice->getRootDeviceEnvironment())) {
        auto dispatchInterface = std::make_unique<MockDispatchKernelEncoder>();
        dispatchInterface->kernelDescriptor.kernelAttributes.numGrfRequired = numGrf;

        EncodeDispatchKernelArgs dispatchArgs = createDefaultDispatchKernelArgs(pDevice, dispatchInterface.get(), dims, requiresUncachedMocs);

        EncodeDispatchKernel<FamilyType>::template encode<DefaultWalkerType>(*cmdContainer.get(), dispatchArgs);

        GenCmdList commands;
        auto commandStream = cmdContainer->getCommandStream();
        CmdParse<FamilyType>::parseCommandBuffer(commands, commandStream->getCpuBase(), commandStream->getUsed());

        auto itor = find<DefaultWalkerType *>(commands.begin(), commands.end());
        ASSERT_NE(itor, commands.end());

        auto walkerCmd = genCmdCast<DefaultWalkerType *>(*itor);
        EXPECT_EQ(valueForIdd, static_cast<uint32_t>(walkerCmd->getInterfaceDescriptor().getRegistersPerThread())) << numGrf;

        memset(commandStream->getCpuBase(), 0u, commandStream->getUsed());
        commandStream->replaceBuffer(commandStream->getCpuBase(), commandStream->getMaxAvailableSpace());
    }
}
