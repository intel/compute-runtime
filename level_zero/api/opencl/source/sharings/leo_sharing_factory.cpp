/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"

#include "shared/source/compiler_interface/oclc_extensions.h"
#include "shared/source/debug_settings/debug_settings_manager.h"

#include <algorithm>

namespace NEO {
namespace LEO {

std::array<SharingBuilderFactory *, SharingType::MAX_SHARING_VALUE> SharingFactory::sharingContextBuilder{};

template <typename FunctionT>
void SharingFactory::forEachBuilder(FunctionT &&function) {
    for (auto *builder : sharingContextBuilder) {
        if (builder != nullptr) {
            function(*builder);
        }
    }
}

void *SharingBuilderFactory::getFormatQueryFunctionAddress(const std::string &functionName, const char *formatQueryName, void *formatQueryFunction) {
    if (debugManager.flags.EnableFormatQuery.get() && functionName == formatQueryName) {
        return formatQueryFunction;
    }
    return nullptr;
}

std::unique_ptr<SharingFactory> SharingFactory::build() {
    auto res = std::make_unique<SharingFactory>();
    forEachBuilder([&res](SharingBuilderFactory &builder) { res->sharings.push_back(builder.createContextBuilder()); });
    return res;
}

std::string SharingFactory::getExtensions(DriverInfo *driverInfo) const {
    std::string res;
    bool sharingAvailable = false;
    forEachBuilder([&](SharingBuilderFactory &builder) {
        res += builder.getExtensions(driverInfo);
        sharingAvailable = true;
    });

    if (debugManager.flags.EnableFormatQuery.get() && sharingAvailable) {
        res += Extensions::sharingFormatQuery;
    }
    return res;
}

void SharingFactory::fillGlobalDispatchTable() const {
    forEachBuilder([](SharingBuilderFactory &builder) { builder.fillGlobalDispatchTable(); });
}

void *SharingFactory::getExtensionFunctionAddress(const std::string &functionName) const {
    for (auto *builder : sharingContextBuilder) {
        if (builder == nullptr) {
            continue;
        }
        if (auto address = builder->getExtensionFunctionAddress(functionName)) {
            return address;
        }
    }
    return nullptr;
}

bool SharingFactory::processProperties(cl_context_properties &propertyType, cl_context_properties &propertyValue) {
    return std::any_of(this->sharings.begin(), this->sharings.end(), [&](const auto &sharing) { return sharing->processProperties(propertyType, propertyValue); });
}

bool SharingFactory::finalizeProperties(Context &context, int32_t &errcodeRet) {
    return std::all_of(this->sharings.begin(), this->sharings.end(), [&](const auto &sharing) { return sharing->finalizeProperties(context, errcodeRet); });
}

void SharingFactory::clearSharingBuilders() {
    for (auto &builder : sharingContextBuilder) {
        delete builder;
        builder = nullptr;
    }
}

void SharingFactory::verifyExtensionSupport(DriverInfo *driverInfo) const {
    forEachBuilder([driverInfo](SharingBuilderFactory &builder) { builder.setExtensionEnabled(driverInfo); });
}

SharingFactory sharingFactory;

} // namespace LEO
} // namespace NEO
