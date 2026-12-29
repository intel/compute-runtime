/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/utilities/stackvec.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <span>
#include <vector>

namespace NEO {
namespace LEO {

template <typename PropertyType, bool (*isListProperty)(PropertyType) = nullptr>
class PropertyList {
  public:
    struct Entry {
        PropertyType name;
        std::span<const PropertyType> values;

        PropertyType value() const { return this->values[0]; }
    };

    explicit PropertyList(const PropertyType *properties) {
        if (properties == nullptr) {
            return;
        }
        auto position = properties;
        while (*position != 0) {
            const auto valuesBegin = position + 1;
            const auto valuesEnd = isList(*position) ? std::ranges::find(valuesBegin, std::unreachable_sentinel, PropertyType{0}) : valuesBegin + 1;
            this->entries.push_back({*position, {valuesBegin, valuesEnd}});
            position = isList(*position) ? valuesEnd + 1 : valuesEnd;
        }
        this->propertiesWithTerminator = {properties, position + 1};
    }

    auto begin() const { return this->entries.begin(); }
    auto end() const { return this->entries.end(); }

    template <typename ValueType>
    std::optional<ValueType> find(PropertyType name) const {
        const auto entry = std::ranges::find(*this, name, &Entry::name);
        if (entry == this->end()) {
            return std::nullopt;
        }
        return static_cast<ValueType>(entry->value());
    }

    template <typename ValueType>
    ValueType getOrZero(PropertyType name) const {
        return this->find<ValueType>(name).value_or(ValueType{});
    }

    template <typename ValueType>
    std::optional<std::vector<ValueType>> findValues(PropertyType name) const {
        std::optional<std::vector<ValueType>> values{};
        for (const auto &[entryName, entryValues] : *this) {
            if (entryName == name) {
                auto &collected = values ? *values : values.emplace();
                std::ranges::transform(entryValues, std::back_inserter(collected), [](PropertyType value) { return static_cast<ValueType>(value); });
            }
        }
        return values;
    }

    size_t count(PropertyType name) const {
        return static_cast<size_t>(std::ranges::count(*this, name, &Entry::name));
    }

    std::vector<PropertyType> copy() const {
        return {this->propertiesWithTerminator.begin(), this->propertiesWithTerminator.end()};
    }

  protected:
    static bool isList(PropertyType name) {
        if constexpr (isListProperty == nullptr) {
            return false;
        } else {
            return isListProperty(name);
        }
    }

    StackVec<Entry, 8> entries;
    std::span<const PropertyType> propertiesWithTerminator;
};

} // namespace LEO
} // namespace NEO
