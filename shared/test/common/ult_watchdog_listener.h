/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "gtest/gtest.h"

#include <cstdint>

namespace NEO {

class UltWatchdogListener : public ::testing::EmptyTestEventListener {
  protected:
    void OnTestIterationStart(const ::testing::UnitTest &, int) override;
    void OnTestIterationEnd(const ::testing::UnitTest &, int) override;
    void OnTestStart(const ::testing::TestInfo &) override;
    void OnTestEnd(const ::testing::TestInfo &) override;

  private:
    uint64_t testStartCpuTimeInMs = 0;
};

} // namespace NEO
