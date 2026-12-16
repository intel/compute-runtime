/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/os_interface/os_thread.h"
#include "shared/test/common/helpers/default_hw_info.inl"
#include "shared/test/common/helpers/ult_hw_config.inl"
#include "shared/test/common/helpers/ult_main_helpers.h"
#include "shared/test/common/helpers/ult_output_guard_listener.h"
#include "shared/test/common/libult/signal_utils.h"
#include "shared/test/common/mocks/mock_gmm_client_context.h"
#include "shared/test/common/ult_watchdog_listener.h"

#include "level_zero/ddi/ze_ddi_tables.h"
#include "level_zero/sysman/source/driver/sysman_driver_handle_imp.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_test_hw_info.h"

#include "gtest/gtest.h"

namespace NEO {
const char *apiName = "L0 Sysman";
} // namespace NEO

bool enableAlarm = ENABLE_ALARM_DEFAULT;

namespace L0::Sysman::ult {

class SysmanUltListener : public NEO::UltWatchdogListener {
    void OnTestStart(const ::testing::TestInfo &testInfo) override {
        NEO::UltWatchdogListener::OnTestStart(testInfo);
        setDispatchValid(true);
    }

    void OnTestEnd(const ::testing::TestInfo &testInfo) override {
        NEO::UltWatchdogListener::OnTestEnd(testInfo);
        setDispatchValid(false);
        EXPECT_EQ(nullptr, L0::Sysman::globalSysmanDriver);
        EXPECT_EQ(nullptr, NEO::defaultHwInfo.get());
        EXPECT_EQ(IGFX_UNKNOWN, activeSysmanTestProduct);
    }

    static void setDispatchValid(bool valid) {
        globalDriverDispatch.core.isValidFlag = valid;
        globalDriverDispatch.tools.isValidFlag = valid;
        globalDriverDispatch.sysman.isValidFlag = valid;
        globalDriverDispatch.runtime.isValidFlag = valid;
    }
};

} // namespace L0::Sysman::ult

int main(int argc, char **argv) {
    NEO::applyUltMainWorkarounds();
    NEO::Thread::createFunc = [](void *(*)(void *), void *) -> std::unique_ptr<NEO::Thread> {
        ADD_FAILURE() << "Sysman ULTs must not create threads";
        return nullptr;
    };

    ::testing::InitGoogleTest(&argc, argv);

    NEO::UltCommandLineOptions ultOptions;
    for (int i = 1; i < argc; ++i) {
        NEO::parseCommonUltOption(argc, argv, i, ultOptions, enableAlarm);
    }

    auto &listeners = ::testing::UnitTest::GetInstance()->listeners();
    if (!ultOptions.useDefaultListener) {
        NEO::replaceDefaultResultPrinter(listeners);
        listeners.Append(new UltOutputGuardListener(true, ultOptions.allowOutput));
    }
    NEO::appendCommonUltListeners(listeners);
    listeners.Append(new L0::Sysman::ult::SysmanUltListener);

    for (auto sigOut : {setSegv(true), setAbrt(true), setAlarm(enableAlarm)}) {
        if (sigOut != 0) {
            return sigOut;
        }
    }

    NEO::GmmHelper::createGmmContextWrapperFunc = NEO::GmmClientContext::create<NEO::MockGmmClientContext>;

    auto retVal = RUN_ALL_TESTS();
    cleanupSignals();
    NEO::reportTestStats(ultOptions);
    return retVal;
}
