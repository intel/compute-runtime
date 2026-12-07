/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/hw_mapper.h"
#include "shared/test/common/test_macros/hw_test_base.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/common/test_macros/test_matcher_registry.h"

#include "gtest/gtest.h"
#include "hw_cmds.h"
#include "neo_igfxfmid.h"
#include "per_product_test_selector.h"
#include "test_mode.h"

#include <array>
#include <utility>

// Macros to provide template based testing.
// Test can use FamilyType in the test -- the GfxFamily of the tested product, e.g. Xe3pCoreFamily
#define HWTEST_TEST_(test_suite_name, test_name, parent_class, parent_id, SetUpT_name, TearDownT_name)                                      \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                      \
                                                                                                                                            \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                 \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public parent_class {                                                        \
                                                                                                                                            \
      public:                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        () {}                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                              \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                   \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete; \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;      \
                                                                                                                                            \
      private:                                                                                                                              \
        template <typename FamilyType>                                                                                                      \
        void testBodyHw();                                                                                                                  \
        template <typename T>                                                                                                               \
        void emptyFcn() {}                                                                                                                  \
        void SetUp() override {                                                                                                             \
            parent_class::SetUp();                                                                                                          \
            FAMILY_SELECTOR(::renderCoreFamily, SetUpT_name);                                                                               \
        }                                                                                                                                   \
        void TearDown() override {                                                                                                          \
            FAMILY_SELECTOR(::renderCoreFamily, TearDownT_name)                                                                             \
            parent_class::TearDown();                                                                                                       \
        }                                                                                                                                   \
                                                                                                                                            \
        void TestBody() override {                                                                                                          \
            FAMILY_SELECTOR(::renderCoreFamily, testBodyHw)                                                                                 \
        }                                                                                                                                   \
        static ::testing::TestInfo *const test_info_;                                                                                       \
    };                                                                                                                                      \
                                                                                                                                            \
    ::testing::TestInfo *const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::test_info_ =                                             \
        ::testing::internal::MakeAndRegisterTestInfo(                                                                                       \
            #test_suite_name, #test_name, nullptr, nullptr,                                                                                 \
            ::testing::internal::CodeLocation(__FILE__, __LINE__), (parent_id),                                                             \
            ::testing::internal::SuiteApiResolver<                                                                                          \
                parent_class>::GetSetUpCaseOrSuite(__FILE__, __LINE__),                                                                     \
            ::testing::internal::SuiteApiResolver<                                                                                          \
                parent_class>::GetTearDownCaseOrSuite(__FILE__, __LINE__),                                                                  \
            new ::testing::internal::TestFactoryImpl<GTEST_TEST_CLASS_NAME_(                                                                \
                test_suite_name, test_name)>);                                                                                              \
    template <typename FamilyType>                                                                                                          \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::testBodyHw()

#define HWTEST_F(test_fixture, test_name)               \
    HWTEST_TEST_(test_fixture, test_name, test_fixture, \
                 ::testing::internal::GetTypeId<test_fixture>(), emptyFcn, emptyFcn)

// Macros to provide template based testing, instantiated once per matched product.
// Test can use productFamily and FamilyType in the test.
// Use only when the test needs productFamily as a compile-time constant, otherwise use HWTEST2_*.
#define HWTEST2_PRODUCT_TEST_(test_suite_name, test_name, parent_class, parent_id, test_matcher)                                            \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                      \
                                                                                                                                            \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                 \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public parent_class {                                                        \
                                                                                                                                            \
      public:                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        () {}                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                              \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                   \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete; \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;      \
                                                                                                                                            \
      private:                                                                                                                              \
        using MatcherType = test_matcher;                                                                                                   \
                                                                                                                                            \
        template <PRODUCT_FAMILY productFamily, typename FamilyType>                                                                        \
        void matchBody();                                                                                                                   \
                                                                                                                                            \
        template <unsigned int matcherOrdinal>                                                                                              \
        void checkForMatch(PRODUCT_FAMILY matchProduct);                                                                                    \
                                                                                                                                            \
        void SetUp() override;                                                                                                              \
        void TearDown() override;                                                                                                           \
        void TestBody() override;                                                                                                           \
                                                                                                                                            \
        static ::testing::TestInfo *const test_info_;                                                                                       \
    };                                                                                                                                      \
                                                                                                                                            \
    ::testing::TestInfo *const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::test_info_ =                                             \
        ::testing::internal::MakeAndRegisterTestInfo(                                                                                       \
            #test_suite_name, #test_name, nullptr, nullptr,                                                                                 \
            ::testing::internal::CodeLocation(__FILE__, __LINE__), (parent_id),                                                             \
            ::testing::internal::SuiteApiResolver<parent_class>::GetSetUpCaseOrSuite(__FILE__, __LINE__),                                   \
            ::testing::internal::SuiteApiResolver<parent_class>::GetTearDownCaseOrSuite(__FILE__, __LINE__),                                \
            new ::testing::internal::TestFactoryImpl<GTEST_TEST_CLASS_NAME_(test_suite_name,                                                \
                                                                            test_name)>);                                                   \
    static const bool test_suite_name##test_name##_matcherRegistered_ =                                                                     \
        (NEO::TestMatcherRegistry::registerMatcher(                                                                                         \
             #test_suite_name #test_name,                                                                                                   \
             &checkProductMatch<test_matcher, supportedProductFamilies.size() - 1u>),                                                       \
         true);                                                                                                                             \
                                                                                                                                            \
    template <unsigned int matcherOrdinal>                                                                                                  \
    void GTEST_TEST_CLASS_NAME_(test_suite_name,                                                                                            \
                                test_name)::checkForMatch(PRODUCT_FAMILY matchProduct) {                                                    \
        constexpr PRODUCT_FAMILY productFamily = supportedProductFamilies[matcherOrdinal];                                                  \
                                                                                                                                            \
        if (matchProduct == productFamily) {                                                                                                \
            if constexpr (MatcherType::isMatched<productFamily>()) {                                                                        \
                using FamilyType = typename NEO::HwMapper<productFamily>::GfxFamily;                                                        \
                matchBody<productFamily, FamilyType>();                                                                                     \
            }                                                                                                                               \
        } else if constexpr (matcherOrdinal > 0) {                                                                                          \
            checkForMatch<matcherOrdinal - 1u>(matchProduct);                                                                               \
        }                                                                                                                                   \
    }                                                                                                                                       \
                                                                                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::SetUp() {                                                                      \
        parent_class::SetUp();                                                                                                              \
    }                                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TearDown() {                                                                   \
        parent_class::TearDown();                                                                                                           \
    }                                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TestBody() {                                                                   \
        checkForMatch<supportedProductFamilies.size() - 1u>(::productFamily);                                                               \
    }                                                                                                                                       \
                                                                                                                                            \
    template <PRODUCT_FAMILY productFamily, typename FamilyType>                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::matchBody()

// Compared to HWTEST2_PRODUCT_TEST_ allows setup and teardown to be called with the FamilyType template
#define HWTEST2_PRODUCT_TEMPLATED_(test_suite_name, test_name, parent_class, parent_id, test_matcher, SetUpT_name, TearDownT_name)          \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                      \
                                                                                                                                            \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                 \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public parent_class {                                                        \
                                                                                                                                            \
      public:                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        () {}                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                              \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                   \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete; \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;      \
                                                                                                                                            \
      private:                                                                                                                              \
        using MatcherType = test_matcher;                                                                                                   \
                                                                                                                                            \
        template <PRODUCT_FAMILY productFamily, typename FamilyType>                                                                        \
        void matchBody();                                                                                                                   \
                                                                                                                                            \
        template <unsigned int matcherOrdinal>                                                                                              \
        void checkForMatch(PRODUCT_FAMILY matchProduct);                                                                                    \
                                                                                                                                            \
        void SetUp() override;                                                                                                              \
        void TearDown() override;                                                                                                           \
        void TestBody() override;                                                                                                           \
                                                                                                                                            \
        static ::testing::TestInfo *const test_info_;                                                                                       \
    };                                                                                                                                      \
                                                                                                                                            \
    ::testing::TestInfo *const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::test_info_ =                                             \
        ::testing::internal::MakeAndRegisterTestInfo(                                                                                       \
            #test_suite_name, #test_name, nullptr, nullptr,                                                                                 \
            ::testing::internal::CodeLocation(__FILE__, __LINE__), (parent_id),                                                             \
            ::testing::internal::SuiteApiResolver<parent_class>::GetSetUpCaseOrSuite(__FILE__, __LINE__),                                   \
            ::testing::internal::SuiteApiResolver<parent_class>::GetTearDownCaseOrSuite(__FILE__, __LINE__),                                \
            new ::testing::internal::TestFactoryImpl<GTEST_TEST_CLASS_NAME_(test_suite_name,                                                \
                                                                            test_name)>);                                                   \
    static const bool test_suite_name##test_name##_matcherRegistered_ =                                                                     \
        (NEO::TestMatcherRegistry::registerMatcher(                                                                                         \
             #test_suite_name #test_name,                                                                                                   \
             &checkProductMatch<test_matcher, supportedProductFamilies.size() - 1u>),                                                       \
         true);                                                                                                                             \
                                                                                                                                            \
    template <unsigned int matcherOrdinal>                                                                                                  \
    void GTEST_TEST_CLASS_NAME_(test_suite_name,                                                                                            \
                                test_name)::checkForMatch(PRODUCT_FAMILY matchProduct) {                                                    \
        constexpr PRODUCT_FAMILY productFamily = supportedProductFamilies[matcherOrdinal];                                                  \
                                                                                                                                            \
        if (matchProduct == productFamily) {                                                                                                \
            if constexpr (MatcherType::isMatched<productFamily>()) {                                                                        \
                using FamilyType = typename NEO::HwMapper<productFamily>::GfxFamily;                                                        \
                matchBody<productFamily, FamilyType>();                                                                                     \
            }                                                                                                                               \
        } else if constexpr (matcherOrdinal > 0) {                                                                                          \
            checkForMatch<matcherOrdinal - 1u>(matchProduct);                                                                               \
        }                                                                                                                                   \
    }                                                                                                                                       \
                                                                                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::SetUp() {                                                                      \
        parent_class::SetUp();                                                                                                              \
        FAMILY_SELECTOR(::renderCoreFamily, SetUpT_name)                                                                                    \
    }                                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TearDown() {                                                                   \
        FAMILY_SELECTOR(::renderCoreFamily, TearDownT_name)                                                                                 \
        parent_class::TearDown();                                                                                                           \
    }                                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TestBody() {                                                                   \
        checkForMatch<supportedProductFamilies.size() - 1u>(::productFamily);                                                               \
    }                                                                                                                                       \
                                                                                                                                            \
    template <PRODUCT_FAMILY productFamily, typename FamilyType>                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::matchBody()

// Macros to provide template based testing, instantiated once per gfx core.
// Test body is compiled for a gfx core only when at least one tested product of that core matches test_matcher
// and it runs only on products matching test_matcher. Test can use FamilyType in the test.
#define HWTEST2_TEST_(test_suite_name, test_name, parent_class, parent_id, test_matcher)                                                    \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                      \
                                                                                                                                            \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                 \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public parent_class {                                                        \
                                                                                                                                            \
      public:                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        () {}                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                              \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                   \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete; \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;      \
                                                                                                                                            \
      private:                                                                                                                              \
        using MatcherType = test_matcher;                                                                                                   \
                                                                                                                                            \
        template <typename FamilyType>                                                                                                      \
        void matchBody();                                                                                                                   \
                                                                                                                                            \
        template <typename FamilyType>                                                                                                      \
        void runIfMatched() {                                                                                                               \
            if constexpr (isAnyProductOfGfxCoreMatched<MatcherType, FamilyType::gfxCoreFamily>()) {                                         \
                matchBody<FamilyType>();                                                                                                    \
            }                                                                                                                               \
        }                                                                                                                                   \
                                                                                                                                            \
        void SetUp() override;                                                                                                              \
        void TearDown() override;                                                                                                           \
        void TestBody() override;                                                                                                           \
                                                                                                                                            \
        static ::testing::TestInfo *const test_info_;                                                                                       \
    };                                                                                                                                      \
                                                                                                                                            \
    ::testing::TestInfo *const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::test_info_ =                                             \
        ::testing::internal::MakeAndRegisterTestInfo(                                                                                       \
            #test_suite_name, #test_name, nullptr, nullptr,                                                                                 \
            ::testing::internal::CodeLocation(__FILE__, __LINE__), (parent_id),                                                             \
            ::testing::internal::SuiteApiResolver<parent_class>::GetSetUpCaseOrSuite(__FILE__, __LINE__),                                   \
            ::testing::internal::SuiteApiResolver<parent_class>::GetTearDownCaseOrSuite(__FILE__, __LINE__),                                \
            new ::testing::internal::TestFactoryImpl<GTEST_TEST_CLASS_NAME_(test_suite_name,                                                \
                                                                            test_name)>);                                                   \
    static const bool test_suite_name##test_name##_matcherRegistered_ =                                                                     \
        (NEO::TestMatcherRegistry::registerMatcher(                                                                                         \
             #test_suite_name #test_name,                                                                                                   \
             &checkProductMatch<test_matcher, supportedProductFamilies.size() - 1u>),                                                       \
         true);                                                                                                                             \
                                                                                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::SetUp() {                                                                      \
        parent_class::SetUp();                                                                                                              \
    }                                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TearDown() {                                                                   \
        parent_class::TearDown();                                                                                                           \
    }                                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TestBody() {                                                                   \
        if (checkProductMatch<test_matcher, supportedProductFamilies.size() - 1u>(::productFamily)) {                                       \
            FAMILY_SELECTOR(::renderCoreFamily, runIfMatched)                                                                               \
        }                                                                                                                                   \
    }                                                                                                                                       \
                                                                                                                                            \
    template <typename FamilyType>                                                                                                          \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::matchBody()

// Compared to HWTEST2_TEST_ allows setup and teardown to be called with the FamilyType template
#define HWTEST2_TEMPLATED_(test_suite_name, test_name, parent_class, parent_id, test_matcher, SetUpT_name, TearDownT_name)                  \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                      \
                                                                                                                                            \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                 \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public parent_class {                                                        \
                                                                                                                                            \
      public:                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        () {}                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                              \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                   \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete; \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;      \
                                                                                                                                            \
      private:                                                                                                                              \
        using MatcherType = test_matcher;                                                                                                   \
                                                                                                                                            \
        template <typename FamilyType>                                                                                                      \
        void matchBody();                                                                                                                   \
                                                                                                                                            \
        template <typename FamilyType>                                                                                                      \
        void runIfMatched() {                                                                                                               \
            if constexpr (isAnyProductOfGfxCoreMatched<MatcherType, FamilyType::gfxCoreFamily>()) {                                         \
                matchBody<FamilyType>();                                                                                                    \
            }                                                                                                                               \
        }                                                                                                                                   \
                                                                                                                                            \
        void SetUp() override;                                                                                                              \
        void TearDown() override;                                                                                                           \
        void TestBody() override;                                                                                                           \
                                                                                                                                            \
        static ::testing::TestInfo *const test_info_;                                                                                       \
    };                                                                                                                                      \
                                                                                                                                            \
    ::testing::TestInfo *const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::test_info_ =                                             \
        ::testing::internal::MakeAndRegisterTestInfo(                                                                                       \
            #test_suite_name, #test_name, nullptr, nullptr,                                                                                 \
            ::testing::internal::CodeLocation(__FILE__, __LINE__), (parent_id),                                                             \
            ::testing::internal::SuiteApiResolver<parent_class>::GetSetUpCaseOrSuite(__FILE__, __LINE__),                                   \
            ::testing::internal::SuiteApiResolver<parent_class>::GetTearDownCaseOrSuite(__FILE__, __LINE__),                                \
            new ::testing::internal::TestFactoryImpl<GTEST_TEST_CLASS_NAME_(test_suite_name,                                                \
                                                                            test_name)>);                                                   \
    static const bool test_suite_name##test_name##_matcherRegistered_ =                                                                     \
        (NEO::TestMatcherRegistry::registerMatcher(                                                                                         \
             #test_suite_name #test_name,                                                                                                   \
             &checkProductMatch<test_matcher, supportedProductFamilies.size() - 1u>),                                                       \
         true);                                                                                                                             \
                                                                                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::SetUp() {                                                                      \
        parent_class::SetUp();                                                                                                              \
        FAMILY_SELECTOR(::renderCoreFamily, SetUpT_name)                                                                                    \
    }                                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TearDown() {                                                                   \
        FAMILY_SELECTOR(::renderCoreFamily, TearDownT_name)                                                                                 \
        parent_class::TearDown();                                                                                                           \
    }                                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TestBody() {                                                                   \
        if (checkProductMatch<test_matcher, supportedProductFamilies.size() - 1u>(::productFamily)) {                                       \
            FAMILY_SELECTOR(::renderCoreFamily, runIfMatched)                                                                               \
        }                                                                                                                                   \
    }                                                                                                                                       \
                                                                                                                                            \
    template <typename FamilyType>                                                                                                          \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::matchBody()

#define HWTEST2_F(test_fixture, test_name, test_matcher)                  \
    HWTEST2_TEST_(test_fixture, test_name##_##test_matcher, test_fixture, \
                  ::testing::internal::GetTypeId<test_fixture>(), test_matcher)

#define HWTEST2_PRODUCT_F(test_fixture, test_name, test_matcher)                  \
    HWTEST2_PRODUCT_TEST_(test_fixture, test_name##_##test_matcher, test_fixture, \
                          ::testing::internal::GetTypeId<test_fixture>(), test_matcher)

#define HWTEST_TEMPLATED_F(test_fixture, test_name)     \
    HWTEST_TEST_(test_fixture, test_name, test_fixture, \
                 ::testing::internal::GetTypeId<test_fixture>(), setUpT, tearDownT)

#define HWTEST2_TEMPLATED_F(test_fixture, test_name, test_matcher)             \
    HWTEST2_TEMPLATED_(test_fixture, test_name##_##test_matcher, test_fixture, \
                       ::testing::internal::GetTypeId<test_fixture>(), test_matcher, setUpT, tearDownT)

#define HWTEST2_PRODUCT_TEMPLATED_F(test_fixture, test_name, test_matcher)             \
    HWTEST2_PRODUCT_TEMPLATED_(test_fixture, test_name##_##test_matcher, test_fixture, \
                               ::testing::internal::GetTypeId<test_fixture>(), test_matcher, setUpT, tearDownT)

// Macros to provide template based testing.
// Test can use FamilyType in the test -- the GfxFamily of the tested product, e.g. Xe3pCoreFamily
#define HWCMDTEST_TEST_(cmdset_gen_base, test_suite_name, test_name, parent_class, parent_id)                                               \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                      \
                                                                                                                                            \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                 \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public parent_class {                                                        \
      public:                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        () {}                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                              \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                   \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete; \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;      \
                                                                                                                                            \
      private:                                                                                                                              \
        template <typename FamilyType>                                                                                                      \
        void testBodyHw();                                                                                                                  \
                                                                                                                                            \
        template <typename FamilyType, bool ShouldBeTested = FamilyType::supportsCmdSet(cmdset_gen_base)>                                   \
            requires(ShouldBeTested)                                                                                                        \
        void runCmdTestHwIfSupported() {                                                                                                    \
            testBodyHw<FamilyType>();                                                                                                       \
        }                                                                                                                                   \
                                                                                                                                            \
        template <typename FamilyType, bool ShouldBeTested = FamilyType::supportsCmdSet(cmdset_gen_base)>                                   \
            requires(false == ShouldBeTested)                                                                                               \
        void runCmdTestHwIfSupported() {                                                                                                    \
            /* do nothing */                                                                                                                \
        }                                                                                                                                   \
                                                                                                                                            \
        void TestBody() override {                                                                                                          \
            FAMILY_SELECTOR(::renderCoreFamily, runCmdTestHwIfSupported)                                                                    \
        }                                                                                                                                   \
        void SetUp() override {                                                                                                             \
            CALL_IF_SUPPORTED(cmdset_gen_base, parent_class::SetUp());                                                                      \
        }                                                                                                                                   \
        void TearDown() override {                                                                                                          \
            CALL_IF_SUPPORTED(cmdset_gen_base, parent_class::TearDown());                                                                   \
        }                                                                                                                                   \
        static ::testing::TestInfo *const test_info_;                                                                                       \
    };                                                                                                                                      \
                                                                                                                                            \
    ::testing::TestInfo *const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::test_info_ =                                             \
        ::testing::internal::MakeAndRegisterTestInfo(                                                                                       \
            #test_suite_name, #test_name, nullptr, nullptr,                                                                                 \
            ::testing::internal::CodeLocation(__FILE__, __LINE__), (parent_id),                                                             \
            ::testing::internal::SuiteApiResolver<                                                                                          \
                parent_class>::GetSetUpCaseOrSuite(__FILE__, __LINE__),                                                                     \
            ::testing::internal::SuiteApiResolver<                                                                                          \
                parent_class>::GetTearDownCaseOrSuite(__FILE__, __LINE__),                                                                  \
            new ::testing::internal::TestFactoryImpl<GTEST_TEST_CLASS_NAME_(                                                                \
                test_suite_name, test_name)>);                                                                                              \
    template <typename FamilyType>                                                                                                          \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::testBodyHw()

// Compared to HWCMDTEST_TEST_ allows setup and teardown to be called with the FamilyType template
#define HWCMDTEST_TEMPLATED_(cmdset_gen_base, test_suite_name, test_name, parent_class, parent_id, SetUpT_name, TearDownT_name)             \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                      \
                                                                                                                                            \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                 \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public parent_class {                                                        \
      public:                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        () {}                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                              \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                   \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete; \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;      \
                                                                                                                                            \
      private:                                                                                                                              \
        template <typename FamilyType>                                                                                                      \
        void testBodyHw();                                                                                                                  \
                                                                                                                                            \
        template <typename FamilyType, bool ShouldBeTested = FamilyType::supportsCmdSet(cmdset_gen_base)>                                   \
            requires(ShouldBeTested)                                                                                                        \
        void runCmdTestHwIfSupported() {                                                                                                    \
            testBodyHw<FamilyType>();                                                                                                       \
        }                                                                                                                                   \
                                                                                                                                            \
        template <typename FamilyType, bool ShouldBeTested = FamilyType::supportsCmdSet(cmdset_gen_base)>                                   \
            requires(false == ShouldBeTested)                                                                                               \
        void runCmdTestHwIfSupported() {                                                                                                    \
            /* do nothing */                                                                                                                \
        }                                                                                                                                   \
                                                                                                                                            \
        void TestBody() override {                                                                                                          \
            FAMILY_SELECTOR(::renderCoreFamily, runCmdTestHwIfSupported)                                                                    \
        }                                                                                                                                   \
        void SetUp() override {                                                                                                             \
            CALL_IF_SUPPORTED(cmdset_gen_base, parent_class::SetUp());                                                                      \
            FAMILY_SELECTOR(::renderCoreFamily, SetUpT_name);                                                                               \
        }                                                                                                                                   \
        void TearDown() override {                                                                                                          \
            FAMILY_SELECTOR(::renderCoreFamily, TearDownT_name);                                                                            \
            CALL_IF_SUPPORTED(cmdset_gen_base, parent_class::TearDown());                                                                   \
        }                                                                                                                                   \
        static ::testing::TestInfo *const test_info_;                                                                                       \
    };                                                                                                                                      \
                                                                                                                                            \
    ::testing::TestInfo *const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::test_info_ =                                             \
        ::testing::internal::MakeAndRegisterTestInfo(                                                                                       \
            #test_suite_name, #test_name, nullptr, nullptr,                                                                                 \
            ::testing::internal::CodeLocation(__FILE__, __LINE__), (parent_id),                                                             \
            ::testing::internal::SuiteApiResolver<                                                                                          \
                parent_class>::GetSetUpCaseOrSuite(__FILE__, __LINE__),                                                                     \
            ::testing::internal::SuiteApiResolver<                                                                                          \
                parent_class>::GetTearDownCaseOrSuite(__FILE__, __LINE__),                                                                  \
            new ::testing::internal::TestFactoryImpl<GTEST_TEST_CLASS_NAME_(                                                                \
                test_suite_name, test_name)>);                                                                                              \
    template <typename FamilyType>                                                                                                          \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::testBodyHw()

#define HWCMDTEST_F(cmdset_gen_base, test_fixture, test_name)               \
    HWCMDTEST_TEST_(cmdset_gen_base, test_fixture, test_name, test_fixture, \
                    ::testing::internal::GetTypeId<test_fixture>())

#define HWCMDTEST_TEMPLATED_F(cmdset_gen_base, test_fixture, test_name)          \
    HWCMDTEST_TEMPLATED_(cmdset_gen_base, test_fixture, test_name, test_fixture, \
                         ::testing::internal::GetTypeId<test_fixture>(), setUpT, tearDownT)

// Equivalent Hw specific macro for permuted tests
// Test can use FamilyType in the test -- the GfxFamily of the tested product, e.g. Xe3pCoreFamily
#define HWTEST_P(test_suite_name, test_name)                                                                                                              \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                                    \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                               \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public test_suite_name {                                                                   \
      public:                                                                                                                                             \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        () {}                                                                                                                                             \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                                            \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                                 \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                    \
        template <typename FamilyType>                                                                                                                    \
        void testBodyHw();                                                                                                                                \
                                                                                                                                                          \
        void TestBody() override {                                                                                                                        \
            FAMILY_SELECTOR(::renderCoreFamily, testBodyHw)                                                                                               \
        }                                                                                                                                                 \
        void SetUp() override {                                                                                                                           \
            test_suite_name::SetUp();                                                                                                                     \
        }                                                                                                                                                 \
        void TearDown() override {                                                                                                                        \
            test_suite_name::TearDown();                                                                                                                  \
        }                                                                                                                                                 \
                                                                                                                                                          \
      private:                                                                                                                                            \
        static int AddToRegistry() {                                                                                                                      \
            ::testing::UnitTest::GetInstance()->parameterized_test_registry().GetTestCasePatternHolder<test_suite_name>(                                  \
                                                                                 #test_suite_name, ::testing::internal::CodeLocation(__FILE__, __LINE__)) \
                ->AddTestPattern(                                                                                                                         \
                    #test_suite_name,                                                                                                                     \
                    #test_name,                                                                                                                           \
                    new ::testing::internal::TestMetaFactory<                                                                                             \
                        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)>(),                                                                            \
                    ::testing::internal::CodeLocation(__FILE__, __LINE__));                                                                               \
            return 0;                                                                                                                                     \
        }                                                                                                                                                 \
        static int gtest_registering_dummy_;                                                                                                              \
    };                                                                                                                                                    \
    int GTEST_TEST_CLASS_NAME_(test_suite_name,                                                                                                           \
                               test_name)::gtest_registering_dummy_ =                                                                                     \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::AddToRegistry();                                                                              \
    template <typename FamilyType>                                                                                                                        \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::testBodyHw()

#define HWTEST_TEMPLATED_P(test_suite_name, test_name)                                                                                                    \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                                    \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                               \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public test_suite_name {                                                                   \
      public:                                                                                                                                             \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        () {}                                                                                                                                             \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                                            \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                                 \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                    \
        template <typename FamilyType>                                                                                                                    \
        void testBodyHw();                                                                                                                                \
                                                                                                                                                          \
        void TestBody() override {                                                                                                                        \
            FAMILY_SELECTOR(::renderCoreFamily, testBodyHw)                                                                                               \
        }                                                                                                                                                 \
        void SetUp() override {                                                                                                                           \
            test_suite_name::SetUp();                                                                                                                     \
            FAMILY_SELECTOR(::renderCoreFamily, setUpT);                                                                                                  \
        }                                                                                                                                                 \
        void TearDown() override {                                                                                                                        \
            FAMILY_SELECTOR(::renderCoreFamily, tearDownT)                                                                                                \
            test_suite_name::TearDown();                                                                                                                  \
        }                                                                                                                                                 \
                                                                                                                                                          \
      private:                                                                                                                                            \
        static int AddToRegistry() {                                                                                                                      \
            ::testing::UnitTest::GetInstance()->parameterized_test_registry().GetTestCasePatternHolder<test_suite_name>(                                  \
                                                                                 #test_suite_name, ::testing::internal::CodeLocation(__FILE__, __LINE__)) \
                ->AddTestPattern(                                                                                                                         \
                    #test_suite_name,                                                                                                                     \
                    #test_name,                                                                                                                           \
                    new ::testing::internal::TestMetaFactory<                                                                                             \
                        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)>(),                                                                            \
                    ::testing::internal::CodeLocation(__FILE__, __LINE__));                                                                               \
            return 0;                                                                                                                                     \
        }                                                                                                                                                 \
        static int gtest_registering_dummy_;                                                                                                              \
    };                                                                                                                                                    \
    int GTEST_TEST_CLASS_NAME_(test_suite_name,                                                                                                           \
                               test_name)::gtest_registering_dummy_ =                                                                                     \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::AddToRegistry();                                                                              \
    template <typename FamilyType>                                                                                                                        \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::testBodyHw()

#define HWCMDTEST_P(cmdset_gen_base, test_suite_name, test_name)                                                                                          \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                                    \
                                                                                                                                                          \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                               \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public test_suite_name {                                                                   \
      public:                                                                                                                                             \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        () {}                                                                                                                                             \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                                            \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                                 \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                    \
                                                                                                                                                          \
        template <typename FamilyType>                                                                                                                    \
        void testBodyHw();                                                                                                                                \
                                                                                                                                                          \
        template <typename FamilyType, bool ShouldBeTested = FamilyType::supportsCmdSet(cmdset_gen_base)>                                                 \
            requires(ShouldBeTested)                                                                                                                      \
        void runCmdTestHwIfSupported() {                                                                                                                  \
            testBodyHw<FamilyType>();                                                                                                                     \
        }                                                                                                                                                 \
                                                                                                                                                          \
        template <typename FamilyType, bool ShouldBeTested = FamilyType::supportsCmdSet(cmdset_gen_base)>                                                 \
            requires(false == ShouldBeTested)                                                                                                             \
        void runCmdTestHwIfSupported() {                                                                                                                  \
            /* do nothing */                                                                                                                              \
        }                                                                                                                                                 \
                                                                                                                                                          \
        void TestBody() override {                                                                                                                        \
            FAMILY_SELECTOR(::renderCoreFamily, runCmdTestHwIfSupported)                                                                                  \
        }                                                                                                                                                 \
        void SetUp() override {                                                                                                                           \
            CALL_IF_SUPPORTED(cmdset_gen_base, test_suite_name::SetUp());                                                                                 \
        }                                                                                                                                                 \
        void TearDown() override {                                                                                                                        \
            CALL_IF_SUPPORTED(cmdset_gen_base, test_suite_name::TearDown());                                                                              \
        }                                                                                                                                                 \
                                                                                                                                                          \
      private:                                                                                                                                            \
        static int AddToRegistry() {                                                                                                                      \
            ::testing::UnitTest::GetInstance()->parameterized_test_registry().GetTestCasePatternHolder<test_suite_name>(                                  \
                                                                                 #test_suite_name, ::testing::internal::CodeLocation(__FILE__, __LINE__)) \
                ->AddTestPattern(                                                                                                                         \
                    #test_suite_name,                                                                                                                     \
                    #test_name,                                                                                                                           \
                    new ::testing::internal::TestMetaFactory<                                                                                             \
                        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)>(),                                                                            \
                    ::testing::internal::CodeLocation(__FILE__, __LINE__));                                                                               \
            return 0;                                                                                                                                     \
        }                                                                                                                                                 \
        static int gtest_registering_dummy_;                                                                                                              \
    };                                                                                                                                                    \
    int GTEST_TEST_CLASS_NAME_(test_suite_name,                                                                                                           \
                               test_name)::gtest_registering_dummy_ =                                                                                     \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::AddToRegistry();                                                                              \
    template <typename FamilyType>                                                                                                                        \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::testBodyHw()

// Macros to provide template based testing, instantiated once per matched product.
// Test can use productFamily, FamilyType in the test.
// Use only when the test needs productFamily as a compile-time constant, otherwise use HWTEST2_P.
#define HWTEST2_PRODUCT_P(test_suite_name, test_name, test_matcher)                                                                         \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                 \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public test_suite_name {                                                     \
                                                                                                                                            \
      public:                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        () {}                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                              \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                   \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete; \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;      \
                                                                                                                                            \
        template <PRODUCT_FAMILY productFamily, typename FamilyType>                                                                        \
        void matchBody();                                                                                                                   \
                                                                                                                                            \
      private:                                                                                                                              \
        using MatcherType = test_matcher;                                                                                                   \
                                                                                                                                            \
        template <unsigned int matcherOrdinal>                                                                                              \
        void checkForMatch(PRODUCT_FAMILY matchProduct);                                                                                    \
                                                                                                                                            \
        void SetUp() override;                                                                                                              \
        void TearDown() override;                                                                                                           \
                                                                                                                                            \
        void TestBody() override;                                                                                                           \
                                                                                                                                            \
        static int AddToRegistry() {                                                                                                        \
            ::testing::UnitTest::GetInstance()                                                                                              \
                ->parameterized_test_registry()                                                                                             \
                .GetTestCasePatternHolder<test_suite_name>(#test_suite_name,                                                                \
                                                           ::testing::internal::CodeLocation(__FILE__, __LINE__))                           \
                ->AddTestPattern(#test_suite_name, #test_name,                                                                              \
                                 new ::testing::internal::TestMetaFactory<GTEST_TEST_CLASS_NAME_(                                           \
                                     test_suite_name, test_name)>(),                                                                        \
                                 ::testing::internal::CodeLocation(__FILE__, __LINE__));                                                    \
            return 0;                                                                                                                       \
        }                                                                                                                                   \
        static int gtest_registering_dummy_;                                                                                                \
    };                                                                                                                                      \
                                                                                                                                            \
    template <unsigned int matcherOrdinal>                                                                                                  \
    void GTEST_TEST_CLASS_NAME_(test_suite_name,                                                                                            \
                                test_name)::checkForMatch(PRODUCT_FAMILY matchProduct) {                                                    \
        constexpr PRODUCT_FAMILY productFamily = supportedProductFamilies[matcherOrdinal];                                                  \
                                                                                                                                            \
        if (matchProduct == productFamily) {                                                                                                \
            if constexpr (MatcherType::isMatched<productFamily>()) {                                                                        \
                using FamilyType = typename NEO::HwMapper<productFamily>::GfxFamily;                                                        \
                matchBody<productFamily, FamilyType>();                                                                                     \
            }                                                                                                                               \
        } else if constexpr (matcherOrdinal > 0) {                                                                                          \
            checkForMatch<matcherOrdinal - 1u>(matchProduct);                                                                               \
        }                                                                                                                                   \
    }                                                                                                                                       \
                                                                                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::SetUp() {                                                                      \
        test_suite_name::SetUp();                                                                                                           \
    }                                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TearDown() {                                                                   \
        test_suite_name::TearDown();                                                                                                        \
    }                                                                                                                                       \
                                                                                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TestBody() {                                                                   \
        checkForMatch<supportedProductFamilies.size() - 1u>(::productFamily);                                                               \
    }                                                                                                                                       \
                                                                                                                                            \
    int GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::gtest_registering_dummy_ =                                                      \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::AddToRegistry();                                                                \
    static const bool test_suite_name##test_name##_matcherRegistered_ =                                                                     \
        (NEO::TestMatcherRegistry::registerMatcher(                                                                                         \
             #test_suite_name #test_name,                                                                                                   \
             &checkProductMatch<test_matcher, supportedProductFamilies.size() - 1u>),                                                       \
         true);                                                                                                                             \
    template <PRODUCT_FAMILY productFamily, typename FamilyType>                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::matchBody()

// Macros to provide template based testing, instantiated once per gfx core.
// Test body is compiled for a gfx core only when at least one tested product of that core matches test_matcher
// and it runs only on products matching test_matcher. Test can use FamilyType in the test.
#define HWTEST2_P(test_suite_name, test_name, test_matcher)                                                                                 \
    bool TEST_EXCLUDE_VARIABLE(test_suite_name, test_name);                                                                                 \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public test_suite_name {                                                     \
                                                                                                                                            \
      public:                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        () {}                                                                                                                               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                              \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                  \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                   \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete; \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;      \
                                                                                                                                            \
        template <typename FamilyType>                                                                                                      \
        void matchBody();                                                                                                                   \
                                                                                                                                            \
      private:                                                                                                                              \
        using MatcherType = test_matcher;                                                                                                   \
                                                                                                                                            \
        template <typename FamilyType>                                                                                                      \
        void runIfMatched() {                                                                                                               \
            if constexpr (isAnyProductOfGfxCoreMatched<MatcherType, FamilyType::gfxCoreFamily>()) {                                         \
                matchBody<FamilyType>();                                                                                                    \
            }                                                                                                                               \
        }                                                                                                                                   \
                                                                                                                                            \
        void SetUp() override;                                                                                                              \
        void TearDown() override;                                                                                                           \
                                                                                                                                            \
        void TestBody() override;                                                                                                           \
                                                                                                                                            \
        static int AddToRegistry() {                                                                                                        \
            ::testing::UnitTest::GetInstance()                                                                                              \
                ->parameterized_test_registry()                                                                                             \
                .GetTestCasePatternHolder<test_suite_name>(#test_suite_name,                                                                \
                                                           ::testing::internal::CodeLocation(__FILE__, __LINE__))                           \
                ->AddTestPattern(#test_suite_name, #test_name,                                                                              \
                                 new ::testing::internal::TestMetaFactory<GTEST_TEST_CLASS_NAME_(                                           \
                                     test_suite_name, test_name)>(),                                                                        \
                                 ::testing::internal::CodeLocation(__FILE__, __LINE__));                                                    \
            return 0;                                                                                                                       \
        }                                                                                                                                   \
        static int gtest_registering_dummy_;                                                                                                \
    };                                                                                                                                      \
                                                                                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::SetUp() {                                                                      \
        test_suite_name::SetUp();                                                                                                           \
    }                                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TearDown() {                                                                   \
        test_suite_name::TearDown();                                                                                                        \
    }                                                                                                                                       \
                                                                                                                                            \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TestBody() {                                                                   \
        if (checkProductMatch<test_matcher, supportedProductFamilies.size() - 1u>(::productFamily)) {                                       \
            FAMILY_SELECTOR(::renderCoreFamily, runIfMatched)                                                                               \
        }                                                                                                                                   \
    }                                                                                                                                       \
                                                                                                                                            \
    int GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::gtest_registering_dummy_ =                                                      \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::AddToRegistry();                                                                \
    static const bool test_suite_name##test_name##_matcherRegistered_ =                                                                     \
        (NEO::TestMatcherRegistry::registerMatcher(                                                                                         \
             #test_suite_name #test_name,                                                                                                   \
             &checkProductMatch<test_matcher, supportedProductFamilies.size() - 1u>),                                                       \
         true);                                                                                                                             \
    template <typename FamilyType>                                                                                                          \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::matchBody()

// Macros for running tests only on the default platform.
// Use only for product-agnostic tests that don't need to run on every enabled platform.

#define HWTEST_F_DEFAULT(test_fixture, test_name)                    \
    FAMILYTEST_TEST_(test_fixture, test_name, test_fixture,          \
                     ::testing::internal::GetTypeId<test_fixture>(), \
                     DEFAULT_TEST_PLATFORM::gfxCoreFamily,           \
                     DEFAULT_TEST_PLATFORM::hwInfo.platform.eProductFamily)

#define HWTEST_P_DEFAULT(test_suite_name, test_name)        \
    FAMILYTEST_TEST_P(test_suite_name, test_name,           \
                      DEFAULT_TEST_PLATFORM::gfxCoreFamily, \
                      DEFAULT_TEST_PLATFORM::hwInfo.platform.eProductFamily)

#define TEST_F_DEFAULT(test_fixture, test_name)                                                                                       \
    CHECK_TEST_NAME_LENGTH(test_fixture, test_name)                                                                                   \
    class GTEST_TEST_CLASS_NAME_(test_fixture, test_name) : public test_fixture {                                                     \
      public:                                                                                                                         \
        GTEST_TEST_CLASS_NAME_(test_fixture, test_name)                                                                               \
        () {}                                                                                                                         \
        GTEST_TEST_CLASS_NAME_(test_fixture, test_name)                                                                               \
        (const GTEST_TEST_CLASS_NAME_(test_fixture, test_name) &) = delete;                                                           \
        GTEST_TEST_CLASS_NAME_(test_fixture, test_name)                                                                               \
        (GTEST_TEST_CLASS_NAME_(test_fixture, test_name) &&) = delete;                                                                \
        GTEST_TEST_CLASS_NAME_(test_fixture, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_fixture, test_name) &) = delete; \
        GTEST_TEST_CLASS_NAME_(test_fixture, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_fixture, test_name) &&) = delete;      \
                                                                                                                                      \
      private:                                                                                                                        \
        void TestBody() override;                                                                                                     \
        void SetUp() override {                                                                                                       \
            test_fixture::SetUp();                                                                                                    \
        }                                                                                                                             \
        void TearDown() override {                                                                                                    \
            test_fixture::TearDown();                                                                                                 \
        }                                                                                                                             \
        [[maybe_unused]] static ::testing::TestInfo *const test_info_;                                                                \
    };                                                                                                                                \
                                                                                                                                      \
    ::testing::TestInfo *const GTEST_TEST_CLASS_NAME_(test_fixture, test_name)::test_info_ =                                          \
        ::testing::internal::MakeAndRegisterTestInfo(                                                                                 \
            #test_fixture, #test_name, nullptr, nullptr,                                                                              \
            ::testing::internal::CodeLocation(__FILE__, __LINE__),                                                                    \
            ::testing::internal::GetTypeId<test_fixture>(),                                                                           \
            ::testing::internal::SuiteApiResolver<test_fixture>::GetSetUpCaseOrSuite(__FILE__, __LINE__),                             \
            ::testing::internal::SuiteApiResolver<test_fixture>::GetTearDownCaseOrSuite(__FILE__, __LINE__),                          \
            new ::testing::internal::TestFactoryImpl<GTEST_TEST_CLASS_NAME_(test_fixture, test_name)>);                               \
    static const bool test_fixture##test_name##_matcherRegistered_ =                                                                  \
        (NEO::TestMatcherRegistry::registerMatcher(                                                                                   \
             #test_fixture #test_name,                                                                                                \
             [](PRODUCT_FAMILY currentProduct) -> bool {                                                                              \
                 return currentProduct == DEFAULT_TEST_PLATFORM::hwInfo.platform.eProductFamily;                                      \
             }),                                                                                                                      \
         true);                                                                                                                       \
    void GTEST_TEST_CLASS_NAME_(test_fixture, test_name)::TestBody()

#define TEST_P_DEFAULT(test_suite_name, test_name)                                                                                                        \
    CHECK_TEST_NAME_LENGTH(test_suite_name, test_name)                                                                                                    \
    class GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) : public test_suite_name {                                                                   \
      public:                                                                                                                                             \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        () {}                                                                                                                                             \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        (const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;                                                                            \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)                                                                                                \
        (GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                                                                                 \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(const GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &) = delete;               \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &operator=(GTEST_TEST_CLASS_NAME_(test_suite_name, test_name) &&) = delete;                    \
                                                                                                                                                          \
      private:                                                                                                                                            \
        void TestBody() override;                                                                                                                         \
        void SetUp() override {                                                                                                                           \
            test_suite_name::SetUp();                                                                                                                     \
        }                                                                                                                                                 \
        void TearDown() override {                                                                                                                        \
            test_suite_name::TearDown();                                                                                                                  \
        }                                                                                                                                                 \
                                                                                                                                                          \
        static int AddToRegistry() {                                                                                                                      \
            ::testing::UnitTest::GetInstance()->parameterized_test_registry().GetTestCasePatternHolder<test_suite_name>(                                  \
                                                                                 #test_suite_name, ::testing::internal::CodeLocation(__FILE__, __LINE__)) \
                ->AddTestPattern(                                                                                                                         \
                    #test_suite_name,                                                                                                                     \
                    #test_name,                                                                                                                           \
                    new ::testing::internal::TestMetaFactory<                                                                                             \
                        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)>(),                                                                            \
                    ::testing::internal::CodeLocation(__FILE__, __LINE__));                                                                               \
            return 0;                                                                                                                                     \
        }                                                                                                                                                 \
        static int gtest_registering_dummy_;                                                                                                              \
    };                                                                                                                                                    \
    int GTEST_TEST_CLASS_NAME_(test_suite_name,                                                                                                           \
                               test_name)::gtest_registering_dummy_ =                                                                                     \
        GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::AddToRegistry();                                                                              \
    static const bool test_suite_name##test_name##_matcherRegistered_ =                                                                                   \
        (NEO::TestMatcherRegistry::registerMatcher(                                                                                                       \
             #test_suite_name #test_name,                                                                                                                 \
             [](PRODUCT_FAMILY currentProduct) -> bool {                                                                                                  \
                 return currentProduct == DEFAULT_TEST_PLATFORM::hwInfo.platform.eProductFamily;                                                          \
             }),                                                                                                                                          \
         true);                                                                                                                                           \
    void GTEST_TEST_CLASS_NAME_(test_suite_name, test_name)::TestBody()

#include "per_product_test_definitions.h"

#define HWTEST_TYPED_TEST(CaseName, TestName)                                                                  \
    CHECK_TEST_NAME_LENGTH(CaseName, TestName)                                                                 \
    template <typename gtest_TypeParam_>                                                                       \
    class GTEST_TEST_CLASS_NAME_(CaseName, TestName) : public CaseName<gtest_TypeParam_> {                     \
      private:                                                                                                 \
        typedef CaseName<gtest_TypeParam_> TestFixture;                                                        \
        typedef gtest_TypeParam_ TypeParam;                                                                    \
        template <typename FamilyType>                                                                         \
        void testBodyHw();                                                                                     \
                                                                                                               \
        void TestBody() override {                                                                             \
            FAMILY_SELECTOR(::renderCoreFamily, testBodyHw)                                                    \
        }                                                                                                      \
    };                                                                                                         \
    bool gtest_##CaseName##_##TestName##_registered_ =                                                         \
        ::testing::internal::TypeParameterizedTest<                                                            \
            CaseName,                                                                                          \
            ::testing::internal::TemplateSel<                                                                  \
                GTEST_TEST_CLASS_NAME_(CaseName, TestName)>,                                                   \
            GTEST_TYPE_PARAMS_(CaseName)>::Register("", ::testing::internal::CodeLocation(__FILE__, __LINE__), \
                                                    #CaseName, #TestName, 0);                                  \
    template <typename gtest_TypeParam_>                                                                       \
    template <typename FamilyType>                                                                             \
    void GTEST_TEST_CLASS_NAME_(CaseName, TestName)<gtest_TypeParam_>::testBodyHw()

[[maybe_unused]] static constexpr std::array supportedProductFamilies = {SUPPORTED_TEST_PRODUCT_FAMILIES};

// Shared by HWTEST2_* macros and NEO::TestMatcherRegistry to avoid duplicating this lookup.
template <typename MatcherType, unsigned int matcherOrdinal>
bool checkProductMatch(PRODUCT_FAMILY matchProduct) {
    constexpr PRODUCT_FAMILY productFamily = supportedProductFamilies[matcherOrdinal];

    if (matchProduct == productFamily) {
        return MatcherType::template isMatched<productFamily>();
    } else if constexpr (matcherOrdinal > 0) {
        return checkProductMatch<MatcherType, matcherOrdinal - 1u>(matchProduct);
    }
    return false;
}

// Shared by HWTEST2_* macros: true when any tested product of gfxCoreFamily matches MatcherType.
template <typename MatcherType, GFXCORE_FAMILY gfxCoreFamily>
consteval bool isAnyProductOfGfxCoreMatched() {
    return []<size_t... productOrdinal>(std::index_sequence<productOrdinal...>) {
        return ((NEO::ToGfxCoreFamily<supportedProductFamilies[productOrdinal]>::get() == gfxCoreFamily &&
                 MatcherType::template isMatched<supportedProductFamilies[productOrdinal]>()) ||
                ...);
    }(std::make_index_sequence<supportedProductFamilies.size()>{});
}

#include "common_matchers.h"
