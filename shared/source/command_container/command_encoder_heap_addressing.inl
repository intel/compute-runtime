/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"

#include <bit>

namespace NEO {
template <typename Family>
void EncodeDispatchKernel<Family>::programInlineDataHeapless(uint8_t *inlineDataPtr, EncodeDispatchKernelArgs &args, CommandContainer &container, uint64_t offsetThreadData, uint64_t scratchPtr) {
}

template <typename Family>
bool EncodeDispatchKernel<Family>::getScratchAddressForImmediatePatching(CommandContainer &container, EncodeDispatchKernelArgs &args, uint64_t &scratchAddress, uint32_t &scratchSlot0SizeAllocated) {
    scratchAddress = 0u;
    scratchSlot0SizeAllocated = 0u;
    return true;
}

template <typename Family>
void EncodeDispatchKernel<Family>::patchScratchAddressInImplicitArgs(ImplicitArgs &implicitArgs, uint64_t scratchAddress, bool scratchPtrRequired) {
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
    auto sizeSamplerState = sizeof(SAMPLER_STATE) * samplerCount;
    auto borderColorSize = samplerStateOffset - borderColorOffset;

    SAMPLER_STATE *dstSamplerState = nullptr;
    uint32_t samplerStateOffsetInDsh = 0;

    dsh->align(NEO::EncodeDispatchKernel<Family>::getDefaultDshAlignment());
    uint32_t borderColorOffsetInDsh = 0;
    auto borderColor = ptrOffset(kernelDynamicStateHeap, borderColorOffset);

    auto &hwInfo = *rootDeviceEnvironment.getHardwareInfo();

    if (!bindlessHeapHelper || (!bindlessHeapHelper->isGlobalDshSupported())) {
        borderColorOffsetInDsh = static_cast<uint32_t>(dsh->getUsed());
        // add offset of graphics allocation base address relative to heap base address
        if (bindlessHeapHelper) {
            borderColorOffsetInDsh += static_cast<uint32_t>(ptrDiff(dsh->getGpuBase(), bindlessHeapHelper->getGlobalHeapsBase()));
        }
        auto borderColorDst = dsh->getSpace(borderColorSize);
        memcpy_s(borderColorDst, borderColorSize, borderColor, borderColorSize);

        dsh->align(InterfaceDescriptorTraits<INTERFACE_DESCRIPTOR_DATA>::samplerStatePointerAlignSize);
        samplerStateOffsetInDsh = static_cast<uint32_t>(dsh->getUsed());

        dstSamplerState = reinterpret_cast<SAMPLER_STATE *>(dsh->getSpace(sizeSamplerState));
    } else {
        auto borderColorState = static_cast<const typename Family::SAMPLER_BORDER_COLOR_STATE *>(borderColor);
        const auto borderColorAlpha = std::bit_cast<float>(borderColorState->getBorderColorAlpha());
        UNRECOVERABLE_IF(std::bit_cast<float>(borderColorState->getBorderColorRed()) != 0.0f ||
                         std::bit_cast<float>(borderColorState->getBorderColorGreen()) != 0.0f ||
                         std::bit_cast<float>(borderColorState->getBorderColorBlue()) != 0.0f ||
                         (borderColorAlpha != 0.0f && borderColorAlpha != 1.0f));
        borderColorOffsetInDsh = borderColorAlpha == 0.0f ? bindlessHeapHelper->getDefaultBorderColorOffset() : bindlessHeapHelper->getAlphaBorderColorOffset();
        dshAlign(dsh);
        auto samplerStateInDsh = bindlessHeapHelper->allocateSSInHeap(sizeSamplerState, nullptr, BindlessHeapsHelper::BindlesHeapType::globalDsh);
        UNRECOVERABLE_IF(samplerStateInDsh.ssPtr == nullptr);
        dstSamplerState = reinterpret_cast<SAMPLER_STATE *>(samplerStateInDsh.ssPtr);
        samplerStateOffsetInDsh = static_cast<uint32_t>(samplerStateInDsh.surfaceStateOffset);
    }

    auto &helper = rootDeviceEnvironment.getHelper<ProductHelper>();
    auto srcSamplerState = reinterpret_cast<const SAMPLER_STATE *>(ptrOffset(kernelDynamicStateHeap, samplerStateOffset));
    for (uint32_t i = 0; i < samplerCount; i++) {
        SAMPLER_STATE state = srcSamplerState[i];
        setSamplerStateBorderColorOffset(&state, borderColorOffsetInDsh);
        helper.adjustSamplerState(&state, hwInfo);
        dstSamplerState[i] = state;
    }

    return samplerStateOffsetInDsh;
}

template <typename Family>
size_t EncodeStates<Family>::getSizeRequiredSamplerStates(const KernelDescriptor &kernelDescriptor) {
    const auto &samplerTable = kernelDescriptor.payloadMappings.samplerTable;
    auto size = alignUp(static_cast<size_t>(samplerTable.tableOffset - samplerTable.borderColor), EncodeDispatchKernel<Family>::getDefaultDshAlignment());
    size += samplerTable.numSamplers * getSamplerStateSize();
    return alignUp(size, InterfaceDescriptorTraits<INTERFACE_DESCRIPTOR_DATA>::samplerStatePointerAlignSize);
}

template <typename Family>
uint32_t EncodeStates<Family>::getSamplerBorderColorStateSize() {
    return SamplerConstants::borderColorStateSize;
}

} // namespace NEO
