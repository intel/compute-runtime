/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/debug_helpers.h"

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

template <size_t onStackCapacity>
struct StackVecSize {
    static constexpr size_t max32 = std::numeric_limits<uint32_t>::max();
    static constexpr size_t max16 = std::numeric_limits<uint16_t>::max();
    static constexpr size_t max8 = std::numeric_limits<uint8_t>::max();

    using SizeT = std::conditional_t<(onStackCapacity < max8), uint8_t,
                                     std::conditional_t<(onStackCapacity < max16), uint16_t,
                                                        std::conditional_t<(onStackCapacity < max32), uint32_t, size_t>>>;
};

template <typename DataType, size_t onStackCapacity,
          typename StackSizeT = typename StackVecSize<onStackCapacity>::SizeT>
class StackVec { // NOLINT(clang-analyzer-optin.performance.Padding)
  public:
    using value_type = DataType; // NOLINT(readability-identifier-naming)
    using SizeT = StackSizeT;
    using iterator = DataType *;                                          // NOLINT(readability-identifier-naming)
    using const_iterator = const DataType *;                              // NOLINT(readability-identifier-naming)
    using reverse_iterator = std::reverse_iterator<iterator>;             // NOLINT(readability-identifier-naming)
    using const_reverse_iterator = std::reverse_iterator<const_iterator>; // NOLINT(readability-identifier-naming)

    static constexpr SizeT onStackCaps = onStackCapacity;

    StackVec() {}

    template <typename ItType>
    StackVec(ItType beginIt, ItType endIt) {
        this->assignToEmpty(beginIt, endIt);
    }

    StackVec(const StackVec &rhs)
        : StackVec(rhs.begin(), rhs.end()) {
    }

    explicit StackVec(size_t initialSize) {
        this->resize(initialSize);
    }

    StackVec(std::initializer_list<DataType> init)
        : StackVec(init.begin(), init.end()) {
    }

    StackVec &operator=(const StackVec &rhs) {
        if (this == &rhs) {
            return *this;
        }
        this->clear();
        this->assignToEmpty(rhs.begin(), rhs.end());
        return *this;
    }

    StackVec(StackVec &&rhs) noexcept {
        if (rhs.usesDynamicMem()) {
            this->takeDynamicMem(rhs);
            return;
        }
        std::uninitialized_move(rhs.stackData(), rhs.stackEnd(), this->stackData());
        this->setStackSize(rhs.size());
        rhs.clear();
    }

    StackVec &operator=(StackVec &&rhs) noexcept {
        if (this == &rhs) {
            return *this;
        }
        this->clear();

        if (rhs.usesDynamicMem()) {
            this->takeDynamicMem(rhs);
            return *this;
        }

        if (this->usesDynamicMem()) {
            this->dynamicMem->assign(std::make_move_iterator(rhs.begin()), std::make_move_iterator(rhs.end()));
            this->syncWithDynamicMem();
        } else {
            std::uninitialized_move(rhs.stackData(), rhs.stackEnd(), this->stackData());
            this->setStackSize(rhs.size());
        }
        rhs.clear();
        return *this;
    }

    ~StackVec() {
        if (this->usesDynamicMem()) {
            std::destroy_at(&this->dynamicMem);
            return;
        }
        std::destroy(this->stackData(), this->stackEnd());
    }

    template <typename T>
    constexpr iterator insert(const_iterator pos, T &&value) {
        const auto offset = pos - this->begin();
        this->push_back(std::forward<T>(value));
        std::rotate(this->begin() + offset, this->end() - 1, this->end());
        return this->begin() + offset;
    }

    template <typename RhsT>
    void swap(RhsT &rhs) {
        if (this->usesDynamicMem() && rhs.usesDynamicMem()) {
            this->dynamicMem.swap(rhs.dynamicMem);
            this->syncWithDynamicMem();
            rhs.syncWithDynamicMem();
            return;
        }
        const size_t smallerSize = std::min(this->size(), rhs.size());
        std::swap_ranges(this->begin(), this->begin() + smallerSize, rhs.begin());
        if (this->size() == smallerSize) {
            for (size_t i = smallerSize; i < rhs.size(); ++i) {
                this->push_back(std::move(rhs[i]));
            }
            rhs.resize(smallerSize);
        } else {
            for (size_t i = smallerSize; i < this->size(); ++i) {
                rhs.push_back(std::move((*this)[i]));
            }
            this->resize(smallerSize);
        }
    }

    size_t size() const {
        return this->elements.size();
    }

    bool empty() const {
        return this->elements.empty();
    }

    size_t capacity() const {
        if (this->usesDynamicMem()) {
            return this->dynamicMem->capacity();
        }
        return onStackCapacity;
    }

    void reserve(size_t newCapacity) {
        if (newCapacity > onStackCaps) {
            this->ensureDynamicMem();
            this->dynamicMem->reserve(newCapacity);
            this->syncWithDynamicMem();
        }
    }

    void clear() {
        if (this->usesDynamicMem()) {
            this->dynamicMem->clear();
            this->syncWithDynamicMem();
            return;
        }
        std::destroy(this->stackData(), this->stackEnd());
        this->setStackSize(0);
    }

    void push_back(const DataType &v) { // NOLINT(readability-identifier-naming)
        this->pushBackImpl(v);
    }

    void push_back(DataType &&v) { // NOLINT(readability-identifier-naming)
        this->pushBackImpl(std::move(v));
    }

    void pop_back() { // NOLINT(readability-identifier-naming)
        if (this->usesDynamicMem()) {
            this->dynamicMem->pop_back();
            this->syncWithDynamicMem();
            return;
        }

        UNRECOVERABLE_IF(this->empty());

        std::destroy_at(&this->back());
        this->setStackSize(this->size() - 1);
    }

    DataType &back() {
        return *(this->end() - 1);
    }

    const DataType &back() const {
        return *(this->end() - 1);
    }

    DataType &operator[](std::size_t idx) {
        return this->data()[idx];
    }

    const DataType &operator[](std::size_t idx) const {
        return this->data()[idx];
    }

    DataType &at(std::size_t idx) { return (*this)[idx]; }

    const DataType &at(std::size_t idx) const { return (*this)[idx]; }

    iterator begin() {
        return this->data();
    }

    const_iterator begin() const {
        return this->data();
    }

    iterator end() {
        return this->data() + this->size();
    }

    const_iterator end() const {
        return this->data() + this->size();
    }

    reverse_iterator rbegin() {
        return reverse_iterator(this->end());
    }

    const_reverse_iterator crbegin() const {
        return const_reverse_iterator(this->end());
    }

    reverse_iterator rend() {
        return reverse_iterator(this->begin());
    }

    const_reverse_iterator crend() const {
        return const_reverse_iterator(this->begin());
    }

    void resize(size_t newSize) {
        this->resizeImpl(newSize);
    }

    void resize(size_t newSize, const DataType &value) {
        const DataType valueCopy(value);
        this->resizeImpl(newSize, valueCopy);
    }

    bool usesDynamicMem() const {
        return this->data() != this->stackData();
    }

    DataType *data() {
        return this->elements.data();
    }

    const DataType *data() const {
        return this->elements.data();
    }

  private:
    template <typename RhsDataType, size_t rhsOnStackCapacity, typename RhsStackSizeT>
    friend class StackVec;

    template <typename ItType>
    void assignToEmpty(ItType beginIt, ItType endIt) {
        if (this->usesDynamicMem()) {
            this->dynamicMem->assign(beginIt, endIt);
            this->syncWithDynamicMem();
            return;
        }
        const size_t count = endIt - beginIt;
        if (count > onStackCapacity) {
            std::construct_at(&this->dynamicMem, std::make_unique<std::vector<DataType>>(beginIt, endIt));
            this->syncWithDynamicMem();
            return;
        }
        std::uninitialized_copy(beginIt, endIt, this->stackData());
        this->setStackSize(count);
    }

    template <typename T>
    void pushBackImpl(T &&v) {
        if (this->usesDynamicMem()) {
            this->dynamicMem->push_back(std::forward<T>(v));
            this->syncWithDynamicMem();
            return;
        }

        if (this->size() < onStackCaps) {
            std::construct_at(this->stackData() + this->size(), std::forward<T>(v));
            this->setStackSize(this->size() + 1);
            return;
        }

        DataType value(std::forward<T>(v));
        this->ensureDynamicMem();
        this->dynamicMem->push_back(std::move(value));
        this->syncWithDynamicMem();
    }

    template <typename... OptValueT>
    void resizeImpl(size_t newSize, OptValueT &&...optValue) {
        constexpr bool nonDefaultInitializer = sizeof...(OptValueT) > 0;
        static_assert(!nonDefaultInitializer || std::is_copy_constructible<DataType>(), "Stackvec cannot resize with value if DataType is not copy-constructible!");

        if (newSize > onStackCaps) {
            this->ensureDynamicMem();
        }

        if (this->usesDynamicMem()) {
            this->dynamicMem->resize(newSize, std::forward<OptValueT>(optValue)...);
            this->syncWithDynamicMem();
            return;
        }

        if (newSize <= this->size()) {
            std::destroy(this->stackData() + newSize, this->stackEnd());
        } else if constexpr (nonDefaultInitializer) {
            std::uninitialized_fill(this->stackEnd(), this->stackData() + newSize, optValue...);
        } else {
            std::uninitialized_value_construct(this->stackEnd(), this->stackData() + newSize);
        }
        this->setStackSize(newSize);
    }

    void ensureDynamicMem() {
        if (this->usesDynamicMem()) {
            return;
        }
        auto heapMem = std::make_unique<std::vector<DataType>>();
        heapMem->reserve(this->size());
        for (auto it = this->stackData(); it != this->stackEnd(); ++it) {
            heapMem->push_back(std::move(*it));
        }
        std::destroy(this->stackData(), this->stackEnd());
        std::construct_at(&this->dynamicMem, std::move(heapMem));
        this->syncWithDynamicMem();
    }

    void takeDynamicMem(StackVec &rhs) {
        if (this->usesDynamicMem()) {
            this->dynamicMem = std::move(rhs.dynamicMem);
        } else {
            std::construct_at(&this->dynamicMem, std::move(rhs.dynamicMem));
        }
        this->syncWithDynamicMem();
        std::destroy_at(&rhs.dynamicMem);
        rhs.setStackSize(0);
    }

    void syncWithDynamicMem() {
        this->elements = std::span<DataType>(this->dynamicMem->data(), this->dynamicMem->size());
    }

    void setStackSize(size_t newSize) {
        this->elements = std::span<DataType>(this->stackData(), newSize);
    }

    DataType *stackData() {
        return this->onStackMem;
    }

    const DataType *stackData() const {
        return this->onStackMem;
    }

    DataType *stackEnd() {
        return this->stackData() + std::min<size_t>(this->size(), onStackCaps);
    }

    std::span<DataType> elements{this->stackData(), 0};
    union {
        alignas(alignof(DataType)) DataType onStackMem[onStackCaps];
        std::unique_ptr<std::vector<DataType>> dynamicMem{};
    };
};

namespace {
static_assert(sizeof(StackVec<char, 1U>::SizeT) == 1u, "");
static_assert(sizeof(StackVec<char, 7U>) <= 24u, "");
static_assert(sizeof(StackVec<uint32_t, 3U>) <= 32u, "");
} // namespace

template <typename T, size_t lhsStackCaps, size_t rhsStackCaps>
bool operator==(const StackVec<T, lhsStackCaps> &lhs,
                const StackVec<T, rhsStackCaps> &rhs) {
    return std::equal(lhs.begin(), lhs.end(), rhs.begin(), rhs.end());
}

constexpr size_t maxRootDeviceIndices = 16;
class RootDeviceIndicesContainer : protected StackVec<uint32_t, maxRootDeviceIndices> {
  public:
    using StackVec<uint32_t, maxRootDeviceIndices>::StackVec;
    using StackVec<uint32_t, maxRootDeviceIndices>::at;
    using StackVec<uint32_t, maxRootDeviceIndices>::begin;
    using StackVec<uint32_t, maxRootDeviceIndices>::end;
    using StackVec<uint32_t, maxRootDeviceIndices>::size;
    using StackVec<uint32_t, maxRootDeviceIndices>::operator[];

    inline void pushUnique(uint32_t rootDeviceIndex) {
        if (indexPresent.size() <= rootDeviceIndex) {
            indexPresent.resize(rootDeviceIndex + 1);
        }
        if (!indexPresent[rootDeviceIndex]) {
            push_back(rootDeviceIndex);
            indexPresent[rootDeviceIndex] = 1;
        }
    }

  protected:
    StackVec<int8_t, maxRootDeviceIndices> indexPresent;
};
using RootDeviceIndicesMap = StackVec<std::tuple<uint32_t, uint32_t>, maxRootDeviceIndices>;

template <typename DataType, size_t onStackCapacity,
          typename StackSizeT = typename StackVecSize<onStackCapacity>::SizeT>
class ConstrainedStackVec : public StackVec<DataType, onStackCapacity, StackSizeT> {
  public:
    template <std::same_as<DataType>... Args>
    ConstrainedStackVec(Args &&...args) : StackVec<DataType, onStackCapacity, StackSizeT>({std::forward<Args>(args)...}) {
        static_assert(sizeof...(Args) <= onStackCapacity, "Initializer size exceeds ConstrainedStackVec capacity");
    }
};
