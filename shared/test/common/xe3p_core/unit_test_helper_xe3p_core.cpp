/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/walker_partition_interface.h"
#include "shared/source/command_container/walker_partition_xehp_and_later.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/xe3p_core/hw_cmds_base.h"
#include "shared/source/xe3p_core/hw_info_xe3p_core.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/helpers/unit_test_helper.inl"
#include "shared/test/common/helpers/unit_test_helper_xe2_and_later.inl"
#include "shared/test/common/helpers/unit_test_helper_xe3p_core_and_later.inl"
#include "shared/test/common/helpers/unit_test_helper_xe_hpc_and_later.inl"
#include "shared/test/common/helpers/unit_test_helper_xehp_and_later.inl"

using Family = NEO::Xe3pCoreFamily;

namespace NEO {

#include "shared/test/common/helpers/unit_test_helper_xe3_and_later.inl"

template <>
uint32_t UnitTestHelper<Family>::getInlineDataSize(bool isHeaplessEnabled) {
    using COMPUTE_WALKER_2 = typename Family::COMPUTE_WALKER_2;
    return COMPUTE_WALKER_2::getInlineDataSize();
}

template <>
std::map<uint32_t, uint32_t> UnitTestHelper<Family>::getIddRegistersPerThreadForNumGrfs() {
    using REGISTERS_PER_THREAD = typename Family::INTERFACE_DESCRIPTOR_DATA_2::REGISTERS_PER_THREAD;

    return {{32u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_32},
            {64u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_64},
            {96u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_96},
            {128u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_128},
            {160u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_160},
            {192u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_192},
            {256u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_256},
            {320u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_320},
            {448u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_448},
            {512u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_512}};
}

template <>
std::map<uint32_t, uint32_t> UnitTestHelper<Family>::getMaxThreadsPerEuForNumGrfs() {
    return {{32u, 10u}, {64u, 10u}, {96u, 10u}, {128u, 8u}, {160u, 6u}, {192u, 5u}, {256u, 4u}, {320u, 2u}, {448u, 2u}, {512u, 2u}};
}

template <>
uint64_t UnitTestHelper<Family>::getWalkerPartitionEstimateSpaceRequiredInCommandBuffer(bool isHeaplessEnabled, WalkerPartition::WalkerPartitionArgs &testArgs) {
    using COMPUTE_WALKER_2 = typename Family::COMPUTE_WALKER_2;
    return WalkerPartition::estimateSpaceRequiredInCommandBuffer<Family, COMPUTE_WALKER_2>(testArgs);
}

template <>
GenCmdList::iterator UnitTestHelper<Family>::findWalkerTypeCmd(GenCmdList::iterator begin, GenCmdList::iterator end) {

    auto walkerIt = find<typename Family::COMPUTE_WALKER_2 *>(begin, end);

    return walkerIt;
}

template <>
std::vector<GenCmdList::iterator> UnitTestHelper<Family>::findAllWalkerTypeCmds(GenCmdList::iterator begin, GenCmdList::iterator end) {
    auto cmds = findAll<typename Family::COMPUTE_WALKER_2 *>(begin, end);
    return cmds;
}

template <>
size_t UnitTestHelper<Family>::getWalkerSize(bool isHeaplessEnabled) {
    using COMPUTE_WALKER_2 = typename Family::COMPUTE_WALKER_2;

    return sizeof(COMPUTE_WALKER_2);
}

template <>
void UnitTestHelper<Family>::getSpaceAndInitWalkerCmd(LinearStream &stream, bool heapless) {
    using COMPUTE_WALKER_2 = typename Family::COMPUTE_WALKER_2;

    *stream.getSpaceForCmd<COMPUTE_WALKER_2>() = Family::template getInitGpuWalker<COMPUTE_WALKER_2>();
}

template <>
void *UnitTestHelper<Family>::getInitWalkerCmd(bool heapless) {
    using COMPUTE_WALKER_2 = typename Family::COMPUTE_WALKER_2;
    return new COMPUTE_WALKER_2;
}

template <>
template <typename WalkerType>
uint64_t UnitTestHelper<Family>::getWalkerActivePostSyncAddress(WalkerType *walkerCmd) {

    using PostSyncData = typename Family::POSTSYNC_DATA_2;
    const std::array<PostSyncData *, 4> postSyncTable = {{{&walkerCmd->getPostSyncOpn3()},
                                                          {&walkerCmd->getPostSyncOpn2()},
                                                          {&walkerCmd->getPostSyncOpn1()},
                                                          {&walkerCmd->getPostSync()}}};
    for (auto &postSync : postSyncTable) {
        if (postSync->getDestinationAddress() != 0) {
            return postSync->getDestinationAddress();
        }
    }
    return 0;
}

template struct UnitTestHelper<Family>;

template uint64_t UnitTestHelper<Family>::getWalkerActivePostSyncAddress<Family::COMPUTE_WALKER_2>(Family::COMPUTE_WALKER_2 *walkerCmd);
} // namespace NEO
