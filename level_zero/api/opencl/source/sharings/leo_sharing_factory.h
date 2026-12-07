/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "CL/cl.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace NEO {
class DriverInfo;

namespace LEO {

class Context;

enum SharingType {
    CLGL_SHARING = 0,
    VA_SHARING = 1,
    D3D9_SHARING = 2,
    D3D10_SHARING = 3,
    D3D11_SHARING = 4,
    UNIFIED_SHARING = 5,
    MAX_SHARING_VALUE = 6
};

class SharingContextBuilder {
  public:
    virtual ~SharingContextBuilder() = default;
    virtual bool processProperties(cl_context_properties &propertyType, cl_context_properties &propertyValue) = 0;
    virtual bool finalizeProperties(Context &context, int32_t &errcodeRet) = 0;
};

class SharingBuilderFactory {
  public:
    virtual ~SharingBuilderFactory() = default;
    virtual std::unique_ptr<SharingContextBuilder> createContextBuilder() = 0;
    virtual std::string getExtensions(DriverInfo *driverInfo) { return {}; }
    virtual void fillGlobalDispatchTable() {}
    virtual void *getExtensionFunctionAddress(const std::string &functionName) { return nullptr; }
    virtual void setExtensionEnabled(DriverInfo *driverInfo) {}

  protected:
    static void *getFormatQueryFunctionAddress(const std::string &functionName, const char *formatQueryName, void *formatQueryFunction);
};

class SharingFactory {
  protected:
    static std::array<SharingBuilderFactory *, SharingType::MAX_SHARING_VALUE> sharingContextBuilder;
    std::vector<std::unique_ptr<SharingContextBuilder>> sharings;

    template <typename FunctionT>
    static void forEachBuilder(FunctionT &&function);

  public:
    template <typename F, typename T>
    class RegisterSharing {
      public:
        RegisterSharing();
    };

    static std::unique_ptr<SharingFactory> build();
    static void clearSharingBuilders();
    bool processProperties(cl_context_properties &propertyType, cl_context_properties &propertyValue);
    bool finalizeProperties(Context &context, int32_t &errcodeRet);
    std::string getExtensions(DriverInfo *driverInfo) const;
    void fillGlobalDispatchTable() const;
    void *getExtensionFunctionAddress(const std::string &functionName) const;
    void verifyExtensionSupport(DriverInfo *driverInfo) const;
};

extern SharingFactory sharingFactory;

} // namespace LEO
} // namespace NEO
