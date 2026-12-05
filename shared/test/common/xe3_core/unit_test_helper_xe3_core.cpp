/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/xe3_core/hw_cmds_base.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/helpers/unit_test_helper.inl"
#include "shared/test/common/helpers/unit_test_helper_from_gen12lp_to_xe3_core.inl"
#include "shared/test/common/helpers/unit_test_helper_xe2_and_later.inl"
#include "shared/test/common/helpers/unit_test_helper_xe_hpc_and_later.inl"
#include "shared/test/common/helpers/unit_test_helper_xehp_and_later.inl"

using Family = NEO::Xe3CoreFamily;

namespace NEO {

#include "shared/test/common/helpers/unit_test_helper_xe3_and_later.inl"

template <>
std::map<uint32_t, uint32_t> UnitTestHelper<Family>::getIddRegistersPerThreadForNumGrfs() {
    using REGISTERS_PER_THREAD = typename Family::INTERFACE_DESCRIPTOR_DATA::REGISTERS_PER_THREAD;

    return {{32u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_32},
            {64u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_64},
            {96u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_96},
            {128u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_128},
            {160u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_160},
            {192u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_192},
            {256u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_256},
            {512u, REGISTERS_PER_THREAD::REGISTERS_PER_THREAD_REGISTERS_512}};
}

template <>
std::map<uint32_t, uint32_t> UnitTestHelper<Family>::getMaxThreadsPerEuForNumGrfs() {
    return {{32u, 10u}, {64u, 10u}, {96u, 10u}, {128u, 8u}, {160u, 6u}, {192u, 5u}, {256u, 4u}, {320u, 2u}, {448u, 2u}, {512u, 2u}};
}

template struct UnitTestHelper<Family>;
template struct UnitTestHelperWithHeap<Family>;

template uint64_t UnitTestHelper<Family>::getWalkerActivePostSyncAddress<Family::COMPUTE_WALKER>(Family::COMPUTE_WALKER *walkerCmd);
} // namespace NEO
