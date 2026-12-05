/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/linux/xe/eudebug/eudebug_interface_prelim.h"
#include "shared/source/os_interface/linux/xe/eudebug/eudebug_interface_prelim_v11.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/test_macros/test.h"

using namespace NEO;

TEST(CreateEuDebugInterfacePrelimTest, givenPrelimVersionOtherThan11WhenCreatingInterfaceThenPrelimV3InterfaceIsReturned) {
    for (const int32_t prelimVersion : {-1, 3, 7}) {
        DebugManagerStateRestore restorer;
        debugManager.flags.DebuggerEuDebugPrelimVersion.set(prelimVersion);

        auto euDebugInterface = createEuDebugInterfacePrelim();
        EXPECT_EQ(EuDebugInterfaceType::prelim, euDebugInterface->getInterfaceType());
        EXPECT_EQ(EuDebugInterfacePrelim{}.getParamValue(EuDebugParam::connect), euDebugInterface->getParamValue(EuDebugParam::connect));
    }
}

TEST(CreateEuDebugInterfacePrelimTest, givenPrelimVersion11WhenCreatingInterfaceThenPrelimV11InterfaceIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.DebuggerEuDebugPrelimVersion.set(11);

    auto euDebugInterface = createEuDebugInterfacePrelim();
    EXPECT_EQ(EuDebugInterfaceType::upstream, euDebugInterface->getInterfaceType());
    EXPECT_EQ(EuDebugInterfacePrelimV11{}.getParamValue(EuDebugParam::connect), euDebugInterface->getParamValue(EuDebugParam::connect));
}
