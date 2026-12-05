/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <optional>
#include <type_traits>
#include <vector>

namespace NEO {
namespace LEO {

template <typename ReturnType, typename PropertyType>
std::optional<ReturnType> findProperty(const PropertyType *properties, std::type_identity_t<PropertyType> propertyName) {
    if (properties == nullptr) {
        return std::nullopt;
    }
    for (; *properties != 0; properties += 2) {
        if (*properties == propertyName) {
            return static_cast<ReturnType>(properties[1]);
        }
    }
    return std::nullopt;
}

template <typename ReturnType, typename PropertyType>
ReturnType getPropertyOrZero(const PropertyType *properties, std::type_identity_t<PropertyType> propertyName) {
    return findProperty<ReturnType>(properties, propertyName).value_or(ReturnType{});
}

template <typename PropertyType>
std::vector<PropertyType> copyPropertyList(const PropertyType *properties) {
    if (properties == nullptr) {
        return {};
    }
    auto propertiesEnd = properties;
    while (*propertiesEnd != 0) {
        propertiesEnd += 2;
    }
    return {properties, propertiesEnd + 1};
}

} // namespace LEO
} // namespace NEO
