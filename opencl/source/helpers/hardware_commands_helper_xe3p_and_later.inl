/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

template <>
template <>
void NEO::HardwareCommandsHelper<NEO::FamilyType>::programInlineData<NEO::FamilyType::COMPUTE_WALKER_2>(
    Kernel &kernel, FamilyType::COMPUTE_WALKER_2 *walkerCmd, uint64_t indirectDataAddress, uint64_t scratchAddress) {

    const auto &kernelDescriptor = kernel.getKernelInfo().kernelDescriptor;
    auto indirectDataPointerAddress = kernelDescriptor.payloadMappings.implicitArgs.indirectDataPointerAddress;
    auto scratchPointerAddress = kernelDescriptor.payloadMappings.implicitArgs.scratchPointerAddress;
    uint8_t *inlineDataPtr = reinterpret_cast<uint8_t *>(walkerCmd->getInlineDataPointer());
    uint32_t inlineDataSize = walkerCmd->getInlineDataSize();

    if (isDefined(indirectDataPointerAddress.pointerSize) && isValidOffset(indirectDataPointerAddress.offset)) {
        uint32_t maxBytesToCopy = std::max(0, static_cast<int32_t>(inlineDataSize - indirectDataPointerAddress.offset));
        memcpy_s(inlineDataPtr + indirectDataPointerAddress.offset, maxBytesToCopy, &indirectDataAddress, indirectDataPointerAddress.pointerSize);
    }
    if (isDefined(scratchPointerAddress.pointerSize) && isValidOffset(scratchPointerAddress.offset) && scratchPointerAddress.offset < inlineDataSize) {
        uint32_t maxBytesToCopy = std::max(0, static_cast<int32_t>(inlineDataSize - scratchPointerAddress.offset));
        memcpy_s(inlineDataPtr + scratchPointerAddress.offset, maxBytesToCopy, &scratchAddress, scratchPointerAddress.pointerSize);
    }
}

template size_t NEO::HardwareCommandsHelper<NEO::FamilyType>::sendIndirectState<NEO::FamilyType::COMPUTE_WALKER_2, NEO::FamilyType::INTERFACE_DESCRIPTOR_DATA_2>(
    LinearStream &commandStream,
    IndirectHeap &dsh,
    IndirectHeap &ioh,
    IndirectHeap &ssh,
    Kernel &kernel,
    uint64_t kernelStartOffset,
    uint32_t simd,
    const size_t localWorkSize[3],
    const uint32_t threadGroupCount,
    const uint64_t offsetInterfaceDescriptorTable,
    uint32_t &interfaceDescriptorIndex,
    PreemptionMode preemptionMode,
    FamilyType::COMPUTE_WALKER_2 *walkerCmd,
    FamilyType::INTERFACE_DESCRIPTOR_DATA_2 *inlineInterfaceDescriptor,
    bool localIdsGenerationByRuntime,
    uint32_t requiredWalkOrder,
    uint64_t scratchAddress,
    const Device &device);

template size_t NEO::HardwareCommandsHelper<NEO::FamilyType>::sendCrossThreadData<NEO::FamilyType::COMPUTE_WALKER_2>(
    IndirectHeap &indirectHeap,
    Kernel &kernel,
    bool inlineDataProgrammingRequired,
    bool localIdsGenerationByRuntime,
    uint32_t requiredWalkOrder,
    FamilyType::COMPUTE_WALKER_2 *walkerCmd,
    uint32_t &sizeCrossThreadData,
    uint64_t scratchAddress,
    const RootDeviceEnvironment &rootDeviceEnvironment);

template size_t NEO::HardwareCommandsHelper<NEO::FamilyType>::sendInterfaceDescriptorData<NEO::FamilyType::COMPUTE_WALKER_2, NEO::FamilyType::INTERFACE_DESCRIPTOR_DATA_2>(
    const IndirectHeap &indirectHeap,
    uint64_t offsetInterfaceDescriptor,
    uint64_t kernelStartOffset,
    size_t sizeCrossThreadData,
    size_t sizePerThreadData,
    size_t bindingTablePointer,
    [[maybe_unused]] size_t offsetSamplerState,
    uint32_t numSamplers,
    const uint32_t threadGroupCount,
    uint32_t numThreadsPerThreadGroup,
    const Kernel &kernel,
    uint32_t bindingTablePrefetchSize,
    PreemptionMode preemptionMode,
    const Device &device,
    FamilyType::COMPUTE_WALKER_2 *walkerCmd,
    FamilyType::INTERFACE_DESCRIPTOR_DATA_2 *inlineInterfaceDescriptor);
