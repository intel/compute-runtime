/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/string.h"
#include "shared/source/os_interface/linux/numa_library.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/linux/mock_numa_library.h"
#include "shared/test/common/mocks/mock_os_library.h"
#include "shared/test/common/test_macros/test.h"

#include <fcntl.h>

using namespace NEO;
using namespace NEO::Linux;

struct WhiteBoxNumaLibrary : NumaLibrary {
  public:
    using NumaLibrary::init;
    using NumaLibrary::numaLibNameStr;
    using NumaLibrary::numaLoaded;
    using NumaLibrary::procGetMemPolicyStr;
    using NumaLibrary::procNumaAvailableStr;
    using NumaLibrary::procNumaMaxNodeStr;
    using NumaLibrary::procNumaNumPossibleNodesStr;
    using GetMemPolicyPtr = NumaLibrary::GetMemPolicyPtr;
    using NumaAvailablePtr = NumaLibrary::NumaAvailablePtr;
    using NumaMaxNodePtr = NumaLibrary::NumaMaxNodePtr;
    using NumaNumPossibleNodesPtr = NumaLibrary::NumaNumPossibleNodesPtr;
    using NumaLibrary::getMemPolicyFunction;
    using NumaLibrary::osLibrary;
};

TEST(NumaLibraryTests, givenNumaLibraryWithValidMockOsLibraryWhenCallingGetMemPolicyThenZeroIsReturned) {
    WhiteBoxNumaLibrary::GetMemPolicyPtr memPolicyHandler =
        [](int *, unsigned long[], unsigned long, void *, unsigned long) -> long { return 0; };
    WhiteBoxNumaLibrary::NumaAvailablePtr numaAvailableHandler =
        [](void) -> int { return 0; };
    WhiteBoxNumaLibrary::NumaMaxNodePtr numaMaxNodeHandler =
        [](void) -> int { return 4; };
    WhiteBoxNumaLibrary::NumaNumPossibleNodesPtr numaNumPossibleNodesHandler =
        [](void) -> int { return 64; };
    MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, true);
    MockOsLibraryCustom *osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);
    // register proc pointers
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procGetMemPolicyStr)] = reinterpret_cast<void *>(memPolicyHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaAvailableStr)] = reinterpret_cast<void *>(numaAvailableHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaMaxNodeStr)] = reinterpret_cast<void *>(numaMaxNodeHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaNumPossibleNodesStr)] = reinterpret_cast<void *>(numaNumPossibleNodesHandler);

    VariableBackup<decltype(NEO::OsLibrary::loadFunc)> funcBackup{&NEO::OsLibrary::loadFunc, MockOsLibraryCustom::load};
    EXPECT_TRUE(WhiteBoxNumaLibrary::init());
    EXPECT_TRUE(WhiteBoxNumaLibrary::numaLoaded);
    EXPECT_EQ(reinterpret_cast<WhiteBoxNumaLibrary::GetMemPolicyPtr>(memPolicyHandler), WhiteBoxNumaLibrary::getMemPolicyFunction);
    std::vector<unsigned long> memPolicyNodeMask;
    int mode = -1;
    EXPECT_EQ(true, WhiteBoxNumaLibrary::getMemPolicy(&mode, memPolicyNodeMask));

    MockOsLibrary::loadLibraryNewObject = nullptr;
    WhiteBoxNumaLibrary::osLibrary.reset();
}

TEST(NumaLibraryTests, givenNumaLibraryWithInvalidMockOsLibraryWhenCallingLoadThenFalseIsReturned) {
    WhiteBoxNumaLibrary::GetMemPolicyPtr memPolicyHandler =
        [](int *, unsigned long[], unsigned long, void *, unsigned long) -> long { return 0; };
    WhiteBoxNumaLibrary::NumaAvailablePtr numaAvailableHandler =
        [](void) -> int { return -1; };
    WhiteBoxNumaLibrary::NumaAvailablePtr numaAvailableHandler2 =
        [](void) -> int { return 0; };
    WhiteBoxNumaLibrary::NumaMaxNodePtr numaMaxNodeHandler =
        [](void) -> int { return 0; };
    WhiteBoxNumaLibrary::NumaMaxNodePtr numaMaxNodeHandler2 =
        [](void) -> int { return 4; };
    WhiteBoxNumaLibrary::NumaNumPossibleNodesPtr numaNumPossibleNodesHandler =
        [](void) -> int { return 64; };

    MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, true);
    MockOsLibraryCustom *osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaAvailableStr)] = nullptr;
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaMaxNodeStr)] = nullptr;
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procGetMemPolicyStr)] = nullptr;

    VariableBackup<decltype(NEO::OsLibrary::loadFunc)> funcBackup{&NEO::OsLibrary::loadFunc, MockOsLibraryCustom::load};
    EXPECT_FALSE(WhiteBoxNumaLibrary::init());
    EXPECT_FALSE(WhiteBoxNumaLibrary::numaLoaded);
    EXPECT_EQ(nullptr, MockOsLibrary::loadLibraryNewObject);

    MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, true);
    osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaAvailableStr)] = reinterpret_cast<void *>(numaAvailableHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaMaxNodeStr)] = nullptr;
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procGetMemPolicyStr)] = nullptr;
    EXPECT_FALSE(WhiteBoxNumaLibrary::init());
    EXPECT_FALSE(WhiteBoxNumaLibrary::numaLoaded);
    EXPECT_EQ(nullptr, MockOsLibrary::loadLibraryNewObject);

    MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, true);
    osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaAvailableStr)] = reinterpret_cast<void *>(numaAvailableHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaMaxNodeStr)] = reinterpret_cast<void *>(numaMaxNodeHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procGetMemPolicyStr)] = nullptr;
    EXPECT_FALSE(WhiteBoxNumaLibrary::init());
    EXPECT_FALSE(WhiteBoxNumaLibrary::numaLoaded);
    EXPECT_EQ(nullptr, MockOsLibrary::loadLibraryNewObject);

    MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, true);
    osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaAvailableStr)] = reinterpret_cast<void *>(numaAvailableHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaMaxNodeStr)] = reinterpret_cast<void *>(numaMaxNodeHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procGetMemPolicyStr)] = reinterpret_cast<void *>(memPolicyHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaNumPossibleNodesStr)] = reinterpret_cast<void *>(numaNumPossibleNodesHandler);
    EXPECT_FALSE(WhiteBoxNumaLibrary::init());
    EXPECT_FALSE(WhiteBoxNumaLibrary::numaLoaded);
    EXPECT_EQ(nullptr, MockOsLibrary::loadLibraryNewObject);

    MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, true);
    osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaAvailableStr)] = reinterpret_cast<void *>(numaAvailableHandler2);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaMaxNodeStr)] = reinterpret_cast<void *>(numaMaxNodeHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procGetMemPolicyStr)] = reinterpret_cast<void *>(memPolicyHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaNumPossibleNodesStr)] = reinterpret_cast<void *>(numaNumPossibleNodesHandler);
    EXPECT_FALSE(WhiteBoxNumaLibrary::init());
    EXPECT_FALSE(WhiteBoxNumaLibrary::numaLoaded);
    EXPECT_EQ(nullptr, MockOsLibrary::loadLibraryNewObject);

    MockOsLibrary::loadLibraryNewObject = new MockOsLibraryCustom(nullptr, true);
    osLibrary = static_cast<MockOsLibraryCustom *>(MockOsLibrary::loadLibraryNewObject);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaAvailableStr)] = reinterpret_cast<void *>(numaAvailableHandler2);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaMaxNodeStr)] = reinterpret_cast<void *>(numaMaxNodeHandler2);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procGetMemPolicyStr)] = reinterpret_cast<void *>(memPolicyHandler);
    osLibrary->procMap[std::string(WhiteBoxNumaLibrary::procNumaNumPossibleNodesStr)] = nullptr;
    EXPECT_FALSE(WhiteBoxNumaLibrary::init());
    EXPECT_FALSE(WhiteBoxNumaLibrary::numaLoaded);
    EXPECT_EQ(nullptr, MockOsLibrary::loadLibraryNewObject);

    MockOsLibrary::loadLibraryNewObject = nullptr;
    EXPECT_FALSE(WhiteBoxNumaLibrary::init());
    EXPECT_FALSE(WhiteBoxNumaLibrary::numaLoaded);
    EXPECT_EQ(nullptr, WhiteBoxNumaLibrary::osLibrary.get());
    WhiteBoxNumaLibrary::osLibrary.reset();
}

TEST(NumaLibraryTests, givenNumaLibraryWithInvalidOsLibraryWhenCallingGetMemPolicyThenErrorIsReturned) {
    MockOsLibrary::loadLibraryNewObject = new MockOsLibrary(nullptr, false);
    VariableBackup<decltype(NEO::OsLibrary::loadFunc)> funcBackup{&NEO::OsLibrary::loadFunc, MockOsLibrary::load};
    EXPECT_FALSE(WhiteBoxNumaLibrary::init());
    EXPECT_FALSE(WhiteBoxNumaLibrary::numaLoaded);

    MockOsLibrary::loadLibraryNewObject = nullptr;
    WhiteBoxNumaLibrary::osLibrary.reset();
}

TEST(NumaLibraryTests, givenNumaLibraryWithInvalidGetMemPolicyWhenCallingGetMemPolicyThenErrorIsReturned) {
    MockOsLibrary::loadLibraryNewObject = new MockOsLibrary(nullptr, true);
    VariableBackup<decltype(NEO::OsLibrary::loadFunc)> funcBackup{&NEO::OsLibrary::loadFunc, MockOsLibrary::load};
    EXPECT_FALSE(WhiteBoxNumaLibrary::init());
    EXPECT_FALSE(WhiteBoxNumaLibrary::numaLoaded);
    EXPECT_EQ(nullptr, WhiteBoxNumaLibrary::getMemPolicyFunction);
    std::vector<unsigned long> memPolicyNodeMask;
    int mode = -1;
    EXPECT_EQ(false, WhiteBoxNumaLibrary::getMemPolicy(&mode, memPolicyNodeMask));
    MockOsLibrary::loadLibraryNewObject = nullptr;
    WhiteBoxNumaLibrary::osLibrary.reset();
}

TEST(NumaLibraryTests, givenPolicyWithSingleNodeWhenGettingSinglePreferredNodeThenNodeIsReturned) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::numaLoaded);

    const std::pair<int, uint32_t> policies[] = {
        {MockNumaLibrary::mpolBind, 1u},
        {MockNumaLibrary::mpolPreferred, 0u},
        {MockNumaLibrary::mpolPreferredMany, 2u},
        {MockNumaLibrary::mpolBind | MockNumaLibrary::mpolFStaticNodes, 1u},
        {MockNumaLibrary::mpolBind | MockNumaLibrary::mpolFNumaBalancing, 1u},
        {MockNumaLibrary::mpolBind, MockNumaLibrary::bitsPerNodeMaskElement + 1}};
    for (const auto &[mode, expectedNode] : policies) {
        numaLibrary.setPolicy(mode, {expectedNode});
        EXPECT_EQ(std::optional<uint32_t>(expectedNode), MockNumaLibrary::getSinglePreferredNode(true)) << mode;
    }
}

TEST(NumaLibraryTests, givenPolicyWithoutSingleNodeWhenGettingSinglePreferredNodeThenNoNodeIsReturned) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::numaLoaded);

    const std::pair<int, std::vector<uint32_t>> policies[] = {
        {MockNumaLibrary::mpolInterleave, {1u}},
        {MockNumaLibrary::mpolBind | MockNumaLibrary::mpolFRelativeNodes, {1u}},
        {MockNumaLibrary::mpolPreferred | MockNumaLibrary::mpolFRelativeNodes, {0u}},
        {MockNumaLibrary::mpolBind, {0u, 1u}},
        {MockNumaLibrary::mpolPreferredMany, {0u, MockNumaLibrary::bitsPerNodeMaskElement}}};
    for (const auto &[mode, nodes] : policies) {
        numaLibrary.setPolicy(mode, nodes);
        EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true)) << mode;
    }
}

TEST(NumaLibraryTests, givenLocalAllocationPolicyWhenGettingSinglePreferredNodeThenNodeOfCurrentCpuIsReturned) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::numaLoaded);

    const std::pair<int, uint32_t> policies[] = {
        {MockNumaLibrary::mpolDefault, 1u},
        {MockNumaLibrary::mpolLocal, 0u},
        {MockNumaLibrary::mpolPreferred, 2u},
        {MockNumaLibrary::mpolDefault, MockNumaLibrary::mockMaxNode}};
    for (const auto &[mode, expectedNode] : policies) {
        numaLibrary.setPolicy(mode, {});
        numaLibrary.setCurrentNode(expectedNode);
        EXPECT_EQ(std::optional<uint32_t>(expectedNode), MockNumaLibrary::getSinglePreferredNode(true)) << mode;
    }
}

TEST(NumaLibraryTests, givenLocalAllocationPolicyAndCurrentCpuNodeNotUsedWhenGettingSinglePreferredNodeThenSingleRunNodeIsReturned) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::numaLoaded);
    numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});
    numaLibrary.setCurrentNode(1u);
    SysCalls::schedGetCpuCalled = 0;

    numaLibrary.setRunNodes({0u, 1u});
    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(false));
    numaLibrary.setRunNodes({2u});
    EXPECT_EQ(std::optional<uint32_t>(2u), MockNumaLibrary::getSinglePreferredNode(false));
    EXPECT_EQ(2u, MockNumaLibrary::runNodeMaskFreeCalls);
    EXPECT_EQ(0, SysCalls::schedGetCpuCalled);
}

TEST(NumaLibraryTests, givenLocalAllocationPolicyAndRunNodeMaskUnavailableWhenGettingSinglePreferredNodeWithoutCurrentCpuNodeThenNoNodeIsReturned) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::numaLoaded);
    numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});
    numaLibrary.setRunNodes({1u});

    MockNumaLibrary::getRunNodeMaskFails = true;
    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(false));
    EXPECT_EQ(0u, MockNumaLibrary::runNodeMaskFreeCalls);
    MockNumaLibrary::getRunNodeMaskFails = false;

    {
        VariableBackup<decltype(MockNumaLibrary::numaGetRunNodeMaskFunction)> getRunNodeMaskBackup{&MockNumaLibrary::numaGetRunNodeMaskFunction, nullptr};
        EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(false));
    }
    {
        VariableBackup<decltype(MockNumaLibrary::numaBitmaskFreeFunction)> bitmaskFreeBackup{&MockNumaLibrary::numaBitmaskFreeFunction, nullptr};
        EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(false));
    }
    EXPECT_EQ(std::optional<uint32_t>(1u), MockNumaLibrary::getSinglePreferredNode(false));
}

TEST(NumaLibraryTests, givenSingleNodePolicyWhenGettingSinglePreferredNodeThenCurrentCpuIsNotQueried) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::numaLoaded);
    numaLibrary.setPolicy(MockNumaLibrary::mpolBind, {1u});
    numaLibrary.setCurrentNode(0u);
    SysCalls::schedGetCpuCalled = 0;

    EXPECT_EQ(std::optional<uint32_t>(1u), MockNumaLibrary::getSinglePreferredNode(true));
    EXPECT_EQ(0, SysCalls::schedGetCpuCalled);
}

TEST(NumaLibraryTests, givenLocalAllocationPolicyAndCurrentCpuWithUnknownNodeWhenGettingSinglePreferredNodeThenNoNodeIsReturned) {
    MockNumaLibrary numaLibrary(true);
    MockNumaLibrary::onlineCpusAtInit = MockNumaLibrary::cpusPerMockNode;
    ASSERT_TRUE(MockNumaLibrary::reinit(true));
    numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});
    numaLibrary.setCurrentNode(1u);
    VariableBackup<int (*)(const char *, int)> accessBackup{&SysCalls::sysCallsAccess, [](const char *, int) { return -1; }};

    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true));
}

TEST(NumaLibraryTests, givenCpuOnlinedAfterInitWhenGettingSinglePreferredNodeForLocalAllocationPolicyThenItsNodeIsLookedUpOnce) {
    MockNumaLibrary numaLibrary(true);
    MockNumaLibrary::onlineCpusAtInit = MockNumaLibrary::cpusPerMockNode;
    ASSERT_TRUE(MockNumaLibrary::reinit(true));
    numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});
    numaLibrary.setCurrentNode(1u);
    VariableBackup<decltype(SysCalls::sysCallsAccess)> accessBackup{&SysCalls::sysCallsAccess, &MockNumaLibrary::mockAccess};
    VariableBackup<uint32_t> accessCalledBackup{&SysCalls::accessFuncCalled, 0u};

    EXPECT_EQ(std::optional<uint32_t>(1u), MockNumaLibrary::getSinglePreferredNode(true));
    const auto accessCalls = SysCalls::accessFuncCalled;
    EXPECT_NE(0u, accessCalls);
    EXPECT_EQ(std::optional<uint32_t>(1u), MockNumaLibrary::getSinglePreferredNode(true));
    EXPECT_EQ(accessCalls, SysCalls::accessFuncCalled);

    numaLibrary.setCurrentNode(0u);
    EXPECT_EQ(std::optional<uint32_t>(0u), MockNumaLibrary::getSinglePreferredNode(true));
    EXPECT_EQ(accessCalls, SysCalls::accessFuncCalled);
}

TEST(NumaLibraryTests, givenNodeToCpusFailsForNodeAtInitWhenGettingSinglePreferredNodeForLocalAllocationPolicyThenOtherNodesKeepTheirCpus) {
    MockNumaLibrary numaLibrary(true);
    MockNumaLibrary::nodeToCpusFailingNode = 1;
    ASSERT_TRUE(MockNumaLibrary::reinit(true));
    numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});
    numaLibrary.setCurrentNode(0u);

    EXPECT_EQ(std::optional<uint32_t>(0u), MockNumaLibrary::getSinglePreferredNode(true));
}

TEST(NumaLibraryTests, givenCpusOnNodeNotInAllNodesMaskWhenGettingSinglePreferredNodeForLocalAllocationPolicyThenNoNodeIsReturnedForTheseCpus) {
    MockNumaLibrary numaLibrary(true);
    MockNumaLibrary::allNodesMask = MockNumaLibrary::createNodeMask({0u});
    VariableBackup<decltype(SysCalls::sysCallsAccess)> accessBackup{&SysCalls::sysCallsAccess, &MockNumaLibrary::mockAccess};
    for (const auto onlineCpusAtInit : {static_cast<uint32_t>(MockNumaLibrary::mockPossibleCpus), 0u}) {
        MockNumaLibrary::onlineCpusAtInit = onlineCpusAtInit;
        ASSERT_TRUE(MockNumaLibrary::reinit(true));
        numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});

        numaLibrary.setCurrentNode(0u);
        EXPECT_EQ(std::optional<uint32_t>(0u), MockNumaLibrary::getSinglePreferredNode(true)) << onlineCpusAtInit;
        numaLibrary.setCurrentNode(1u);
        EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true)) << onlineCpusAtInit;
    }
}

TEST(NumaLibraryTests, givenNodeBeyondAllNodesMaskSizeWhenGettingSinglePreferredNodeForLocalAllocationPolicyThenNoNodeIsReturnedForCpusOfThisNode) {
    MockNumaLibrary numaLibrary(true);
    VariableBackup<unsigned long> allNodesSizeBackup{&MockNumaLibrary::allNodes.size, 1ul};
    ASSERT_TRUE(MockNumaLibrary::reinit(true));
    numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});

    numaLibrary.setCurrentNode(0u);
    EXPECT_EQ(std::optional<uint32_t>(0u), MockNumaLibrary::getSinglePreferredNode(true));
    numaLibrary.setCurrentNode(1u);
    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true));
}

TEST(NumaLibraryTests, givenCurrentCpuNegativeOrBeyondPossibleCpusWhenGettingSinglePreferredNodeForLocalAllocationPolicyThenNoNodeIsReturned) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::numaLoaded);
    numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});

    for (const auto cpu : {-1, MockNumaLibrary::mockPossibleCpus}) {
        MockNumaLibrary::currentCpu = cpu;
        EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true)) << cpu;
    }
}

TEST(NumaLibraryTests, givenNumaLibraryWithoutAllNodesMaskOrWithoutPossibleCpusWhenGettingSinglePreferredNodeForLocalAllocationPolicyThenNoNodeIsReturned) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::reinitWithout(MockNumaLibrary::procNumaAllNodesPtrStr));
    numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});
    numaLibrary.setCurrentNode(1u);
    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true));

    MockNumaLibrary::allNodesPtr = nullptr;
    ASSERT_TRUE(MockNumaLibrary::reinit(true));
    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true));

    MockNumaLibrary::allNodesPtr = &MockNumaLibrary::allNodes;
    MockNumaLibrary::possibleCpusRetVal = 0;
    MockNumaLibrary::nodeToCpusCalled = 0;
    ASSERT_TRUE(MockNumaLibrary::reinit(true));
    EXPECT_EQ(0u, MockNumaLibrary::nodeToCpusCalled);
    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true));

    MockNumaLibrary::possibleCpusRetVal = MockNumaLibrary::mockPossibleCpus;
    MockNumaLibrary::nodeToCpusCalled = 0;
    ASSERT_TRUE(MockNumaLibrary::reinitWithout(MockNumaLibrary::procNumaNumPossibleCpusStr));
    EXPECT_EQ(0u, MockNumaLibrary::nodeToCpusCalled);
    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true));
}

TEST(NumaLibraryTests, givenNumaLibraryWithoutNodeToCpusFunctionWhenGettingSinglePreferredNodeForLocalAllocationPolicyThenNoNodeIsReturned) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::reinitWithout(MockNumaLibrary::procNumaNodeToCpusStr));
    numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});
    numaLibrary.setCurrentNode(1u);

    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true));
}

TEST(NumaLibraryTests, givenNumaLibraryNotLoadedWhenGettingSinglePreferredNodeThenNoNodeIsReturned) {
    MockNumaLibrary numaLibrary(true);
    numaLibrary.setPolicy(MockNumaLibrary::mpolBind, {1u});
    MockNumaLibrary::numaLoaded = false;

    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true));
}

TEST(NumaLibraryTests, givenNumaLibraryLoadedWhenInitIfNotLoadedThenLibraryIsNotInitializedAgain) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::numaLoaded);
    MockOsLibrary::loadLibraryNewObject = nullptr;
    VariableBackup<decltype(NEO::OsLibrary::loadFunc)> loadFuncBackup{&NEO::OsLibrary::loadFunc, MockOsLibrary::load};

    EXPECT_TRUE(MockNumaLibrary::initIfNotLoaded());
}

TEST(NumaLibraryTests, givenGetMemPolicyFailsWhenGettingSinglePreferredNodeThenNoNodeIsReturned) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::numaLoaded);
    numaLibrary.setPolicy(MockNumaLibrary::mpolBind, {1u});
    MockNumaLibrary::getMemPolicyRetVal = -1;

    EXPECT_EQ(std::nullopt, MockNumaLibrary::getSinglePreferredNode(true));
}

TEST(NumaLibraryTests, givenNumaDistanceAvailableWhenGettingDistanceThenDistanceIsReturnedAndZeroIsReportedAsUnknown) {
    MockNumaLibrary numaLibrary(true);
    ASSERT_TRUE(MockNumaLibrary::numaLoaded);

    EXPECT_EQ(MockNumaLibrary::localDistance, MockNumaLibrary::getDistance(1u, 1u));
    EXPECT_EQ(MockNumaLibrary::remoteDistance, MockNumaLibrary::getDistance(0u, 1u));

    MockNumaLibrary::distances[0][1] = 0;
    EXPECT_EQ(-1, MockNumaLibrary::getDistance(0u, 1u));
}

TEST(NumaLibraryTests, givenNumaDistanceNotAvailableWhenGettingDistanceThenMinusOneIsReturned) {
    {
        MockNumaLibrary numaLibrary(false);
        ASSERT_TRUE(MockNumaLibrary::numaLoaded);
        EXPECT_EQ(-1, MockNumaLibrary::getDistance(0u, 1u));
    }
    EXPECT_FALSE(MockNumaLibrary::numaLoaded);
    EXPECT_EQ(-1, MockNumaLibrary::getDistance(0u, 1u));
}
