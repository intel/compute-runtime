/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

template <>
void UnitTestHelper<Family>::validateSbaMocs(uint32_t expectedMocs, CommandStreamReceiver &csr) {
}

template <>
std::map<uint32_t, uint32_t> UnitTestHelper<Family>::getIddRegistersPerThreadForNumGrfs();

template <>
uint32_t UnitTestHelper<Family>::getProgrammedGrfValue(CommandStreamReceiver &csr, LinearStream &linearStream) {
    using InterfaceDescriptorType = typename Family::DefaultWalkerType::InterfaceDescriptorType;

    HardwareParse hwParser;
    hwParser.parseCommands<Family>(csr, linearStream);

    auto &idd = *reinterpret_cast<InterfaceDescriptorType *>(hwParser.cmdInterfaceDescriptorData);
    const auto registersPerThread = static_cast<uint32_t>(idd.getRegistersPerThread());
    for (const auto &[numGrf, valueForIdd] : getIddRegistersPerThreadForNumGrfs()) {
        if (valueForIdd == registersPerThread) {
            return numGrf;
        }
    }
    return 0u;
}
