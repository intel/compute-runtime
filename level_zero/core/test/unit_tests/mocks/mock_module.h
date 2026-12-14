/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/compiler_interface/compiler_interface.h"
#include "shared/source/compiler_interface/external_functions.h"
#include "shared/source/device_binary_format/elf/elf_decoder.h"
#include "shared/source/device_binary_format/elf/ocl_elf.h"
#include "shared/source/helpers/string.h"
#include "shared/source/program/kernel_info.h"
#include "shared/source/utilities/shared_pool_allocation.h"
#include "shared/source/utilities/span_helper.h"
#include "shared/test/common/mocks/mock_cif.h"
#include "shared/test/common/test_macros/mock_method_macros.h"

#include "level_zero/core/source/module/module_imp.h"
#include "level_zero/core/test/unit_tests/mock.h"
#include "level_zero/core/test/unit_tests/white_box.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <iterator>
#include <span>

namespace NEO {
class GraphicsAllocation;
} // namespace NEO

namespace L0 {
struct Device;
struct KernelImmutableData;
struct ModuleBuildLog;

namespace ult {
template <typename Type>
struct Mock;
template <typename Type>
struct WhiteBox;

struct MockModuleTranslationUnit : public L0::ModuleTranslationUnit {
    using BaseClass = L0::ModuleTranslationUnit;
    using BaseClass::isGeneratedByIgc;

    MockModuleTranslationUnit(L0::Device *device) : BaseClass{device} {}

    ADDMETHOD(processUnpackedBinary, ze_result_t, true, ZE_RESULT_SUCCESS, (), ());

    ze_result_t compileGenBinary(NEO::TranslationInput &inputArgs, CompilationMode compilationMode) override {
        this->passedCompilationMode = compilationMode;
        this->passedSrcType = inputArgs.srcType;
        if (unpackedDeviceBinarySize && unpackedDeviceBinary) {
            return ZE_RESULT_SUCCESS;
        } else {
            return ModuleTranslationUnit::compileGenBinary(inputArgs, compilationMode);
        }
    }

    void setDummyKernelInfo() {
        this->programInfo.kernelInfos.push_back(dummyKernelInfo.get());
    }

    std::unique_ptr<NEO::KernelInfo> dummyKernelInfo = {};
    CompilationMode passedCompilationMode{};
    IGC::CodeType::CodeType_t passedSrcType = IGC::CodeType::invalid;
};

constexpr inline MockModuleTranslationUnit *toMockPtr(L0::ModuleTranslationUnit *tu) {
    return static_cast<MockModuleTranslationUnit *>(tu);
}

template <>
struct WhiteBox<::L0::Module> : public ::L0::ModuleImp {
    using BaseClass = ::L0::ModuleImp;
    using BaseClass::allocateKernelsIsaMemory;
    using BaseClass::allocatePrivateMemoryPerDispatch;
    using BaseClass::BaseClass;
    using BaseClass::builtFromSpirv;
    using BaseClass::checkIfPrivateMemoryPerDispatchIsNeeded;
    using BaseClass::copyPatchedSegments;
    using BaseClass::device;
    using BaseClass::exportedFunctionsSurface;
    using BaseClass::getIsaAllocationPageSize;
    using BaseClass::importedSymbolAllocations;
    using BaseClass::isaSegmentsForPatching;
    using BaseClass::isFullyLinked;
    using BaseClass::isFunctionSymbolExportEnabled;
    using BaseClass::isGlobalSymbolExportEnabled;
    using BaseClass::isLlvmBitcode;
    using BaseClass::kernelImmData;
    using BaseClass::linkInternalRequiredLibsModule;
    using BaseClass::setIsaGraphicsAllocations;
    using BaseClass::symbols;
    using BaseClass::translationUnit;
    using BaseClass::type;
    using BaseClass::unresolvedExternalsInfo;

    WhiteBox(Device *device, ModuleBuildLog *moduleBuildLog, ModuleType type)
        : ::L0::ModuleImp{device, moduleBuildLog, type} {
        this->translationUnit.reset(new MockModuleTranslationUnit{device});
    }

    ze_result_t initializeTranslationUnit(const ze_module_desc_t *desc, NEO::Device *neoDevice) override;

    std::unique_ptr<NEO::SharedPoolAllocation> mockGlobalVarBuffer = nullptr;
    std::unique_ptr<NEO::SharedPoolAllocation> mockGlobalConstBuffer = nullptr;

    ze_result_t performDynamicLink(uint32_t numModules, ze_module_handle_t *phModules, ze_module_build_log_handle_t *phLinkLog) override {
        ++performDynamicLinkCalled;
        performDynamicLinkRecordedPhModules.reserve(numModules);
        std::copy(phModules, phModules + numModules, std::back_inserter(performDynamicLinkRecordedPhModules));
        if (performDynamicLinkCallBase) {
            return BaseClass::performDynamicLink(numModules, phModules, phLinkLog);
        }
        return performDynamicLinkResult;
    }
    int performDynamicLinkCalled = 0;
    std::vector<ze_module_handle_t> performDynamicLinkRecordedPhModules = {};
    bool performDynamicLinkCallBase = true;
    ze_result_t performDynamicLinkResult = ZE_RESULT_SUCCESS;
};

using Module = WhiteBox<::L0::Module>;

template <>
struct Mock<Module> : public Module {

    Mock(::L0::Device *device, ModuleBuildLog *moduleBuildLog, ModuleType type) : WhiteBox(device, moduleBuildLog, type) {}
    Mock(::L0::Device *device, ModuleBuildLog *moduleBuildLog) : Mock(device, moduleBuildLog, ModuleType::user) {};

    ADDMETHOD_NOBASE(createKernel, ze_result_t, ZE_RESULT_SUCCESS, (const ze_kernel_desc_t *desc, ze_kernel_handle_t *kernelHandle));
    ADDMETHOD_NOBASE(destroy, ze_result_t, ZE_RESULT_SUCCESS, ());
    ADDMETHOD_NOBASE(getFunctionPointer, ze_result_t, ZE_RESULT_SUCCESS, (const char *pKernelName, void **pfnFunction));
    ADDMETHOD_NOBASE(getNativeBinary, ze_result_t, ZE_RESULT_SUCCESS, (size_t *pSize, uint8_t *pModuleNativeBinary));
    ADDMETHOD_CONST_NOBASE(getKernelImmutableData, const L0::KernelImmutableData *, nullptr, (const char *kernelName));
    ADDMETHOD_CONST_NOBASE(getMaxGroupSize, uint32_t, 256, (const NEO::KernelDescriptor &));
    ADDMETHOD_NOBASE(getKernelNames, ze_result_t, ZE_RESULT_SUCCESS, (uint32_t *pCount, const char **pNames));
    ADDMETHOD_NOBASE(performDynamicLink, ze_result_t, ZE_RESULT_SUCCESS,
                     (uint32_t numModules, ze_module_handle_t *phModules, ze_module_build_log_handle_t *phLinkLog));
    ADDMETHOD_NOBASE(getProperties, ze_result_t, ZE_RESULT_SUCCESS, (ze_module_properties_t * pModuleProperties));
    ADDMETHOD_NOBASE(getGlobalPointer, ze_result_t, ZE_RESULT_SUCCESS, (const char *pGlobalName, size_t *pSize, void **pPtr));
    ADDMETHOD(initializeTranslationUnit, ze_result_t, true, ZE_RESULT_SUCCESS, (const ze_module_desc_t *desc, NEO::Device *neoDevice), (desc, neoDevice));
    ADDMETHOD_NOBASE_VOIDRETURN(updateBuildLog, (NEO::Device * neoDevice));
    ADDMETHOD(allocateKernelsIsaMemory, NEO::GraphicsAllocation *, true, nullptr, (size_t isaSize), (isaSize));
    ADDMETHOD(linkInternalRequiredLibsModule, bool, false, true, (), ());
};

struct MockModule : public L0::ModuleImp {
    using ModuleImp::allocateKernelImmutableData;
    using ModuleImp::allocateKernelsIsaMemory;
    using ModuleImp::debugModuleHandle;
    using ModuleImp::getIsaAllocationPageSize;
    using ModuleImp::getModuleAllocations;
    using ModuleImp::initializeKernelImmutableData;
    using ModuleImp::isaAllocationPageSize;
    using ModuleImp::isFunctionSymbolExportEnabled;
    using ModuleImp::isGlobalSymbolExportEnabled;
    using ModuleImp::kernelImmData;
    using ModuleImp::populateHostGlobalSymbolsMap;
    using ModuleImp::setIsaGraphicsAllocations;
    using ModuleImp::sharedIsaAllocation;
    using ModuleImp::symbols;
    using ModuleImp::translationUnit;

    MockModule(L0::Device *device,
               L0::ModuleBuildLog *moduleBuildLog,
               L0::ModuleType type) : ModuleImp(device, moduleBuildLog, type) {
        this->translationUnit.reset(new MockModuleTranslationUnit{device});
    };

    ~MockModule() override = default;

    const KernelImmutableData *getKernelImmutableData(const char *kernelName) const override {
        return data;
    }

    std::vector<std::unique_ptr<KernelImmutableData>> &getKernelImmutableDataVectorRef() { return kernelImmData; }

    KernelImmutableData *data = nullptr;
};

struct MockCompilerInterface : public NEO::CompilerInterface {
    NEO::TranslationErrorCode build(const NEO::Device &device,
                                    const NEO::TranslationInput &input,
                                    NEO::TranslationOutput &output) override {

        receivedApiOptions = input.apiOptions.data();
        inputInternalOptions = input.internalOptions.data();

        cachingPassed = input.allowCaching;

        if (failBuild) {
            return NEO::TranslationErrorCode::buildFailure;
        }
        return NEO::TranslationErrorCode::success;
    }
    NEO::TranslationErrorCode link(const NEO::Device &device,
                                   const NEO::TranslationInput &input,
                                   NEO::TranslationOutput &output) override {

        receivedApiOptions = input.apiOptions.data();
        inputInternalOptions = input.internalOptions.data();

        return NEO::TranslationErrorCode::success;
    }
    NEO::TranslationErrorCode createLibrary(NEO::Device &device,
                                            const NEO::TranslationInput &input,
                                            NEO::TranslationOutput &output) override {
        createLibraryCallCount++;
        return NEO::TranslationErrorCode::success;
    }

    uint32_t createLibraryCallCount = 0u;
    std::string receivedApiOptions;
    std::string inputInternalOptions;
    bool failBuild = false;
    bool cachingPassed = false;
};
template <typename T1, typename T2>
struct MockCompilerInterfaceWithSpecConstants : public NEO::CompilerInterface {
    MockCompilerInterfaceWithSpecConstants(uint32_t moduleNumSpecConstants) : moduleNumSpecConstants(moduleNumSpecConstants) {
    }
    NEO::TranslationErrorCode build(const NEO::Device &device,
                                    const NEO::TranslationInput &input,
                                    NEO::TranslationOutput &output) override {

        EXPECT_EQ(moduleNumSpecConstants, input.specializedValues.size());

        return NEO::TranslationErrorCode::success;
    }
    NEO::TranslationErrorCode link(const NEO::Device &device,
                                   const NEO::TranslationInput &input,
                                   NEO::TranslationOutput &output) override {
        receivedLinkInput.assign(input.src.begin(), input.src.end());
        return NEO::TranslationErrorCode::success;
    }

    // For each SPIR-V module of the link input, in order: the constants from the SC sections preceding it.
    std::vector<NEO::specConstValuesMap> getLinkedSpecConstantsPerSpirV() const {
        std::string errors;
        std::string warnings;
        auto elf = NEO::Elf::decodeElf(reinterpretSpan<const uint8_t>(receivedLinkInput), errors, warnings);
        EXPECT_NE(nullptr, elf.elfFileHeader) << errors;

        std::vector<NEO::specConstValuesMap> specConstantsPerSpirV;
        std::span<const uint8_t> ids;
        std::span<const uint8_t> values;
        for (const auto &section : elf.sectionHeaders) {
            if (NEO::Elf::SHT_OPENCL_SPIRV_SC_IDS == section.header->type) {
                ids = section.data;
            } else if (NEO::Elf::SHT_OPENCL_SPIRV_SC_VALUES == section.header->type) {
                values = section.data;
            } else if (NEO::Elf::SHT_OPENCL_SPIRV == section.header->type) {
                auto &specConstants = specConstantsPerSpirV.emplace_back();
                EXPECT_EQ(ids.size() / sizeof(uint32_t), values.size() / sizeof(uint64_t));
                for (size_t i = 0; i < ids.size() / sizeof(uint32_t); i++) {
                    uint32_t id = 0u;
                    uint64_t value = 0u;
                    memcpy_s(&id, sizeof(id), ids.data() + i * sizeof(id), sizeof(id));
                    memcpy_s(&value, sizeof(value), values.data() + i * sizeof(value), sizeof(value));
                    specConstants[id] = value;
                }
                ids = {};
                values = {};
            }
        }
        return specConstantsPerSpirV;
    }

    NEO::TranslationErrorCode getSpecConstantsInfo(const NEO::Device &device,
                                                   std::span<const char> srcSpirV, NEO::SpecConstantInfo &output,
                                                   IGC::CodeType::CodeType_t srcCodeType) override {
        receivedSpecConstantsCodeType = srcCodeType;
        getSpecConstantsInfoCalled++;
        output.idsBuffer.reset(new NEO::MockCIFBuffer());
        output.sizesBuffer.reset(new NEO::MockCIFBuffer());
        for (uint32_t i = 0; i < moduleNumSpecConstants; i++) {
            output.idsBuffer->PushBackRawCopy(moduleSpecConstantsIds[i]);
            output.sizesBuffer->PushBackRawCopy(moduleSpecConstantsSizes[i]);
        }
        return NEO::TranslationErrorCode::success;
    }
    IGC::CodeType::CodeType_t receivedSpecConstantsCodeType = IGC::CodeType::invalid;
    std::vector<char> receivedLinkInput;
    uint32_t getSpecConstantsInfoCalled = 0u;
    uint32_t moduleNumSpecConstants = 0u;
    const std::vector<uint32_t> moduleSpecConstantsIds{2, 0, 1, 3, 5, 4};
    const std::vector<T1> moduleSpecConstantsValuesT1{10, 20, 30};
    const std::vector<T2> moduleSpecConstantsValuesT2{static_cast<T2>(std::numeric_limits<T1>::max()) + 60u, static_cast<T2>(std::numeric_limits<T1>::max()) + 50u, static_cast<T2>(std::numeric_limits<T1>::max()) + 40u};
    const std::vector<uint32_t> moduleSpecConstantsSizes{sizeof(T2), sizeof(T1), sizeof(T2), sizeof(T1), sizeof(T2), sizeof(T1)};
    static_assert(sizeof(T1) < sizeof(T2));
};

struct MockCompilerInterfaceLinkFailure : public NEO::CompilerInterface {
    NEO::TranslationErrorCode link(const NEO::Device &device,
                                   const NEO::TranslationInput &input,
                                   NEO::TranslationOutput &output) override {

        return NEO::TranslationErrorCode::buildFailure;
    }
};

template <>
struct WhiteBox<::L0::ModulesPackage> : public ::L0::ModulesPackage {
    using BaseClass = ::L0::ModulesPackage;

    WhiteBox(L0::Device *device) : ModulesPackage(device, nullptr, ModuleType::user) {
    }

    WhiteBox(L0::Device *device, ModuleBuildLog *moduleBuildLog, ModuleType type)
        : ModulesPackage(device, moduleBuildLog, type) {
    }

    using BaseClass::debugInfo;
    using BaseClass::device;
    using BaseClass::modules;
    using BaseClass::nativeBinary;
    using BaseClass::packageBuildLog;
    using BaseClass::prepareDebugInfo;
    using BaseClass::prepareNativeBinary;
    using BaseClass::setNativeBinary;
    using BaseClass::type;
};

using ModulesPackage = WhiteBox<::L0::ModulesPackage>;

} // namespace ult
} // namespace L0
