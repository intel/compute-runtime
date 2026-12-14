/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device_binary_format/zebin/zebin_elf.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/kernel/kernel_descriptor.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/unified_memory/usm_memory_support.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/api/leo_dispatch.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/kernel/leo_kernel.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/api/opencl/source/program/leo_program.h"
#include "level_zero/api/opencl/source/sampler/leo_sampler.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing.h"
#include "level_zero/api/opencl/test/common/fixtures/kernel_image_arg.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/image/image_imp.h"
#include "level_zero/core/source/module/module.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_context.h"
#include "level_zero/core/test/unit_tests/mocks/mock_kernel.h"
#include "level_zero/core/test/unit_tests/mocks/mock_module.h"

#include "CL/cl.h"
#include "CL/cl_ext.h"

#include <limits>
#include <map>

namespace NEO {
namespace LEO {
namespace ult {

struct MockModule : public L0::Module {
    std::vector<std::string> kernelNamesStorage;
    std::vector<const char *> kernelNamePtrs;

    MockModule(std::vector<std::string> names = {}) : kernelNamesStorage(std::move(names)) {
        for (auto &name : kernelNamesStorage) {
            kernelNamePtrs.push_back(name.c_str());
        }
    }

    ze_result_t getKernelNames(uint32_t *pCount, const char **pNames) override {
        if (*pCount == 0) {
            *pCount = static_cast<uint32_t>(kernelNamePtrs.size());
            return ZE_RESULT_SUCCESS;
        }
        if (*pCount > static_cast<uint32_t>(kernelNamePtrs.size())) {
            *pCount = static_cast<uint32_t>(kernelNamePtrs.size());
        }
        for (uint32_t i = 0; i < *pCount; i++) {
            pNames[i] = kernelNamePtrs[i];
        }
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t initialize(const ze_module_desc_t *, NEO::Device *) override { return ZE_RESULT_SUCCESS; }
    L0::Device *getDevice() const override { return nullptr; }
    ze_result_t createKernel(const ze_kernel_desc_t *, ze_kernel_handle_t *) override { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; }
    ze_result_t destroy() override { return ZE_RESULT_SUCCESS; }
    ze_result_t getNativeBinary(size_t *, uint8_t *) override { return ZE_RESULT_SUCCESS; }
    ze_result_t getIrBinary(size_t *, uint8_t *) override { return ZE_RESULT_SUCCESS; }
    ze_result_t getFunctionPointer(const char *, void **) override { return ZE_RESULT_SUCCESS; }
    ze_result_t getGlobalPointer(const char *, size_t *, void **) override { return ZE_RESULT_SUCCESS; }
    ze_result_t getDebugInfo(size_t *, uint8_t *) override { return ZE_RESULT_SUCCESS; }
    ze_result_t getProperties(ze_module_properties_t *) override { return ZE_RESULT_SUCCESS; }
    ze_result_t performDynamicLink(uint32_t, ze_module_handle_t *, ze_module_build_log_handle_t *) override { return ZE_RESULT_SUCCESS; }
    ze_result_t inspectLinkage(ze_linkage_inspection_ext_desc_t *, uint32_t, ze_module_handle_t *, ze_module_build_log_handle_t *) override { return ZE_RESULT_SUCCESS; }
    const L0::KernelImmutableData *getKernelImmutableData(const char *) const override { return nullptr; }
    const std::vector<std::unique_ptr<L0::KernelImmutableData>> &getKernelImmutableDataVector() const override { return emptyKernelImmData; }
    uint32_t getMaxGroupSize(const NEO::KernelDescriptor &) const override { return 0; }
    bool shouldAllocatePrivateMemoryPerDispatch() const override { return false; }
    uint32_t getProfileFlags() const override { return 0; }
    void checkIfPrivateMemoryPerDispatchIsNeeded() override {}

    void populateZebinExtendedArgsMetadata() override {
        populateZebinExtendedArgsMetadataCalledTimes++;
        if (nullptr == descriptorForMetadata || argTypeSizesFromZeInfo.empty()) {
            return;
        }

        auto &extendedMetadata = descriptorForMetadata->explicitArgsExtendedMetadata;
        extendedMetadata.resize(argTypeSizesFromZeInfo.size());
        for (size_t argIndex = 0; argIndex < argTypeSizesFromZeInfo.size(); argIndex++) {
            extendedMetadata[argIndex].typeSize = argTypeSizesFromZeInfo[argIndex];
        }
    }

    void generateDefaultExtendedArgsMetadata() override {
        generateDefaultExtendedArgsMetadataCalledTimes++;
        if (nullptr == descriptorForMetadata) {
            return;
        }

        auto &extendedMetadata = descriptorForMetadata->explicitArgsExtendedMetadata;
        if (extendedMetadata.empty()) {
            extendedMetadata.resize(descriptorForMetadata->payloadMappings.explicitArgs.size());
        }
    }

    bool isModulesPackage() const override { return false; }
    bool isLinkedFully() const override { return true; }

    std::vector<std::unique_ptr<L0::KernelImmutableData>> emptyKernelImmData;
    NEO::KernelDescriptor *descriptorForMetadata = nullptr;
    std::vector<size_t> argTypeSizesFromZeInfo;
    uint32_t populateZebinExtendedArgsMetadataCalledTimes = 0;
    uint32_t generateDefaultExtendedArgsMetadataCalledTimes = 0;
};

struct MockContextForKernelNames : public Context {
    MockContextForKernelNames() : Context(nullptr, nullptr, 0, nullptr, false) {}
    ~MockContextForKernelNames() override = default;
};

struct MockProgramForKernelNames : public Program {
    MockProgramForKernelNames(MockContextForKernelNames *ctx, ze_module_handle_t moduleHandle) : Program(ctx) {
        this->setModuleHandle(0u, moduleHandle);
    }
    ~MockProgramForKernelNames() override {
        this->deviceModules.clear();
    }
};

struct MockL0KernelForSuggestedLocalWorkSize : public L0::ult::Mock<L0::KernelImp> {
    explicit MockL0KernelForSuggestedLocalWorkSize(NEO::GmmHelper *gmmHelper) : L0::ult::Mock<L0::KernelImp>(gmmHelper) {
        this->privateState.kernelArgHandlers.resize(1);
    }
};

struct GetKernelSuggestedLocalWorkSizeFixture : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        device = platform->getDevices()[0].get();
        cl_device_id clDevice = device;
        context = std::make_unique<Context>(nullptr, nullptr, 1, &clDevice, true);
        commandQueue = std::make_unique<CommandQueue>(context.get(), device, nullptr, nullptr);
        l0Kernel = std::make_unique<MockL0KernelForSuggestedLocalWorkSize>(device->getDevice().getGmmHelper());
        l0Module = std::make_unique<L0::ult::Mock<L0::ult::Module>>(device->getL0Object(), nullptr);
        l0Kernel->setModule(l0Module.get());
        program = std::make_unique<Program>(context.get());
        std::map<uint32_t, ze_kernel_handle_t> kernelHandles{{0u, l0Kernel->toHandle()}};
        kernel = std::make_unique<Kernel>(std::move(kernelHandles), program.get());
    }

    void TearDown() override {
        kernel.reset();
        program.reset();
        l0Kernel.release();
        l0Module.reset();
        commandQueue.reset();
        context.reset();
        Test<OclFixture>::TearDown();
    }

    ClDevice *device = nullptr;
    std::unique_ptr<Context> context;
    std::unique_ptr<CommandQueue> commandQueue;
    std::unique_ptr<MockL0KernelForSuggestedLocalWorkSize> l0Kernel;
    std::unique_ptr<L0::ult::Mock<L0::ult::Module>> l0Module;
    std::unique_ptr<Program> program;
    std::unique_ptr<Kernel> kernel;
};

TEST(CreateKernelTests, givenNullProgramWhenCreateKernelThenReturnsCLInvalidProgram) {
    cl_int errcode = CL_SUCCESS;
    auto kernel = clCreateKernel(nullptr, "kernelName", &errcode);
    EXPECT_EQ(nullptr, kernel);
    EXPECT_EQ(CL_INVALID_PROGRAM, errcode);
}

TEST(RetainReleaseKernelTests, givenNullKernelWhenRetainKernelThenReturnsCLInvalidKernel) {
    auto retVal = clRetainKernel(nullptr);
    EXPECT_EQ(CL_INVALID_KERNEL, retVal);
}

TEST(RetainReleaseKernelTests, givenNullKernelWhenReleaseKernelThenReturnsCLInvalidKernel) {
    auto retVal = clReleaseKernel(nullptr);
    EXPECT_EQ(CL_INVALID_KERNEL, retVal);
}

TEST(GetKernelInfoTests, givenNullKernelWhenGetKernelInfoThenReturnsCLInvalidKernel) {
    auto retVal = clGetKernelInfo(nullptr, CL_KERNEL_FUNCTION_NAME, 0, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_KERNEL, retVal);
}

TEST(GetKernelArgInfoTests, givenNullKernelWhenGetKernelArgInfoThenReturnsCLInvalidKernel) {
    auto retVal = clGetKernelArgInfo(nullptr, 0, CL_KERNEL_ARG_NAME, 0, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_KERNEL, retVal);
}

TEST(GetKernelWorkGroupInfoTests, givenNullKernelWhenGetKernelWorkGroupInfoThenReturnsCLInvalidKernel) {
    auto retVal = clGetKernelWorkGroupInfo(nullptr, nullptr, CL_KERNEL_WORK_GROUP_SIZE, 0, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_KERNEL, retVal);
}

TEST(GetKernelSubGroupInfoTests, givenNullKernelWhenGetKernelSubGroupInfoThenReturnsCLInvalidKernel) {
    auto retVal = clGetKernelSubGroupInfo(nullptr, nullptr, CL_KERNEL_MAX_SUB_GROUP_SIZE_FOR_NDRANGE, 0, nullptr, 0, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_KERNEL, retVal);
}

TEST(SetKernelArgTests, givenNullKernelWhenSetKernelArgThenReturnsCLInvalidKernel) {
    auto retVal = clSetKernelArg(nullptr, 0, 0, nullptr);
    EXPECT_EQ(CL_INVALID_KERNEL, retVal);
}

TEST(SetKernelArgSVMPointerTests, givenNullKernelWhenSetKernelArgSVMPointerThenReturnsCLInvalidKernel) {
    auto retVal = clSetKernelArgSVMPointer(nullptr, 0, nullptr);
    EXPECT_EQ(CL_INVALID_KERNEL, retVal);
}

TEST(SetKernelExecInfoTests, givenNullKernelWhenSetKernelExecInfoThenReturnsCLInvalidKernel) {
    cl_bool value = CL_TRUE;
    auto retVal = clSetKernelExecInfo(nullptr, CL_KERNEL_EXEC_INFO_INDIRECT_DEVICE_ACCESS_INTEL, sizeof(cl_bool), &value);
    EXPECT_EQ(CL_INVALID_KERNEL, retVal);
}

TEST(CreateKernelsInProgramTests, givenNullProgramWhenCreateKernelsInProgramThenReturnsCLInvalidProgram) {
    auto retVal = clCreateKernelsInProgram(nullptr, 0, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_PROGRAM, retVal);
}

TEST(CreateKernelsInProgramTests, givenProgramWithExternalFunctionsWhenCreateKernelsInProgramThenExternalFunctionsAreFilteredOut) {
    std::string externalFunctionsName{NEO::Zebin::Elf::SectionNames::externalFunctions};
    MockModule mockModule({"kernel0", externalFunctionsName, "kernel1"});

    MockContextForKernelNames context;
    MockProgramForKernelNames program(&context, mockModule.toHandle());

    cl_uint numKernels = 0;
    auto retVal = clCreateKernelsInProgram(&program, 0, nullptr, &numKernels);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(2u, numKernels);
}

TEST(GetProgramInfoTests, givenProgramWithExternalFunctionsWhenGetProgramInfoWithNumKernelsThenExternalFunctionsAreFilteredOut) {
    std::string externalFunctionsName{NEO::Zebin::Elf::SectionNames::externalFunctions};
    MockModule mockModule({"kernel0", externalFunctionsName, "kernel1"});

    MockContextForKernelNames context;
    MockProgramForKernelNames program(&context, mockModule.toHandle());

    size_t numKernels = 0;
    auto retVal = clGetProgramInfo(&program, CL_PROGRAM_NUM_KERNELS, sizeof(numKernels), &numKernels, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(2u, numKernels);
}

TEST(GetProgramInfoTests, givenProgramWhenGetProgramInfoWithNumKernelsThenSizeOfSizeTIsReturned) {
    MockModule mockModule({"kernel0", "kernel1"});

    MockContextForKernelNames context;
    MockProgramForKernelNames program(&context, mockModule.toHandle());

    size_t paramValueSizeRet = 0;
    auto retVal = clGetProgramInfo(&program, CL_PROGRAM_NUM_KERNELS, 0, nullptr, &paramValueSizeRet);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(sizeof(size_t), paramValueSizeRet);

    size_t numKernels = std::numeric_limits<size_t>::max();
    paramValueSizeRet = 0;
    retVal = clGetProgramInfo(&program, CL_PROGRAM_NUM_KERNELS, sizeof(numKernels), &numKernels, &paramValueSizeRet);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(sizeof(size_t), paramValueSizeRet);
    EXPECT_EQ(2u, numKernels);
}

TEST(GetProgramInfoTests, givenProgramWithExternalFunctionsWhenGetProgramInfoWithKernelNamesThenExternalFunctionsAreFilteredOut) {
    std::string externalFunctionsName{NEO::Zebin::Elf::SectionNames::externalFunctions};
    MockModule mockModule({"kernel0", externalFunctionsName, "kernel1"});

    MockContextForKernelNames context;
    MockProgramForKernelNames program(&context, mockModule.toHandle());

    char kernelNames[64] = {};
    auto retVal = clGetProgramInfo(&program, CL_PROGRAM_KERNEL_NAMES, sizeof(kernelNames), kernelNames, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_STREQ("kernel0;kernel1", kernelNames);
}

TEST(CloneKernelTests, givenNullKernelWhenCloneKernelThenReturnsCLInvalidKernel) {
    cl_int errcode = CL_SUCCESS;
    auto kernel = clCloneKernel(nullptr, &errcode);
    EXPECT_EQ(nullptr, kernel);
    EXPECT_EQ(CL_INVALID_KERNEL, errcode);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenNullKernelWhenGetKernelSuggestedLocalWorkSizeThenReturnsCLInvalidKernel) {
    size_t globalWorkSize[3] = {1, 1, 1};
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSize(commandQueue.get(), nullptr, 1, nullptr, globalWorkSize, suggestedLocalWorkSize);

    EXPECT_EQ(CL_INVALID_KERNEL, retVal);
}

TEST(GetKernelSuggestedLocalWorkSizeTests, GivenIcdDispatchTableWhenCheckingFunctionPointerThenCoreFunctionIsRegistered) {
    auto icdStoredFunction = icdGlobalDispatchTable.clGetKernelSuggestedLocalWorkSize;
    auto pFunction = &clGetKernelSuggestedLocalWorkSize;
    EXPECT_EQ(icdStoredFunction, pFunction);
}

TEST(GetKernelSuggestedLocalWorkSizeTests, GivenClGetKernelSuggestedLocalWorkSizeWhenGettingExtensionFunctionThenCorrectAddressIsReturned) {
    auto retVal = clGetExtensionFunctionAddress("clGetKernelSuggestedLocalWorkSize");
    EXPECT_EQ(retVal, reinterpret_cast<void *>(clGetKernelSuggestedLocalWorkSize));
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenNullCommandQueueWhenGetKernelSuggestedLocalWorkSizeThenReturnsCLInvalidCommandQueue) {
    size_t globalWorkSize[3] = {1, 1, 1};
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSize(nullptr, kernel.get(), 1, nullptr, globalWorkSize, suggestedLocalWorkSize);

    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenNullSuggestedLocalWorkSizeWhenGetKernelSuggestedLocalWorkSizeThenReturnsCLInvalidValue) {
    size_t globalWorkSize[3] = {1, 1, 1};

    auto retVal = clGetKernelSuggestedLocalWorkSize(commandQueue.get(), kernel.get(), 1, nullptr, globalWorkSize, nullptr);

    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenNullGlobalWorkSizeWhenGetKernelSuggestedLocalWorkSizeThenReturnsCLInvalidGlobalWorkSize) {
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSize(commandQueue.get(), kernel.get(), 1, nullptr, nullptr, suggestedLocalWorkSize);

    EXPECT_EQ(CL_INVALID_GLOBAL_WORK_SIZE, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenZeroGlobalWorkSizeWhenGetKernelSuggestedLocalWorkSizeThenReturnsCLInvalidGlobalWorkSize) {
    size_t globalWorkSize[3] = {1, 0, 1};
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSize(commandQueue.get(), kernel.get(), 2, nullptr, globalWorkSize, suggestedLocalWorkSize);

    EXPECT_EQ(CL_INVALID_GLOBAL_WORK_SIZE, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenInvalidWorkDimWhenGetKernelSuggestedLocalWorkSizeThenReturnsCLInvalidWorkDimension) {
    size_t globalWorkSize[3] = {1, 1, 1};
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSize(commandQueue.get(), kernel.get(), 0, nullptr, globalWorkSize, suggestedLocalWorkSize);
    EXPECT_EQ(CL_INVALID_WORK_DIMENSION, retVal);

    retVal = clGetKernelSuggestedLocalWorkSize(commandQueue.get(), kernel.get(), 4, nullptr, globalWorkSize, suggestedLocalWorkSize);
    EXPECT_EQ(CL_INVALID_WORK_DIMENSION, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenGlobalWorkOffsetOverflowWhenGetKernelSuggestedLocalWorkSizeThenReturnsCLInvalidGlobalOffset) {
    size_t globalWorkOffset[3] = {std::numeric_limits<size_t>::max(), 0, 0};
    size_t globalWorkSize[3] = {1, 1, 1};
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSize(commandQueue.get(), kernel.get(), 1, globalWorkOffset, globalWorkSize, suggestedLocalWorkSize);

    EXPECT_EQ(CL_INVALID_GLOBAL_OFFSET, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenValidInputWhenGetKernelSuggestedLocalWorkSizeThenReturnsSuggestedSize) {
    size_t globalWorkSize[3] = {8, 1, 1};
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSize(commandQueue.get(), kernel.get(), 1, nullptr, globalWorkSize, suggestedLocalWorkSize);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(8u, suggestedLocalWorkSize[0]);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenTrailingUnitGlobalWorkSizeWhenGetKernelSuggestedLocalWorkSizeThenWorkDimIsUsedAsPassed) {
    size_t globalWorkSize[3] = {8, 1, 1};
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSize(commandQueue.get(), kernel.get(), 2, nullptr, globalWorkSize, suggestedLocalWorkSize);
    ASSERT_EQ(CL_SUCCESS, retVal);

    uint32_t enqueueGroupSize[3] = {1, 1, 1};
    ASSERT_EQ(ZE_RESULT_SUCCESS, l0Kernel->suggestGroupSize(8u, 1u, 1u, 2u, &enqueueGroupSize[0], &enqueueGroupSize[1], &enqueueGroupSize[2]));

    EXPECT_EQ(enqueueGroupSize[0], suggestedLocalWorkSize[0]);
    EXPECT_EQ(enqueueGroupSize[1], suggestedLocalWorkSize[1]);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenRequiredWorkgroupSizeWhenGetKernelSuggestedLocalWorkSizeThenReturnsRequiredSize) {
    auto &requiredWorkgroupSize = l0Kernel->descriptor.kernelAttributes.requiredWorkgroupSize;
    requiredWorkgroupSize[0] = 4;
    requiredWorkgroupSize[1] = 2;
    requiredWorkgroupSize[2] = 1;

    size_t globalWorkSize[3] = {8, 4, 1};
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSize(commandQueue.get(), kernel.get(), 3, nullptr, globalWorkSize, suggestedLocalWorkSize);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(4u, suggestedLocalWorkSize[0]);
    EXPECT_EQ(2u, suggestedLocalWorkSize[1]);
    EXPECT_EQ(1u, suggestedLocalWorkSize[2]);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenConcurrentTypeWhenSetKernelExecInfoKernelTypeThenExecutionTypeIsStored) {
    cl_execution_info_kernel_type_intel type = CL_KERNEL_EXEC_INFO_CONCURRENT_TYPE_INTEL;

    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_KERNEL_TYPE_INTEL, sizeof(type), &type);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(NEO::KernelExecutionType::concurrent, kernel->getExecutionType());
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenDefaultTypeWhenSetKernelExecInfoKernelTypeThenExecutionTypeIsStored) {
    cl_execution_info_kernel_type_intel type = CL_KERNEL_EXEC_INFO_DEFAULT_TYPE_INTEL;

    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_KERNEL_TYPE_INTEL, sizeof(type), &type);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(NEO::KernelExecutionType::defaultType, kernel->getExecutionType());
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenInvalidTypeWhenSetKernelExecInfoKernelTypeThenReturnsCLInvalidValue) {
    cl_execution_info_kernel_type_intel type = CL_KERNEL_EXEC_INFO_CONCURRENT_TYPE_INTEL + 0xff;

    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_KERNEL_TYPE_INTEL, sizeof(type), &type);

    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenInvalidParamValueSizeWhenSetKernelExecInfoKernelTypeThenReturnsCLInvalidValue) {
    cl_execution_info_kernel_type_intel type = CL_KERNEL_EXEC_INFO_CONCURRENT_TYPE_INTEL;

    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_KERNEL_TYPE_INTEL, sizeof(type) - 1, &type);

    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenNullParamValueWhenSetKernelExecInfoKernelTypeThenReturnsCLInvalidValue) {
    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_KERNEL_TYPE_INTEL, sizeof(cl_execution_info_kernel_type_intel), nullptr);

    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenConcurrentDispatchTypeWhenSetKernelExecInfoDispatchTypeThenExecutionTypeIsStored) {
    cl_kernel_exec_info_dispatch_type_intel type = CL_KERNEL_EXEC_INFO_DISPATCH_TYPE_CONCURRENT_INTEL;

    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_DISPATCH_TYPE_INTEL, sizeof(type), &type);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(NEO::KernelExecutionType::concurrent, kernel->getExecutionType());
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenConcurrentKernelWhenSetKernelExecInfoDispatchTypeToDefaultThenExecutionTypeIsRestored) {
    cl_kernel_exec_info_dispatch_type_intel type = CL_KERNEL_EXEC_INFO_DISPATCH_TYPE_CONCURRENT_INTEL;
    ASSERT_EQ(CL_SUCCESS, clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_DISPATCH_TYPE_INTEL, sizeof(type), &type));

    type = CL_KERNEL_EXEC_INFO_DISPATCH_TYPE_DEFAULT_INTEL;
    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_DISPATCH_TYPE_INTEL, sizeof(type), &type);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(NEO::KernelExecutionType::defaultType, kernel->getExecutionType());
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenInvalidTypeWhenSetKernelExecInfoDispatchTypeThenReturnsCLInvalidValue) {
    cl_kernel_exec_info_dispatch_type_intel type = CL_KERNEL_EXEC_INFO_DISPATCH_TYPE_CONCURRENT_INTEL + 1;

    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_DISPATCH_TYPE_INTEL, sizeof(type), &type);

    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenNullCommandQueueWhenGetKernelSuggestedLocalWorkSizeINTELThenReturnsCLInvalidCommandQueue) {
    size_t globalWorkSize[3] = {1, 1, 1};
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSizeINTEL(nullptr, kernel.get(), 1, nullptr, globalWorkSize, suggestedLocalWorkSize);

    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, retVal);
}

TEST_F(GetKernelSuggestedLocalWorkSizeFixture, givenNullCommandQueueWhenGetKernelSuggestedLocalWorkSizeKHRThenReturnsCLInvalidCommandQueue) {
    size_t globalWorkSize[3] = {1, 1, 1};
    size_t suggestedLocalWorkSize[3] = {};

    auto retVal = clGetKernelSuggestedLocalWorkSizeKHR(nullptr, kernel.get(), 1, nullptr, globalWorkSize, suggestedLocalWorkSize);

    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, retVal);
}

struct DriverBackedL0Context : public L0::ult::Mock<L0::Context> {
    DriverBackedL0Context(L0::DriverHandle *driverHandle) : L0::ult::Mock<L0::Context>(driverHandle), backingDriver(driverHandle) {}
    L0::DriverHandle *getDriverHandle() override { return backingDriver; }
    L0::DriverHandle *backingDriver = nullptr;
};

struct SvmKernelValidationFixture : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        l0Context = std::make_unique<DriverBackedL0Context>(driverHandle.get());
        context = std::make_unique<Context>(nullptr, l0Context->toHandle(), 1, &clDeviceId, true);
        program = std::make_unique<Program>(context.get());
        l0Kernel = std::make_unique<L0::ult::Mock<L0::KernelImp>>(device->getNEODevice()->getGmmHelper());
        l0Kernel->privateState.kernelArgHandlers.resize(1);
        l0Kernel->checkPassedArgumentValues = true;
        l0Kernel->passedArgumentValues.resize(1);
        auto &explicitArgs = l0Kernel->descriptor.payloadMappings.explicitArgs;
        explicitArgs.resize(1);
        explicitArgs[0] = NEO::ArgDescriptor(NEO::ArgDescriptor::argTPointer);
        std::map<uint32_t, ze_kernel_handle_t> kernelHandles{{0u, l0Kernel->toHandle()}};
        kernel = std::make_unique<Kernel>(std::move(kernelHandles), program.get());
    }

    void TearDown() override {
        kernel.reset();
        l0Kernel.release();
        program.reset();
        context.reset();
        l0Context.reset();
        Test<OclFixture>::TearDown();
    }

    void setArgAddressQualifier(NEO::KernelArgMetadata::AddressSpaceQualifier addressQualifier) {
        l0Kernel->descriptor.payloadMappings.explicitArgs[0].getTraits().addressQualifier = addressQualifier;
    }

    NEO::ResidencyContainer getExecInfoResidency(Kernel &leoKernel, uint32_t rootDeviceIndex) {
        L0::ult::Mock<L0::ult::CommandList> commandList;
        commandList.getCmdContainer().clearResidencyContainer();
        leoKernel.addExecInfoAllocationsToResidency(commandList.toHandle(), rootDeviceIndex);
        return commandList.getCmdContainer().getResidencyContainer();
    }

    ClDevice *clDevice = nullptr;
    std::unique_ptr<DriverBackedL0Context> l0Context;
    std::unique_ptr<Context> context;
    std::unique_ptr<Program> program;
    std::unique_ptr<L0::ult::Mock<L0::KernelImp>> l0Kernel;
    std::unique_ptr<Kernel> kernel;
};

TEST_F(SvmKernelValidationFixture, givenLocalAddressQualifierArgWhenSetKernelArgSVMPointerThenReturnsInvalidArgValue) {
    setArgAddressQualifier(NEO::KernelArgMetadata::AddrLocal);
    int dummy = 0;
    auto retVal = clSetKernelArgSVMPointer(kernel.get(), 0, &dummy);
    EXPECT_EQ(CL_INVALID_ARG_VALUE, retVal);
}

TEST_F(SvmKernelValidationFixture, givenGlobalAddressQualifierArgWhenSetKernelArgSVMPointerThenReturnsSuccess) {
    setArgAddressQualifier(NEO::KernelArgMetadata::AddrGlobal);
    int dummy = 0;
    auto retVal = clSetKernelArgSVMPointer(kernel.get(), 0, &dummy);
    EXPECT_EQ(CL_SUCCESS, retVal);
}

TEST_F(SvmKernelValidationFixture, givenArgIndexOutOfRangeWhenSetKernelArgSVMPointerThenReturnsInvalidArgIndex) {
    int dummy = 0;
    auto retVal = clSetKernelArgSVMPointer(kernel.get(), 1, &dummy);
    EXPECT_EQ(CL_INVALID_ARG_INDEX, retVal);
}

TEST_F(SvmKernelValidationFixture, givenSvmPtrsWithSizeNotMultipleOfPointerSizeWhenSetKernelExecInfoThenReturnsInvalidValue) {
    int dummy = 0;
    void *ptr = &dummy;
    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_SVM_PTRS, 3, &ptr);
    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(SvmKernelValidationFixture, givenSvmPtrsWithUnknownPointerWhenSetKernelExecInfoThenReturnsInvalidValue) {
    DebugManagerStateRestore restore;
    NEO::debugManager.flags.EnableSharedSystemUsmSupport.set(0);

    void *unknownPtr = reinterpret_cast<void *>(0x1000);
    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_SVM_PTRS, sizeof(void *), &unknownPtr);
    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(SvmKernelValidationFixture, givenInvalidParamNameWhenSetKernelExecInfoThenReturnsInvalidValue) {
    int dummy = 0;
    void *ptr = &dummy;
    auto retVal = clSetKernelExecInfo(kernel.get(), 0, sizeof(void *), &ptr);
    EXPECT_EQ(CL_INVALID_VALUE, retVal);
}

TEST_F(SvmKernelValidationFixture, givenFineGrainSystemWhenSetKernelExecInfoThenReturnsInvalidOperation) {
    cl_bool enabled = CL_TRUE;
    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_SVM_FINE_GRAIN_SYSTEM, sizeof(cl_bool), &enabled);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);
}

TEST_F(SvmKernelValidationFixture, givenKnownSvmPointerWhenSetKernelExecInfoSvmPtrsThenSucceedsAndDoesNotEnableIndirectAccess) {
    constexpr uint64_t gpuAddress = 0x1000u;
    void *svmPtr = reinterpret_cast<void *>(gpuAddress);
    NEO::MockGraphicsAllocation mockAllocation(svmPtr, gpuAddress, 0x1000u);
    NEO::SvmAllocationData allocData(0u);
    allocData.size = 0x1000u;
    allocData.gpuAllocations.addAllocation(&mockAllocation);
    context->getL0Object()->getDriverHandle()->getSvmAllocsManager()->insertSVMAlloc(allocData);

    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_SVM_PTRS, sizeof(void *), &svmPtr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    auto unifiedMemoryControls = l0Kernel->getUnifiedMemoryControls();
    EXPECT_FALSE(unifiedMemoryControls.indirectDeviceAllocationsAllowed);
    EXPECT_FALSE(unifiedMemoryControls.indirectHostAllocationsAllowed);
    EXPECT_FALSE(unifiedMemoryControls.indirectSharedAllocationsAllowed);

    context->getL0Object()->getDriverHandle()->getSvmAllocsManager()->removeSVMAlloc(allocData);
}

TEST_F(SvmKernelValidationFixture, givenSharedSystemPointerWhenSetKernelExecInfoSvmPtrsThenSucceedsAndNoAllocationIsMadeResident) {
    DebugManagerStateRestore restore;
    NEO::debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    NEO::debugManager.flags.EnableRecoverablePageFaults.set(1);
    auto &hwInfo = *clDevice->getDevice().getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities, uint64_t{UnifiedSharedMemoryFlags::access}};

    void *systemPtr = reinterpret_cast<void *>(0x1000);
    EXPECT_EQ(CL_SUCCESS, clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_SVM_PTRS, sizeof(void *), &systemPtr));
    EXPECT_TRUE(getExecInfoResidency(*kernel, 0u).empty());
    EXPECT_TRUE(l0Kernel->privateState.execInfoUsesSystemMemory);
    EXPECT_FALSE(l0Kernel->privateState.execInfoUsesImportedAllocation);
}

TEST_F(SvmKernelValidationFixture, givenKernelWithoutDetectedIndirectAccessWhenSetKernelExecInfoSvmPtrsThenAllocationIsMadeResidentWithoutIndirectAccess) {
    constexpr uint64_t gpuAddress = 0x1000u;
    void *svmPtr = reinterpret_cast<void *>(gpuAddress);
    NEO::MockGraphicsAllocation mockAllocation(svmPtr, gpuAddress, 0x1000u);
    NEO::SvmAllocationData allocData(0u);
    allocData.size = 0x1000u;
    allocData.gpuAllocations.addAllocation(&mockAllocation);
    context->getL0Object()->getDriverHandle()->getSvmAllocsManager()->insertSVMAlloc(allocData);
    l0Kernel->privateState.kernelHasIndirectAccess = false;

    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_SVM_PTRS, sizeof(void *), &svmPtr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_FALSE(l0Kernel->hasIndirectAllocationsAllowed());
    const auto execInfoResidency = getExecInfoResidency(*kernel, 0u);
    ASSERT_EQ(1u, execInfoResidency.size());
    EXPECT_EQ(&mockAllocation, execInfoResidency[0]);
    EXPECT_FALSE(l0Kernel->privateState.execInfoUsesSystemMemory);
    EXPECT_FALSE(l0Kernel->privateState.execInfoUsesImportedAllocation);

    context->getL0Object()->getDriverHandle()->getSvmAllocsManager()->removeSVMAlloc(allocData);
}

TEST_F(SvmKernelValidationFixture, givenSystemMemoryAndImportedAllocationsInSvmAndUsmPtrsWhenListsAreSetAndClearedThenL0KernelExecInfoFlagsCoverBothLists) {
    constexpr uint64_t svmGpuAddress = 0x1000u;
    constexpr uint64_t usmGpuAddress = 0x3000u;
    void *svmPtr = reinterpret_cast<void *>(svmGpuAddress);
    void *usmPtr = reinterpret_cast<void *>(usmGpuAddress);
    NEO::MockGraphicsAllocation hostAllocation(svmPtr, svmGpuAddress, 0x1000u);
    hostAllocation.setAllocationType(NEO::AllocationType::bufferHostMemory);
    NEO::MockGraphicsAllocation importedAllocation(usmPtr, usmGpuAddress, 0x1000u);
    importedAllocation.setAllocationType(NEO::AllocationType::buffer);
    importedAllocation.setIsImported();
    NEO::SvmAllocationData svmAllocData(0u);
    svmAllocData.size = 0x1000u;
    svmAllocData.setAllocId(1u);
    svmAllocData.gpuAllocations.addAllocation(&hostAllocation);
    NEO::SvmAllocationData usmAllocData(0u);
    usmAllocData.size = 0x1000u;
    usmAllocData.setAllocId(2u);
    usmAllocData.gpuAllocations.addAllocation(&importedAllocation);
    auto svmAllocsManager = context->getL0Object()->getDriverHandle()->getSvmAllocsManager();
    svmAllocsManager->insertSVMAlloc(svmAllocData);
    svmAllocsManager->insertSVMAlloc(usmAllocData);
    auto &l0KernelState = l0Kernel->privateState;

    EXPECT_EQ(CL_SUCCESS, clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_SVM_PTRS, sizeof(void *), &svmPtr));
    EXPECT_TRUE(l0KernelState.execInfoUsesSystemMemory);
    EXPECT_FALSE(l0KernelState.execInfoUsesImportedAllocation);

    EXPECT_EQ(CL_SUCCESS, clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_USM_PTRS_INTEL, sizeof(void *), &usmPtr));
    EXPECT_TRUE(l0KernelState.execInfoUsesSystemMemory);
    EXPECT_TRUE(l0KernelState.execInfoUsesImportedAllocation);

    EXPECT_EQ(CL_SUCCESS, clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_SVM_PTRS, 0u, nullptr));
    EXPECT_FALSE(l0KernelState.execInfoUsesSystemMemory);
    EXPECT_TRUE(l0KernelState.execInfoUsesImportedAllocation);

    EXPECT_EQ(CL_SUCCESS, clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_USM_PTRS_INTEL, 0u, nullptr));
    EXPECT_FALSE(l0KernelState.execInfoUsesSystemMemory);
    EXPECT_FALSE(l0KernelState.execInfoUsesImportedAllocation);

    svmAllocsManager->removeSVMAlloc(usmAllocData);
    svmAllocsManager->removeSVMAlloc(svmAllocData);
}

TEST_F(SvmKernelValidationFixture, givenSvmAndUsmPtrsSetWhenSvmPtrsAreSetAgainThenOnlySvmAllocationsAreReplaced) {
    constexpr uint64_t svmGpuAddress = 0x1000u;
    constexpr uint64_t usmGpuAddress = 0x3000u;
    void *svmPtr = reinterpret_cast<void *>(svmGpuAddress);
    void *usmPtr = reinterpret_cast<void *>(usmGpuAddress);
    NEO::MockGraphicsAllocation svmAllocation(svmPtr, svmGpuAddress, 0x1000u);
    NEO::MockGraphicsAllocation usmAllocation(usmPtr, usmGpuAddress, 0x1000u);
    NEO::SvmAllocationData svmAllocData(0u);
    svmAllocData.size = 0x1000u;
    svmAllocData.setAllocId(1u);
    svmAllocData.gpuAllocations.addAllocation(&svmAllocation);
    NEO::SvmAllocationData usmAllocData(0u);
    usmAllocData.size = 0x1000u;
    usmAllocData.setAllocId(2u);
    usmAllocData.memoryType = InternalMemoryType::deviceUnifiedMemory;
    usmAllocData.gpuAllocations.addAllocation(&usmAllocation);
    auto svmAllocsManager = context->getL0Object()->getDriverHandle()->getSvmAllocsManager();
    svmAllocsManager->insertSVMAlloc(svmAllocData);
    svmAllocsManager->insertSVMAlloc(usmAllocData);

    EXPECT_EQ(CL_SUCCESS, clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_SVM_PTRS, sizeof(void *), &svmPtr));
    EXPECT_EQ(CL_SUCCESS, clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_USM_PTRS_INTEL, sizeof(void *), &usmPtr));
    const NEO::ResidencyContainer bothAllocations{&svmAllocation, &usmAllocation};
    EXPECT_EQ(bothAllocations, getExecInfoResidency(*kernel, 0u));

    EXPECT_EQ(CL_SUCCESS, clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_SVM_PTRS, 0u, nullptr));
    const NEO::ResidencyContainer usmAllocationOnly{&usmAllocation};
    EXPECT_EQ(usmAllocationOnly, getExecInfoResidency(*kernel, 0u));

    svmAllocsManager->removeSVMAlloc(usmAllocData);
    svmAllocsManager->removeSVMAlloc(svmAllocData);
}

TEST_F(SvmKernelValidationFixture, givenTwoRootDeviceKernelAndAllocationOnlyOnFirstRootDeviceWhenSetKernelExecInfoSvmPtrsThenItIsMadeResidentOnlyForFirstRootDevice) {
    auto rootDevice0L0Kernel = std::make_unique<L0::ult::Mock<L0::KernelImp>>(device->getNEODevice()->getGmmHelper());
    auto rootDevice1L0Kernel = std::make_unique<L0::ult::Mock<L0::KernelImp>>(device->getNEODevice()->getGmmHelper());
    std::map<uint32_t, ze_kernel_handle_t> kernelHandles{{0u, rootDevice0L0Kernel.release()->toHandle()}, {1u, rootDevice1L0Kernel.release()->toHandle()}};
    auto twoRootDeviceKernel = std::make_unique<Kernel>(std::move(kernelHandles), program.get());

    constexpr uint64_t gpuAddress = 0x1000u;
    void *svmPtr = reinterpret_cast<void *>(gpuAddress);
    NEO::MockGraphicsAllocation rootDevice0Allocation(svmPtr, gpuAddress, 0x1000u);
    NEO::SvmAllocationData allocData(1u);
    allocData.size = 0x1000u;
    allocData.gpuAllocations.addAllocation(&rootDevice0Allocation);
    auto svmAllocsManager = context->getL0Object()->getDriverHandle()->getSvmAllocsManager();
    svmAllocsManager->insertSVMAlloc(allocData);

    EXPECT_EQ(CL_SUCCESS, clSetKernelExecInfo(twoRootDeviceKernel.get(), CL_KERNEL_EXEC_INFO_SVM_PTRS, sizeof(void *), &svmPtr));

    const NEO::ResidencyContainer rootDevice0Allocations{&rootDevice0Allocation};
    EXPECT_EQ(rootDevice0Allocations, getExecInfoResidency(*twoRootDeviceKernel, 0u));
    EXPECT_TRUE(getExecInfoResidency(*twoRootDeviceKernel, 1u).empty());

    svmAllocsManager->removeSVMAlloc(allocData);
}

struct ImmediateArgKernelFixture : public Test<OclFixture> {
    struct PaddedStruct {
        uint32_t a;
        char b;
    };
    static_assert(sizeof(PaddedStruct) > sizeof(uint32_t) + sizeof(char), "PaddedStruct is expected to have trailing padding");

    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        context = std::make_unique<Context>(nullptr, nullptr, 1, &clDeviceId, true);
        program = std::make_unique<Program>(context.get());

        l0Kernel = std::make_unique<L0::ult::Mock<L0::KernelImp>>(device->getNEODevice()->getGmmHelper());
        l0Kernel->privateState.kernelArgHandlers.resize(1);
        l0Kernel->checkPassedArgumentValues = true;
        l0Kernel->passedArgumentValues.resize(1);
        auto &explicitArgs = l0Kernel->descriptor.payloadMappings.explicitArgs;
        explicitArgs.resize(1);
        explicitArgs[0] = NEO::ArgDescriptor(NEO::ArgDescriptor::argTValue);

        module = std::make_unique<MockModule>();
        module->descriptorForMetadata = &l0Kernel->descriptor;
        l0Kernel->setModule(module.get());

        std::map<uint32_t, ze_kernel_handle_t> kernelHandles{{0u, l0Kernel->toHandle()}};
        kernel = std::make_unique<Kernel>(std::move(kernelHandles), program.get());
    }

    void TearDown() override {
        kernel.reset();
        l0Kernel.release();
        module.reset();
        program.reset();
        context.reset();
        Test<OclFixture>::TearDown();
    }

    void setArgTypeSizeFromZeInfo(size_t typeSize) {
        module->argTypeSizesFromZeInfo = {typeSize};
    }

    ClDevice *clDevice = nullptr;
    std::unique_ptr<Context> context;
    std::unique_ptr<Program> program;
    std::unique_ptr<MockModule> module;
    std::unique_ptr<L0::ult::Mock<L0::KernelImp>> l0Kernel;
    std::unique_ptr<Kernel> kernel;
};

TEST_F(ImmediateArgKernelFixture, givenImmediateArgAndArgSizeSmallerThanRequiredWhenSetKernelArgThenReturnsInvalidArgSize) {
    setArgTypeSizeFromZeInfo(sizeof(uint32_t));
    uint16_t argValue = 0xabcd;

    auto retVal = clSetKernelArg(kernel.get(), 0, sizeof(argValue), &argValue);

    EXPECT_EQ(CL_INVALID_ARG_SIZE, retVal);
}

TEST_F(ImmediateArgKernelFixture, givenImmediateArgAndExactArgSizeWhenSetKernelArgThenReturnsSuccessAndValueIsPassedToL0) {
    setArgTypeSizeFromZeInfo(sizeof(uint32_t));
    uint32_t argValue = 0x12345678;

    auto retVal = clSetKernelArg(kernel.get(), 0, sizeof(argValue), &argValue);

    EXPECT_EQ(CL_SUCCESS, retVal);
    ASSERT_EQ(sizeof(argValue), l0Kernel->passedArgumentValues[0].size());
    EXPECT_EQ(argValue, *reinterpret_cast<uint32_t *>(l0Kernel->passedArgumentValues[0].data()));
}

TEST_F(ImmediateArgKernelFixture, givenImmediateArgAndArgSizeLargerThanRequiredWhenSetKernelArgThenReturnsSuccess) {
    setArgTypeSizeFromZeInfo(sizeof(uint32_t));
    uint64_t argValue = 0x1234567887654321ull;

    auto retVal = clSetKernelArg(kernel.get(), 0, sizeof(argValue), &argValue);

    EXPECT_EQ(CL_SUCCESS, retVal);
}

TEST_F(ImmediateArgKernelFixture, givenStructWithTrailingPaddingAndExactArgSizeWhenSetKernelArgThenReturnsSuccess) {
    setArgTypeSizeFromZeInfo(sizeof(PaddedStruct));
    PaddedStruct argValue{0xaaaaaaaa, 'x'};

    auto retVal = clSetKernelArg(kernel.get(), 0, sizeof(argValue), &argValue);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(sizeof(PaddedStruct), l0Kernel->passedArgumentValues[0].size());
}

TEST_F(ImmediateArgKernelFixture, givenStructWithTrailingPaddingAndArgSizeWithoutPaddingWhenSetKernelArgThenReturnsInvalidArgSize) {
    setArgTypeSizeFromZeInfo(sizeof(PaddedStruct));
    PaddedStruct argValue{0xaaaaaaaa, 'x'};

    auto retVal = clSetKernelArg(kernel.get(), 0, sizeof(uint32_t) + sizeof(char), &argValue);

    EXPECT_EQ(CL_INVALID_ARG_SIZE, retVal);
}

TEST_F(ImmediateArgKernelFixture, givenNoArgTypeSizeInZeInfoWhenSetKernelArgWithSmallerArgSizeThenReturnsSuccess) {
    PaddedStruct argValue{0xaaaaaaaa, 'x'};

    auto retVal = clSetKernelArg(kernel.get(), 0, sizeof(uint32_t) + sizeof(char), &argValue);

    EXPECT_EQ(CL_SUCCESS, retVal);
    ASSERT_FALSE(l0Kernel->descriptor.explicitArgsExtendedMetadata.empty());
    EXPECT_EQ(0u, l0Kernel->descriptor.explicitArgsExtendedMetadata[0].typeSize);
}

TEST_F(ImmediateArgKernelFixture, givenEmptyExtendedArgsMetadataWhenSetKernelArgWithSmallerArgSizeThenReturnsSuccess) {
    module->descriptorForMetadata = nullptr;
    PaddedStruct argValue{0xaaaaaaaa, 'x'};

    auto retVal = clSetKernelArg(kernel.get(), 0, sizeof(uint32_t) + sizeof(char), &argValue);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_TRUE(l0Kernel->descriptor.explicitArgsExtendedMetadata.empty());
}

TEST_F(ImmediateArgKernelFixture, givenNoArgTypeSizeInZeInfoAndArgByValSizeInPayloadWhenSetKernelArgWithSmallerArgSizeThenReturnsInvalidArgSize) {
    l0Kernel->descriptor.payloadMappings.explicitArgs[0].getTraits().argByValSize = sizeof(uint32_t);
    uint16_t argValue = 0xabcd;

    auto retVal = clSetKernelArg(kernel.get(), 0, sizeof(argValue), &argValue);

    EXPECT_EQ(CL_INVALID_ARG_SIZE, retVal);
    ASSERT_FALSE(l0Kernel->descriptor.explicitArgsExtendedMetadata.empty());
    EXPECT_EQ(0u, l0Kernel->descriptor.explicitArgsExtendedMetadata[0].typeSize);
}

TEST_F(ImmediateArgKernelFixture, givenImmediateArgWhenSetKernelArgThenExtendedArgsMetadataIsPopulated) {
    setArgTypeSizeFromZeInfo(sizeof(uint32_t));
    EXPECT_EQ(0u, module->populateZebinExtendedArgsMetadataCalledTimes);
    uint32_t argValue = 0x12345678;

    auto retVal = clSetKernelArg(kernel.get(), 0, sizeof(argValue), &argValue);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(1u, module->populateZebinExtendedArgsMetadataCalledTimes);
    EXPECT_EQ(1u, module->generateDefaultExtendedArgsMetadataCalledTimes);
}

TEST_F(ImmediateArgKernelFixture, givenNullArgValueWhenSetKernelArgWithSmallerArgSizeThenArgSizeIsNotValidated) {
    setArgTypeSizeFromZeInfo(sizeof(uint32_t));

    auto retVal = clSetKernelArg(kernel.get(), 0, sizeof(uint16_t), nullptr);

    EXPECT_EQ(CL_SUCCESS, retVal);
}

TEST_F(ImmediateArgKernelFixture, givenImmediateArgAndArgSizeSmallerThanRequiredWhenSetKernelArgThenArgIsNotMarkedAsSet) {
    setArgTypeSizeFromZeInfo(sizeof(uint32_t));
    uint32_t argValue = 0x12345678;

    EXPECT_EQ(CL_INVALID_ARG_SIZE, clSetKernelArg(kernel.get(), 0, sizeof(uint16_t), &argValue));
    EXPECT_FALSE(kernel->areAllArgsSet());

    EXPECT_EQ(CL_SUCCESS, clSetKernelArg(kernel.get(), 0, sizeof(argValue), &argValue));
    EXPECT_TRUE(kernel->areAllArgsSet());
}

TEST_F(ImmediateArgKernelFixture, givenArgIndexOutOfRangeWhenSetKernelArgThenReturnsInvalidArgIndex) {
    setArgTypeSizeFromZeInfo(sizeof(uint32_t));
    uint32_t argValue = 0x12345678;

    auto retVal = clSetKernelArg(kernel.get(), 1, sizeof(argValue), &argValue);

    EXPECT_EQ(CL_INVALID_ARG_INDEX, retVal);
}

struct SharedObjKernelArgFixture : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        rootDeviceIndex = clDevice->getRootDeviceIndex();
        memoryManager = driverHandle->getMemoryManager();
        l0Context = std::make_unique<DriverBackedL0Context>(driverHandle.get());
        context = std::make_unique<Context>(nullptr, l0Context->toHandle(), 1, &clDeviceId, true);
        program = std::make_unique<Program>(context.get());

        l0Kernel = std::make_unique<L0::ult::Mock<L0::KernelImp>>(device->getNEODevice()->getGmmHelper());
        l0Kernel->privateState.kernelArgHandlers.resize(numArgs);
        l0Kernel->checkPassedArgumentValues = true;
        l0Kernel->passedArgumentValues.resize(numArgs);
        auto &explicitArgs = l0Kernel->descriptor.payloadMappings.explicitArgs;
        explicitArgs.resize(numArgs);
        for (auto &explicitArg : explicitArgs) {
            explicitArg = NEO::ArgDescriptor(NEO::ArgDescriptor::argTPointer);
            explicitArg.getTraits().addressQualifier = NEO::KernelArgMetadata::AddrGlobal;
        }

        std::map<uint32_t, ze_kernel_handle_t> kernelHandles{{0u, l0Kernel->toHandle()}};
        kernel = std::make_unique<Kernel>(std::move(kernelHandles), program.get());
    }

    void TearDown() override {
        kernel.reset();
        l0Kernel.release();
        program.reset();
        context.reset();
        l0Context.reset();
        Test<OclFixture>::TearDown();
    }

    GraphicsAllocation *allocate() {
        return memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize});
    }

    Buffer *createSharedBuffer(GraphicsAllocation *graphicsAllocation) {
        return Buffer::createSharedBuffer(context.get(), CL_MEM_READ_WRITE, new SharingHandler(),
                                          GraphicsAllocationHelper::toMultiGraphicsAllocation(graphicsAllocation));
    }

    Buffer *createPlainBuffer(void *usmPtr) {
        auto memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(CL_MEM_READ_WRITE, 0, 0, &clDevice->getDevice());
        return new Buffer(context.get(), memoryProperties, CL_MEM_READ_WRITE, usmPtr, nullptr, MemoryConstants::pageSize, true);
    }

    uint64_t getPassedArgAddress(uint32_t argIndex) {
        EXPECT_EQ(sizeof(uint64_t), l0Kernel->passedArgumentValues[argIndex].size());
        return *reinterpret_cast<uint64_t *>(l0Kernel->passedArgumentValues[argIndex].data());
    }

    static constexpr uint32_t numArgs = 2u;

    ClDevice *clDevice = nullptr;
    uint32_t rootDeviceIndex = 0u;
    MemoryManager *memoryManager = nullptr;
    std::unique_ptr<DriverBackedL0Context> l0Context;
    std::unique_ptr<Context> context;
    std::unique_ptr<Program> program;
    std::unique_ptr<L0::ult::Mock<L0::KernelImp>> l0Kernel;
    std::unique_ptr<Kernel> kernel;
};

TEST_F(SharedObjKernelArgFixture, givenBufferWithoutSharingHandlerWhenSetKernelArgThenKernelIsNotUsingSharedObjArgs) {
    uint64_t dummyStorage = 0u;
    std::unique_ptr<Buffer> buffer{createPlainBuffer(&dummyStorage)};
    cl_mem clMem = buffer.get();

    EXPECT_EQ(CL_SUCCESS, clSetKernelArg(kernel.get(), 0, sizeof(cl_mem), &clMem));

    EXPECT_FALSE(kernel->isUsingSharedObjArgs());
}

TEST_F(SharedObjKernelArgFixture, givenBufferWithSharingHandlerWhenSetKernelArgThenKernelIsUsingSharedObjArgs) {
    auto graphicsAllocation = allocate();
    ASSERT_NE(nullptr, graphicsAllocation);
    std::unique_ptr<Buffer> buffer{createSharedBuffer(graphicsAllocation)};
    cl_mem clMem = buffer.get();

    EXPECT_EQ(CL_SUCCESS, clSetKernelArg(kernel.get(), 0, sizeof(cl_mem), &clMem));

    EXPECT_TRUE(kernel->isUsingSharedObjArgs());
}

TEST_F(SharedObjKernelArgFixture, givenSharedBufferArgWhenSameIndexIsReboundToSvmPointerThenSharedObjArgIsDropped) {
    auto graphicsAllocation = allocate();
    ASSERT_NE(nullptr, graphicsAllocation);
    std::unique_ptr<Buffer> buffer{createSharedBuffer(graphicsAllocation)};
    cl_mem clMem = buffer.get();

    ASSERT_EQ(CL_SUCCESS, clSetKernelArg(kernel.get(), 0, sizeof(cl_mem), &clMem));
    ASSERT_TRUE(kernel->isUsingSharedObjArgs());

    uint64_t svmStorage = 0u;
    EXPECT_EQ(CL_SUCCESS, clSetKernelArgSVMPointer(kernel.get(), 0, &svmStorage));

    EXPECT_FALSE(kernel->isUsingSharedObjArgs());
}

TEST_F(SharedObjKernelArgFixture, givenSharedBufferArgWhoseAddressChangedWhenResetSharedObjectsPatchAddressesThenNewAddressIsPassedToL0) {
    auto graphicsAllocation = allocate();
    ASSERT_NE(nullptr, graphicsAllocation);
    const auto baseAddress = graphicsAllocation->getGpuAddress();

    std::unique_ptr<Buffer> buffer{createSharedBuffer(graphicsAllocation)};
    cl_mem clMem = buffer.get();

    ASSERT_EQ(CL_SUCCESS, clSetKernelArg(kernel.get(), 1, sizeof(cl_mem), &clMem));
    ASSERT_EQ(baseAddress, getPassedArgAddress(1));

    graphicsAllocation->setAllocationOffset(0x40u);
    buffer->refreshDeviceAddress(rootDeviceIndex);

    ASSERT_TRUE(kernel->isUsingSharedObjArgs());
    kernel->resetSharedObjectsPatchAddresses();

    EXPECT_EQ(baseAddress + 0x40u, getPassedArgAddress(1));
}

TEST_F(SharedObjKernelArgFixture, givenSubBufferOfSharedBufferWhenResetSharedObjectsPatchAddressesThenArgFollowsTheParentAddress) {
    auto graphicsAllocation = allocate();
    ASSERT_NE(nullptr, graphicsAllocation);
    const auto baseAddress = graphicsAllocation->getGpuAddress();

    std::unique_ptr<Buffer> buffer{createSharedBuffer(graphicsAllocation)};
    ASSERT_NE(nullptr, buffer);

    constexpr size_t regionOrigin = 0x100u;
    cl_buffer_region region{regionOrigin, 0x100u};
    std::unique_ptr<Buffer> subBuffer{buffer->createSubBuffer(CL_MEM_READ_WRITE, 0, &region)};
    ASSERT_NE(nullptr, subBuffer);

    cl_mem clMem = subBuffer.get();
    ASSERT_EQ(CL_SUCCESS, clSetKernelArg(kernel.get(), 0, sizeof(cl_mem), &clMem));
    ASSERT_EQ(baseAddress + regionOrigin, getPassedArgAddress(0));

    ASSERT_TRUE(kernel->isUsingSharedObjArgs());
    graphicsAllocation->setAllocationOffset(0x40u);
    buffer->refreshDeviceAddress(rootDeviceIndex);
    kernel->resetSharedObjectsPatchAddresses();

    EXPECT_EQ(baseAddress + 0x40u + regionOrigin, getPassedArgAddress(0));
}

TEST_F(SharedObjKernelArgFixture, givenNoSharedObjArgsWhenResetSharedObjectsPatchAddressesThenNothingIsPassedToL0) {
    uint64_t dummyStorage = 0u;
    std::unique_ptr<Buffer> buffer{createPlainBuffer(&dummyStorage)};
    cl_mem clMem = buffer.get();
    ASSERT_EQ(CL_SUCCESS, clSetKernelArg(kernel.get(), 0, sizeof(cl_mem), &clMem));
    ASSERT_FALSE(kernel->isUsingSharedObjArgs());

    l0Kernel->passedArgumentValues[0].clear();
    kernel->resetSharedObjectsPatchAddresses();

    EXPECT_TRUE(l0Kernel->passedArgumentValues[0].empty());
}

struct MockL0ImageWithSamples : public L0::ImageImp {
    MockL0ImageWithSamples(uint32_t numSamples) {
        this->imgInfo.surfaceFormat = &mockSurfaceFormat;
        this->imgInfo.imgDesc.imageType = NEO::ImageType::image2D;
        this->imgInfo.imgDesc.numSamples = numSamples;
    }

    ze_result_t initialize(L0::Device *device, const ze_image_desc_t *desc) override {
        return ZE_RESULT_SUCCESS;
    }

    void copySurfaceStateToSSH(void *surfaceStateHeap, uint32_t surfaceStateOffset, uint32_t bindlessSlot,
                               bool isMediaBlockArg, uint32_t mipLevel) override {}

    NEO::SurfaceFormatInfo mockSurfaceFormat{};
};

struct ImageKernelArgFixture : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        context = std::make_unique<Context>(nullptr, nullptr, 1, &clDeviceId, true);
        program = std::make_unique<Program>(context.get());

        l0Kernel = std::make_unique<L0::ult::Mock<L0::KernelImp>>(device->getNEODevice()->getGmmHelper());
        l0Kernel->privateState.kernelArgHandlers.resize(1);
        l0Kernel->checkPassedArgumentValues = true;
        l0Kernel->passedArgumentValues.resize(1);
        auto &explicitArgs = l0Kernel->descriptor.payloadMappings.explicitArgs;
        explicitArgs.resize(1);
        explicitArgs[0] = NEO::ArgDescriptor(NEO::ArgDescriptor::argTImage);

        std::map<uint32_t, ze_kernel_handle_t> kernelHandles{{0u, l0Kernel->toHandle()}};
        kernel = std::make_unique<Kernel>(std::move(kernelHandles), program.get());
    }

    void TearDown() override {
        kernel.reset();
        l0Kernel.release();
        program.reset();
        context.reset();
        Test<OclFixture>::TearDown();
    }

    void setArgImageType(NEO::NEOImageType imageType) {
        l0Kernel->descriptor.payloadMappings.explicitArgs[0].as<NEO::ArgDescImage>().imageType = imageType;
    }

    std::unique_ptr<Image> createImage(uint32_t numSamples) {
        auto l0Image = new MockL0ImageWithSamples(numSamples);
        auto memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(CL_MEM_READ_ONLY, 0, 0, &clDevice->getDevice());
        cl_image_format format{CL_RGBA, CL_UNSIGNED_INT8};
        return std::make_unique<Image>(context.get(), memoryProperties, CL_MEM_READ_ONLY, l0Image->toHandle(), nullptr, nullptr,
                                       false, format, nullptr);
    }

    ClDevice *clDevice = nullptr;
    std::unique_ptr<Context> context;
    std::unique_ptr<Program> program;
    std::unique_ptr<L0::ult::Mock<L0::KernelImp>> l0Kernel;
    std::unique_ptr<Kernel> kernel;
};

TEST_F(ImageKernelArgFixture, givenMsaaImageArgAndSingleSampleImageWhenSetKernelArgThenInvalidMemObjectIsReturnedAndArgIsNotSet) {
    const NEO::NEOImageType msaaTypes[] = {NEO::NEOImageType::imageType2DMSAA, NEO::NEOImageType::imageType2DMSAADepth,
                                           NEO::NEOImageType::imageType2DArrayMSAA, NEO::NEOImageType::imageType2DArrayMSAADepth};
    auto image = createImage(0u);
    cl_mem clMem = image.get();

    for (auto imageType : msaaTypes) {
        setArgImageType(imageType);

        EXPECT_EQ(CL_INVALID_MEM_OBJECT, clSetKernelArg(kernel.get(), 0, sizeof(cl_mem), &clMem)) << "imageType=" << static_cast<int>(imageType);
        EXPECT_FALSE(kernel->areAllArgsSet());
        EXPECT_TRUE(kernel->getImageArgs().empty());
        EXPECT_TRUE(l0Kernel->passedArgumentValues[0].empty());
    }
}

TEST_F(ImageKernelArgFixture, givenMsaaImageArgSetWhenSetKernelArgWithSingleSampleImageThenInvalidMemObjectIsReturnedAndPreviousImageIsKept) {
    setArgImageType(NEO::NEOImageType::imageType2DMSAA);
    auto msaaImage = createImage(4u);
    auto singleSampleImage = createImage(0u);
    cl_mem msaaMem = msaaImage.get();
    cl_mem singleSampleMem = singleSampleImage.get();
    ASSERT_EQ(CL_SUCCESS, clSetKernelArg(kernel.get(), 0, sizeof(cl_mem), &msaaMem));

    EXPECT_EQ(CL_INVALID_MEM_OBJECT, clSetKernelArg(kernel.get(), 0, sizeof(cl_mem), &singleSampleMem));

    EXPECT_TRUE(kernel->areAllArgsSet());
    ASSERT_EQ(1u, kernel->getImageArgs().size());
    EXPECT_EQ(msaaImage.get(), getKernelImageArg(*kernel, 0));
    ASSERT_EQ(sizeof(ze_image_handle_t), l0Kernel->passedArgumentValues[0].size());
    EXPECT_EQ(msaaImage->getL0Handle(), *reinterpret_cast<ze_image_handle_t *>(l0Kernel->passedArgumentValues[0].data()));
}

TEST_F(ImageKernelArgFixture, givenMsaaImageArgAndMultisampleImageWhenSetKernelArgThenImageIsPassedToL0) {
    setArgImageType(NEO::NEOImageType::imageType2DMSAA);
    auto image = createImage(4u);
    cl_mem clMem = image.get();

    EXPECT_EQ(CL_SUCCESS, clSetKernelArg(kernel.get(), 0, sizeof(cl_mem), &clMem));

    ASSERT_EQ(sizeof(ze_image_handle_t), l0Kernel->passedArgumentValues[0].size());
    EXPECT_EQ(image->getL0Handle(), *reinterpret_cast<ze_image_handle_t *>(l0Kernel->passedArgumentValues[0].data()));
}

TEST_F(ImageKernelArgFixture, givenSamplerArgWhenSetKernelArgWithSamplerThenSamplerHandleIsPassedToL0) {
    if (!clDevice->getHardwareInfo().capabilityTable.supportsImages) {
        GTEST_SKIP() << "Product does not support images";
    }
    l0Kernel->descriptor.payloadMappings.explicitArgs[0] = NEO::ArgDescriptor(NEO::ArgDescriptor::argTSampler);
    cl_int errcode = CL_SUCCESS;
    cl_device_id clDeviceId = clDevice;
    cl_context samplerContext = clCreateContext(nullptr, 1, &clDeviceId, nullptr, nullptr, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);
    cl_sampler sampler = clCreateSampler(samplerContext, CL_FALSE, CL_ADDRESS_NONE, CL_FILTER_NEAREST, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);
    ASSERT_NE(nullptr, sampler);

    EXPECT_EQ(CL_SUCCESS, clSetKernelArg(kernel.get(), 0, sizeof(cl_sampler), &sampler));

    EXPECT_TRUE(kernel->areAllArgsSet());
    ASSERT_EQ(sizeof(ze_sampler_handle_t), l0Kernel->passedArgumentValues[0].size());
    EXPECT_EQ(castToObject<Sampler>(sampler)->getL0Handle(clDevice->getRootDeviceIndex()),
              *reinterpret_cast<ze_sampler_handle_t *>(l0Kernel->passedArgumentValues[0].data()));

    EXPECT_EQ(CL_SUCCESS, clReleaseSampler(sampler));
    EXPECT_EQ(CL_SUCCESS, clReleaseContext(samplerContext));
}

struct MockL0KernelForSchedulingHint : public L0::ult::Mock<L0::KernelImp> {
    using L0::ult::Mock<L0::KernelImp>::Mock;

    ze_result_t setSchedulingHintExp(ze_scheduling_hint_exp_desc_t *pHint) override {
        passedHint = *pHint;
        setSchedulingHintExpCalledTimes++;
        return ZE_RESULT_SUCCESS;
    }

    ze_scheduling_hint_exp_desc_t passedHint = {};
    uint32_t setSchedulingHintExpCalledTimes = 0u;
};

struct SchedulingHintKernelFixture : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        context = std::make_unique<Context>(nullptr, nullptr, 1, &clDeviceId, true);
        program = std::make_unique<Program>(context.get());

        l0Kernel = std::make_unique<MockL0KernelForSchedulingHint>(clDevice->getDevice().getGmmHelper());
        std::map<uint32_t, ze_kernel_handle_t> kernelHandles{{0u, l0Kernel->toHandle()}};
        kernel = std::make_unique<Kernel>(std::move(kernelHandles), program.get());
    }

    void TearDown() override {
        kernel.reset();
        l0Kernel.release();
        program.reset();
        context.reset();
        Test<OclFixture>::TearDown();
    }

    ClDevice *clDevice = nullptr;
    std::unique_ptr<Context> context;
    std::unique_ptr<Program> program;
    std::unique_ptr<MockL0KernelForSchedulingHint> l0Kernel;
    std::unique_ptr<Kernel> kernel;
};

TEST_F(SchedulingHintKernelFixture, givenThreadArbitrationPolicyWhenSetKernelExecInfoThenFullyInitializedDescriptorIsPassedToL0) {
    uint32_t policy = CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_ROUND_ROBIN_INTEL;

    auto retVal = clSetKernelExecInfo(kernel.get(), CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_INTEL, sizeof(policy), &policy);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(1u, l0Kernel->setSchedulingHintExpCalledTimes);
    EXPECT_EQ(ZE_STRUCTURE_TYPE_SCHEDULING_HINT_EXP_DESC, l0Kernel->passedHint.stype);
    EXPECT_EQ(nullptr, l0Kernel->passedHint.pNext);
    EXPECT_EQ(static_cast<ze_scheduling_hint_exp_flags_t>(ZE_SCHEDULING_HINT_EXP_FLAG_ROUND_ROBIN), l0Kernel->passedHint.flags);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
