/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/basic_math.h"
#include "shared/source/os_interface/linux/numa_library.h"
#include "shared/source/os_interface/linux/os_inc.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_os_library.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

namespace NEO {

class MockNumaLibrary : public Linux::NumaLibrary {
  public:
    using NumaLibrary::mpolBind;
    using NumaLibrary::mpolDefault;
    using NumaLibrary::mpolFNumaBalancing;
    using NumaLibrary::mpolFRelativeNodes;
    using NumaLibrary::mpolFStaticNodes;
    using NumaLibrary::mpolLocal;
    using NumaLibrary::mpolPreferred;
    using NumaLibrary::mpolPreferredMany;
    using NumaLibrary::nodeOfCpu;
    using NumaLibrary::numaBitmaskFreeFunction;
    using NumaLibrary::numaGetRunNodeMaskFunction;
    using NumaLibrary::numaLoaded;
    using NumaLibrary::procNumaAllNodesPtrStr;
    using NumaLibrary::procNumaNodeToCpusStr;
    using NumaLibrary::procNumaNumPossibleCpusStr;

    static constexpr int mpolInterleave = 3;
    static constexpr uint32_t maxMockNodes = 4;

    explicit MockNumaLibrary(bool withDistance) {
        getMemPolicyRetVal = 0;
        policyMode = mpolDefault;
        policyNodeMask = {};
        currentCpu = 0;
        allNodesMask = {~0ul, ~0ul};
        allNodesPtr = &allNodes;
        possibleCpusRetVal = mockPossibleCpus;
        onlineCpusAtInit = mockPossibleCpus;
        nodeToCpusFailingNode = -1;
        nodeToCpusCalled = 0;
        runNodeMask = {};
        getRunNodeMaskFails = false;
        runNodeMaskFreeCalls = 0;
        for (uint32_t fromNode = 0; fromNode < maxMockNodes; fromNode++) {
            for (uint32_t toNode = 0; toNode < maxMockNodes; toNode++) {
                distances[fromNode][toNode] = (fromNode == toNode) ? localDistance : remoteDistance;
            }
        }

        reinit(withDistance);
    }

    static bool reinit(bool withDistance) {
        MockOsLibrary::loadLibraryNewObject = createOsLibrary(withDistance);
        VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, MockOsLibraryCustom::load};
        return NumaLibrary::init();
    }

    static bool reinitWithout(const char *procName) {
        auto osLibrary = createOsLibrary(true);
        osLibrary->procMap.erase(std::string(procName));
        MockOsLibrary::loadLibraryNewObject = osLibrary;
        VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, MockOsLibraryCustom::load};
        return NumaLibrary::init();
    }

    ~MockNumaLibrary() {
        osLibrary.reset();
        numaLoaded = false;
        getMemPolicyFunction = nullptr;
        numaAvailableFunction = nullptr;
        numaMaxNodeFunction = nullptr;
        numaDistanceFunction = nullptr;
        numaNumPossibleNodesFunction = nullptr;
        numaNumPossibleCpusFunction = nullptr;
        numaNodeToCpusFunction = nullptr;
        numaGetRunNodeMaskFunction = nullptr;
        numaBitmaskFreeFunction = nullptr;
        allowedNodes = nullptr;
        nodeOfCpu = std::vector<std::atomic<int>>{};
        maxNode = -1;
        possibleNodes = 0;
    }

    static MockOsLibraryCustom *createOsLibrary(bool withDistance) {
        auto mockOsLibrary = new MockOsLibraryCustom(nullptr, true);
        mockOsLibrary->procMap[std::string(procGetMemPolicyStr)] = reinterpret_cast<void *>(&MockNumaLibrary::mockGetMemPolicy);
        mockOsLibrary->procMap[std::string(procNumaAvailableStr)] = reinterpret_cast<void *>(&MockNumaLibrary::mockNumaAvailable);
        mockOsLibrary->procMap[std::string(procNumaMaxNodeStr)] = reinterpret_cast<void *>(&MockNumaLibrary::mockNumaMaxNode);
        mockOsLibrary->procMap[std::string(procNumaNumPossibleNodesStr)] = reinterpret_cast<void *>(&MockNumaLibrary::mockNumaNumPossibleNodes);
        mockOsLibrary->procMap[std::string(procNumaGetRunNodeMaskStr)] = reinterpret_cast<void *>(&MockNumaLibrary::mockNumaGetRunNodeMask);
        mockOsLibrary->procMap[std::string(procNumaBitmaskFreeStr)] = reinterpret_cast<void *>(&MockNumaLibrary::mockNumaBitmaskFree);
        mockOsLibrary->procMap[std::string(procNumaNumPossibleCpusStr)] = reinterpret_cast<void *>(&MockNumaLibrary::mockNumaNumPossibleCpus);
        mockOsLibrary->procMap[std::string(procNumaNodeToCpusStr)] = reinterpret_cast<void *>(&MockNumaLibrary::mockNumaNodeToCpus);
        mockOsLibrary->procMap[std::string(procNumaAllNodesPtrStr)] = reinterpret_cast<void *>(&MockNumaLibrary::allNodesPtr);
        if (withDistance) {
            mockOsLibrary->procMap[std::string(procNumaDistanceStr)] = reinterpret_cast<void *>(&MockNumaLibrary::mockNumaDistance);
        }
        return mockOsLibrary;
    }

    static std::array<unsigned long, 2> createNodeMask(const std::vector<uint32_t> &nodes) {
        std::array<unsigned long, 2> nodeMask{};
        for (auto node : nodes) {
            nodeMask[node / bitsPerNodeMaskElement] |= 1ul << (node % bitsPerNodeMaskElement);
        }
        return nodeMask;
    }

    void setPolicy(int mode, const std::vector<uint32_t> &nodes) {
        policyMode = mode;
        policyNodeMask = createNodeMask(nodes);
    }

    void setRunNodes(const std::vector<uint32_t> &nodes) {
        runNodeMask = createNodeMask(nodes);
    }

    void setCurrentNode(uint32_t node) {
        currentCpu = static_cast<int>(node * cpusPerMockNode + cpusPerMockNode - 1);
    }

    static constexpr int localDistance = 10;
    static constexpr int remoteDistance = 21;
    static constexpr int mockMaxNode = static_cast<int>(bitsPerNodeMaskElement) + 1;
    static constexpr int mockPossibleNodes = (mockMaxNode + 1) * static_cast<int>(bitsPerNodeMaskElement) * 2;
    static constexpr uint32_t cpusPerMockNode = 2;
    static constexpr int mockPossibleCpus = (mockMaxNode + 1) * static_cast<int>(cpusPerMockNode);

    static inline long getMemPolicyRetVal = 0;
    static inline int policyMode = mpolDefault;
    static inline std::array<unsigned long, 2> policyNodeMask{};
    static inline std::array<std::array<int, maxMockNodes>, maxMockNodes> distances{};
    static inline int currentCpu = 0;
    static inline std::array<unsigned long, 2> runNodeMask{};
    static inline bool getRunNodeMaskFails = false;
    static inline uint32_t runNodeMaskFreeCalls = 0;
    static inline NumaBitmask runNodeBitmask{};
    static inline std::array<unsigned long, 2> allNodesMask{~0ul, ~0ul};
    static inline NumaBitmask allNodes{sizeof(allNodesMask) * CHAR_BIT, allNodesMask.data()};
    static inline NumaBitmask *allNodesPtr = &allNodes;
    static inline int possibleCpusRetVal = mockPossibleCpus;
    static inline uint32_t onlineCpusAtInit = mockPossibleCpus;
    static inline int nodeToCpusFailingNode = -1;
    static inline uint32_t nodeToCpusCalled = 0;
    VariableBackup<decltype(SysCalls::sysCallsSchedGetCpu)> schedGetCpuBackup{&SysCalls::sysCallsSchedGetCpu, &MockNumaLibrary::mockSchedGetCpu};

    static uint32_t mockNodeOfCpu(uint32_t cpu) { return cpu / cpusPerMockNode; }
    static int mockAccess(const char *pathName, int) {
        unsigned int cpu = 0;
        unsigned int node = 0;
        const auto format = std::string(Os::sysFsSystemCpuPathPrefix) + "/cpu%u/node%u";
        if (std::sscanf(pathName, format.c_str(), &cpu, &node) != 2) {
            return -1;
        }
        return (cpu < static_cast<uint32_t>(mockPossibleCpus) && node == mockNodeOfCpu(cpu)) ? 0 : -1;
    }

  protected:
    static long mockGetMemPolicy(int *mode, unsigned long nodeMask[], unsigned long maxNodeArg, void *, unsigned long) {
        if (maxNodeArg < static_cast<unsigned long>(mockPossibleNodes)) {
            return -1;
        }
        *mode = policyMode;
        nodeMask[0] = policyNodeMask[0];
        nodeMask[1] = policyNodeMask[1];
        return getMemPolicyRetVal;
    }
    static int mockNumaAvailable() { return 0; }
    static int mockNumaMaxNode() { return mockMaxNode; }
    static int mockNumaNumPossibleNodes() { return mockPossibleNodes; }
    static NumaBitmask *mockNumaGetRunNodeMask() {
        if (getRunNodeMaskFails) {
            return nullptr;
        }
        runNodeBitmask.size = runNodeMask.size() * bitsPerNodeMaskElement;
        runNodeBitmask.maskp = runNodeMask.data();
        return &runNodeBitmask;
    }
    static void mockNumaBitmaskFree(NumaBitmask *bitmask) {
        if (bitmask == &runNodeBitmask) {
            runNodeMaskFreeCalls++;
        }
    }
    static int mockNumaNumPossibleCpus() { return possibleCpusRetVal; }
    static int mockNumaNodeToCpus(int node, NumaBitmask *mask) {
        nodeToCpusCalled++;
        if (node == nodeToCpusFailingNode) {
            return -1;
        }
        std::fill_n(mask->maskp, Math::divideAndRoundUp(mask->size, bitsPerNodeMaskElement), 0ul);
        for (uint32_t cpu = 0; cpu < onlineCpusAtInit; cpu++) {
            if (mockNodeOfCpu(cpu) != static_cast<uint32_t>(node)) {
                continue;
            }
            mask->maskp[cpu / bitsPerNodeMaskElement] |= 1ul << (cpu % bitsPerNodeMaskElement);
        }
        return 0;
    }
    static int mockSchedGetCpu() { return currentCpu; }
    static int mockNumaDistance(int fromNode, int toNode) {
        return distances[fromNode][toNode];
    }
};

} // namespace NEO
