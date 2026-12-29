/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/kernel/kernel_execution_type.h"

#include "level_zero/api/opencl/source/api/leo_cl_types.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/program/leo_program.h"
#include "level_zero/core/source/cmdlist/cmdlist_launch_params.h"
#include "level_zero/core/source/kernel/kernel.h"
#include "level_zero/core/source/kernel/kernel_imp.h"

#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace NEO {
namespace LEO {

class Buffer;
class ClDevice;
class Image;
class Kernel;
class Sampler;

template <>
struct OpenCLObjectMapper<_cl_kernel> {
    using DerivedType = Kernel;
};

class Kernel : public BaseObject<_cl_kernel> {
  public:
    static constexpr cl_ulong objectMagic = 0x3284ADC8EA0AFE25LL;

    static ze_kernel_indirect_access_flags_t indirectAccessFlagToL0(cl_kernel_exec_info clFlag);
    static ze_scheduling_hint_exp_flags_t schedulingHintToL0(uint32_t arbitrationPolicy);

    Kernel(std::map<uint32_t, ze_kernel_handle_t> kernelHandles, Program *program);
    Kernel(Kernel *sourceKernel);
    Kernel() = delete;
    ~Kernel() override;

    cl_int getInfo(cl_kernel_info paramName, size_t paramValueSize,
                   void *paramValue, size_t *paramValueSizeRet) const;

    cl_int getWorkGroupInfo(cl_device_id device,
                            cl_kernel_work_group_info paramName,
                            size_t inputValueSize,
                            const void *inputValue,
                            size_t paramValueSize,
                            void *paramValue,
                            size_t *paramValueSizeRet) const;

    cl_int getArgInfo(cl_uint argIndex, cl_kernel_arg_info paramName, size_t paramValueSize,
                      void *paramValue, size_t *paramValueSizeRet) const;

    cl_int getSuggestedLocalWorkSize(const ClDevice &clDevice, cl_uint workDim, const size_t *globalWorkSize,
                                     size_t *suggestedLocalWorkSize);
    cl_int setupDispatch(const ClDevice &clDevice, cl_uint workDim, const size_t *globalWorkOffset,
                         const size_t *globalWorkSize, const size_t *localWorkSize, ze_group_count_t &groupCount,
                         std::optional<L0::CmdListNonUniformLaunchArgs> *nonUniformLaunchArgs);
    cl_int getMaxConcurrentWorkGroupCount(cl_uint workDim, const size_t *localWorkSize, size_t *suggestedWorkGroupCount);
    Context *getContext() const { return this->program->getContext(); }

    bool areAllArgsSet() const { return this->numArgsSet == this->argsSet.size(); }
    void markArgAsSet(cl_uint argIndex) {
        this->numArgsSet += !this->argsSet[argIndex];
        this->argsSet[argIndex] = true;
    }
    size_t getNumArgs() const { return this->argsSet.size(); }

    cl_int setIndirectAccess(cl_kernel_exec_info flag, cl_bool val);
    void setExecInfoAllocations(cl_kernel_exec_info paramName, void *const *pointers, size_t numPointers);
    void addExecInfoAllocationsToResidency(ze_command_list_handle_t commandList, uint32_t rootDeviceIndex) const;
    bool hasExecInfoAllocations() const { return !this->svmExecInfoAllocations.empty() || !this->usmExecInfoAllocations.empty(); }
    cl_int setThreadArbitrationPolicy(uint32_t flag);
    cl_int setKernelExecutionType(cl_execution_info_kernel_type_intel type);
    NEO::KernelExecutionType getExecutionType() const { return this->executionType; }

    cl_int setArgumentValue(uint32_t argIndex, size_t argSize, const void *argValue);
    cl_int setImageArgument(uint32_t argIndex, Image &image);
    cl_int setSamplerArgument(uint32_t argIndex, const Sampler &sampler);
    cl_int validateImmediateArgSize(uint32_t argIndex, size_t argSize) const;

    using ImageArgs = std::vector<std::pair<uint32_t, Image *>>;
    void setImageArg(uint32_t argIndex, Image *image);
    void clearImageArg(uint32_t argIndex);
    const ImageArgs &getImageArgs() const { return this->imageArgs; }

    void setSharedObjArg(uint32_t argIndex, Buffer *buffer);
    void clearSharedObjArg(uint32_t argIndex) { this->sharedObjArgs.erase(argIndex); }
    bool isUsingSharedObjArgs() const { return !this->sharedObjArgs.empty(); }
    void resetSharedObjectsPatchAddresses();

    ze_kernel_handle_t getL0Handle() const { return this->kernelHandles.begin()->second; }
    ze_kernel_handle_t getL0Handle(uint32_t rootDeviceIndex) const {
        const auto it = this->kernelHandles.find(rootDeviceIndex);
        return it == this->kernelHandles.end() ? this->getL0Handle() : it->second;
    }
    L0::KernelImp *getL0Object() const { return toL0Object(this->getL0Handle()); }
    L0::KernelImp *getL0Object(uint32_t rootDeviceIndex) const { return toL0Object(this->getL0Handle(rootDeviceIndex)); }

  protected:
    static L0::KernelImp *toL0Object(ze_kernel_handle_t kernelHandle) { return static_cast<L0::KernelImp *>(L0::Kernel::fromHandle(kernelHandle)); }

    cl_int setupNonUniformDispatch(const ClDevice &clDevice, cl_uint workDim, const size_t *globalWorkSize, const uint32_t *groupSize,
                                   std::optional<L0::CmdListNonUniformLaunchArgs> &nonUniformLaunchArgs) const;

    Kernel *clonedFromKernel = nullptr;

    std::vector<bool> argsSet{};
    size_t numArgsSet = 0;
    std::map<uint32_t, ze_kernel_handle_t> kernelHandles{};
    ImageArgs imageArgs{};
    std::map<uint32_t, Buffer *> sharedObjArgs{};
    std::map<uint32_t, std::vector<GraphicsAllocation *>> svmExecInfoAllocations{};
    std::map<uint32_t, std::vector<GraphicsAllocation *>> usmExecInfoAllocations{};
    bool svmExecInfoHasSharedSystemPointer = false;
    bool usmExecInfoHasSharedSystemPointer = false;
    Program *program = nullptr;
    NEO::KernelExecutionType executionType = NEO::KernelExecutionType::defaultType;
};

static_assert(NEO::NonCopyableAndNonMovable<Kernel>);

} // namespace LEO
} // namespace NEO
