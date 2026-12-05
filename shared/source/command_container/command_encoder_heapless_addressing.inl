/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/cmdcontainer.h"
#include "shared/source/command_container/command_encoder.h"
#include "shared/source/command_stream/command_stream_receiver.h"

#include "implicit_args.h"

namespace NEO {

template <typename Family>
void EncodeDispatchKernel<Family>::programInlineDataHeapless(uint8_t *inlineDataPtr, EncodeDispatchKernelArgs &args, CommandContainer &container, uint64_t offsetThreadData, uint64_t scratchPtr) {

    if (!args.makeCommandView) {
        const auto &kernelDescriptor = args.dispatchInterface->getKernelDescriptor();
        auto indirectDataPointerAddress = kernelDescriptor.payloadMappings.implicitArgs.indirectDataPointerAddress;
        auto heap = container.getIndirectHeap(HeapType::indirectObject);
        auto indirectDataAddress = heap->getHeapGpuBase() + offsetThreadData;
        uint32_t inlineDataSize = DefaultWalkerType::getInlineDataSize();
        if (isDefined(indirectDataPointerAddress.pointerSize) && isValidOffset(indirectDataPointerAddress.offset)) {
            uint32_t maxBytesToCopy = std::max(0, static_cast<int32_t>(inlineDataSize - indirectDataPointerAddress.offset));
            memcpy_s(inlineDataPtr + indirectDataPointerAddress.offset, maxBytesToCopy, &indirectDataAddress, indirectDataPointerAddress.pointerSize);
        }

        if (args.immediateScratchAddressPatching) {
            auto scratchPointerAddress = kernelDescriptor.payloadMappings.implicitArgs.scratchPointerAddress;
            if (isDefined(scratchPointerAddress.pointerSize) && isValidOffset(scratchPointerAddress.offset) &&
                (static_cast<uint32_t>(scratchPointerAddress.offset) + scratchPointerAddress.pointerSize <= inlineDataSize)) {
                uint32_t maxBytesToCopy = std::max(0, static_cast<int32_t>(inlineDataSize - scratchPointerAddress.offset));
                memcpy_s(inlineDataPtr + scratchPointerAddress.offset, maxBytesToCopy, &scratchPtr, scratchPointerAddress.pointerSize);
            }
        }
    }
}

template <typename Family>
bool EncodeDispatchKernel<Family>::getScratchAddressForImmediatePatching(CommandContainer &container, EncodeDispatchKernelArgs &args, uint64_t &scratchAddress, uint32_t &scratchSlot0SizeAllocated) {

    scratchAddress = 0u;
    scratchSlot0SizeAllocated = 0u;

    if (args.immediateScratchAddressPatching) {
        const auto &kernelDescriptor = args.dispatchInterface->getKernelDescriptor();
        auto requiredScratchSlot0Size = kernelDescriptor.kernelAttributes.perThreadScratchSize[0];
        auto requiredScratchSlot1Size = kernelDescriptor.kernelAttributes.perThreadScratchSize[1];
        auto csr = container.getImmediateCmdListCsr();
        NEO::IndirectHeap *ssh = nullptr;
        if (csr->getGlobalStatelessHeapAllocation() != nullptr) {
            ssh = csr->getGlobalStatelessHeap();
        } else {
            ssh = args.surfaceStateHeap ? args.surfaceStateHeap : container.getIndirectHeap(HeapType::surfaceState);
        }

        if (!EncodeDispatchKernel<Family>::setScratchAddress(scratchAddress, requiredScratchSlot0Size, requiredScratchSlot1Size, ssh, *csr)) {
            return false;
        }

        scratchSlot0SizeAllocated = csr->getPerThreadScratchSizeSlot0Allocated();
    }

    return true;
}

template <typename Family>
void EncodeDispatchKernel<Family>::patchScratchAddressInImplicitArgs(ImplicitArgs &implicitArgs, uint64_t scratchAddress, bool scratchPtrPatchingRequired) {

    if (scratchPtrPatchingRequired) {
        implicitArgs.setScratchBufferPtr(scratchAddress);
    }
}

template <typename Family>
uint32_t EncodeStates<Family>::copySamplerState(IndirectHeap *dsh,
                                                uint32_t samplerStateOffset,
                                                uint32_t samplerCount,
                                                uint32_t borderColorOffset,
                                                const void *kernelDynamicStateHeap,
                                                BindlessHeapsHelper *bindlessHeapHelper,
                                                const RootDeviceEnvironment &rootDeviceEnvironment) {
    using SAMPLER_STATE = typename Family::SAMPLER_STATE;
    const auto sizeSamplerState = sizeof(SAMPLER_STATE) * samplerCount;
    SAMPLER_STATE *dstSamplerState = nullptr;
    uint32_t samplerStateOffsetInDsh = 0;

    if (bindlessHeapHelper && bindlessHeapHelper->isGlobalDshSupported()) {
        auto samplerStateInDsh = bindlessHeapHelper->allocateSSInHeap(sizeSamplerState, nullptr, BindlessHeapsHelper::BindlesHeapType::globalDsh);
        UNRECOVERABLE_IF(samplerStateInDsh.ssPtr == nullptr);
        dstSamplerState = reinterpret_cast<SAMPLER_STATE *>(samplerStateInDsh.ssPtr);
        samplerStateOffsetInDsh = static_cast<uint32_t>(samplerStateInDsh.surfaceStateOffset);
    } else {
        dsh->align(NEO::EncodeDispatchKernel<Family>::getDefaultDshAlignment());
        samplerStateOffsetInDsh = static_cast<uint32_t>(dsh->getUsed());
        dstSamplerState = reinterpret_cast<SAMPLER_STATE *>(dsh->getSpace(sizeSamplerState));
    }

    const auto &productHelper = rootDeviceEnvironment.getHelper<ProductHelper>();
    const auto &hwInfo = *rootDeviceEnvironment.getHardwareInfo();
    const auto srcSamplerState = reinterpret_cast<const SAMPLER_STATE *>(ptrOffset(kernelDynamicStateHeap, samplerStateOffset));
    for (uint32_t i = 0; i < samplerCount; i++) {
        SAMPLER_STATE state = srcSamplerState[i];
        productHelper.adjustSamplerState(&state, hwInfo);
        dstSamplerState[i] = state;
    }

    return samplerStateOffsetInDsh;
}

template <typename Family>
size_t EncodeStates<Family>::getSizeRequiredSamplerStates(const KernelDescriptor &kernelDescriptor) {
    return alignUp(kernelDescriptor.payloadMappings.samplerTable.numSamplers * getSamplerStateSize(), EncodeDispatchKernel<Family>::getDefaultDshAlignment());
}

template <typename Family>
uint32_t EncodeStates<Family>::getSamplerBorderColorStateSize() {
    return 0u;
}

} // namespace NEO
