/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/test/common/mocks/mock_gmm_client_context_base.h"

namespace NEO {
class MockGmmClientContext : public MockGmmClientContextBase {
  public:
    using MockGmmClientContextBase::MockGmmClientContextBase;
};

class MockGmmClientContextWithFailingInitialize : public MockGmmClientContext {
  public:
    bool initialize(const RootDeviceEnvironment &rootDeviceEnvironment) override {
        return false;
    }
};
} // namespace NEO
