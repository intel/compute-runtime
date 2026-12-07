/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/fence_type.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/gfx_core_helper_tests.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/test_macros/hw_test.h"

using namespace NEO;

using GfxCoreHelperXe3AndLaterTests = GfxCoreHelperTest;

HWTEST2_F(GfxCoreHelperXe3AndLaterTests, givenVariousValuesAndXe3AndLaterPlatformsWhenCallingCalculateAvailableThreadCountAndThreadCountAvailableIsBiggerThenCorrectValueIsReturned, IsAtLeastXe3Core) {
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &rootDeviceEnvironment = *mockExecutionEnvironment.rootDeviceEnvironments[0];

    const auto &releaseHelper = rootDeviceEnvironment.getReleaseHelper();

    auto &gfxCoreHelper = getHelper<GfxCoreHelper>();
    for (const auto &[grfCount, maxThreadsPerEuCount] : UnitTestHelper<FamilyType>::getMaxThreadsPerEuForNumGrfs()) {
        auto expectedThreadCountPerEu = releaseHelper.adjustMaxThreadsPerEuCount(maxThreadsPerEuCount, grfCount);
        auto calculatedThreadCount = expectedThreadCountPerEu * hardwareInfo.gtSystemInfo.EUCount;
        // force always bigger Thread Count available
        hardwareInfo.gtSystemInfo.ThreadCount = calculatedThreadCount * 2;
        auto result = gfxCoreHelper.calculateAvailableThreadCount(hardwareInfo, grfCount, rootDeviceEnvironment);
        EXPECT_EQ(calculatedThreadCount, result) << grfCount;
    }
}

HWTEST2_F(GfxCoreHelperXe3AndLaterTests, givenVariousValuesAndXe3AndLaterPlatformsWhenCallingCalculateAvailableThreadCountAndThreadCountAvailableIsSmallerThenCorrectValueIsReturned, IsAtLeastXe3Core) {
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &rootDeviceEnvironment = *mockExecutionEnvironment.rootDeviceEnvironments[0];

    const auto &releaseHelper = rootDeviceEnvironment.getReleaseHelper();

    auto &gfxCoreHelper = getHelper<GfxCoreHelper>();
    for (const auto &[grfCount, maxThreadsPerEuCount] : UnitTestHelper<FamilyType>::getMaxThreadsPerEuForNumGrfs()) {
        auto expectedThreadCountPerEu = releaseHelper.adjustMaxThreadsPerEuCount(maxThreadsPerEuCount, grfCount);
        auto calculatedThreadCount = expectedThreadCountPerEu * hardwareInfo.gtSystemInfo.EUCount;
        // force thread count smaller than calculation
        hardwareInfo.gtSystemInfo.ThreadCount = calculatedThreadCount / 2;
        auto result = gfxCoreHelper.calculateAvailableThreadCount(hardwareInfo, grfCount, rootDeviceEnvironment);
        EXPECT_EQ(hardwareInfo.gtSystemInfo.ThreadCount, result) << grfCount;
    }
}

HWTEST2_F(GfxCoreHelperXe3AndLaterTests, GivenModifiedGtSystemInfoAndXe3AndLaterPlatformsWhenCallingCalculateAvailableThreadCountThenCorrectValueIsReturned, IsAtLeastXe3Core) {
    MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &rootDeviceEnvironment = *mockExecutionEnvironment.rootDeviceEnvironments[0];
    const auto expectedThreadCountPerEu = rootDeviceEnvironment.getReleaseHelper().adjustMaxThreadsPerEuCount(UnitTestHelper<FamilyType>::getMaxThreadsPerEuForNumGrfs().at(256u), 256u);

    auto &gfxCoreHelper = getHelper<GfxCoreHelper>();
    auto hwInfo = hardwareInfo;
    for (const auto euCount : {64u, 96u, 128u}) {
        const auto expectedThreadCount = expectedThreadCountPerEu * euCount;
        hwInfo.gtSystemInfo.EUCount = euCount;
        hwInfo.gtSystemInfo.ThreadCount = expectedThreadCount * 2;
        auto result = gfxCoreHelper.calculateAvailableThreadCount(hwInfo, 256, rootDeviceEnvironment);
        EXPECT_EQ(expectedThreadCount, result) << euCount;
    }
}

HWTEST2_F(GfxCoreHelperXe3AndLaterTests, givenDefaultMemorySynchronizationCommandsWhenGettingSizeForAdditionalSynchronizationThenCorrectValueIsReturned, IsAtLeastXe3Core) {
    using MI_MEM_FENCE = typename FamilyType::MI_MEM_FENCE;
    const bool releaseFenceRequired = getHelper<ProductHelper>().isReleaseGlobalFenceInCommandStreamRequired(pDevice->getHardwareInfo());

    EXPECT_EQ(releaseFenceRequired * sizeof(MI_MEM_FENCE), MemorySynchronizationCommands<FamilyType>::getSizeForAdditionalSynchronization(NEO::FenceType::release, pDevice->getRootDeviceEnvironment()));
}

HWTEST2_F(GfxCoreHelperXe3AndLaterTests, givenDebugMemorySynchronizationCommandsWhenGettingSizeForAdditionalSynchronizationThenCorrectValueIsReturned, IsAtLeastXe3Core) {
    DebugManagerStateRestore restorer;
    debugManager.flags.DisablePipeControlPrecedingPostSyncCommand.set(1);
    using MI_MEM_FENCE = typename FamilyType::MI_MEM_FENCE;
    const bool releaseFenceRequired = getHelper<ProductHelper>().isReleaseGlobalFenceInCommandStreamRequired(pDevice->getHardwareInfo());

    EXPECT_EQ(releaseFenceRequired * 2 * sizeof(MI_MEM_FENCE), MemorySynchronizationCommands<FamilyType>::getSizeForAdditionalSynchronization(NEO::FenceType::release, pDevice->getRootDeviceEnvironment()));
}

HWTEST2_F(GfxCoreHelperXe3AndLaterTests, givenDefaultGfxCoreHelperHwWhenGettingIsBlitCopyRequiredForLocalMemoryThenFalseIsReturned, IsAtLeastXe3Core) {
    auto &productHelper = getHelper<ProductHelper>();
    MockGraphicsAllocation allocation;
    allocation.overrideMemoryPool(MemoryPool::localMemory);
    allocation.setAllocationType(AllocationType::bufferHostMemory);
    EXPECT_FALSE(productHelper.isBlitCopyRequiredForLocalMemory(pDevice->getRootDeviceEnvironment(), allocation));
}
