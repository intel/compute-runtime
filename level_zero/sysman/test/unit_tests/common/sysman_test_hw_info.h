/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/hw_info.h"

#include "gtest/gtest.h"
#include "igfxfmid.h"

#include <optional>

namespace NEO {
struct RootDeviceEnvironment;
} // namespace NEO

namespace L0::Sysman::ult {

extern PRODUCT_FAMILY activeSysmanTestProduct;

PRODUCT_FAMILY defaultSysmanTestProduct();
bool isSysmanTestProductSupported(PRODUCT_FAMILY product);
NEO::HardwareInfo createSysmanTestHwInfo(PRODUCT_FAMILY product);
NEO::HardwareInfo createGenericSysmanTestHwInfo();
void initSysmanTestRootDeviceEnvironment(NEO::RootDeviceEnvironment &rootDeviceEnvironment, const NEO::HardwareInfo *hwInfo);

class ScopedDefaultHwInfo {
  public:
    explicit ScopedDefaultHwInfo(PRODUCT_FAMILY product);
    ~ScopedDefaultHwInfo();
    ScopedDefaultHwInfo(const ScopedDefaultHwInfo &) = delete;
    ScopedDefaultHwInfo &operator=(const ScopedDefaultHwInfo &) = delete;
};

class ScopedGenericSysmanProductHelper {
  public:
    ScopedGenericSysmanProductHelper();
    ~ScopedGenericSysmanProductHelper();
    ScopedGenericSysmanProductHelper(const ScopedGenericSysmanProductHelper &) = delete;
    ScopedGenericSysmanProductHelper &operator=(const ScopedGenericSysmanProductHelper &) = delete;
};

class SysmanHwInfoTest : public ::testing::Test {
  public:
    ScopedGenericSysmanProductHelper scopedGenericSysmanProductHelper;
    NEO::HardwareInfo sysmanHwInfo = createGenericSysmanTestHwInfo();
};

template <typename BaseFixture>
class SysmanProductFixture : public BaseFixture {
  public:
    void SetUp() override {
        if (!isSysmanTestProductSupported(this->product)) {
            GTEST_SKIP();
        }
        this->sysmanHwInfo = createSysmanTestHwInfo(this->product);
        activeSysmanTestProduct = this->product;
        BaseFixture::SetUp();
    }
    void TearDown() override {
        if (isSysmanTestProductSupported(this->product)) {
            BaseFixture::TearDown();
        }
        activeSysmanTestProduct = IGFX_UNKNOWN;
    }

  protected:
    explicit SysmanProductFixture(PRODUCT_FAMILY product) : product(product) {}

    const PRODUCT_FAMILY product;
};

// NEO ULT mocks read NEO::defaultHwInfo instead of the sysman hwInfo.
template <typename BaseFixture>
class SysmanDefaultProductFixture : public SysmanProductFixture<BaseFixture> {
  public:
    SysmanDefaultProductFixture() : SysmanProductFixture<BaseFixture>(defaultSysmanTestProduct()) {}

    void SetUp() override {
        scopedDefaultHwInfo.emplace(this->product);
        SysmanProductFixture<BaseFixture>::SetUp();
    }
    void TearDown() override {
        SysmanProductFixture<BaseFixture>::TearDown();
        scopedDefaultHwInfo.reset();
    }

  private:
    std::optional<ScopedDefaultHwInfo> scopedDefaultHwInfo;
};

} // namespace L0::Sysman::ult
