/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/kernel/leo_kernel.h"

#include "shared/source/command_container/cmdcontainer.h"
#include "shared/source/command_container/implicit_scaling.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/kernel_helpers.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/program/kernel_info.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"
#include "level_zero/api/opencl/source/helpers/leo_info_writer.h"
#include "level_zero/api/opencl/source/kernel/leo_kernel_info_cl.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/sampler/leo_sampler.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/device/device.h"

#include <algorithm>
#include <array>
#include <functional>
#include <numeric>
#include <ranges>

namespace NEO {
namespace LEO {

namespace {

template <typename CallT>
cl_int callForEachKernelHandle(const std::map<uint32_t, ze_kernel_handle_t> &kernelHandles, CallT &&call) {
    cl_int result = CL_SUCCESS;
    for (const auto &[rootDeviceIndex, kernelHandle] : kernelHandles) {
        const auto ret = L0ToClResultMapper(call(rootDeviceIndex, kernelHandle));
        if (ret != CL_SUCCESS) {
            result = ret;
        }
    }
    return result;
}

template <typename ObjectT>
cl_int setPerDeviceHandleArgument(const std::map<uint32_t, ze_kernel_handle_t> &kernelHandles, uint32_t argIndex, const ObjectT &object) {
    return callForEachKernelHandle(kernelHandles, [&object, argIndex](uint32_t rootDeviceIndex, ze_kernel_handle_t kernelHandle) {
        const auto objectHandle = object.getL0Handle(rootDeviceIndex);
        return zeKernelSetArgumentValue(kernelHandle, argIndex, sizeof(objectHandle), &objectHandle);
    });
}

bool hasZeroSize(const size_t *sizes, cl_uint workDim) {
    return std::find(sizes, sizes + workDim, size_t{0}) != sizes + workDim;
}

cl_int validateNumDimensions(const ClDevice *clDevice, size_t numDimensions) {
    if (nullptr == clDevice) {
        return CL_INVALID_DEVICE;
    }
    if (numDimensions == 0 ||
        numDimensions > static_cast<size_t>(clDevice->getDeviceInfo().maxWorkItemDimensions)) {
        return CL_INVALID_VALUE;
    }
    return CL_SUCCESS;
}

template <typename ImageArgsT>
auto lowerBoundImageArg(ImageArgsT &imageArgs, uint32_t argIndex) {
    return std::lower_bound(imageArgs.begin(), imageArgs.end(), argIndex,
                            [](const auto &entry, uint32_t index) { return entry.first < index; });
}

} // namespace

Kernel::Kernel(std::map<uint32_t, ze_kernel_handle_t> kernelHandles, Program *program)
    : argsSet(toL0Object(kernelHandles.begin()->second)->getPrivateState().kernelArgHandlers.size(), false),
      kernelHandles(std::move(kernelHandles)), program(program) {
    program->incRefInternal();
    program->retainForKernel();
}

Kernel::Kernel(Kernel *sourceKernel)
    : clonedFromKernel(sourceKernel),
      argsSet(sourceKernel->argsSet),
      numArgsSet(sourceKernel->numArgsSet),
      imageArgs(sourceKernel->imageArgs),
      sharedObjArgs(sourceKernel->sharedObjArgs),
      svmExecInfoAllocations(sourceKernel->svmExecInfoAllocations),
      usmExecInfoAllocations(sourceKernel->usmExecInfoAllocations),
      svmExecInfoHasSharedSystemPointer(sourceKernel->svmExecInfoHasSharedSystemPointer),
      usmExecInfoHasSharedSystemPointer(sourceKernel->usmExecInfoHasSharedSystemPointer),
      program(sourceKernel->program),
      executionType(sourceKernel->executionType) {
    for (const auto &[rootDeviceIndex, kernelHandle] : sourceKernel->kernelHandles) {
        this->kernelHandles[rootDeviceIndex] = toL0Object(kernelHandle)->makeDependentClone().release();
    }
    this->clonedFromKernel->incRefInternal();
    program->incRefInternal();
    program->retainForKernel();
}

Kernel::~Kernel() {
    for (const auto kernelHandle : this->kernelHandles | std::views::values) {
        zeKernelDestroy(kernelHandle);
    }
    if (this->clonedFromKernel) {
        this->clonedFromKernel->decRefInternal();
    }
    program->releaseForKernel();
    program->decRefInternal();
}

cl_int Kernel::getInfo(cl_kernel_info paramName, size_t paramValueSize,
                       void *paramValue, size_t *paramValueSizeRet) const {
    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);
    const auto &kernelImmData = *getL0Object()->getImmutableData();
    const auto &kernelInfo = *kernelImmData.getKernelInfo();
    const auto &kernelMetadata = kernelInfo.kernelDescriptor.kernelMetadata;

    switch (paramName) {
    case CL_KERNEL_FUNCTION_NAME:
        return infoWriter.writeString(kernelMetadata.kernelName);

    case CL_KERNEL_NUM_ARGS:
        return infoWriter.writeValue(static_cast<cl_uint>(kernelInfo.kernelDescriptor.payloadMappings.explicitArgs.size()));

    case CL_KERNEL_CONTEXT:
        return infoWriter.writeValue<const _cl_context *>(program->getContext());

    case CL_KERNEL_PROGRAM:
        return infoWriter.writeValue<const _cl_program *>(program);

    case CL_KERNEL_REFERENCE_COUNT:
        return infoWriter.writeValue(static_cast<cl_uint>(this->getRefApiCount()));

    case CL_KERNEL_ATTRIBUTES:
        return infoWriter.writeString(kernelMetadata.kernelLanguageAttributes);

    case CL_KERNEL_BINARY_PROGRAM_INTEL:
        return infoWriter.writeBytes(kernelInfo.heapInfo.pKernelHeap, kernelInfo.heapInfo.kernelHeapSize);

    case CL_KERNEL_BINARY_GPU_ADDRESS_INTEL: {
        const auto gmmHelper = program->getContext()->getClDevice()->getL0Object()->getNEODevice()->getGmmHelper();
        const uint64_t nonCanonizedGpuAddress = gmmHelper->decanonize(kernelImmData.getIsaGraphicsAllocation()->getGpuAddress() + kernelImmData.getIsaOffsetInParentAllocation());
        return infoWriter.writeValue(nonCanonizedGpuAddress);
    }

    default:
        return CL_INVALID_VALUE;
    }
}

cl_int Kernel::getWorkGroupInfo(cl_device_id device,
                                cl_kernel_work_group_info paramName,
                                size_t inputValueSize,
                                const void *inputValue,
                                size_t paramValueSize,
                                void *paramValue,
                                size_t *paramValueSizeRet) const {
    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);
    const auto &kernelInfo = *getL0Object()->getImmutableData()->getKernelInfo();
    const auto maxSimdSize = static_cast<size_t>(kernelInfo.getMaxSimdSize());
    size_t numDimensions = 0u;

    auto pDevice = NEO::LEO::castToObject<NEO::LEO::ClDevice>(device);
    if ((paramName == CL_KERNEL_MAX_SUB_GROUP_SIZE_FOR_NDRANGE_KHR) ||
        (paramName == CL_KERNEL_SUB_GROUP_COUNT_FOR_NDRANGE_KHR)) {
        if (!inputValue) {
            return CL_INVALID_VALUE;
        }
        if (inputValueSize % sizeof(size_t) != 0) {
            return CL_INVALID_VALUE;
        }
        numDimensions = inputValueSize / sizeof(size_t);
        if (const auto ret = validateNumDimensions(pDevice, numDimensions); ret != CL_SUCCESS) {
            return ret;
        }
    }

    if (paramName == CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT) {
        if (!inputValue || inputValueSize != sizeof(size_t)) {
            return CL_INVALID_VALUE;
        }
        if (!paramValue) {
            return CL_INVALID_VALUE;
        }
        if (paramValueSize % sizeof(size_t) != 0) {
            return CL_INVALID_VALUE;
        }
        numDimensions = paramValueSize / sizeof(size_t);
        if (const auto ret = validateNumDimensions(pDevice, numDimensions); ret != CL_SUCCESS) {
            return ret;
        }
    }

    ze_kernel_properties_t kernelProperties{ZE_STRUCTURE_TYPE_KERNEL_PROPERTIES};
    ze_kernel_max_group_size_properties_ext_t kernelMaxGroupSizeProperties{ZE_STRUCTURE_TYPE_KERNEL_MAX_GROUP_SIZE_EXT_PROPERTIES};
    kernelProperties.pNext = &kernelMaxGroupSizeProperties;
    ze_kernel_preferred_group_size_properties_t kernelPreferredGroupSizeProperties{ZE_STRUCTURE_TYPE_KERNEL_PREFERRED_GROUP_SIZE_PROPERTIES};
    kernelMaxGroupSizeProperties.pNext = &kernelPreferredGroupSizeProperties;
    const auto rootDeviceIndex = pDevice ? pDevice->getRootDeviceIndex() : this->program->getContext()->getDefaultRootDeviceIndex();
    zeKernelGetProperties(this->getL0Handle(rootDeviceIndex), &kernelProperties);

    switch (paramName) {
    case CL_KERNEL_WORK_GROUP_SIZE:
        return infoWriter.writeValue(static_cast<size_t>(kernelMaxGroupSizeProperties.maxGroupSize));

    case CL_KERNEL_COMPILE_WORK_GROUP_SIZE:
        return infoWriter.writeValue(std::array<size_t, 3>{kernelProperties.requiredGroupSizeX, kernelProperties.requiredGroupSizeY, kernelProperties.requiredGroupSizeZ});

    case CL_KERNEL_PREFERRED_WORK_GROUP_SIZE_MULTIPLE:
        return infoWriter.writeValue(static_cast<size_t>(kernelPreferredGroupSizeProperties.preferredMultiple));

    case CL_KERNEL_LOCAL_MEM_SIZE:
        return infoWriter.writeValue(static_cast<cl_ulong>(kernelProperties.localMemSize));

    case CL_KERNEL_SPILL_MEM_SIZE_INTEL:
        return infoWriter.writeValue(static_cast<cl_ulong>(kernelProperties.spillMemSize));

    case CL_KERNEL_PRIVATE_MEM_SIZE:
        return infoWriter.writeValue(static_cast<cl_ulong>(kernelProperties.privateMemSize));

    case CL_KERNEL_MAX_NUM_SUB_GROUPS:
        return infoWriter.writeValue(static_cast<size_t>(kernelProperties.maxNumSubgroups));

    case CL_KERNEL_COMPILE_NUM_SUB_GROUPS:
        return infoWriter.writeValue(static_cast<size_t>(kernelProperties.requiredNumSubGroups));

    case CL_KERNEL_COMPILE_SUB_GROUP_SIZE_INTEL:
        return infoWriter.writeValue(static_cast<size_t>(kernelProperties.requiredSubgroupSize));

    case CL_KERNEL_MAX_SUB_GROUP_SIZE_FOR_NDRANGE_KHR:
        return infoWriter.writeValue(maxSimdSize);

    case CL_KERNEL_SUB_GROUP_COUNT_FOR_NDRANGE_KHR: {
        const auto ndrangeSizes = static_cast<const size_t *>(inputValue);
        const auto wgs = std::reduce(ndrangeSizes, ndrangeSizes + numDimensions, size_t{1}, std::multiplies<>{});
        return infoWriter.writeValue((wgs / maxSimdSize) + std::min(static_cast<size_t>(1), wgs % maxSimdSize)); // add 1 if WGS % maxSimdSize != 0
    }

    case CL_KERNEL_EU_THREAD_COUNT_INTEL:
        return infoWriter.writeValue(kernelInfo.kernelDescriptor.kernelAttributes.numThreadsRequired);

    case CL_KERNEL_REGISTER_COUNT_INTEL:
        return infoWriter.writeValue(static_cast<cl_uint>(kernelInfo.kernelDescriptor.kernelAttributes.numGrfRequired));

    case CL_KERNEL_LOCAL_SIZE_FOR_SUB_GROUP_COUNT: {
        const auto maxRequiredWorkGroupSize = static_cast<size_t>(kernelInfo.getMaxRequiredWorkGroupSize(kernelMaxGroupSizeProperties.maxGroupSize));
        const auto subGroupsNum = *static_cast<const size_t *>(inputValue);
        auto workGroupSize = subGroupsNum * maxSimdSize;
        // return workgroup size in first dimension, the rest shall be 1 in positive case
        if (workGroupSize > maxRequiredWorkGroupSize) {
            workGroupSize = 0;
        }
        // If no work group size can accommodate the requested number of subgroups, return 0 in each element of the returned array.
        const size_t remainingDimensionsSize = (workGroupSize > 0) ? 1u : 0u;
        const std::array<size_t, 3> localSizeForSubGroupCount = {workGroupSize, remainingDimensionsSize, remainingDimensionsSize};
        return infoWriter.writeBytes(localSizeForSubGroupCount.data(), sizeof(size_t) * numDimensions);
    }

    default:
        return CL_INVALID_VALUE;
    }
}

cl_int Kernel::getArgInfo(cl_uint argIndex, cl_kernel_arg_info paramName, size_t paramValueSize,
                          void *paramValue, size_t *paramValueSizeRet) const {
    const auto &kernelInfo = *getL0Object()->getImmutableData()->getKernelInfo();
    const auto &args = kernelInfo.kernelDescriptor.payloadMappings.explicitArgs;

    if (argIndex >= args.size()) {
        return CL_INVALID_ARG_INDEX;
    }

    getL0Object()->populateMetadata();

    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);
    const auto &argTraits = args[argIndex].getTraits();
    const auto &argMetadata = kernelInfo.kernelDescriptor.explicitArgsExtendedMetadata[argIndex];

    switch (paramName) {
    case CL_KERNEL_ARG_ADDRESS_QUALIFIER:
        return infoWriter.writeValue(asClKernelArgAddressQualifier(argTraits.getAddressQualifier()));

    case CL_KERNEL_ARG_ACCESS_QUALIFIER:
        return infoWriter.writeValue(asClKernelArgAccessQualifier(argTraits.getAccessQualifier()));

    case CL_KERNEL_ARG_TYPE_QUALIFIER:
        return infoWriter.writeValue(asClKernelArgTypeQualifier(argTraits.typeQualifiers));

    case CL_KERNEL_ARG_TYPE_NAME:
        return infoWriter.writeString(argMetadata.type);

    case CL_KERNEL_ARG_NAME:
        return infoWriter.writeString(argMetadata.argName);

    default:
        return CL_INVALID_VALUE;
    }
}

cl_int Kernel::getSuggestedLocalWorkSize(const ClDevice &clDevice, cl_uint workDim, const size_t *globalWorkSize,
                                         size_t *suggestedLocalWorkSize) {
    if (nullptr == suggestedLocalWorkSize) {
        return CL_INVALID_VALUE;
    }
    if (nullptr == globalWorkSize) {
        return CL_INVALID_GLOBAL_WORK_SIZE;
    }
    if (0u == workDim || workDim > 3u) {
        return CL_INVALID_WORK_DIMENSION;
    }
    if (this->kernelHandles.empty()) {
        return CL_INVALID_KERNEL;
    }
    auto lock = this->takeOwnership();

    std::array<uint32_t, 3> globalSize = {1, 1, 1};
    for (auto dim = 0u; dim < workDim; ++dim) {
        if (0u == globalWorkSize[dim] ||
            globalWorkSize[dim] > std::numeric_limits<uint32_t>::max()) {
            return CL_INVALID_GLOBAL_WORK_SIZE;
        }
        globalSize[dim] = static_cast<uint32_t>(globalWorkSize[dim]);
    }

    auto l0Kernel = this->getL0Object(clDevice.getRootDeviceIndex());
    const auto &requiredWorkgroupSize = l0Kernel->getKernelDescriptor().kernelAttributes.requiredWorkgroupSize;

    std::array<uint32_t, 3> suggestedGroupSize = {1, 1, 1};
    if (0u != requiredWorkgroupSize[0]) {
        suggestedGroupSize = toUint32Dims(workDim, requiredWorkgroupSize, 1u);
    } else {
        auto ret = l0Kernel->suggestGroupSize(globalSize[0], globalSize[1], globalSize[2], workDim,
                                              &suggestedGroupSize[0], &suggestedGroupSize[1], &suggestedGroupSize[2]);
        if (ZE_RESULT_SUCCESS != ret) {
            return L0ToClResultMapper(ret);
        }
    }

    std::copy_n(suggestedGroupSize.begin(), workDim, suggestedLocalWorkSize);
    return CL_SUCCESS;
}

cl_int Kernel::setupDispatch(const ClDevice &clDevice, cl_uint workDim, const size_t *globalWorkOffset,
                             const size_t *globalWorkSize, const size_t *localWorkSize, ze_group_count_t &groupCount,
                             std::optional<L0::CmdListNonUniformLaunchArgs> *nonUniformLaunchArgs) {
    UNRECOVERABLE_IF(workDim > 3u);
    const auto rootDeviceIndex = clDevice.getRootDeviceIndex();
    auto kernelHandle = this->getL0Handle(rootDeviceIndex);

    const auto gwo = globalWorkOffset ? toUint32Dims(workDim, globalWorkOffset, 0u) : std::array<uint32_t, 3>{};
    zeKernelSetGlobalOffsetExp(kernelHandle, gwo[0], gwo[1], gwo[2]);

    std::array<uint32_t, 3> lws = {1, 1, 1};
    if (localWorkSize) {
        if (hasZeroSize(localWorkSize, workDim)) [[unlikely]] {
            return CL_INVALID_WORK_GROUP_SIZE;
        }
        lws = toUint32Dims(workDim, localWorkSize, 1u);
    } else if (const auto &requiredWorkgroupSize = this->getL0Object()->getKernelDescriptor().kernelAttributes.requiredWorkgroupSize; requiredWorkgroupSize[0]) {
        lws = toUint32Dims(workDim, requiredWorkgroupSize, 1u);
    } else {
        const auto gws = toUint32Dims(workDim, globalWorkSize, 1u);
        auto ret = toL0Object(kernelHandle)->suggestGroupSize(gws[0], gws[1], gws[2], workDim, &lws[0], &lws[1], &lws[2]);
        if (ret != ZE_RESULT_SUCCESS) {
            return L0ToClResultMapper(ret);
        }
    }

    auto ret = zeKernelSetGroupSize(kernelHandle, lws[0], lws[1], lws[2]);
    if (ret != ZE_RESULT_SUCCESS) {
        return L0ToClResultMapper(ret);
    }

    std::array<size_t, 3> groupCounts = {1, 1, 1};
    std::array<size_t, 3> remainders = {0, 0, 0};
    for (cl_uint i = 0; i < workDim; ++i) {
        groupCounts[i] = globalWorkSize[i] / lws[i];
        remainders[i] = globalWorkSize[i] % lws[i];
    }
    groupCount = {static_cast<uint32_t>(groupCounts[0]), static_cast<uint32_t>(groupCounts[1]), static_cast<uint32_t>(groupCounts[2])};

    for (cl_uint i = 0; i < workDim; ++i) {
        if (remainders[i] != 0) [[unlikely]] {
            return nonUniformLaunchArgs ? this->setupNonUniformDispatch(clDevice, workDim, globalWorkSize, lws.data(), *nonUniformLaunchArgs) : CL_INVALID_WORK_GROUP_SIZE;
        }
        // ze_group_count_t is 32 bit, so a group count that does not fit cannot be dispatched
        if (!NEO::LEO::fitsInUint32(groupCounts[i])) [[unlikely]] {
            return CL_OUT_OF_RESOURCES;
        }
    }
    return CL_SUCCESS;
}

cl_int Kernel::setupNonUniformDispatch(const ClDevice &clDevice, cl_uint workDim, const size_t *globalWorkSize, const uint32_t *groupSize,
                                       std::optional<L0::CmdListNonUniformLaunchArgs> &nonUniformLaunchArgs) const {
    if (!clDevice.getDeviceInfo().nonUniformWorkGroupSupport || !this->program->getAllowNonUniform()) {
        return CL_INVALID_WORK_GROUP_SIZE;
    }

    L0::CmdListNonUniformLaunchArgs launchArgs{};
    launchArgs.workDim = workDim;
    for (cl_uint i = 0; i < workDim; ++i) {
        if (!NEO::LEO::fitsInUint32(globalWorkSize[i])) {
            return CL_INVALID_GLOBAL_WORK_SIZE;
        }
        launchArgs.globalWorkSize[i] = static_cast<uint32_t>(globalWorkSize[i]);
        launchArgs.enqueuedGroupSize[i] = groupSize[i];
    }
    nonUniformLaunchArgs = launchArgs;
    return CL_SUCCESS;
}

cl_int Kernel::setArgumentValue(uint32_t argIndex, size_t argSize, const void *argValue) {
    return callForEachKernelHandle(this->kernelHandles, [&](uint32_t, ze_kernel_handle_t kernelHandle) {
        return zeKernelSetArgumentValue(kernelHandle, argIndex, argSize, argValue);
    });
}

cl_int Kernel::setImageArgument(uint32_t argIndex, Image &image) {
    const auto result = setPerDeviceHandleArgument(this->kernelHandles, argIndex, image);
    this->setImageArg(argIndex, &image);
    return result;
}

void Kernel::setImageArg(uint32_t argIndex, Image *image) {
    const auto it = lowerBoundImageArg(this->imageArgs, argIndex);
    if (it != this->imageArgs.end() && it->first == argIndex) {
        it->second = image;
    } else {
        this->imageArgs.insert(it, {argIndex, image});
    }
}

void Kernel::clearImageArg(uint32_t argIndex) {
    const auto it = lowerBoundImageArg(this->imageArgs, argIndex);
    if (it != this->imageArgs.end() && it->first == argIndex) {
        this->imageArgs.erase(it);
    }
}

cl_int Kernel::setSamplerArgument(uint32_t argIndex, const Sampler &sampler) {
    return setPerDeviceHandleArgument(this->kernelHandles, argIndex, sampler);
}

void Kernel::setSharedObjArg(uint32_t argIndex, Buffer *buffer) {
    if (buffer->peekSharingHandler()) {
        this->sharedObjArgs[argIndex] = buffer;
    } else {
        this->sharedObjArgs.erase(argIndex);
    }
}

void Kernel::resetSharedObjectsPatchAddresses() {
    for (const auto &[argIndex, buffer] : this->sharedObjArgs) {
        const auto ptr = buffer->getUsmPtr();
        this->setArgumentValue(argIndex, sizeof(ptr), &ptr);
    }
}

cl_int Kernel::validateImmediateArgSize(uint32_t argIndex, size_t argSize) const {
    auto l0Kernel = getL0Object();
    l0Kernel->populateMetadata();

    const auto &extendedMetadata = l0Kernel->getKernelDescriptor().explicitArgsExtendedMetadata;
    if (argIndex >= extendedMetadata.size()) {
        return CL_SUCCESS;
    }

    const auto requiredArgSize = extendedMetadata[argIndex].typeSize;
    if (requiredArgSize != 0u && argSize < requiredArgSize) {
        return CL_INVALID_ARG_SIZE;
    }

    return CL_SUCCESS;
}

cl_int Kernel::setIndirectAccess(cl_kernel_exec_info flag, cl_bool val) {
    auto lock = this->takeOwnership();
    if (CL_TRUE != val) {
        return CL_SUCCESS;
    }
    return callForEachKernelHandle(this->kernelHandles, [flag](uint32_t, ze_kernel_handle_t kernelHandle) {
        return zeKernelSetIndirectAccess(kernelHandle, NEO::LEO::Kernel::indirectAccessFlagToL0(flag));
    });
}

void Kernel::setExecInfoAllocations(cl_kernel_exec_info paramName, void *const *pointers, size_t numPointers) {
    auto lock = this->takeOwnership();
    const bool isSvmList = (paramName == CL_KERNEL_EXEC_INFO_SVM_PTRS);
    auto &execInfoAllocations = isSvmList ? this->svmExecInfoAllocations : this->usmExecInfoAllocations;
    auto &execInfoHasSharedSystemPointer = isSvmList ? this->svmExecInfoHasSharedSystemPointer : this->usmExecInfoHasSharedSystemPointer;
    execInfoAllocations.clear();
    execInfoHasSharedSystemPointer = false;
    auto svmAllocsManager = this->getContext()->getSvmAllocsManager();
    for (const auto rootDeviceIndex : this->kernelHandles | std::views::keys) {
        std::vector<GraphicsAllocation *> rootDeviceAllocations;
        for (size_t i = 0; i < numPointers; i++) {
            auto allocationData = svmAllocsManager ? svmAllocsManager->getSVMAlloc(pointers[i]) : nullptr;
            if (allocationData == nullptr) {
                execInfoHasSharedSystemPointer = true;
                continue;
            }
            if (auto graphicsAllocation = allocationData->gpuAllocations.getGraphicsAllocation(rootDeviceIndex)) {
                rootDeviceAllocations.push_back(graphicsAllocation);
            }
        }
        if (!rootDeviceAllocations.empty()) {
            execInfoAllocations.emplace(rootDeviceIndex, std::move(rootDeviceAllocations));
        }
    }

    for (const auto rootDeviceIndex : this->kernelHandles | std::views::keys) {
        auto &l0KernelState = this->getL0Object(rootDeviceIndex)->getPrivateState();
        l0KernelState.execInfoUsesSystemMemory = this->svmExecInfoHasSharedSystemPointer || this->usmExecInfoHasSharedSystemPointer;
        l0KernelState.execInfoUsesImportedAllocation = false;
        for (const auto *allocationsPerRootDevice : {&this->svmExecInfoAllocations, &this->usmExecInfoAllocations}) {
            auto rootDeviceAllocations = allocationsPerRootDevice->find(rootDeviceIndex);
            if (rootDeviceAllocations == allocationsPerRootDevice->end()) {
                continue;
            }
            const auto &allocations = rootDeviceAllocations->second;
            l0KernelState.execInfoUsesSystemMemory |= L0::CommandList::containsSystemAllocation(allocations);
            l0KernelState.execInfoUsesImportedAllocation |= std::any_of(allocations.begin(), allocations.end(), [](const auto allocation) { return allocation->getIsImported(); });
        }
    }
}

void Kernel::addExecInfoAllocationsToResidency(ze_command_list_handle_t commandList, uint32_t rootDeviceIndex) const {
    if (this->svmExecInfoAllocations.empty() && this->usmExecInfoAllocations.empty()) [[likely]] {
        return;
    }
    auto &commandContainer = L0::CommandList::fromHandle(commandList)->getCmdContainer();
    for (const auto *execInfoAllocations : {&this->svmExecInfoAllocations, &this->usmExecInfoAllocations}) {
        auto rootDeviceAllocations = execInfoAllocations->find(rootDeviceIndex);
        if (rootDeviceAllocations == execInfoAllocations->end()) {
            continue;
        }
        for (auto allocation : rootDeviceAllocations->second) {
            commandContainer.addToResidencyContainer(allocation);
        }
    }
}

cl_int Kernel::setThreadArbitrationPolicy(uint32_t flag) {
    auto lock = this->takeOwnership();
    ze_scheduling_hint_exp_desc_t schedulingDesc{ZE_STRUCTURE_TYPE_SCHEDULING_HINT_EXP_DESC, nullptr, NEO::LEO::Kernel::schedulingHintToL0(flag)};
    return callForEachKernelHandle(this->kernelHandles, [&schedulingDesc](uint32_t, ze_kernel_handle_t kernelHandle) {
        return zeKernelSchedulingHintExp(kernelHandle, &schedulingDesc);
    });
}

ze_kernel_indirect_access_flags_t Kernel::indirectAccessFlagToL0(cl_kernel_exec_info clFlag) {
    switch (clFlag) {
    case CL_KERNEL_EXEC_INFO_INDIRECT_DEVICE_ACCESS_INTEL:
        return ZE_KERNEL_INDIRECT_ACCESS_FLAG_DEVICE;
    case CL_KERNEL_EXEC_INFO_INDIRECT_HOST_ACCESS_INTEL:
        return ZE_KERNEL_INDIRECT_ACCESS_FLAG_HOST;
    case CL_KERNEL_EXEC_INFO_INDIRECT_SHARED_ACCESS_INTEL:
        return ZE_KERNEL_INDIRECT_ACCESS_FLAG_SHARED;
    default:
        UNRECOVERABLE_IF(true);
        return 0;
    }
}

ze_scheduling_hint_exp_flags_t Kernel::schedulingHintToL0(uint32_t arbitrationPolicy) {
    switch (arbitrationPolicy) {
    default:
    case CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_AFTER_DEPENDENCY_ROUND_ROBIN_INTEL:
    case CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_STALL_BASED_ROUND_ROBIN_INTEL:
        return ZE_SCHEDULING_HINT_EXP_FLAG_STALL_BASED_ROUND_ROBIN;
    case CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_ROUND_ROBIN_INTEL:
        return ZE_SCHEDULING_HINT_EXP_FLAG_ROUND_ROBIN;
    case CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_OLDEST_FIRST_INTEL:
        return ZE_SCHEDULING_HINT_EXP_FLAG_OLDEST_FIRST;
    }
}

cl_int Kernel::setKernelExecutionType(cl_execution_info_kernel_type_intel type) {
    auto lock = this->takeOwnership();
    switch (type) {
    case CL_KERNEL_EXEC_INFO_DISPATCH_TYPE_DEFAULT_INTEL:
    case CL_KERNEL_EXEC_INFO_DEFAULT_TYPE_INTEL:
        this->executionType = NEO::KernelExecutionType::defaultType;
        break;
    case CL_KERNEL_EXEC_INFO_DISPATCH_TYPE_CONCURRENT_INTEL:
    case CL_KERNEL_EXEC_INFO_CONCURRENT_TYPE_INTEL:
        this->executionType = NEO::KernelExecutionType::concurrent;
        break;
    default:
        return CL_INVALID_VALUE;
    }
    return CL_SUCCESS;
}

cl_int Kernel::getMaxConcurrentWorkGroupCount(cl_uint workDim, const size_t *localWorkSize, size_t *suggestedWorkGroupCount) {
    if (nullptr == suggestedWorkGroupCount) {
        return CL_INVALID_VALUE;
    }
    if (0u == workDim || workDim > 3u) {
        return CL_INVALID_WORK_DIMENSION;
    }
    if (nullptr == localWorkSize) {
        return CL_INVALID_WORK_GROUP_SIZE;
    }
    if (this->kernelHandles.empty()) {
        return CL_INVALID_KERNEL;
    }
    if (hasZeroSize(localWorkSize, workDim)) {
        return CL_INVALID_WORK_GROUP_SIZE;
    }

    auto *l0Kernel = getL0Object();
    auto &neoDevice = *l0Kernel->getParentModule().getDevice()->getNEODevice();
    auto &helper = neoDevice.getGfxCoreHelper();
    auto &descriptor = l0Kernel->getImmutableData()->getDescriptor();

    auto usedSlmSize = helper.alignSlmSizePerThreadGroup(l0Kernel->getPrivateState().slmArgsTotalSize + descriptor.kernelAttributes.slmInlineSize,
                                                         neoDevice.getRootDeviceEnvironment().getReleaseHelper());

    bool platformImplicitScaling = helper.platformSupportsImplicitScaling(neoDevice.getRootDeviceEnvironment());
    bool isImplicitScalingEnabled = NEO::ImplicitScalingHelper::isImplicitScalingEnabled(neoDevice.getDeviceBitfield(), platformImplicitScaling);

    *suggestedWorkGroupCount = NEO::KernelHelper::getMaxWorkGroupCount(neoDevice,
                                                                       descriptor.kernelAttributes.numGrfRequired,
                                                                       descriptor.kernelAttributes.simdSize,
                                                                       descriptor.kernelAttributes.barrierCount,
                                                                       usedSlmSize,
                                                                       workDim,
                                                                       localWorkSize,
                                                                       NEO::EngineGroupType::compute,
                                                                       isImplicitScalingEnabled,
                                                                       false,
                                                                       helper.isSingleWorkGroupPerDssRequired(descriptor));

    return CL_SUCCESS;
}
} // namespace LEO
} // namespace NEO
