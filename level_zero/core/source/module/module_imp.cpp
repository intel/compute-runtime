/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/module/module_imp.h"

#include "shared/source/ail/ail_configuration.h"
#include "shared/source/aub/aub_center.h"
#include "shared/source/aub/aub_kernel_info_helper.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/compiler_interface/compiler_interface.h"
#include "shared/source/compiler_interface/compiler_options.h"
#include "shared/source/compiler_interface/compiler_warnings/compiler_warnings.h"
#include "shared/source/compiler_interface/external_functions.h"
#include "shared/source/compiler_interface/intermediate_representations.h"
#include "shared/source/compiler_interface/linker.h"
#include "shared/source/compiler_interface/tokenized_string.h"
#include "shared/source/debugger/debugger_l0.h"
#include "shared/source/device/device.h"
#include "shared/source/device_binary_format/device_binary_formats.h"
#include "shared/source/device_binary_format/elf/elf.h"
#include "shared/source/device_binary_format/elf/elf_encoder.h"
#include "shared/source/device_binary_format/elf/ocl_elf.h"
#include "shared/source/device_binary_format/zebin/debug_zebin.h"
#include "shared/source/device_binary_format/zebin/zebin_decoder.h"
#include "shared/source/device_binary_format/zebin/zeinfo_decoder.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/addressing_mode_helper.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/compiler_options_parser.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/file_io.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/kernel_helpers.h"
#include "shared/source/helpers/string.h"
#include "shared/source/helpers/string_helpers.h"
#include "shared/source/kernel/implicit_args_helper.h"
#include "shared/source/kernel/kernel_descriptor.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/memory_manager/unified_memory_pooling.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/program/kernel_info.h"
#include "shared/source/program/metadata_generation.h"
#include "shared/source/program/program_initialization.h"
#include "shared/source/utilities/const_stringref.h"
#include "shared/source/utilities/isa_pool_allocator.h"
#include "shared/source/utilities/logger.h"
#include "shared/source/utilities/span_helper.h"
#include "shared/source/utilities/stackvec.h"

#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/helpers/pnext.h"
#include "level_zero/core/source/kernel/kernel.h"
#include "level_zero/core/source/module/internal_core_program_ext.h"
#include "level_zero/core/source/module/module_build_log.h"
#include "level_zero/core/source/module/modules_package_binary.h"
#include "level_zero/ze_intel_gpu.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace L0 {

namespace BuildOptions {
NEO::ConstStringRef optDisable = "-ze-opt-disable";
NEO::ConstStringRef optLevel = "-ze-opt-level";
NEO::ConstStringRef greaterThan4GbRequired = "-ze-opt-greater-than-4GB-buffer-required";
NEO::ConstStringRef hasBufferOffsetArg = "-ze-intel-has-buffer-offset-arg";
NEO::ConstStringRef debugKernelEnable = "-ze-kernel-debug-enable";
NEO::ConstStringRef profileFlags = "-zet-profile-flags";
NEO::ConstStringRef optLargeRegisterFile = "-ze-opt-large-register-file";
NEO::ConstStringRef optAutoGrf = "-ze-intel-enable-auto-large-GRF-mode";
NEO::ConstStringRef enableLibraryCompile = "-library-compilation";
NEO::ConstStringRef enableLibraryCompileAlias = "-ze-library-compilation";
NEO::ConstStringRef enableGlobalVariableSymbols = "-ze-take-global-address";
NEO::ConstStringRef enableFP64GenEmu = "-ze-fp64-gen-emu";
NEO::ConstStringRef registerFileSize = "-ze-exp-register-file-size";
} // namespace BuildOptions

namespace {
constexpr std::string_view specConstantsForNativeModuleError = "Specialization constants are not supported for native modules\n";

bool hasSpecConstants(const ze_module_constants_t *specConstants) {
    return (nullptr != specConstants) && (specConstants->numConstants > 0);
}

std::string getIgcaTargetName(IGC::CodeType::CodeType_t intermediateType, std::span<const uint8_t> intermediateRepresentation) {
    if (IGC::CodeType::spirV == intermediateType) {
        return NEO::getIgcaTargetFromSpirv(intermediateRepresentation);
    }
    if (NEO::pisaCodeType == intermediateType) {
        return NEO::getIgcaTargetFromPisa(intermediateRepresentation);
    }
    return {};
}

IgcaTarget getIgcaTarget(IGC::CodeType::CodeType_t intermediateType, std::span<const uint8_t> intermediateRepresentation) {
    if (false == Device::isIgcaTargetPropertiesEnabled()) {
        return {};
    }
    return ProductConfigHelper::parseIgcaTarget(getIgcaTargetName(intermediateType, intermediateRepresentation));
}

bool isDivergentBarrierHandlingRequired(const NEO::Device &neoDevice) {
    if (NEO::debugManager.flags.EnableDivergentBarrierHandling.get()) {
        return true;
    }
    const auto ailHelper = neoDevice.getRootDeviceEnvironment().getAILConfigurationHelper();
    return ailHelper != nullptr && ailHelper->handleDivergentBarriers();
}

bool isIgcaTargetCompatibleWithDevice(const Device &device, const IgcaTarget &moduleIgcaTarget) {
    if (0u == moduleIgcaTarget.target) {
        return true;
    }
    IgcaTarget deviceIgcaTarget{};
    const auto ipVersion = device.getNEODevice()->getCompilerProductHelper().getHwIpVersion(device.getHwInfo());
    if (false == ProductConfigHelper::getIgcaTarget(ipVersion, deviceIgcaTarget)) {
        return true;
    }
    return ProductConfigHelper::isIgcaTargetCompatible(moduleIgcaTarget, deviceIgcaTarget);
}

ze_result_t checkIntermediateIgcaTarget(ModuleTranslationUnit &translationUnit, IGC::CodeType::CodeType_t intermediateType, std::span<const uint8_t> intermediateRepresentation,
                                        IgcaTarget &outModuleIgcaTarget) {
    if (false == Device::isIgcaTargetPropertiesEnabled()) {
        return ZE_RESULT_SUCCESS;
    }
    const auto igcaTargetName = getIgcaTargetName(intermediateType, intermediateRepresentation);
    const auto moduleIgcaTarget = ProductConfigHelper::parseIgcaTarget(igcaTargetName);
    if (false == isIgcaTargetCompatibleWithDevice(*translationUnit.device, moduleIgcaTarget)) {
        CREATE_DEBUG_STRING(str, "IGCA target %s of the module is not supported by the device\n", igcaTargetName.c_str());
        translationUnit.device->getDriverHandle()->setErrorDescription(std::string(str.get()));
        translationUnit.updateBuildLog(std::string(str.get()));
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "%s", str.get());
        return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    }
    outModuleIgcaTarget = moduleIgcaTarget;
    return ZE_RESULT_SUCCESS;
}

IgcaTarget getIgcaTarget(NEO::ConstStringRef zeInfo) {
    if (false == Device::isIgcaTargetPropertiesEnabled()) {
        return {};
    }
    return ProductConfigHelper::parseIgcaTarget(NEO::Zebin::ZeInfo::decodeZeInfoIgcaTargetValue(zeInfo));
}

IgcaTarget getCommonIgcaTarget(const std::vector<IgcaTarget> &igcaTargets) {
    if (igcaTargets.empty() || std::ranges::any_of(igcaTargets, [&](const auto &igcaTarget) { return igcaTarget != igcaTargets.front(); })) {
        return {};
    }
    return igcaTargets.front();
}

ze_module_igca_target_ext_properties_t *getIgcaTargetProperties(ze_module_properties_t *moduleProperties) {
    for (auto extendedProperties = static_cast<ze_base_properties_t *>(moduleProperties->pNext); nullptr != extendedProperties;
         extendedProperties = static_cast<ze_base_properties_t *>(extendedProperties->pNext)) {
        if (ZE_STRUCTURE_TYPE_MODULE_IGCA_TARGET_EXT_PROPERTIES == extendedProperties->stype) {
            return reinterpret_cast<ze_module_igca_target_ext_properties_t *>(extendedProperties);
        }
    }
    return nullptr;
}

bool areModuleDescExtensionsSupported(const ze_module_desc_t *desc) {
    L0::PNextRange extensions(desc->pNext);
    return std::all_of(extensions.begin(), extensions.end(), [](const auto &extension) {
        return (extension.stype == ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC) ||
               (extension.stype == ZE_STRUCTURE_TYPE_MODULE_PROGRAM_LLVMBC_EXT_DESC) ||
               (extension.stype == ZE_STRUCTURE_TYPE_MODULE_PROGRAM_HEADERS_EXT_DESC) ||
               (extension.stype == ZE_STRUCTURE_TYPE_MODULE_OCL_EXTENSIONS_EXT_DESC);
    });
}

bool isSupportedModuleFormat(ze_module_format_t format) {
    return (ZE_MODULE_FORMAT_NATIVE == format) || (ZE_MODULE_FORMAT_IL_SPIRV == format) ||
           (ZE_MODULE_FORMAT_PISA == format) || (ZE_MODULE_FORMAT_OCLC == format);
}

bool isRecognizedIntermediateRepresentation(IGC::CodeType::CodeType_t intermediateType, std::span<const uint8_t> intermediateRepresentation) {
    if (IGC::CodeType::spirV == intermediateType) {
        return NEO::isSpirVBitcode(intermediateRepresentation);
    }
    if (IGC::CodeType::llvmBc == intermediateType) {
        return NEO::isLlvmBitcode(intermediateRepresentation);
    }
    return true;
}

ze_result_t checkModuleUnitCompatibility(Device &device, ze_module_format_t format, std::span<const uint8_t> unit, bool &isCompatible) {
    IgcaTarget moduleIgcaTarget{};
    if (ZE_MODULE_FORMAT_NATIVE == format) {
        if (false == NEO::isAnyDeviceBinaryFormat(unit)) {
            return ZE_RESULT_ERROR_INVALID_NATIVE_BINARY;
        }
        auto neoDevice = device.getNEODevice();
        auto productAbbreviation = NEO::hardwarePrefix[neoDevice->getHardwareInfo().platform.eProductFamily];
        std::string decodeErrors;
        std::string decodeWarnings;
        auto singleDeviceBinary = NEO::unpackSingleDeviceBinary(unit, NEO::ConstStringRef(productAbbreviation, strlen(productAbbreviation)),
                                                                NEO::getTargetDevice(neoDevice->getRootDeviceEnvironment()), decodeErrors, decodeWarnings);
        if (false == singleDeviceBinary.deviceBinary.empty()) {
            isCompatible = true;
            return ZE_RESULT_SUCCESS;
        }
        if (singleDeviceBinary.intermediateRepresentation.empty()) {
            isCompatible = false;
            return ZE_RESULT_SUCCESS;
        }
        if (false == isRecognizedIntermediateRepresentation(singleDeviceBinary.intermediateRepresentationCodeType, singleDeviceBinary.intermediateRepresentation)) {
            return ZE_RESULT_ERROR_INVALID_NATIVE_BINARY;
        }
        moduleIgcaTarget = getIgcaTarget(singleDeviceBinary.intermediateRepresentationCodeType, singleDeviceBinary.intermediateRepresentation);
    } else if (ZE_MODULE_FORMAT_IL_SPIRV == format) {
        const auto intermediateType = NEO::isLlvmBitcode(unit) ? IGC::CodeType::llvmBc : IGC::CodeType::spirV;
        if (false == isRecognizedIntermediateRepresentation(intermediateType, unit)) {
            return ZE_RESULT_ERROR_INVALID_NATIVE_BINARY;
        }
        moduleIgcaTarget = getIgcaTarget(intermediateType, unit);
    } else if (ZE_MODULE_FORMAT_PISA == format) {
        moduleIgcaTarget = getIgcaTarget(NEO::pisaCodeType, unit);
    }
    isCompatible = isIgcaTargetCompatibleWithDevice(device, moduleIgcaTarget);
    return ZE_RESULT_SUCCESS;
}
} // namespace

ModuleTranslationUnit::ModuleTranslationUnit(L0::Device *device)
    : device(device) {
}

ModuleTranslationUnit::~ModuleTranslationUnit() {
    freeGlobalBufferAllocation(globalConstBuffer);
    freeGlobalBufferAllocation(globalVarBuffer);
}

void ModuleTranslationUnit::freeGlobalBufferAllocation(std::unique_ptr<NEO::SharedPoolAllocation> &globalBuffer) {
    if (!globalBuffer) {
        return;
    }

    auto graphicsAllocation = globalBuffer->getGraphicsAllocation();
    if (!graphicsAllocation) {
        return;
    }

    auto gpuAddress = reinterpret_cast<void *>(globalBuffer->getGpuAddress());

    if (NEO::UsmMemAllocPool::freeIfOwned(device->getNEODevice()->getUsmConstantSurfaceAllocPool(), gpuAddress, NEO::FreePolicyType::defer)) {
        return;
    }

    if (NEO::UsmMemAllocPool::freeIfOwned(device->getNEODevice()->getUsmGlobalSurfaceAllocPool(), gpuAddress, NEO::FreePolicyType::defer)) {
        return;
    }

    if (auto &pool = device->getNEODevice()->getConstantSurfacePoolAllocator();
        pool.isPoolBuffer(graphicsAllocation)) {
        pool.free(globalBuffer.release());
        return;
    }

    if (auto &pool = device->getNEODevice()->getGlobalSurfacePoolAllocator();
        pool.isPoolBuffer(graphicsAllocation)) {
        pool.free(globalBuffer.release());
        return;
    }

    auto svmAllocsManager = device->getDriverHandle()->getSvmAllocsManager();

    if (svmAllocsManager->getSVMAlloc(gpuAddress)) {
        svmAllocsManager->freeSVMAlloc(gpuAddress);
    } else {
        this->device->getNEODevice()->getExecutionEnvironment()->memoryManager->checkGpuUsageAndDestroyGraphicsAllocations(graphicsAllocation);
    }
}

std::vector<uint8_t> ModuleTranslationUnit::generateElfFromSpirV(const std::vector<const char *> &inputSpirVs,
                                                                 const std::vector<uint32_t> &inputModuleSizes) {
    return generateElfFromSpirVAndLlvmBc(inputSpirVs,
                                         inputModuleSizes,
                                         {}, // empty, no specialization constants
                                         {}, // empty, no LLVM BCs
                                         {});
}

std::vector<uint8_t> ModuleTranslationUnit::generateElfFromSpirVAndLlvmBc(const std::vector<const char *> &inputSpirVs,
                                                                          const std::vector<uint32_t> &inputModuleSizes,
                                                                          const std::vector<NEO::specConstValuesMap> &inputSpecConstantsValues,
                                                                          const std::vector<const char *> &inputLlvmBcs,
                                                                          const std::vector<uint32_t> &inputLlvmBcSizes) {
    NEO::Elf::ElfEncoder<> elfEncoder(true, false, 1U);
    elfEncoder.getElfFileHeader().type = NEO::Elf::ET_OPENCL_OBJECTS;

    StackVec<uint32_t, 64> specConstIds;
    StackVec<uint64_t, 64> specConstValues;
    for (uint32_t i = 0; i < static_cast<uint32_t>(inputSpirVs.size()); i++) {
        if (i < inputSpecConstantsValues.size() && inputSpecConstantsValues[i].size() > 0) {
            const auto &moduleSpecConstantsValues = inputSpecConstantsValues[i];
            specConstIds.clear();
            specConstValues.clear();
            specConstIds.reserve(moduleSpecConstantsValues.size());
            specConstValues.reserve(moduleSpecConstantsValues.size());
            for (const auto &specConst : moduleSpecConstantsValues) {
                specConstIds.push_back(specConst.first);
                specConstValues.push_back(specConst.second);
            }
            elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_SPIRV_SC_IDS, NEO::Elf::SectionNamesOpenCl::spirvSpecConstIds,
                                     reinterpretSpan<const uint8_t>(specConstIds));
            elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_SPIRV_SC_VALUES, NEO::Elf::SectionNamesOpenCl::spirvSpecConstValues,
                                     reinterpretSpan<const uint8_t>(specConstValues));
        }

        auto sectionType = NEO::Elf::SHT_OPENCL_SPIRV;
        NEO::ConstStringRef sectionName = NEO::Elf::SectionNamesOpenCl::spirvObject;
        elfEncoder.appendSection(sectionType, sectionName, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(inputSpirVs[i]), inputModuleSizes[i]));
    }

    for (uint32_t i = 0; i < static_cast<uint32_t>(inputLlvmBcs.size()); i++) {
        auto sectionType = NEO::Elf::SHT_OPENCL_LLVM_BINARY;
        NEO::ConstStringRef sectionName = NEO::Elf::SectionNamesOpenCl::llvmObject;
        elfEncoder.appendSection(sectionType, sectionName, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(inputLlvmBcs[i]), inputLlvmBcSizes[i]));
    }

    return elfEncoder.encode();
}

std::string ModuleTranslationUnit::generateCompilerOptions(const char *buildOptions, const char *internalBuildOptions) {
    if (nullptr != buildOptions) {
        options = buildOptions;
    }
    std::string internalOptions = NEO::CompilerOptions::concatenate(internalBuildOptions, BuildOptions::hasBufferOffsetArg);
    auto &neoDevice = *device->getNEODevice();

    if (NEO::debugManager.flags.NEO_FP64_EMULATION.get()) {
        internalOptions = NEO::CompilerOptions::concatenate(internalOptions, BuildOptions::enableFP64GenEmu);
    }

    const auto &compilerProductHelper = neoDevice.getRootDeviceEnvironment().getHelper<NEO::CompilerProductHelper>();
    auto forceToStatelessRequired = compilerProductHelper.isForceToStatelessRequired();
    auto statelessToStatefulOptimizationDisabled = NEO::debugManager.flags.DisableStatelessToStatefulOptimization.get();

    if (forceToStatelessRequired || statelessToStatefulOptimizationDisabled) {
        internalOptions = NEO::CompilerOptions::concatenate(internalOptions, NEO::CompilerOptions::greaterThan4gbBuffersRequired);
    }
    bool isDebuggerActive = neoDevice.getDebugger() != nullptr;
    NEO::CompilerOptions::concatenateAppend(internalOptions, compilerProductHelper.getCachingPolicyOptions(isDebuggerActive));

    NEO::CompilerOptions::applyExtraInternalOptions(internalOptions, device->getHwInfo(), compilerProductHelper, NEO::CompilerOptions::HeaplessMode::defaultMode);
    return internalOptions;
}

bool ModuleTranslationUnit::processSpecConstantInfo(NEO::CompilerInterface *compilerInterface, const ze_module_constants_t *pConstants, const char *input, uint32_t inputSize,
                                                    IGC::CodeType::CodeType_t srcCodeType, NEO::specConstValuesMap &outSpecConstantsValues) {
    if (pConstants && pConstants->numConstants > 0) {
        NEO::SpecConstantInfo specConstInfo;
        auto retVal = compilerInterface->getSpecConstantsInfo(*device->getNEODevice(), std::span<const char>(input, inputSize), specConstInfo, srcCodeType);
        if (retVal != NEO::TranslationErrorCode::success) {
            return false;
        }
        for (uint32_t i = 0; i < pConstants->numConstants; i++) {
            uint64_t specConstantValue = 0;
            uint32_t specConstantId = pConstants->pConstantIds[i];
            auto atributeSize = 0u;
            uint32_t j;
            for (j = 0; j < specConstInfo.sizesBuffer->GetSize<uint32_t>(); j++) {
                if (specConstantId == specConstInfo.idsBuffer->GetMemory<uint32_t>()[j]) {
                    atributeSize = specConstInfo.sizesBuffer->GetMemory<uint32_t>()[j];
                    break;
                }
            }
            if (j == specConstInfo.sizesBuffer->GetSize<uint32_t>()) {
                return false;
            }
            memcpy_s(&specConstantValue, sizeof(uint64_t),
                     const_cast<void *>(pConstants->pConstantValues[i]), atributeSize);
            outSpecConstantsValues[specConstantId] = specConstantValue;
        }
    }
    return true;
}

bool ModuleTranslationUnit::hasCreateLibraryOption() const {
    return NEO::CompilerOptions::contains(this->options, NEO::CompilerOptions::createLibrary);
}

ze_result_t ModuleTranslationUnit::compileGenBinary(NEO::TranslationInput &inputArgs, CompilationMode compilationMode) {
    auto compilerInterface = device->getNEODevice()->getCompilerInterface();
    const auto driverHandle = device->getDriverHandle();
    if (!compilerInterface) {
        driverHandle->clearErrorDescription();
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }

    inputArgs.specializedValues = this->specConstantsValues;

    NEO::TranslationOutput compilerOuput = {};
    NEO::TranslationErrorCode compilerErr = NEO::TranslationErrorCode::unknownError;
    bool onlyIrOutput = false;
    switch (compilationMode) {
    case CompilationMode::createLibrary:
        onlyIrOutput = true;
        compilerErr = compilerInterface->createLibrary(*device->getNEODevice(), inputArgs, compilerOuput);
        break;
    case CompilationMode::compile:
        onlyIrOutput = true;
        compilerErr = compilerInterface->compile(*device->getNEODevice(), inputArgs, compilerOuput);
        break;
    case CompilationMode::staticLink:
        compilerErr = compilerInterface->link(*device->getNEODevice(), inputArgs, compilerOuput);
        break;
    case CompilationMode::build:
    default:
        compilerErr = compilerInterface->build(*device->getNEODevice(), inputArgs, compilerOuput);
        break;
    }

    this->updateBuildLog(compilerOuput.frontendCompilerLog);
    this->updateBuildLog(compilerOuput.backendCompilerLog);

    if (NEO::TranslationErrorCode::success != compilerErr) {
        driverHandle->clearErrorDescription();
        return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    }
    this->irBinary = std::move(compilerOuput.intermediateRepresentation.mem);
    this->irBinarySize = compilerOuput.intermediateRepresentation.size;
    this->irCodeType = compilerOuput.intermediateCodeType;
    this->unpackedDeviceBinary = std::move(compilerOuput.deviceBinary.mem);
    this->unpackedDeviceBinarySize = compilerOuput.deviceBinary.size;
    this->debugData = std::move(compilerOuput.debugData.mem);
    this->debugDataSize = compilerOuput.debugData.size;
    if (onlyIrOutput) {
        return ZE_RESULT_SUCCESS;
    }
    return processUnpackedBinary();
}

ze_result_t ModuleTranslationUnit::staticLinkSpirV(const std::vector<const char *> &inputSpirVs,
                                                   const std::vector<uint32_t> &inputModuleSizes,
                                                   const char *buildOptions,
                                                   const char *internalBuildOptions,
                                                   const std::vector<const ze_module_constants_t *> &specConstants) {
    return staticLinkSpirVAndLlvmBc(inputSpirVs,
                                    inputModuleSizes,
                                    buildOptions,
                                    internalBuildOptions,
                                    specConstants,
                                    {},  // empty inputLlvmBcs
                                    {}); // empty inputLlvmBcSizes
}

ze_result_t ModuleTranslationUnit::staticLinkSpirVAndLlvmBc(const std::vector<const char *> &inputSpirVs,
                                                            const std::vector<uint32_t> &inputModuleSizes,
                                                            const char *buildOptions,
                                                            const char *internalBuildOptions,
                                                            const std::vector<const ze_module_constants_t *> &specConstants,
                                                            const std::vector<const char *> &inputLlvmBcs,
                                                            const std::vector<uint32_t> &inputLlvmBcSizes) {
    // LLVM bitcode inputs have no IGCA target.
    std::vector<IgcaTarget> inputIgcaTargets(inputLlvmBcs.size());
    for (size_t i = 0; i < inputSpirVs.size(); i++) {
        IgcaTarget inputIgcaTarget{};
        if (auto result = checkIntermediateIgcaTarget(*this, IGC::CodeType::spirV, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(inputSpirVs[i]), inputModuleSizes[i]), inputIgcaTarget);
            ZE_RESULT_SUCCESS != result) {
            return result;
        }
        inputIgcaTargets.push_back(inputIgcaTarget);
    }

    auto compilerInterface = device->getNEODevice()->getCompilerInterface();
    const auto driverHandle = device->getDriverHandle();
    if (!compilerInterface) {
        driverHandle->clearErrorDescription();
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }

    std::string internalOptions = this->generateCompilerOptions(buildOptions, internalBuildOptions);
    this->igcaTarget = getCommonIgcaTarget(inputIgcaTargets);

    std::vector<NEO::specConstValuesMap> inputSpecConstantsValues(specConstants.size());
    for (uint32_t i = 0; i < static_cast<uint32_t>(specConstants.size()); i++) {
        auto specConstantResult = this->processSpecConstantInfo(compilerInterface, specConstants[i], inputSpirVs[i], inputModuleSizes[i], IGC::CodeType::spirV, inputSpecConstantsValues[i]);
        if (!specConstantResult) {
            driverHandle->clearErrorDescription();
            return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
        }
    }

    NEO::TranslationInput linkInputArgs = {IGC::CodeType::elf, IGC::CodeType::oclGenBin};
    auto compileMode = CompilationMode::staticLink;
    if (this->hasCreateLibraryOption()) {
        linkInputArgs.outType = IGC::CodeType::llvmBc;
        compileMode = CompilationMode::createLibrary;
    }

    auto spirvElfSource = generateElfFromSpirVAndLlvmBc(inputSpirVs, inputModuleSizes, inputSpecConstantsValues, inputLlvmBcs, inputLlvmBcSizes);

    linkInputArgs.src = reinterpretSpan<const char>(spirvElfSource);
    linkInputArgs.apiOptions = std::span<const char>(options.c_str(), options.length());
    linkInputArgs.internalOptions = std::span<const char>(internalOptions.c_str(), internalOptions.length());
    return this->compileGenBinary(linkInputArgs, compileMode);
}

namespace {
bool isOptionValue(NEO::ConstStringRef token) {
    constexpr char optionPrefix = '-';
    return (token[0] != optionPrefix) || ((token.size() > 1) && std::isdigit(static_cast<unsigned char>(token[1])));
}

std::string removeBackendOnlyOptions(const std::string &options) {
    constexpr char valueDelimiter = '=';
    const std::array<NEO::ConstStringRef, 4> backendOnlyOptions = {BuildOptions::optLevel, BuildOptions::profileFlags, BuildOptions::registerFileSize, BuildOptions::debugKernelEnable};

    const auto tokens = NEO::CompilerOptions::tokenize(options);
    std::string frontendOptions;
    for (size_t i = 0; i < tokens.size(); i++) {
        const auto &token = tokens[i];
        const auto option = std::find_if(backendOnlyOptions.begin(), backendOnlyOptions.end(), [&token](NEO::ConstStringRef optionName) {
            return token.startsWith(optionName) && ((token.size() == optionName.size()) || (token[optionName.size()] == valueDelimiter));
        });
        if (option == backendOnlyOptions.end()) {
            NEO::CompilerOptions::concatenateAppend(frontendOptions, token);
        } else if ((token.size() == option->size()) && (i + 1 < tokens.size()) && isOptionValue(tokens[i + 1])) {
            i++;
        }
    }
    return frontendOptions;
}
} // namespace

ze_result_t ModuleTranslationUnit::buildFromSource(ze_module_format_t inputFormat, const char *input, uint32_t inputSize, const char *buildOptions, const char *internalBuildOptions) {
    const auto &neoDevice = device->getNEODevice();
    auto compilerInterface = neoDevice->getCompilerInterface();
    const auto driverHandle = device->getDriverHandle();
    if (!compilerInterface) {
        driverHandle->clearErrorDescription();
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }

    std::string internalOptions = this->generateCompilerOptions(buildOptions, internalBuildOptions);
    NEO::appendExtensionsToInternalOptions(neoDevice->getHardwareInfo(), this->options, internalOptions);

    NEO::TranslationInput inputArgs = {IGC::CodeType::oclC, IGC::CodeType::undefined};
    auto compileMode = CompilationMode::build;
    if (this->hasCreateLibraryOption()) {
        inputArgs.outType = IGC::CodeType::llvmBc;
        compileMode = CompilationMode::createLibrary;
    }
    inputArgs.src = std::span<const char>(input, inputSize);
    inputArgs.apiOptions = std::span<const char>(this->options.c_str(), this->options.length());
    const std::string frontendApiOptions = removeBackendOnlyOptions(this->options);
    inputArgs.frontendApiOptions = std::span<const char>(frontendApiOptions.c_str(), frontendApiOptions.length());
    inputArgs.internalOptions = std::span<const char>(internalOptions.c_str(), internalOptions.length());
    return this->compileGenBinary(inputArgs, compileMode);
}

ze_result_t ModuleTranslationUnit::buildFromSourceWithHeaders(ze_module_format_t inputFormat, const char *input, uint32_t inputSize, const char *buildOptions, const char *internalBuildOptions, std::span<const char *> headers, std::span<const size_t> headerSizes, std::span<const char *> headerNames) {
    const auto &neoDevice = device->getNEODevice();
    auto compilerInterface = neoDevice->getCompilerInterface();
    const auto driverHandle = device->getDriverHandle();
    if (!compilerInterface) {
        driverHandle->clearErrorDescription();
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }

    std::string internalOptions = this->generateCompilerOptions(buildOptions, internalBuildOptions);
    NEO::appendExtensionsToInternalOptions(neoDevice->getHardwareInfo(), this->options, internalOptions);

    NEO::Elf::ElfEncoder<> elfEncoder(true, true, 1U);
    elfEncoder.getElfFileHeader().type = NEO::Elf::ET_OPENCL_SOURCE;
    elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_SOURCE, "CLMain", reinterpretSpan<const uint8_t>(input, inputSize));

    for (auto i = 0u; i < headers.size(); i++) {
        elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_HEADER, NEO::ConstStringRef(headerNames[i], strlen(headerNames[i])), reinterpretSpan<const uint8_t>(headers[i], headerSizes[i]));
    }
    std::vector<uint8_t> compileData = elfEncoder.encode();
    NEO::TranslationInput inputArgs = {IGC::CodeType::elf, IGC::CodeType::undefined};
    inputArgs.src = reinterpretSpan<const char>(compileData);
    inputArgs.apiOptions = std::span<const char>(this->options.c_str(), this->options.length());
    const std::string frontendApiOptions = removeBackendOnlyOptions(this->options);
    inputArgs.frontendApiOptions = std::span<const char>(frontendApiOptions.c_str(), frontendApiOptions.length());
    inputArgs.internalOptions = std::span<const char>(internalOptions.c_str(), internalOptions.length());
    auto compileMode = CompilationMode::compile;
    if (this->hasCreateLibraryOption()) {
        inputArgs.outType = IGC::CodeType::llvmBc;
        compileMode = CompilationMode::createLibrary;
    }
    return this->compileGenBinary(inputArgs, compileMode);
}

ze_result_t ModuleTranslationUnit::buildFromIntermediate(IGC::CodeType::CodeType_t intermediateType, const char *input, uint32_t inputSize, const char *buildOptions, const char *internalBuildOptions,
                                                         const ze_module_constants_t *pConstants) {
    IgcaTarget moduleIgcaTarget{};
    if (auto result = checkIntermediateIgcaTarget(*this, intermediateType, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(input), inputSize), moduleIgcaTarget);
        ZE_RESULT_SUCCESS != result) {
        return result;
    }

    const auto &neoDevice = device->getNEODevice();
    auto compilerInterface = neoDevice->getCompilerInterface();
    const auto driverHandle = device->getDriverHandle();
    if (!compilerInterface) {
        driverHandle->clearErrorDescription();
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }

    auto specConstantResult = this->processSpecConstantInfo(compilerInterface, pConstants, input, inputSize, intermediateType, this->specConstantsValues);
    if (!specConstantResult) {
        driverHandle->clearErrorDescription();
        return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    }

    std::string internalOptions = this->generateCompilerOptions(buildOptions, internalBuildOptions);
    this->igcaTarget = moduleIgcaTarget;

    NEO::TranslationInput inputArgs = {intermediateType, IGC::CodeType::oclGenBin};

    inputArgs.src = std::span<const char>(input, inputSize);
    inputArgs.apiOptions = std::span<const char>(this->options.c_str(), this->options.length());
    inputArgs.internalOptions = std::span<const char>(internalOptions.c_str(), internalOptions.length());
    return this->compileGenBinary(inputArgs, CompilationMode::build);
}

ze_result_t ModuleTranslationUnit::createFromNativeBinary(const char *input, size_t inputSize, const char *internalBuildOptions) {
    UNRECOVERABLE_IF((nullptr == device) || (nullptr == device->getNEODevice()));
    auto productAbbreviation = NEO::hardwarePrefix[device->getNEODevice()->getHardwareInfo().platform.eProductFamily];

    NEO::TargetDevice targetDevice = NEO::getTargetDevice(device->getNEODevice()->getRootDeviceEnvironment());
    std::string decodeErrors;
    std::string decodeWarnings;
    std::span<const uint8_t> archive(reinterpret_cast<const uint8_t *>(input), inputSize);
    auto singleDeviceBinary = unpackSingleDeviceBinary(archive, NEO::ConstStringRef(productAbbreviation, strlen(productAbbreviation)), targetDevice,
                                                       decodeErrors, decodeWarnings);
    const auto driverHandle = device->getDriverHandle();
    if (decodeWarnings.empty() == false) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "%s\n", decodeWarnings.c_str());
    }
    if (singleDeviceBinary.intermediateRepresentation.empty() && singleDeviceBinary.deviceBinary.empty()) {
        this->updateBuildLog(decodeErrors);
        CREATE_DEBUG_STRING(str, "%s\n", decodeErrors.c_str());
        driverHandle->setErrorDescription(std::string(str.get()));
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "%s\n", decodeErrors.c_str());
        return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    } else {
        this->irBinary = makeCopy(singleDeviceBinary.intermediateRepresentation.data(), singleDeviceBinary.intermediateRepresentation.size());
        this->irBinarySize = singleDeviceBinary.intermediateRepresentation.size();
        this->irCodeType = singleDeviceBinary.intermediateRepresentationCodeType;
        this->options = singleDeviceBinary.buildOptions.str();

        this->specConstantsValues = NEO::getSpecConstantsFromBinary(singleDeviceBinary);

        if (false == singleDeviceBinary.debugData.empty()) {
            this->debugData = makeCopy(singleDeviceBinary.debugData.data(), singleDeviceBinary.debugData.size());
            this->debugDataSize = singleDeviceBinary.debugData.size();
        }

        this->isGeneratedByIgc = singleDeviceBinary.generator == NEO::GeneratorType::igc;

        bool rebuild = NEO::debugManager.flags.RebuildPrecompiledKernels.get() && irBinarySize != 0;
        rebuild |= !NEO::debugManager.flags.EnvOneapiPvcSendWarWa.get();

        auto &rootDeviceEnvironment = device->getNEODevice()->getRootDeviceEnvironment();
        auto &productHelper = rootDeviceEnvironment.getProductHelper();
        if (productHelper.isL1PolicyMissmatchCheckNeeded()) {
            const bool debuggerActive = device->getNEODevice()->getDebugger() != nullptr;
            const auto zebinL1CachePolicy = NEO::Zebin::ZeInfo::decodeZeInfoL1CachePolicyValue(singleDeviceBinary.zeInfo);
            if (zebinL1CachePolicy != NEO::Zebin::ZeInfo::Types::L1CachePolicy::L1CachePolicyUnknown) {
                if (NEO::checkL1CachePolicyMismatch(zebinL1CachePolicy, productHelper.getL1CachePolicy(debuggerActive))) {
                    if (irBinarySize != 0) {
                        rebuild = true;
                        NEO::replaceL1CachePolicyInBuildOptions(
                            this->options,
                            rootDeviceEnvironment.getHelper<NEO::CompilerProductHelper>().getCachingPolicyOptions(debuggerActive));
                    } else {
                        this->l1CachePolicyOverride = NEO::getL1CacheControlForZebinPolicy(zebinL1CachePolicy);
                    }
                }
            } else {
                rebuild |= NEO::checkAndReplaceL1CachePolicy(this->options, singleDeviceBinary.generatorFeatureVersions.version,
                                                             rootDeviceEnvironment.getHelper<NEO::CompilerProductHelper>().getCachingPolicyOptions(debuggerActive));
            }
        }

        if (rebuild && irBinarySize == 0) {
            driverHandle->clearErrorDescription();
            return ZE_RESULT_ERROR_INVALID_NATIVE_BINARY;
        }
        if ((false == singleDeviceBinary.deviceBinary.empty()) && (false == rebuild)) {
            this->unpackedDeviceBinary = makeCopy<char>(singleDeviceBinary.deviceBinary.data(), singleDeviceBinary.deviceBinary.size());
            this->unpackedDeviceBinarySize = singleDeviceBinary.deviceBinary.size();
            // If the Native Binary was an Archive, then packedTargetDeviceBinary will be the packed Binary for the Target Device.
            if (singleDeviceBinary.packedTargetDeviceBinary.size() > 0) {
                this->packedDeviceBinary = makeCopy<char>(singleDeviceBinary.packedTargetDeviceBinary.data(), singleDeviceBinary.packedTargetDeviceBinary.size());
                this->packedDeviceBinarySize = singleDeviceBinary.packedTargetDeviceBinary.size();
            } else {
                this->packedDeviceBinary = makeCopy<char>(reinterpret_cast<const char *>(archive.data()), archive.size());
                this->packedDeviceBinarySize = archive.size();
            }
            // IR taken from generic_ir is only for rebuilding, the device binary was not necessarily compiled from it.
            if (false == singleDeviceBinary.isIntermediateRepresentationFromGenericIr) {
                this->igcaTarget = getIgcaTarget(this->irCodeType, singleDeviceBinary.intermediateRepresentation);
            }
            if (0u == this->igcaTarget.target) {
                this->igcaTarget = getIgcaTarget(singleDeviceBinary.zeInfo);
            }
        }
    }

    if (nullptr == this->unpackedDeviceBinary) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "%s\n", NEO::CompilerWarnings::recompiledFromIr.data());
        if (!shouldSuppressRebuildWarning) {
            updateBuildLog(NEO::CompilerWarnings::recompiledFromIr.str());
        }

        return buildFromIntermediate(this->irCodeType, this->irBinary.get(), static_cast<uint32_t>(this->irBinarySize), this->options.c_str(), internalBuildOptions, nullptr);
    } else {
        if (processUnpackedBinary() != ZE_RESULT_SUCCESS) {
            driverHandle->clearErrorDescription();
            return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
        }
        return ZE_RESULT_SUCCESS;
    }
}

ze_result_t ModuleTranslationUnit::processUnpackedBinary() {
    const auto driverHandle = device->getDriverHandle();
    if (0 == unpackedDeviceBinarySize) {
        driverHandle->clearErrorDescription();
        return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    }
    auto blob = std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(this->unpackedDeviceBinary.get()), this->unpackedDeviceBinarySize);
    NEO::SingleDeviceBinary binary = {};
    binary.deviceBinary = blob;
    binary.targetDevice = NEO::getTargetDevice(device->getNEODevice()->getRootDeviceEnvironment());
    std::string decodeErrors;
    std::string decodeWarnings;

    NEO::DecodeError decodeError;
    NEO::DeviceBinaryFormat singleDeviceBinaryFormat;
    auto &gfxCoreHelper = device->getGfxCoreHelper();
    std::tie(decodeError, singleDeviceBinaryFormat) = NEO::decodeSingleDeviceBinary(programInfo, binary, decodeErrors, decodeWarnings, gfxCoreHelper);
    if (decodeWarnings.empty() == false) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "%s\n", decodeWarnings.c_str());
    }

    if (NEO::DecodeError::success != decodeError) {
        this->updateBuildLog(decodeErrors);
        CREATE_DEBUG_STRING(str, "%s\n", decodeErrors.c_str());
        driverHandle->setErrorDescription(std::string(str.get()));
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "%s\n", decodeErrors.c_str());
        return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    }

    if (singleDeviceBinaryFormat == NEO::DeviceBinaryFormat::zebin && NEO::debugManager.flags.DumpZEBin.get() == 1) {
        NEO::dumpFileIncrement(reinterpret_cast<const char *>(blob.data()), blob.size(), "dumped_zebin_module", ".elf");
    }

    size_t slmNeeded = NEO::getMaxInlineSlmNeeded(programInfo);
    size_t slmAvailable = static_cast<size_t>(device->getDeviceInfo().localMemSize);

    if (slmNeeded > slmAvailable) {
        CREATE_DEBUG_STRING(str, "Size of SLM (%u) larger than available (%u)\n", static_cast<uint32_t>(slmNeeded), static_cast<uint32_t>(slmAvailable));
        driverHandle->setErrorDescription(std::string(str.get()));
        this->updateBuildLog(std::string(str.get()));
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, str.get());
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    auto svmAllocsManager = device->getDriverHandle()->getSvmAllocsManager();
    auto globalConstDataSize = programInfo.globalConstants.size + programInfo.globalConstants.zeroInitSize;
    if (globalConstDataSize != 0) {
        this->globalConstBuffer.reset(NEO::allocateGlobalsSurface(svmAllocsManager, *device->getNEODevice(), globalConstDataSize,
                                                                  programInfo.globalConstants.zeroInitSize, true, programInfo.linkerInput.get(), programInfo.globalConstants.initData));
    }

    auto globalVariablesDataSize = programInfo.globalVariables.size + programInfo.globalVariables.zeroInitSize;
    if (globalVariablesDataSize != 0) {
        this->globalVarBuffer.reset(NEO::allocateGlobalsSurface(svmAllocsManager, *device->getNEODevice(), globalVariablesDataSize,
                                                                programInfo.globalVariables.zeroInitSize, false, programInfo.linkerInput.get(), programInfo.globalVariables.initData));
    }

    if (this->packedDeviceBinary != nullptr) {
        return ZE_RESULT_SUCCESS;
    }

    NEO::SingleDeviceBinary singleDeviceBinary = {};
    singleDeviceBinary.targetDevice = NEO::getTargetDevice(device->getNEODevice()->getRootDeviceEnvironment());
    singleDeviceBinary.buildOptions = this->options;
    singleDeviceBinary.deviceBinary = std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(this->unpackedDeviceBinary.get()), this->unpackedDeviceBinarySize);
    singleDeviceBinary.intermediateRepresentation = std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(this->irBinary.get()), this->irBinarySize);
    singleDeviceBinary.debugData = std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(this->debugData.get()), this->debugDataSize);
    std::string packWarnings;
    std::string packErrors;
    auto packedDeviceBinary = NEO::packDeviceBinary(singleDeviceBinary, packErrors, packWarnings);
    if (packedDeviceBinary.empty()) {
        driverHandle->clearErrorDescription();
        DEBUG_BREAK_IF(true);
        return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    }
    this->packedDeviceBinary = makeCopy(packedDeviceBinary.data(), packedDeviceBinary.size());
    this->packedDeviceBinarySize = packedDeviceBinary.size();

    return ZE_RESULT_SUCCESS;
}

void ModuleTranslationUnit::updateBuildLog(const std::string &newLogEntry) {
    if (newLogEntry.empty() || ('\0' == newLogEntry[0])) {
        return;
    }

    buildLog += newLogEntry.c_str();
    if ('\n' != *buildLog.rbegin()) {
        buildLog.append("\n");
    }
}

NEO::GraphicsAllocation *ModuleTranslationUnit::getGlobalConstBufferGA() const {
    return globalConstBuffer ? globalConstBuffer->getGraphicsAllocation() : nullptr;
}

NEO::GraphicsAllocation *ModuleTranslationUnit::getGlobalVarBufferGA() const {
    return globalVarBuffer ? globalVarBuffer->getGraphicsAllocation() : nullptr;
}

uint64_t acquireModuleId(Device *device) {
    if ((nullptr == device) || (nullptr == device->getDriverHandle())) {
        return std::numeric_limits<uint64_t>::max();
    }
    return device->getDriverHandle()->getNextModuleId();
}

ModuleImp::ModuleImp(Device *device, ModuleBuildLog *moduleBuildLog, ModuleType type)
    : device(device), translationUnit(std::make_unique<ModuleTranslationUnit>(device)),
      moduleBuildLog(moduleBuildLog), type(type) {
    this->moduleId = acquireModuleId(device);
    this->metadataGeneration = std::make_unique<NEO::MetadataGeneration>();
    this->isaAllocationPageSize = getIsaAllocationPageSize();
}

ModuleImp::~ModuleImp() {
    for (auto &kernel : this->printfKernelContainer) {
        if (kernel.get() != nullptr) {
            destroyPrintfKernel(kernel->toHandle());
        }
    }
    this->kernelImmData.clear();
    if (this->sharedIsaAllocation) {
        auto neoDevice = this->device->getNEODevice();
        neoDevice->getIsaPoolAllocator().freeSharedIsaAllocation(this->sharedIsaAllocation.release());
    }
    if (this->kernelsIsaParentRegion) {
        DEBUG_BREAK_IF(this->device->getNEODevice()->getMemoryManager() == nullptr);
        this->device->getNEODevice()->getMemoryManager()->freeGraphicsMemory(this->kernelsIsaParentRegion);
    }
}

NEO::Zebin::Debug::Segments ModuleImp::getZebinSegments() {
    std::vector<NEO::Zebin::Debug::Segments::KernelNameIsaTupleT> kernels;
    for (const auto &data : kernelImmData) {
        NEO::Zebin::Debug::Segments::Segment segment = {data->getIsaGraphicsAllocation()->getGpuAddress(), data->getIsaGraphicsAllocation()->getUnderlyingBufferSize()};
        if (data->getIsaParentAllocation()) {
            segment.address += data->getIsaOffsetInParentAllocation();
            segment.size = data->getIsaSubAllocationSize();
        }
        kernels.emplace_back(data->getDescriptor().kernelMetadata.kernelName, segment);
    }

    std::span<const uint8_t> strings = {reinterpret_cast<const uint8_t *>(translationUnit->programInfo.globalStrings.initData),
                                        translationUnit->programInfo.globalStrings.size};
    return NEO::Zebin::Debug::Segments(translationUnit->globalVarBuffer.get(), translationUnit->globalConstBuffer.get(), strings, kernels);
}

void ModuleImp::populateZebinExtendedArgsMetadata() {
    auto refBin = reinterpretSpan<const uint8_t>(translationUnit->unpackedDeviceBinary.get(), translationUnit->unpackedDeviceBinarySize);
    this->metadataGeneration->callPopulateZebinExtendedArgsMetadataOnce(refBin, this->translationUnit->programInfo.kernelMiscInfoPos, this->translationUnit->programInfo.kernelInfos);
}

void ModuleImp::generateDefaultExtendedArgsMetadata() {
    this->metadataGeneration->callGenerateDefaultExtendedArgsMetadataOnce(this->translationUnit->programInfo.kernelInfos);
}

ze_result_t ModuleImp::initialize(const ze_module_desc_t *desc, NEO::Device *neoDevice) {
    bool linkageSuccessful = true;
    ze_result_t result = this->initializeTranslationUnit(desc, neoDevice);

    this->updateBuildLog(neoDevice);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    if (this->shouldBuildBeFailed(neoDevice)) {
        return ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    }
    if (result = this->initializeKernelImmutableData(); result != ZE_RESULT_SUCCESS) {
        return result;
    }

    this->hasDeviceBinary = this->translationUnit->unpackedDeviceBinary != nullptr;

    StackVec<NEO::GraphicsAllocation *, 32> moduleAllocs = getModuleAllocations();
    if (!moduleAllocs.empty()) {
        auto minGpuAddressAlloc = std::min_element(moduleAllocs.begin(), moduleAllocs.end(), [](const auto &alloc1, const auto &alloc2) { return alloc1->getGpuAddress() < alloc2->getGpuAddress(); });
        moduleLoadAddress = (*minGpuAddressAlloc)->getGpuAddress();
    }

    registerElfInDebuggerL0();

    checkIfPrivateMemoryPerDispatchIsNeeded();

    linkageSuccessful = this->linkBinary();

    linkageSuccessful &= populateHostGlobalSymbolsMap(this->translationUnit->programInfo.globalsDeviceToHostNameMap);
    this->updateBuildLog(neoDevice);

    linkageSuccessful &= linkInternalRequiredLibsModule();

    if ((this->isFullyLinked && this->type == ModuleType::user) ||
        ((this->sharedIsaAllocation || this->kernelsIsaParentRegion) && this->type == ModuleType::builtin)) {
        this->transferIsaSegmentsToAllocation(neoDevice, nullptr);

        if (device->getL0Debugger()) {
            auto allocs = getModuleAllocations();
            device->getL0Debugger()->notifyModuleLoadAllocations(device->getNEODevice(), allocs);
            notifyModuleCreate();
        }

        if (!device->getNEODevice()->getDefaultEngine().commandStreamReceiver->isHardwareMode()) [[unlikely]] {
            this->dumpKernelInfoToAubComments();
        }
    }
    if (linkageSuccessful == false) {
        result = ZE_RESULT_ERROR_MODULE_LINK_FAILURE;
    }
    return result;
}

void ModuleImp::transferIsaSegmentsToAllocation(NEO::Device *neoDevice, const NEO::Linker::PatchableSegments *isaSegmentsForPatching) {
    const auto &productHelper = neoDevice->getProductHelper();
    auto &rootDeviceEnvironment = neoDevice->getRootDeviceEnvironment();

    if ((this->sharedIsaAllocation || this->kernelsIsaParentRegion) && this->kernelImmData.size()) {
        if (this->kernelImmData[0]->isIsaCopiedToAllocation()) {
            return;
        }

        NEO::GraphicsAllocation *moduleAllocation = nullptr;
        size_t moduleOffset = 0;
        size_t isaBufferSize = 0;
        std::optional<std::unique_lock<std::mutex>> lock;

        if (this->sharedIsaAllocation) {
            moduleAllocation = this->sharedIsaAllocation->getGraphicsAllocation();
            moduleOffset = this->sharedIsaAllocation->getOffset();
            isaBufferSize = this->sharedIsaAllocation->getSize();
            lock = this->sharedIsaAllocation->obtainSharedAllocationLock();
        } else {
            moduleAllocation = this->kernelsIsaParentRegion;
            moduleOffset = 0;
            isaBufferSize = this->kernelsIsaParentRegion->getUnderlyingBufferSize();
        }

        DEBUG_BREAK_IF(isaBufferSize == 0);
        auto isaBuffer = std::vector<std::byte>(isaBufferSize);

        for (auto &data : this->kernelImmData) {
            DEBUG_BREAK_IF(data->isIsaCopiedToAllocation());
            data->getIsaGraphicsAllocation()->setAubWritable(true, std::numeric_limits<uint32_t>::max());
            data->getIsaGraphicsAllocation()->setTbxWritable(true, std::numeric_limits<uint32_t>::max());

            auto [kernelHeapPtr, kernelHeapSize] = this->getKernelHeapPointerAndSize(data, isaSegmentsForPatching);
            auto isaOffset = data->getIsaOffsetInParentAllocation() - moduleOffset;
            memcpy_s(isaBuffer.data() + isaOffset, isaBufferSize - isaOffset, kernelHeapPtr, kernelHeapSize);
        }
        NEO::MemoryTransferHelper::transferMemoryToAllocation(productHelper.isBlitCopyRequiredForLocalMemory(rootDeviceEnvironment, *moduleAllocation),
                                                              *neoDevice,
                                                              moduleAllocation,
                                                              moduleOffset,
                                                              isaBuffer.data(),
                                                              isaBuffer.size());

        if (neoDevice->getDefaultEngine().commandStreamReceiver->getType() != NEO::CommandStreamReceiverType::hardware) {
            neoDevice->getDefaultEngine().commandStreamReceiver->writeMemory(*moduleAllocation);
        }

        for (auto &data : kernelImmData) {
            data->setIsaCopiedToAllocation();
        }
    } else {
        for (auto &data : kernelImmData) {
            if (nullptr == data->getIsaGraphicsAllocation() || data->isIsaCopiedToAllocation()) {
                continue;
            }
            data->getIsaGraphicsAllocation()->setAubWritable(true, std::numeric_limits<uint32_t>::max());
            data->getIsaGraphicsAllocation()->setTbxWritable(true, std::numeric_limits<uint32_t>::max());

            auto [kernelHeapPtr, kernelHeapSize] = this->getKernelHeapPointerAndSize(data, isaSegmentsForPatching);
            NEO::MemoryTransferHelper::transferMemoryToAllocation(productHelper.isBlitCopyRequiredForLocalMemory(rootDeviceEnvironment, *data->getIsaGraphicsAllocation()),
                                                                  *neoDevice,
                                                                  data->getIsaGraphicsAllocation(),
                                                                  0u,
                                                                  kernelHeapPtr,
                                                                  kernelHeapSize);
            data->setIsaCopiedToAllocation();
        }
    }
}

std::pair<const void *, size_t> ModuleImp::getKernelHeapPointerAndSize(const std::unique_ptr<KernelImmutableData> &kernelImmData,
                                                                       const NEO::Linker::PatchableSegments *isaSegmentsForPatching) {
    if (isaSegmentsForPatching) {
        auto &segments = *isaSegmentsForPatching;
        auto segmentId = &kernelImmData - &this->kernelImmData[0];
        return {segments[segmentId].hostPointer, segments[segmentId].segmentSize};
    } else {
        return {kernelImmData->getKernelInfo()->heapInfo.pKernelHeap,
                static_cast<size_t>(kernelImmData->getKernelInfo()->heapInfo.kernelHeapSize)};
    }
}

ze_result_t ModuleImp::buildFromSpirVProgramExt(const ze_module_desc_t *desc, const ze_module_program_exp_desc_t *moduleProgExt) {
    std::string buildOptions;
    std::string internalBuildOptions;
    this->builtFromSpirv = true;
    std::vector<const char *> inputSpirVs;
    std::vector<uint32_t> inputModuleSizes;
    std::vector<const ze_module_constants_t *> specConstants;
    const ze_module_constants_t *firstSpecConstants = nullptr;
    std::vector<const char *> inputLlvmBcs;
    std::vector<uint32_t> inputLlvmBcSizes;
    this->createBuildOptions(desc->pBuildFlags, buildOptions, internalBuildOptions);
    this->isLlvmBitcode = NEO::CompilerOptions::contains(buildOptions, NEO::CompilerOptions::createLibrary);

    inputSpirVs.reserve(moduleProgExt->count);
    inputModuleSizes.reserve(moduleProgExt->count);
    for (uint32_t i = 0; i < static_cast<uint32_t>(moduleProgExt->count); i++) {
        std::string tmpBuildOptions;
        std::string tmpInternalBuildOptions;
        inputSpirVs.push_back(reinterpret_cast<const char *>(moduleProgExt->pInputModules[i]));
        uint32_t inputSize = static_cast<uint32_t>(moduleProgExt->inputSizes[i]);
        inputModuleSizes.push_back(inputSize);
        if (moduleProgExt->pConstants) {
            specConstants.push_back(moduleProgExt->pConstants[i]);
            if (i == 0) {
                firstSpecConstants = specConstants[0];
            }
        }
        if (moduleProgExt->pBuildFlags) {
            this->createBuildOptions(moduleProgExt->pBuildFlags[i], tmpBuildOptions, tmpInternalBuildOptions);
            NEO::CompilerOptions::concatenateAppend(buildOptions, tmpBuildOptions);
            NEO::CompilerOptions::concatenateAppend(internalBuildOptions, tmpInternalBuildOptions);
        }
    }
    auto llvmProgExt = L0::PNextRange(desc->pNext).get<ze_module_program_llvmbc_exp_desc_t>(ZE_STRUCTURE_TYPE_MODULE_PROGRAM_LLVMBC_EXT_DESC);
    if (llvmProgExt) {
        for (uint32_t i = 0; i < static_cast<uint32_t>(llvmProgExt->count); i++) {
            inputLlvmBcs.push_back(reinterpret_cast<const char *>(llvmProgExt->pInputModules[i]));
            uint32_t inputSize = static_cast<uint32_t>(llvmProgExt->inputSizes[i]);
            inputLlvmBcSizes.push_back(inputSize);
        }
    }
    if (type == ModuleType::user && isDivergentBarrierHandlingRequired(*this->device->getNEODevice())) {
        NEO::CompilerOptions::concatenateAppend(internalBuildOptions, NEO::CompilerOptions::enableDivergentBarriers);
    }
    // LEO link: apply the OpenCL-C contract options carried on the module desc.
    auto oclExtensionsExt = L0::PNextRange(desc->pNext).get<ze_module_ocl_extensions_exp_desc_t>(ZE_STRUCTURE_TYPE_MODULE_OCL_EXTENSIONS_EXT_DESC);
    if (oclExtensionsExt != nullptr && oclExtensionsExt->pInternalBuildOptions != nullptr) {
        NEO::CompilerOptions::concatenateAppend(internalBuildOptions, oclExtensionsExt->pInternalBuildOptions);
    }
    // precompiled is left at its default false here: every dispatch below recompiles from IR.
    if (inputLlvmBcs.size() > 0) {
        // internal path for linking with llvm bcs
        return this->translationUnit->staticLinkSpirVAndLlvmBc(std::move(inputSpirVs),
                                                               std::move(inputModuleSizes),
                                                               buildOptions.c_str(),
                                                               internalBuildOptions.c_str(),
                                                               std::move(specConstants),
                                                               std::move(inputLlvmBcs),
                                                               std::move(inputLlvmBcSizes));
    } else if (inputSpirVs.size() > 1 || this->isLlvmBitcode) {
        return this->translationUnit->staticLinkSpirV(std::move(inputSpirVs),
                                                      std::move(inputModuleSizes),
                                                      buildOptions.c_str(),
                                                      internalBuildOptions.c_str(),
                                                      std::move(specConstants));
    } else {
        // If the user passed in only 1 SPIRV, then fallback to standard build
        return this->translationUnit->buildFromSpirV(reinterpret_cast<const char *>(moduleProgExt->pInputModules[0]),
                                                     inputModuleSizes[0],
                                                     buildOptions.c_str(),
                                                     internalBuildOptions.c_str(),
                                                     firstSpecConstants);
    }
}

inline ze_result_t ModuleImp::initializeTranslationUnit(const ze_module_desc_t *desc, NEO::Device *neoDevice) {
    std::string buildOptions;
    std::string internalBuildOptions;

    auto extensions = L0::PNextRange(desc->pNext);
    auto moduleProgExt = extensions.get<ze_module_program_exp_desc_t>(ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC);
    auto headersProgExt = extensions.get<ze_module_program_headers_exp_desc_t>(ZE_STRUCTURE_TYPE_MODULE_PROGRAM_HEADERS_EXT_DESC);
    auto oclExtensionsExt = extensions.get<ze_module_ocl_extensions_exp_desc_t>(ZE_STRUCTURE_TYPE_MODULE_OCL_EXTENSIONS_EXT_DESC);
    if (false == areModuleDescExtensionsSupported(desc)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    const char *oclExtensionsInternalOptions = (oclExtensionsExt != nullptr) ? oclExtensionsExt->pInternalBuildOptions : nullptr;
    if (moduleProgExt && (desc->format == ZE_MODULE_FORMAT_IL_SPIRV)) {
        return this->buildFromSpirVProgramExt(desc, moduleProgExt);
    } else {
        std::string buildFlagsInput{desc->pBuildFlags != nullptr ? desc->pBuildFlags : ""};
        if (!this->verifyBuildOptions(buildFlagsInput)) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }

        this->translationUnit->shouldSuppressRebuildWarning = NEO::CompilerOptions::extract(NEO::CompilerOptions::noRecompiledFromIr, buildFlagsInput);
        this->translationUnit->isBuiltIn = this->type == ModuleType::builtin ? true : false;
        this->createBuildOptions(buildFlagsInput.c_str(), buildOptions, internalBuildOptions);

        if (type == ModuleType::user) {
            if (NEO::debugManager.flags.InjectInternalBuildOptions.get() != "unk") {
                NEO::CompilerOptions::concatenateAppend(internalBuildOptions, NEO::debugManager.flags.InjectInternalBuildOptions.get());
            }

            if (NEO::debugManager.flags.InjectApiBuildOptions.get() != "unk") {
                NEO::CompilerOptions::concatenateAppend(buildOptions, NEO::debugManager.flags.InjectApiBuildOptions.get());
            }

            if (isDivergentBarrierHandlingRequired(*neoDevice)) {
                NEO::CompilerOptions::concatenateAppend(internalBuildOptions, NEO::CompilerOptions::enableDivergentBarriers);
            }
        }

        if (desc->format == ZE_MODULE_FORMAT_NATIVE) {
            if (hasSpecConstants(desc->pConstants)) {
                this->translationUnit->updateBuildLog(std::string(specConstantsForNativeModuleError));
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
            // Assume Symbol Generation Given Prebuilt Binary
            this->isFunctionSymbolExportEnabled = true;
            this->isGlobalSymbolExportEnabled = true;
            this->precompiled = true;
            return this->translationUnit->createFromNativeBinary(reinterpret_cast<const char *>(desc->pInputModule), desc->inputSize, internalBuildOptions.c_str());
        } else if (desc->format == ZE_MODULE_FORMAT_IL_SPIRV) {
            this->builtFromSpirv = true;
            if (oclExtensionsInternalOptions != nullptr) {
                NEO::CompilerOptions::concatenateAppend(internalBuildOptions, oclExtensionsInternalOptions);
            }
            std::span<const uint8_t> il(reinterpret_cast<const uint8_t *>(desc->pInputModule), desc->inputSize);
            auto ilCodeType = NEO::isLlvmBitcode(il) ? IGC::CodeType::llvmBc : IGC::CodeType::spirV;
            return this->translationUnit->buildFromIntermediate(ilCodeType,
                                                                reinterpret_cast<const char *>(desc->pInputModule),
                                                                static_cast<uint32_t>(desc->inputSize),
                                                                buildOptions.c_str(),
                                                                internalBuildOptions.c_str(),
                                                                desc->pConstants);
        } else if (desc->format == ZE_MODULE_FORMAT_OCLC) {
            this->isLlvmBitcode = NEO::CompilerOptions::contains(buildOptions, NEO::CompilerOptions::createLibrary);
            if (headersProgExt) {
                auto inputHeaders = std::span<const char *>(headersProgExt->headerSources, headersProgExt->count);
                auto inputHeaderSizes = std::span<const size_t>(headersProgExt->headerSourceSizes, headersProgExt->count);
                auto inputHeaderNames = std::span<const char *>(headersProgExt->headerNames, headersProgExt->count);
                return this->translationUnit->buildFromSourceWithHeaders(desc->format,
                                                                         reinterpret_cast<const char *>(desc->pInputModule),
                                                                         static_cast<uint32_t>(desc->inputSize),
                                                                         buildOptions.c_str(),
                                                                         internalBuildOptions.c_str(),
                                                                         inputHeaders,
                                                                         inputHeaderSizes,
                                                                         inputHeaderNames);
            }
            return this->translationUnit->buildFromSource(desc->format,
                                                          reinterpret_cast<const char *>(desc->pInputModule),
                                                          static_cast<uint32_t>(desc->inputSize),
                                                          buildOptions.c_str(),
                                                          internalBuildOptions.c_str());
        } else if (desc->format == ZE_MODULE_FORMAT_PISA) {
            this->isFunctionSymbolExportEnabled = true;
            this->isGlobalSymbolExportEnabled = true;
            return this->translationUnit->buildFromIntermediate(NEO::pisaCodeType,
                                                                reinterpret_cast<const char *>(desc->pInputModule),
                                                                static_cast<uint32_t>(desc->inputSize),
                                                                buildOptions.c_str(),
                                                                internalBuildOptions.c_str(),
                                                                desc->pConstants);
        } else {
            return ZE_RESULT_ERROR_INVALID_ENUMERATION;
        }
    }
}

inline bool ModuleImp::shouldBuildBeFailed(NEO::Device *neoDevice) {
    auto &rootDeviceEnvironment = neoDevice->getRootDeviceEnvironment();
    auto containsBufferStatefulAccess = NEO::AddressingModeHelper::containsBufferStatefulAccess(translationUnit->programInfo.kernelInfos);
    auto isUserKernel = (type == ModuleType::user);
    auto isGeneratedByIgc = translationUnit->isGeneratedByIgc;
    return containsBufferStatefulAccess &&
           isUserKernel &&
           NEO::AddressingModeHelper::failBuildProgramWithBufferStatefulAccess(rootDeviceEnvironment) &&
           isGeneratedByIgc;
}

ze_result_t ModuleImp::initializeKernelImmutableData() {
    if (size_t kernelsCount = this->translationUnit->programInfo.kernelInfos.size(); kernelsCount > 0lu) {
        ze_result_t result;
        if (result = this->allocateKernelImmutableData(kernelsCount); result != ZE_RESULT_SUCCESS) {
            return result;
        }
        for (size_t i = 0lu; i < kernelsCount; i++) {
            result = kernelImmData[i]->initialize(this->translationUnit->programInfo.kernelInfos[i],
                                                  device,
                                                  this->translationUnit->globalConstBuffer.get(),
                                                  this->translationUnit->globalVarBuffer.get());
            if (result != ZE_RESULT_SUCCESS) {
                kernelImmData[i].reset();
                return result;
            }
        }
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t ModuleImp::allocateKernelImmutableData(size_t kernelsCount) {
    if (this->kernelImmData.size() == kernelsCount) {
        return ZE_RESULT_SUCCESS;
    }

    this->kernelImmData.reserve(kernelsCount);
    for (size_t i = 0lu; i < kernelsCount; i++) {
        this->kernelImmData.emplace_back(new KernelImmutableData(this->device));
        this->kernelImmData.back()->setKernelOrdinal(static_cast<uint32_t>(i));
    }
    return this->setIsaGraphicsAllocations();
}

ze_result_t ModuleImp::setIsaGraphicsAllocations() {
    size_t kernelsCount = this->kernelImmData.size();

    auto kernelsChunks = std::vector<std::pair<size_t, size_t>>(kernelsCount);
    size_t kernelsIsaTotalSize = 0lu;
    for (auto i = 0lu; i < kernelsCount; i++) {
        auto kernelInfo = this->translationUnit->programInfo.kernelInfos[i];
        DEBUG_BREAK_IF(kernelInfo->heapInfo.kernelHeapSize == 0lu);
        DEBUG_BREAK_IF(!kernelInfo->heapInfo.pKernelHeap);
        auto chunkOffset = kernelsIsaTotalSize;
        auto chunkSize = NEO::KernelHelper::computeKernelIsaAllocationAlignedSizeWithPadding(*this->device->getNEODevice(), kernelInfo->heapInfo.kernelHeapSize, ((i + 1) == kernelsCount));
        kernelsIsaTotalSize += chunkSize;
        kernelsChunks[i] = {chunkOffset, chunkSize};
    }

    bool debuggerDisabled = (this->device->getL0Debugger() == nullptr);
    if (debuggerDisabled && kernelsIsaTotalSize <= isaAllocationPageSize) {
        auto neoDevice = this->device->getNEODevice();
        auto &isaAllocator = neoDevice->getIsaPoolAllocator();
        auto crossModuleAllocation = isaAllocator.requestGraphicsAllocationForIsa(this->type == ModuleType::builtin, kernelsIsaTotalSize);
        if (crossModuleAllocation == nullptr) {
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        this->sharedIsaAllocation.reset(crossModuleAllocation);
        for (auto i = 0lu; i < kernelsCount; i++) {
            auto [isaOffset, isaSize] = kernelsChunks[i];
            this->kernelImmData[i]->setIsaParentAllocation(this->sharedIsaAllocation->getGraphicsAllocation());
            this->kernelImmData[i]->setIsaSubAllocationOffset(this->sharedIsaAllocation->getOffset() + isaOffset);
            this->kernelImmData[i]->setIsaSubAllocationSize(isaSize);
        }
    } else if (debuggerDisabled) {
        if (auto allocation = this->allocateKernelsIsaMemory(kernelsIsaTotalSize); allocation == nullptr) {
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        } else {
            this->kernelsIsaParentRegion = allocation;
        }

        for (auto i = 0lu; i < kernelsCount; i++) {
            auto [isaOffset, isaSize] = kernelsChunks[i];
            this->kernelImmData[i]->setIsaParentAllocation(this->kernelsIsaParentRegion);
            this->kernelImmData[i]->setIsaSubAllocationOffset(isaOffset);
            this->kernelImmData[i]->setIsaSubAllocationSize(isaSize);
        }
    } else {
        for (auto i = 0lu; i < kernelsCount; i++) {
            auto kernelInfo = this->translationUnit->programInfo.kernelInfos[i];
            if (auto allocation = this->allocateKernelsIsaMemory(kernelInfo->heapInfo.kernelHeapSize); allocation == nullptr) {
                return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
            } else {
                this->kernelImmData[i]->setIsaPerKernelAllocation(allocation);
            }
        }
    }
    return ZE_RESULT_SUCCESS;
}

NEO::GraphicsAllocation *ModuleImp::allocateKernelsIsaMemory(size_t size) {
    auto allocType = (this->type == ModuleType::builtin ? NEO::AllocationType::kernelIsaInternal : NEO::AllocationType::kernelIsa);
    auto neoDevice = this->device->getNEODevice();

    NEO::AllocationProperties properties{neoDevice->getRootDeviceIndex(), size, allocType, neoDevice->getDeviceBitfield()};

    if (NEO::debugManager.flags.AlignLocalMemoryVaTo2MB.get() == 1) {
        properties.alignment = MemoryConstants::pageSize2M;
    }

    return neoDevice->getMemoryManager()->allocateGraphicsMemoryWithProperties(properties);
}

void ModuleImp::createDebugZebin() {
    if (translationUnit->debugData) {
        return;
    }
    auto refBin = reinterpretSpan<const uint8_t>(translationUnit->unpackedDeviceBinary.get(), translationUnit->unpackedDeviceBinarySize);
    auto segments = getZebinSegments();
    auto debugZebin = NEO::Zebin::Debug::createDebugZebin(refBin, segments);

    translationUnit->debugDataSize = debugZebin.size();
    translationUnit->debugData.reset(new char[translationUnit->debugDataSize]);
    memcpy_s(translationUnit->debugData.get(), translationUnit->debugDataSize,
             debugZebin.data(), debugZebin.size());
}

const KernelImmutableData *ModuleImp::getKernelImmutableData(const char *kernelName) const {
    for (auto &data : kernelImmData) {
        if (data->getDescriptor().kernelMetadata.kernelName.compare(kernelName) == 0) {
            return data.get();
        }
    }
    return nullptr;
}

uint32_t ModuleImp::getMaxGroupSize(const NEO::KernelDescriptor &kernelDescriptor) const {
    return this->device->getGfxCoreHelper().calculateMaxWorkGroupSize(kernelDescriptor, static_cast<uint32_t>(this->device->getDeviceInfo().maxWorkGroupSize), device->getNEODevice()->getRootDeviceEnvironment());
}

void ModuleImp::createBuildOptions(const char *pBuildFlags, std::string &apiOptions, std::string &internalBuildOptions) {
    if (pBuildFlags != nullptr) {
        std::string buildFlags(pBuildFlags);

        apiOptions = pBuildFlags;
        NEO::CompilerOptions::applyAdditionalApiOptions(apiOptions);

        moveBuildOption(apiOptions, apiOptions, NEO::CompilerOptions::optDisable, BuildOptions::optDisable);
        moveBuildOption(internalBuildOptions, apiOptions, NEO::CompilerOptions::greaterThan4gbBuffersRequired, BuildOptions::greaterThan4GbRequired);
        moveBuildOption(internalBuildOptions, apiOptions, NEO::CompilerOptions::largeGrf, BuildOptions::optLargeRegisterFile);
        moveBuildOption(internalBuildOptions, apiOptions, NEO::CompilerOptions::autoGrf, BuildOptions::optAutoGrf);

        NEO::CompilerOptions::applyAdditionalInternalOptions(internalBuildOptions);

        moveOptLevelOption(apiOptions, apiOptions);
        moveProfileFlagsOption(apiOptions, apiOptions);
        moveBuildOption(apiOptions, apiOptions, BuildOptions::enableLibraryCompile, BuildOptions::enableLibraryCompileAlias);
        this->isFunctionSymbolExportEnabled = moveBuildOption(apiOptions, apiOptions, BuildOptions::enableLibraryCompile, BuildOptions::enableLibraryCompile);
        this->isGlobalSymbolExportEnabled = moveBuildOption(apiOptions, apiOptions, BuildOptions::enableGlobalVariableSymbols, BuildOptions::enableGlobalVariableSymbols);

        if (NEO::debugManager.flags.EnvOneapiPvcSendWarWa.get() == false) {
            NEO::CompilerOptions::concatenateAppend(internalBuildOptions, NEO::CompilerOptions::optDisableSendWarWa);
        }
    }
    if (NEO::ApiSpecificConfig::getBindlessMode(*device->getNEODevice())) {
        NEO::CompilerOptions::concatenateAppend(internalBuildOptions, NEO::CompilerOptions::bindlessMode.str());
    }
}

bool ModuleImp::moveOptLevelOption(std::string &dstOptionsSet, std::string &srcOptionSet) {
    const char optDelim = ' ';
    const char valDelim = '=';

    auto optInSrcPos = srcOptionSet.find(BuildOptions::optLevel.begin());
    if (std::string::npos == optInSrcPos) {
        return false;
    }

    std::string dstOptionStr(NEO::CompilerOptions::optLevel);
    auto valInSrcPos = srcOptionSet.find(valDelim, optInSrcPos);
    auto optInSrcEndPos = srcOptionSet.find(optDelim, optInSrcPos);
    if (std::string::npos == valInSrcPos) {
        return false;
    }
    dstOptionStr += srcOptionSet.substr(valInSrcPos + 1, (optInSrcEndPos - (valInSrcPos + 1)));
    srcOptionSet.erase(optInSrcPos, (optInSrcEndPos + 1 - optInSrcPos));
    NEO::CompilerOptions::concatenateAppend(dstOptionsSet, dstOptionStr);
    return true;
}

bool ModuleImp::moveProfileFlagsOption(std::string &dstOptionsSet, std::string &srcOptionSet) {
    const char optDelim = ' ';

    auto optInSrcPos = srcOptionSet.find(BuildOptions::profileFlags.begin());
    if (std::string::npos == optInSrcPos) {
        return false;
    }

    std::string dstOptionStr(BuildOptions::profileFlags);
    auto valInSrcPos = srcOptionSet.find(optDelim, optInSrcPos);
    auto optInSrcEndPos = srcOptionSet.find(optDelim, valInSrcPos + 1);
    if (std::string::npos == valInSrcPos) {
        return false;
    }
    std::string valStr = srcOptionSet.substr(valInSrcPos, (optInSrcEndPos - valInSrcPos));
    profileFlags = static_cast<uint32_t>(strtoul(valStr.c_str(), nullptr, 16));
    dstOptionStr += valStr;

    srcOptionSet.erase(optInSrcPos, (optInSrcEndPos + 1 - optInSrcPos));
    NEO::CompilerOptions::concatenateAppend(dstOptionsSet, dstOptionStr);
    return true;
}

void ModuleImp::updateBuildLog(NEO::Device *neoDevice) {
    if (this->moduleBuildLog) {
        moduleBuildLog->appendString(this->translationUnit->buildLog.c_str(), this->translationUnit->buildLog.size());
    }
}

ze_result_t ModuleImp::createKernel(const ze_kernel_desc_t *desc,
                                    ze_kernel_handle_t *kernelHandle) {
    ze_result_t res;
    const auto driverHandle = this->getDevice()->getDriverHandle();
    if (!isFullyLinked) {
        driverHandle->clearErrorDescription();
        return ZE_RESULT_ERROR_INVALID_MODULE_UNLINKED;
    }
    auto kernel = Kernel::create(this, desc, &res);

    if (res == ZE_RESULT_SUCCESS) {
        *kernelHandle = kernel->toHandle();
        if (kernel->getPrintfBufferAllocation() != nullptr) {
            this->printfKernelContainer.push_back(std::shared_ptr<Kernel>(kernel));
        }
    } else {
        driverHandle->clearErrorDescription();
    }

    return res;
}

std::weak_ptr<Kernel> ModuleImp::getPrintfKernelWeakPtr(ze_kernel_handle_t kernelHandle) const {
    std::lock_guard<std::mutex> lock(device->printfKernelMutex);
    Kernel *kernel = Kernel::fromHandle(kernelHandle);
    auto it = std::find_if(this->printfKernelContainer.begin(), this->printfKernelContainer.end(), [&kernel](const auto &kernelSharedPtr) { return kernelSharedPtr.get() == kernel; });
    if (it == this->printfKernelContainer.end()) {
        return std::weak_ptr<Kernel>{};
    } else {
        return std::weak_ptr<Kernel>{*it};
    }
}

ze_result_t ModuleImp::destroyPrintfKernel(ze_kernel_handle_t kernelHandle) {
    std::lock_guard<std::mutex> lock(device->printfKernelMutex);
    Kernel *kernel = Kernel::fromHandle(kernelHandle);
    auto it = std::find_if(this->printfKernelContainer.begin(), this->printfKernelContainer.end(), [&kernel](const auto &kernelSharedPtr) { return kernelSharedPtr.get() == kernel; });
    if (it == this->printfKernelContainer.end()) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    it->reset();
    return ZE_RESULT_SUCCESS;
}

ze_result_t ModuleImp::getIrBinary(size_t *pSize, uint8_t *pModuleIrBinary) {
    auto irBinary = this->translationUnit->irBinary.get();

    *pSize = this->translationUnit->irBinarySize;
    if (pModuleIrBinary != nullptr) {
        memcpy_s(pModuleIrBinary, this->translationUnit->irBinarySize, irBinary, this->translationUnit->irBinarySize);
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t ModuleImp::getNativeBinary(size_t *pSize, uint8_t *pModuleNativeBinary) {
    auto genBinary = this->translationUnit->packedDeviceBinary.get();

    *pSize = this->translationUnit->packedDeviceBinarySize;
    if (pModuleNativeBinary != nullptr) {
        memcpy_s(pModuleNativeBinary, this->translationUnit->packedDeviceBinarySize, genBinary, this->translationUnit->packedDeviceBinarySize);
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t ModuleImp::getDebugInfo(size_t *pDebugDataSize, uint8_t *pDebugData) {
    if (translationUnit == nullptr) {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }

    createDebugZebin();
    if (pDebugData != nullptr) {
        if (*pDebugDataSize < translationUnit->debugDataSize) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        memcpy_s(pDebugData, *pDebugDataSize, translationUnit->debugData.get(), translationUnit->debugDataSize);
    }
    *pDebugDataSize = translationUnit->debugDataSize;
    return ZE_RESULT_SUCCESS;
}

void ModuleImp::copyPatchedSegments(const NEO::Linker::PatchableSegments &isaSegmentsForPatching) {
    if (this->translationUnit->programInfo.linkerInput && this->translationUnit->programInfo.linkerInput->getTraits().requiresPatchingOfInstructionSegments) {
        auto neoDevice = this->device->getNEODevice();
        auto &rootDeviceEnvironment = neoDevice->getRootDeviceEnvironment();

        this->transferIsaSegmentsToAllocation(neoDevice, &isaSegmentsForPatching);

        for (auto &data : this->kernelImmData) {
            if (device->getL0Debugger()) {
                NEO::MemoryOperationsHandler *memoryOperationsIface = rootDeviceEnvironment.memoryOperationsInterface.get();
                auto allocation = data->getIsaGraphicsAllocation();
                if (memoryOperationsIface) {
                    memoryOperationsIface->makeResident(neoDevice, std::span<NEO::GraphicsAllocation *>(&allocation, 1), false, false);
                }
            }
        }
    }
}

bool ModuleImp::linkBinary() {
    using namespace NEO;
    auto linkerInput = this->translationUnit->programInfo.linkerInput.get();
    if (linkerInput == nullptr) {
        isFullyLinked = true;
        return true;
    }
    Linker linker(*linkerInput, type == ModuleType::user);
    Linker::SegmentInfo globals;
    Linker::SegmentInfo constants;
    Linker::SegmentInfo exportedFunctions;
    Linker::SegmentInfo strings;
    SharedPoolAllocation *globalsForPatching = translationUnit->globalVarBuffer.get();
    SharedPoolAllocation *constantsForPatching = translationUnit->globalConstBuffer.get();

    auto &compilerProductHelper = this->device->getNEODevice()->getCompilerProductHelper();
    bool useFullAddress = compilerProductHelper.isHeaplessModeEnabled(this->device->getHwInfo());

    if (globalsForPatching != nullptr) {
        globals.gpuAddress = static_cast<uintptr_t>(globalsForPatching->getGpuAddress());
        globals.segmentSize = globalsForPatching->getSize();
    }
    if (constantsForPatching != nullptr) {
        constants.gpuAddress = static_cast<uintptr_t>(constantsForPatching->getGpuAddress());
        constants.segmentSize = constantsForPatching->getSize();
    }
    if (translationUnit->programInfo.globalStrings.initData != nullptr) {
        strings.gpuAddress = reinterpret_cast<uintptr_t>(translationUnit->programInfo.globalStrings.initData);
        strings.segmentSize = translationUnit->programInfo.globalStrings.size;
    }
    if (linkerInput->getExportedFunctionsSegmentId() >= 0) {
        auto exportedFunctionHeapId = linkerInput->getExportedFunctionsSegmentId();
        this->exportedFunctionsSurface = this->kernelImmData[exportedFunctionHeapId]->getIsaGraphicsAllocation();
        auto offsetInParentAllocation = this->kernelImmData[exportedFunctionHeapId]->getIsaOffsetInParentAllocation();

        uintptr_t isaAddressToPatch = 0;
        if (useFullAddress) {
            isaAddressToPatch = static_cast<uintptr_t>(exportedFunctionsSurface->getGpuAddress() + offsetInParentAllocation);
        } else {
            isaAddressToPatch = static_cast<uintptr_t>(exportedFunctionsSurface->getGpuAddressToPatch() + offsetInParentAllocation);
        }

        exportedFunctions.gpuAddress = isaAddressToPatch;
        exportedFunctions.segmentSize = this->kernelImmData[exportedFunctionHeapId]->getIsaSize();
    }

    Linker::KernelDescriptorsT kernelDescriptors;

    if (linkerInput->getTraits().requiresPatchingOfInstructionSegments) {
        patchedIsaTempStorage.reserve(this->kernelImmData.size());
        kernelDescriptors.reserve(this->kernelImmData.size());
        for (size_t i = 0; i < kernelImmData.size(); i++) {
            auto kernelInfo = this->translationUnit->programInfo.kernelInfos.at(i);
            auto &kernHeapInfo = kernelInfo->heapInfo;
            const char *originalIsa = reinterpret_cast<const char *>(kernHeapInfo.pKernelHeap);
            patchedIsaTempStorage.emplace_back(originalIsa, originalIsa + kernHeapInfo.kernelHeapSize);
            uintptr_t isaAddressToPatch = 0;
            if (useFullAddress) {
                isaAddressToPatch = static_cast<uintptr_t>(kernelImmData.at(i)->getIsaGraphicsAllocation()->getGpuAddress() +
                                                           kernelImmData.at(i)->getIsaOffsetInParentAllocation());
            } else {
                isaAddressToPatch = static_cast<uintptr_t>(kernelImmData.at(i)->getIsaGraphicsAllocation()->getGpuAddressToPatch() +
                                                           kernelImmData.at(i)->getIsaOffsetInParentAllocation());
            }

            isaSegmentsForPatching.push_back(Linker::PatchableSegment{patchedIsaTempStorage.rbegin()->data(), isaAddressToPatch, kernHeapInfo.kernelHeapSize});
            kernelDescriptors.push_back(&kernelInfo->kernelDescriptor);
        }
    }

    auto linkStatus = linker.link(globals, constants, exportedFunctions, strings,
                                  globalsForPatching, constantsForPatching,
                                  isaSegmentsForPatching, unresolvedExternalsInfo, this->device->getNEODevice(),
                                  translationUnit->programInfo.globalConstants.initData,
                                  translationUnit->programInfo.globalConstants.size,
                                  translationUnit->programInfo.globalVariables.initData,
                                  translationUnit->programInfo.globalVariables.size,
                                  kernelDescriptors, translationUnit->programInfo.externalFunctions);
    this->symbols = linker.extractRelocatedSymbols();
    if (LinkingStatus::linkedFully != linkStatus) {
        if (moduleBuildLog) {
            std::vector<std::string> kernelNames;
            for (const auto &kernelInfo : this->translationUnit->programInfo.kernelInfos) {
                kernelNames.push_back("kernel : " + kernelInfo->kernelDescriptor.kernelMetadata.kernelName);
            }
            auto error = constructLinkerErrorMessage(unresolvedExternalsInfo, kernelNames);
            moduleBuildLog->appendString(error.c_str(), error.size());
        }
        isFullyLinked = false;
        return LinkingStatus::linkedPartially == linkStatus;
    } else {
        copyPatchedSegments(isaSegmentsForPatching);
    }

    DBG_LOG(PrintRelocations, NEO::constructRelocationsDebugMessage(this->symbols));
    isFullyLinked = true;
    for (auto kernelId = 0u; kernelId < kernelImmData.size(); kernelId++) {
        auto &kernImmData = kernelImmData[kernelId];

        kernImmData->getResidencyContainer().reserve(kernImmData->getResidencyContainer().size() +
                                                     ((this->exportedFunctionsSurface != nullptr) ? 1 : 0) + this->importedSymbolAllocations.size());

        if (nullptr != this->exportedFunctionsSurface) {
            kernImmData->getResidencyContainer().push_back(this->exportedFunctionsSurface);
        }
        kernImmData->getResidencyContainer().insert(kernImmData->getResidencyContainer().end(), this->importedSymbolAllocations.begin(),
                                                    this->importedSymbolAllocations.end());
    }
    return true;
}

ze_result_t ModuleImp::getFunctionPointer(const char *pFunctionName, void **pfnFunction) {
    const auto driverHandle = this->getDevice()->getDriverHandle();
    // Check if the function is in the exported symbol table
    auto symbolIt = symbols.find(pFunctionName);
    if ((symbolIt != symbols.end()) && (symbolIt->second.symbol.segment == NEO::SegmentType::instructions)) {
        *pfnFunction = reinterpret_cast<void *>(symbolIt->second.gpuAddress);
    }
    // If the Function Pointer is not in the exported symbol table, then this function might be a kernel.
    // Check if the function name matches a kernel and return the gpu address to that function
    if (*pfnFunction == nullptr) {
        auto kernelImmData = this->getKernelImmutableData(pFunctionName);
        if (kernelImmData != nullptr) {
            auto isaAllocation = kernelImmData->getIsaGraphicsAllocation();
            *pfnFunction = reinterpret_cast<void *>(isaAllocation->getGpuAddress() + kernelImmData->getIsaOffsetInParentAllocation());
            // Ensure that any kernel in this module which uses this kernel module function pointer has access to the memory.
            for (auto &data : this->getKernelImmutableDataVector()) {
                if (data.get() != kernelImmData && data.get()->getIsaOffsetInParentAllocation() == 0lu) {
                    data.get()->getResidencyContainer().insert(data.get()->getResidencyContainer().end(), isaAllocation);
                }
            }
        }
    }

    if (*pfnFunction == nullptr) {
        if (!this->isFunctionSymbolExportEnabled) {
            CREATE_DEBUG_STRING(str, "Function Pointers Not Supported Without Compiler flag %s\n", BuildOptions::enableLibraryCompile.str().c_str());
            driverHandle->setErrorDescription(std::string(str.get()));
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Function Pointers Not Supported Without Compiler flag %s\n", BuildOptions::enableLibraryCompile.str().c_str());
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        return ZE_RESULT_ERROR_INVALID_FUNCTION_NAME;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t ModuleImp::getGlobalPointer(const char *pGlobalName, size_t *pSize, void **pPtr) {
    uint64_t address;
    size_t size;
    const auto driverHandle = this->getDevice()->getDriverHandle();

    auto hostSymbolIt = hostGlobalSymbolsMap.find(pGlobalName);
    if (hostSymbolIt != hostGlobalSymbolsMap.end()) {
        address = hostSymbolIt->second.address;
        size = hostSymbolIt->second.size;
    } else {
        auto deviceSymbolIt = symbols.find(pGlobalName);
        if (deviceSymbolIt != symbols.end()) {
            if (deviceSymbolIt->second.symbol.segment == NEO::SegmentType::instructions) {
                driverHandle->clearErrorDescription();
                return ZE_RESULT_ERROR_INVALID_GLOBAL_NAME;
            }
        } else {
            if (!this->isGlobalSymbolExportEnabled) {
                CREATE_DEBUG_STRING(str, "Global Pointers Not Supported Without Compiler flag %s\n", BuildOptions::enableGlobalVariableSymbols.str().c_str());
                driverHandle->setErrorDescription(std::string(str.get()));
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Global Pointers Not Supported Without Compiler flag %s\n", BuildOptions::enableGlobalVariableSymbols.str().c_str());
                return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
            }
            driverHandle->clearErrorDescription();
            return ZE_RESULT_ERROR_INVALID_GLOBAL_NAME;
        }
        address = deviceSymbolIt->second.gpuAddress;
        size = deviceSymbolIt->second.symbol.size;
    }
    if (pPtr) {
        *pPtr = reinterpret_cast<void *>(address);
    }
    if (pSize) {
        *pSize = size;
    }
    return ZE_RESULT_SUCCESS;
}

Module *Module::create(Device *device, const ze_module_desc_t *desc,
                       ModuleBuildLog *moduleBuildLog, ModuleType type, ze_result_t *result) {
    Module *module = nullptr;
    if (ModulesPackage::isModulesPackageInput(desc)) {
        module = new ModulesPackage(device, moduleBuildLog, type);
    } else {
        module = new ModuleImp(device, moduleBuildLog, type);
    }

    *result = module->initialize(desc, device->getNEODevice());
    if (*result != ZE_RESULT_SUCCESS) {
        module->destroy();
        return nullptr;
    }

    return module;
}

ze_result_t Module::checkCompatibility(Device *device, const ze_module_desc_t *desc, ze_module_compatibility_properties_t *pCompatibilityProperties) {
    if (nullptr != pCompatibilityProperties->pNext) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    if (0u == desc->inputSize) {
        return ZE_RESULT_ERROR_INVALID_SIZE;
    }
    if ((nullptr != desc->pConstants) || (false == areModuleDescExtensionsSupported(desc))) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    if (false == isSupportedModuleFormat(desc->format)) {
        return ZE_RESULT_ERROR_INVALID_ENUMERATION;
    }

    std::vector<std::span<const uint8_t>> units;
    std::optional<ModulesPackageBinary> modulesPackage;
    L0::PNextRange extensions(desc->pNext);
    auto moduleProgramExt = extensions.get<ze_module_program_exp_desc_t>(ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC);
    if (nullptr != moduleProgramExt) {
        auto llvmBcProgramExt = extensions.get<ze_module_program_llvmbc_exp_desc_t>(ZE_STRUCTURE_TYPE_MODULE_PROGRAM_LLVMBC_EXT_DESC);
        if ((ZE_MODULE_FORMAT_IL_SPIRV == desc->format) && (nullptr != llvmBcProgramExt)) {
            for (uint32_t i = 0; i < llvmBcProgramExt->count; ++i) {
                if (false == NEO::isLlvmBitcode(std::span<const uint8_t>(llvmBcProgramExt->pInputModules[i], llvmBcProgramExt->inputSizes[i]))) {
                    return ZE_RESULT_ERROR_INVALID_NATIVE_BINARY;
                }
            }
        }
        for (uint32_t i = 0; i < moduleProgramExt->count; ++i) {
            units.emplace_back(moduleProgramExt->pInputModules[i], moduleProgramExt->inputSizes[i]);
        }
    } else if (ModulesPackage::isModulesPackageInput(desc)) {
        std::string decodeErrors;
        std::string decodeWarnings;
        modulesPackage = ModulesPackageBinary::decode(std::span(desc->pInputModule, desc->inputSize), decodeErrors, decodeWarnings);
        if (false == modulesPackage.has_value()) {
            return ZE_RESULT_ERROR_INVALID_NATIVE_BINARY;
        }
        for (const auto &packageUnit : modulesPackage->units) {
            units.push_back(packageUnit.data);
        }
    } else {
        units.emplace_back(desc->pInputModule, desc->inputSize);
    }

    bool isModuleCompatible = true;
    for (const auto &unit : units) {
        bool isUnitCompatible = false;
        auto result = checkModuleUnitCompatibility(*device, desc->format, unit, isUnitCompatible);
        if (ZE_RESULT_SUCCESS != result) {
            return result;
        }
        isModuleCompatible &= isUnitCompatible;
    }
    pCompatibilityProperties->result = isModuleCompatible ? ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE : ZE_MODULE_COMPATIBILITY_RESULT_INCOMPATIBLE;
    return ZE_RESULT_SUCCESS;
}

ze_result_t ModuleImp::getKernelNames(uint32_t *pCount, const char **pNames) {
    auto &kernelImmData = this->getKernelImmutableDataVector();
    if (*pCount == 0) {
        *pCount = static_cast<uint32_t>(kernelImmData.size());
        return ZE_RESULT_SUCCESS;
    }

    if (*pCount > static_cast<uint32_t>(kernelImmData.size())) {
        *pCount = static_cast<uint32_t>(kernelImmData.size());
    }

    uint32_t outCount = 0;
    for (auto &kernelImmData : kernelImmData) {
        *(pNames + outCount) = kernelImmData->getDescriptor().kernelMetadata.kernelName.c_str();
        outCount++;
        if (outCount == *pCount) {
            break;
        }
    }

    return ZE_RESULT_SUCCESS;
}

void ModuleImp::checkIfPrivateMemoryPerDispatchIsNeeded() {
    size_t modulePrivateMemorySize = 0;
    auto neoDevice = this->device->getNEODevice();
    for (auto &data : this->kernelImmData) {
        if (0 == data->getDescriptor().kernelAttributes.perHwThreadPrivateMemorySize) {
            continue;
        }
        auto kernelPrivateMemorySize = NEO::KernelHelper::getPrivateSurfaceSize(data->getDescriptor().kernelAttributes.perHwThreadPrivateMemorySize,
                                                                                neoDevice->getDeviceInfo().computeUnitsUsedForScratch);
        modulePrivateMemorySize += kernelPrivateMemorySize;
    }

    this->allocatePrivateMemoryPerDispatch = false;
    if (modulePrivateMemorySize > 0U) {
        auto deviceBitfield = neoDevice->getDeviceBitfield();
        auto globalMemorySize = neoDevice->getRootDevice()->getGlobalMemorySize(static_cast<uint32_t>(deviceBitfield.to_ulong()));
        auto numSubDevices = deviceBitfield.count();
        this->allocatePrivateMemoryPerDispatch = modulePrivateMemorySize * numSubDevices > globalMemorySize;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Private Memory Per Dispatch %d for modulePrivateMemorySize %zu subDevices %zu globalMemorySize %" PRIu64 "\n",
                     this->allocatePrivateMemoryPerDispatch, modulePrivateMemorySize, numSubDevices, globalMemorySize);
    }
}

bool ModuleImp::linkInternalRequiredLibsModule() {
    if (translationUnit->programInfo.requiredLibs.empty()) {
        return true;
    }

    auto hModules = StackVec<ze_module_handle_t, 4>{this->toHandle()};
    for (const auto &libName : translationUnit->programInfo.requiredLibs) {
        auto libModule = this->device->getRequiredLibModule(libName, moduleBuildLog);
        if (nullptr == libModule) {
            this->isFullyLinked = false;
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Linking required_libs failed: dependency (%s) unavailable\n", libName.c_str());
            return false;
        }
        hModules.push_back(libModule->toHandle());
    }
    ze_module_build_log_handle_t hLinkLog = {};
    DEBUG_BREAK_IF(hModules.size() > std::numeric_limits<uint32_t>::max());
    auto ret = performDynamicLink(static_cast<uint32_t>(hModules.size()), hModules.data(), moduleBuildLog ? &hLinkLog : nullptr);
    if (hLinkLog) {
        UNRECOVERABLE_IF(nullptr == this->moduleBuildLog);
        auto linkLogInternal = ModuleBuildLog::fromHandle(hLinkLog);
        append(*this->moduleBuildLog, *linkLogInternal);
        linkLogInternal->destroy();
    }

    if (ret != ZE_RESULT_SUCCESS) {
        this->isFullyLinked = false;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Linking required_libs failed\n");
        return false;
    }
    return true;
}

ze_result_t ModuleImp::getProperties(ze_module_properties_t *pModuleProperties) {
    auto igcaTargetProperties = getIgcaTargetProperties(pModuleProperties);
    if ((nullptr != igcaTargetProperties) && (false == Device::isIgcaTargetPropertiesEnabled())) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    pModuleProperties->flags = 0;

    if (!unresolvedExternalsInfo.empty()) {
        pModuleProperties->flags |= ZE_MODULE_PROPERTY_FLAG_IMPORTS;
    }

    if (nullptr != igcaTargetProperties) {
        igcaTargetProperties->target = this->translationUnit->igcaTarget.target;
        igcaTargetProperties->featureSets = this->translationUnit->igcaTarget.featureSets;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t ModuleImp::inspectLinkage(
    ze_linkage_inspection_ext_desc_t *pInspectDesc,
    uint32_t numModules,
    ze_module_handle_t *phModules,
    ze_module_build_log_handle_t *phLog) {
    for (uint32_t i = 0; i < numModules; ++i) {
        if (L0::Module::fromHandle(phModules[i])->isModulesPackage()) {
            return static_cast<L0::ModulesPackage *>(phModules[i])->inspectLinkage(pInspectDesc, numModules, phModules, phLog);
        }
    }

    ModuleBuildLog *moduleLinkageLog = nullptr;
    moduleLinkageLog = ModuleBuildLog::create();
    *phLog = moduleLinkageLog->toHandle();

    for (auto i = 0u; i < numModules; i++) {
        auto moduleId = static_cast<ModuleImp *>(Module::fromHandle(phModules[i]));

        std::vector<std::string> unresolvedSymbolLogMessages;
        std::vector<std::string> resolvedSymbolLogMessages;
        std::vector<std::string> exportedSymbolLogMessages;
        std::stringstream logMessage;

        // Add All Reported Symbols as Exported Symbols
        for (auto const &symbolIt : moduleId->symbols) {
            logMessage.clear();
            logMessage << "Module <" << moduleId << ">: "
                       << " Exported Symbol <" << symbolIt.first << ">"
                       << "\n";
            exportedSymbolLogMessages.push_back(logMessage.str());
        }
        for (const auto &unresolvedExternal : moduleId->unresolvedExternalsInfo) {
            bool resolvedSymbol = false;
            for (auto resolvedModuleIndex = 0u; resolvedModuleIndex < numModules; resolvedModuleIndex++) {
                auto moduleHandle = static_cast<ModuleImp *>(Module::fromHandle(phModules[resolvedModuleIndex]));
                auto symbolIt = moduleHandle->symbols.find(unresolvedExternal.unresolvedRelocation.symbolName);
                if (symbolIt != moduleHandle->symbols.end() || moduleId->isFullyLinked) {
                    // Add Imported Symbols to the Imported Symbols Log if the modules included would resolve the symbol or this module has been fully linked
                    logMessage.clear();
                    logMessage << "Module <" << moduleId << ">: "
                               << " Imported Symbol <" << unresolvedExternal.unresolvedRelocation.symbolName << ">"
                               << "\n";
                    resolvedSymbolLogMessages.push_back(logMessage.str());
                    resolvedSymbol = true;
                    break;
                }
            }
            // Add the Symbol to the Unresolved Imports Log if none of the included modules would be able to resolve the symbol.
            if (!resolvedSymbol) {
                logMessage.clear();
                logMessage << "Module <" << moduleId << ">: "
                           << " Unresolved Imported Symbol <" << unresolvedExternal.unresolvedRelocation.symbolName << ">"
                           << "\n";
                unresolvedSymbolLogMessages.push_back(logMessage.str());
            }
        }

        if (pInspectDesc->flags & ZE_LINKAGE_INSPECTION_EXT_FLAG_IMPORTS) {
            for (auto logIndex = 0u; logIndex < resolvedSymbolLogMessages.size(); logIndex++) {
                moduleLinkageLog->appendString(resolvedSymbolLogMessages[logIndex].c_str(), resolvedSymbolLogMessages[logIndex].size());
            }
        }

        if (pInspectDesc->flags & ZE_LINKAGE_INSPECTION_EXT_FLAG_UNRESOLVABLE_IMPORTS) {
            for (auto logIndex = 0u; logIndex < unresolvedSymbolLogMessages.size(); logIndex++) {
                moduleLinkageLog->appendString(unresolvedSymbolLogMessages[logIndex].c_str(), unresolvedSymbolLogMessages[logIndex].size());
            }
        }

        if (pInspectDesc->flags & ZE_LINKAGE_INSPECTION_EXT_FLAG_EXPORTS) {
            for (auto logIndex = 0u; logIndex < exportedSymbolLogMessages.size(); logIndex++) {
                moduleLinkageLog->appendString(exportedSymbolLogMessages[logIndex].c_str(), exportedSymbolLogMessages[logIndex].size());
            }
        }
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t ModuleImp::performDynamicLink(uint32_t numModules,
                                          ze_module_handle_t *phModules,
                                          ze_module_build_log_handle_t *phLinkLog) {
    for (uint32_t i = 0; i < numModules; ++i) {
        auto *mod = L0::Module::fromHandle(phModules[i]);
        if (mod->isModulesPackage()) {
            return static_cast<L0::ModulesPackage *>(mod)->performDynamicLink(numModules, phModules, phLinkLog);
        }
    }

    std::map<void *, std::map<void *, void *>> dependencies;
    ModuleBuildLog *moduleLinkLog = nullptr;
    const auto driverHandle = this->getDevice()->getDriverHandle();
    if (phLinkLog) {
        moduleLinkLog = ModuleBuildLog::create();
        *phLinkLog = moduleLinkLog->toHandle();
    }
    for (auto i = 0u; i < numModules; i++) {
        auto moduleId = static_cast<ModuleImp *>(Module::fromHandle(phModules[i]));
        // Add all provided Module's Exported Functions Surface to each Module to allow for all symbols
        // to be accessed from any module either directly thru Unresolved symbol resolution below or indirectly
        // thru function pointers or callbacks between the Modules.
        uint32_t functionSymbolExportEnabledCounter = 0;
        for (auto i = 0u; i < numModules; i++) {
            auto moduleHandle = static_cast<ModuleImp *>(Module::fromHandle(phModules[i]));
            functionSymbolExportEnabledCounter += static_cast<uint32_t>(moduleHandle->isFunctionSymbolExportEnabled);
            if (nullptr != moduleHandle->exportedFunctionsSurface) {
                moduleId->importedSymbolAllocations.insert(moduleHandle->exportedFunctionsSurface);
            }
        }
        for (auto &data : moduleId->kernelImmData) {
            data->getResidencyContainer().insert(data->getResidencyContainer().end(), moduleId->importedSymbolAllocations.begin(),
                                                 moduleId->importedSymbolAllocations.end());
        }

        // If the Module is fully linked, this means no Unresolved Symbols Exist that require patching.
        if (moduleId->isFullyLinked) {
            continue;
        }

        // Resolve Unresolved Symbols in the Relocation Table between the Modules if Required.
        auto &isaSegmentsForPatching = moduleId->isaSegmentsForPatching;
        auto &patchedIsaTempStorage = moduleId->patchedIsaTempStorage;
        uint32_t numPatchedSymbols = 0u;
        auto &compilerProductHelper = this->device->getNEODevice()->getCompilerProductHelper();
        std::vector<std::string> unresolvedSymbolLogMessages;
        if (moduleId->translationUnit->programInfo.linkerInput && moduleId->translationUnit->programInfo.linkerInput->getTraits().requiresPatchingOfInstructionSegments) {
            if (patchedIsaTempStorage.empty()) {
                patchedIsaTempStorage.reserve(moduleId->kernelImmData.size());
                for (size_t i = 0; i < kernelImmData.size(); i++) {
                    const auto kernelInfo = this->translationUnit->programInfo.kernelInfos.at(i);
                    auto &kernHeapInfo = kernelInfo->heapInfo;
                    const char *originalIsa = reinterpret_cast<const char *>(kernHeapInfo.pKernelHeap);
                    patchedIsaTempStorage.emplace_back(originalIsa, originalIsa + kernHeapInfo.kernelHeapSize);

                    uintptr_t isaAddressToPatch = 0;
                    if (compilerProductHelper.isHeaplessModeEnabled(this->device->getHwInfo())) {
                        isaAddressToPatch = static_cast<uintptr_t>(kernelImmData.at(i)->getIsaGraphicsAllocation()->getGpuAddress() +
                                                                   kernelImmData.at(i)->getIsaOffsetInParentAllocation());
                    } else {
                        isaAddressToPatch = static_cast<uintptr_t>(kernelImmData.at(i)->getIsaGraphicsAllocation()->getGpuAddressToPatch() +
                                                                   kernelImmData.at(i)->getIsaOffsetInParentAllocation());
                    }

                    isaSegmentsForPatching.push_back(NEO::Linker::PatchableSegment{patchedIsaTempStorage.rbegin()->data(), isaAddressToPatch, kernHeapInfo.kernelHeapSize});
                }
            }
            for (const auto &unresolvedExternal : moduleId->unresolvedExternalsInfo) {
                if (moduleLinkLog) {
                    std::stringstream logMessage;
                    logMessage << "Module <" << moduleId << ">: "
                               << " Unresolved Symbol <" << unresolvedExternal.unresolvedRelocation.symbolName << ">";
                    unresolvedSymbolLogMessages.push_back(logMessage.str());
                }
                for (auto i = 0u; i < numModules; i++) {
                    auto moduleHandle = static_cast<ModuleImp *>(Module::fromHandle(phModules[i]));
                    auto symbolIt = moduleHandle->symbols.find(unresolvedExternal.unresolvedRelocation.symbolName);
                    if (symbolIt != moduleHandle->symbols.end()) {
                        auto relocAddress = ptrOffset(isaSegmentsForPatching[unresolvedExternal.instructionsSegmentId].hostPointer,
                                                      static_cast<uintptr_t>(unresolvedExternal.unresolvedRelocation.offset));

                        NEO::Linker::patchAddress(relocAddress, symbolIt->second.gpuAddress, unresolvedExternal.unresolvedRelocation);
                        numPatchedSymbols++;

                        if (moduleLinkLog) {
                            std::stringstream logMessage;
                            logMessage << " Successfully Resolved Thru Dynamic Link to Module <" << moduleHandle << ">";
                            unresolvedSymbolLogMessages.back().append(logMessage.str());
                        }

                        break;
                    }
                }
            }
        }
        if (moduleLinkLog) {
            for (int i = 0; i < (int)unresolvedSymbolLogMessages.size(); i++) {
                moduleLinkLog->appendString(unresolvedSymbolLogMessages[i].c_str(), unresolvedSymbolLogMessages[i].size());
            }
        }
        if (numPatchedSymbols != moduleId->unresolvedExternalsInfo.size()) {
            driverHandle->clearErrorDescription();
            if (functionSymbolExportEnabledCounter == 0) {
                CREATE_DEBUG_STRING(str, "Dynamic Link Not Supported Without Compiler flag %s\n", BuildOptions::enableLibraryCompile.str().c_str());
                driverHandle->setErrorDescription(std::string(str.get()));
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Dynamic Link Not Supported Without Compiler flag %s\n", BuildOptions::enableLibraryCompile.str().c_str());
            }
            return ZE_RESULT_ERROR_MODULE_LINK_FAILURE;
        }
        moduleId->copyPatchedSegments(isaSegmentsForPatching);
        moduleId->isFullyLinked = true;
    }

    {
        NEO::ExternalFunctionInfosT externalFunctionInfos;
        NEO::FunctionDependenciesT extFuncDependencies;
        NEO::KernelDependenciesT kernelDependencies;
        NEO::KernelDescriptorMapT nameToKernelDescriptor;
        for (auto i = 0u; i < numModules; i++) {
            auto moduleId = static_cast<ModuleImp *>(Module::fromHandle(phModules[i]));

            for (auto &data : moduleId->kernelImmData) {
                for (uint32_t j = 0; j < numModules; ++j) {
                    if (i == j) {
                        continue;
                    }
                    auto moduleIdLinked = static_cast<ModuleImp *>(Module::fromHandle(phModules[j]));
                    if (moduleIdLinked->translationUnit->getGlobalVarBufferGA()) {
                        data->getResidencyContainer().push_back(moduleIdLinked->translationUnit->getGlobalVarBufferGA());
                    }
                    if (moduleIdLinked->translationUnit->getGlobalConstBufferGA()) {
                        data->getResidencyContainer().push_back(moduleIdLinked->translationUnit->getGlobalConstBufferGA());
                    }
                }
            }

            auto &programInfo = moduleId->translationUnit->programInfo;

            auto toPtrVec = [](auto &inVec, auto &outPtrVec) {
                auto pos = outPtrVec.size();
                outPtrVec.resize(pos + inVec.size());
                for (size_t i = 0; i < inVec.size(); i++) {
                    outPtrVec[pos + i] = &inVec[i];
                }
            };
            toPtrVec(programInfo.externalFunctions, externalFunctionInfos);
            if (programInfo.linkerInput) {
                toPtrVec(programInfo.linkerInput->getFunctionDependencies(), extFuncDependencies);
                toPtrVec(programInfo.linkerInput->getKernelDependencies(), kernelDependencies);
            }

            for (auto &kernelInfo : programInfo.kernelInfos) {
                auto &kd = kernelInfo->kernelDescriptor;
                nameToKernelDescriptor[kd.kernelMetadata.kernelName] = &kd;
            }
        }
        auto error = NEO::resolveExternalDependencies(externalFunctionInfos, kernelDependencies, extFuncDependencies, nameToKernelDescriptor);
        if (error != NEO::RESOLVE_SUCCESS) {
            driverHandle->clearErrorDescription();
            return ZE_RESULT_ERROR_MODULE_LINK_FAILURE;
        }
    }
    return ZE_RESULT_SUCCESS;
}

bool ModuleImp::populateHostGlobalSymbolsMap(std::unordered_map<std::string, std::string> &devToHostNameMapping) {
    bool retVal = true;
    hostGlobalSymbolsMap.reserve(devToHostNameMapping.size());
    for (auto &[devName, hostName] : devToHostNameMapping) {
        auto findSymbolRes = symbols.find(devName);
        if (findSymbolRes != symbols.end()) {
            auto symbol = findSymbolRes->second;
            if (isDataSegment(symbol.symbol.segment)) {
                HostGlobalSymbol hostGlobalSymbol;
                hostGlobalSymbol.address = symbol.gpuAddress;
                hostGlobalSymbol.size = symbol.symbol.size;
                hostGlobalSymbolsMap[hostName] = hostGlobalSymbol;
            } else {
                translationUnit->buildLog.append("Error: Symbol with given device name: " + devName + " is not in .data segment.\n");
                retVal = false;
            }
        } else {
            translationUnit->buildLog.append("Error: No symbol found with given device name: " + devName + ".\n");
            retVal = false;
        }
    }
    return retVal;
}

ze_result_t ModuleImp::destroy() {
    notifyModuleDestroy();

    auto tempHandle = debugModuleHandle;
    auto tempDevice = device;

    auto neoDevice = getDevice()->getNEODevice();
    auto rootDeviceIndex = neoDevice->getRootDeviceIndex();
    auto memoryManager = neoDevice->getMemoryManager();

    // Register before the ISA allocation or pooled ISA region is released.
    if (auto isaAllocation = getKernelsIsaParentAllocation()) {
        memoryManager->registerInstructionCacheFlushForAllocation(rootDeviceIndex, *isaAllocation);
    } else {
        for (const auto &data : this->kernelImmData) {
            if (data == nullptr) {
                continue;
            }

            if (auto isaAllocation = data->getIsaGraphicsAllocation()) {
                memoryManager->registerInstructionCacheFlushForAllocation(rootDeviceIndex, *isaAllocation);
            }
        }
    }

    delete this;

    if (tempDevice->getL0Debugger() && tempHandle != 0) {
        tempDevice->getL0Debugger()->removeZebinModule(tempHandle);
    }

    return ZE_RESULT_SUCCESS;
}

void ModuleImp::registerElfInDebuggerL0() {
    auto debuggerL0 = device->getL0Debugger();

    if (this->type != ModuleType::user || !debuggerL0 || !this->hasDeviceBinary) {
        return;
    }

    createDebugZebin();
    const std::span<const char> debugZebin(translationUnit->debugData.get(), translationUnit->debugDataSize);
    this->debugElfHandle = debuggerL0->registerElf(debugZebin);

    if (NEO::debugManager.flags.DebuggerLogBitmask.get() & NEO::DebugVariables::DEBUGGER_LOG_BITMASK::DUMP_ELF) {
        NEO::dumpFileIncrement(debugZebin.data(), debugZebin.size(), "dumped_debug_module", ".elf");
    }

    StackVec<NEO::GraphicsAllocation *, 32> segmentAllocs;
    for (auto &data : kernelImmData) {
        segmentAllocs.push_back(data->getIsaGraphicsAllocation());
    }

    if (translationUnit->globalVarBuffer) {
        segmentAllocs.push_back(translationUnit->globalVarBuffer->getGraphicsAllocation());
    }
    if (translationUnit->globalConstBuffer) {
        segmentAllocs.push_back(translationUnit->globalConstBuffer->getGraphicsAllocation());
    }

    debuggerL0->attachZebinModuleToSegmentAllocations(segmentAllocs, this->debugModuleHandle, this->debugElfHandle);
}

void ModuleImp::notifyModuleCreate() {
    auto debuggerL0 = device->getL0Debugger();

    if (!debuggerL0 || !this->hasDeviceBinary) {
        return;
    }

    createDebugZebin();
    debuggerL0->notifyModuleCreate({translationUnit->debugData.get(), translationUnit->debugDataSize}, moduleLoadAddress);
}

void ModuleImp::notifyModuleDestroy() {
    auto debuggerL0 = device->getL0Debugger();

    if (!debuggerL0 || !this->hasDeviceBinary) {
        return;
    }

    debuggerL0->notifyModuleDestroy(moduleLoadAddress);
}

StackVec<NEO::GraphicsAllocation *, 32> ModuleImp::getModuleAllocations() {
    StackVec<NEO::GraphicsAllocation *, 32> allocs;
    if (auto isaParentAllocation = this->getKernelsIsaParentAllocation(); isaParentAllocation != nullptr) {
        allocs.push_back(isaParentAllocation);
    } else {
        // ISA allocations not optimized
        for (auto &data : kernelImmData) {
            allocs.push_back(data->getIsaGraphicsAllocation());
        }
    }

    if (translationUnit) {
        if (translationUnit->globalVarBuffer) {
            allocs.push_back(translationUnit->globalVarBuffer->getGraphicsAllocation());
        }
        if (translationUnit->globalConstBuffer) {
            allocs.push_back(translationUnit->globalConstBuffer->getGraphicsAllocation());
        }
    }
    return allocs;
}

bool moveBuildOption(std::string &dstOptionsSet, std::string &srcOptionSet, NEO::ConstStringRef dstOptionName, NEO::ConstStringRef srcOptionName) {
    auto optInSrcPos = srcOptionSet.find(srcOptionName.begin());
    if (std::string::npos == optInSrcPos) {
        return false;
    }

    srcOptionSet.erase(optInSrcPos, srcOptionName.length());
    NEO::CompilerOptions::concatenateAppend(dstOptionsSet, dstOptionName);
    return true;
}

NEO::GraphicsAllocation *ModuleImp::getKernelsIsaParentAllocation() const {
    if (sharedIsaAllocation) {
        return sharedIsaAllocation->getGraphicsAllocation();
    }
    if (kernelsIsaParentRegion) {
        return kernelsIsaParentRegion;
    }
    return nullptr;
}

size_t ModuleImp::getIsaAllocationPageSize() const {
    auto &gfxCoreHelper = device->getGfxCoreHelper();
    auto &hwInfo = device->getHwInfo();

    if (gfxCoreHelper.useSystemMemoryPlacementForISA(hwInfo)) {
        return MemoryConstants::pageSize;
    }

    if (device->getProductHelper().is2MBLocalMemAlignmentEnabled()) {
        return MemoryConstants::pageSize2M;
    } else {
        return MemoryConstants::pageSize64k;
    }
}

FORCE_NOINLINE void ModuleImp::dumpKernelInfoToAubComments() {

    if (NEO::debugManager.flags.PrintZeInfoInAub.get() == false) {
        return;
    }

    auto neoDevice = device->getNEODevice();

    auto &compilerProductHelper = neoDevice->getCompilerProductHelper();
    const auto &hwInfo = device->getHwInfo();
    bool useFullAddress = compilerProductHelper.isHeaplessModeEnabled(hwInfo);
    auto &options = translationUnit->options;
    auto deviceBinary = translationUnit->unpackedDeviceBinary.get();
    auto deviceBinarySize = translationUnit->unpackedDeviceBinarySize;
    auto refBin = reinterpretSpan<const uint8_t>(deviceBinary, deviceBinarySize);
    auto &executionEnvironment = *neoDevice->getExecutionEnvironment();
    auto aubCenter = executionEnvironment.rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->aubCenter.get();

    if (!deviceBinary) {
        return;
    }

    auto implicitArgsVersion = NEO::ImplicitArgsHelper::resolveImplicitArgsVersion(
        hwInfo.caps.implicitArgsVersion,
        translationUnit->programInfo.indirectAccessBufferMajorVersion);

    NEO::AubComment::dumpKernelInfoToAubComments(useFullAddress, aubCenter, kernelImmData, symbols, options, refBin, implicitArgsVersion);
}

ze_result_t ModulesPackage::initialize(const ze_module_desc_t *desc, NEO::Device *neoDevice) {
    UNRECOVERABLE_IF(ZE_MODULE_FORMAT_NATIVE != desc->format && ZE_MODULE_FORMAT_PISA != desc->format);
    StackVec<ze_module_desc_t, 32> unitsInPackage;
    std::optional<ModulesPackageBinary> package;

    L0::PNextRange exts{desc->pNext};
    auto moduleProgamExt = exts.get<ze_module_program_exp_desc_t>(ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC);
    if (nullptr == moduleProgamExt) {
        // native modules package binary
        std::string decodeWarings;
        std::string decodeErrors;
        package = ModulesPackageBinary::decode(std::span(desc->pInputModule, desc->inputSize), decodeErrors, decodeWarings);
        append(packageBuildLog, std::string_view(decodeWarings));
        append(packageBuildLog, std::string_view(decodeErrors));
        if (package.has_value() == false) {
            return ZE_RESULT_ERROR_INVALID_NATIVE_BINARY;
        }

        auto baseDesc = *desc;
        for (decltype(package->units.size()) i = 0, e = package->units.size(); i != e; ++i) {
            baseDesc = *desc;
            baseDesc.pInputModule = package->units[i].data.data();
            baseDesc.inputSize = package->units[i].data.size();
            unitsInPackage.push_back(baseDesc);
        }
        this->setNativeBinary(std::span(desc->pInputModule, desc->inputSize));
    } else {
        for (decltype(moduleProgamExt->count) i = 0, e = moduleProgamExt->count; i != e; ++i) {
            auto baseDesc = *desc;
            baseDesc.pBuildFlags = nullptr;
            baseDesc.pConstants = moduleProgamExt->pConstants ? moduleProgamExt->pConstants[i] : nullptr;
            baseDesc.pInputModule = moduleProgamExt->pInputModules[i];
            baseDesc.inputSize = moduleProgamExt->inputSizes[i];
            if (moduleProgamExt->pBuildFlags && moduleProgamExt->pBuildFlags[i]) {
                baseDesc.pBuildFlags = moduleProgamExt->pBuildFlags[i];
            }
            unitsInPackage.push_back(baseDesc);
        }
    }

    if ((ZE_MODULE_FORMAT_NATIVE == desc->format) &&
        std::any_of(unitsInPackage.begin(), unitsInPackage.end(), [](const auto &unitDesc) { return hasSpecConstants(unitDesc.pConstants); })) {
        append(packageBuildLog, specConstantsForNativeModuleError);
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    for (auto &moduleDesc : unitsInPackage) {
        ModuleBuildLog *unitBuildLog = nullptr;
        if (this->packageBuildLog) {
            unitBuildLog = ModuleBuildLog::create();
        }
        auto module = createModuleUnit(this->device, unitBuildLog, this->type);
        auto res = module->initialize(&moduleDesc, neoDevice);
        if (ZE_RESULT_SUCCESS != res) {
            if (this->packageBuildLog) {
                append(this->packageBuildLog, std::string_view("Failed to load binary unit"));
                if (unitBuildLog) {
                    append(*this->packageBuildLog, *unitBuildLog);
                    unitBuildLog->destroy();
                }
            }
            return res;
        }
        if (unitBuildLog) {
            unitBuildLog->destroy();
        }
        this->modules.push_back(std::move(module));
    }

    if (this->modules.size() > 1) {
        StackVec<ze_module_handle_t, 32> modulesToLink;
        std::transform(modules.begin(), modules.end(), std::back_inserter(modulesToLink),
                       [](const auto &module) -> ze_module_handle_t { return module->toHandle(); });
        ze_module_build_log_handle_t linkLog = {};
        this->modules[0]->performDynamicLink(static_cast<uint32_t>(modulesToLink.size()),
                                             modulesToLink.data(),
                                             this->packageBuildLog ? &linkLog : nullptr);
        if (linkLog) {
            UNRECOVERABLE_IF(nullptr == this->packageBuildLog);
            auto linkLogInternal = ModuleBuildLog::fromHandle(linkLog);
            append(*this->packageBuildLog, *linkLogInternal);
            linkLogInternal->destroy();
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t ModulesPackage::getProperties(ze_module_properties_t *pModuleProperties) {
    auto igcaTargetProperties = getIgcaTargetProperties(pModuleProperties);
    if ((nullptr != igcaTargetProperties) && (false == Device::isIgcaTargetPropertiesEnabled())) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    pModuleProperties->flags = 0;
    std::vector<IgcaTarget> moduleIgcaTargets;
    auto ret = allModulesUnless<ReturnsFailure>([&](Module &mod) {
        ze_module_igca_target_ext_properties_t unitIgcaTargetProperties = {ZE_STRUCTURE_TYPE_MODULE_IGCA_TARGET_EXT_PROPERTIES};
        ze_module_properties_t unitProperties = {ZE_STRUCTURE_TYPE_MODULE_PROPERTIES, igcaTargetProperties ? &unitIgcaTargetProperties : nullptr};
        auto ret = mod.getProperties(&unitProperties);
        pModuleProperties->flags |= unitProperties.flags;
        DEBUG_BREAK_IF((pModuleProperties->flags != 0) && (pModuleProperties->flags != ZE_MODULE_PROPERTY_FLAG_IMPORTS));
        moduleIgcaTargets.push_back({unitIgcaTargetProperties.target, unitIgcaTargetProperties.featureSets});
        return ret;
    });

    if ((ZE_RESULT_SUCCESS == ret) && (nullptr != igcaTargetProperties)) {
        const auto igcaTarget = getCommonIgcaTarget(moduleIgcaTargets);
        igcaTargetProperties->target = igcaTarget.target;
        igcaTargetProperties->featureSets = igcaTarget.featureSets;
    }
    return ret;
}

ze_result_t ModulesPackage::getIrBinary(size_t *pSize, uint8_t *pModuleIrBinary) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ModulesPackage::getNativeBinary(size_t *pSize, uint8_t *pModuleNativeBinary) {
    auto binariesStatus = prepareNativeBinary();
    if (ZE_RESULT_SUCCESS != binariesStatus) {
        return binariesStatus;
    }
    if ((0 == *pSize) || (nullptr == pModuleNativeBinary)) {
        *pSize = nativeBinary.size();
        return ZE_RESULT_SUCCESS;
    } else {
        if (*pSize < nativeBinary.size()) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        memcpy_s(pModuleNativeBinary, *pSize, nativeBinary.data(), nativeBinary.size());
        return ZE_RESULT_SUCCESS;
    }
}

ze_result_t ModulesPackage::prepareNativeBinary() {
    auto lock = std::lock_guard(nativeBinaryPrepareLock);
    if (false == this->nativeBinary.empty()) {
        return ZE_RESULT_SUCCESS;
    }

    std::vector<std::vector<uint8_t>> binaries;
    binaries.reserve(modules.size());
    ModulesPackageBinary modulesPackage;
    modulesPackage.units.reserve(modules.size());
    auto unitsErr = allModulesUnless<ReturnsFailure>([&](Module &mod) {
        size_t unitSize = 0;
        auto ret = mod.getNativeBinary(&unitSize, nullptr);
        if (ZE_RESULT_SUCCESS != ret) {
            return ret;
        }
        std::vector<uint8_t> binary;
        binary.resize(unitSize);
        ret = mod.getNativeBinary(&unitSize, binary.data());
        if (ZE_RESULT_SUCCESS != ret) {
            return ret;
        }
        binaries.push_back(std::move(binary));
        ModulesPackageBinary::Unit unit;
        unit.data = *binaries.rbegin();
        modulesPackage.units.push_back(std::move(unit));
        return ret;
    });
    if (ZE_RESULT_SUCCESS != unitsErr) {
        return unitsErr;
    }

    this->nativeBinary = modulesPackage.encode();

    return ZE_RESULT_SUCCESS;
}

void ModulesPackage::setNativeBinary(std::span<const uint8_t> binary) {
    auto lock = std::lock_guard(nativeBinaryPrepareLock);
    this->nativeBinary.resize(binary.size());
    memcpy_s(this->nativeBinary.data(), this->nativeBinary.size(), binary.data(), binary.size());
}

bool ModulesPackage::isModulesPackageInput(const ze_module_desc_t *desc) {
    if (desc->format != ZE_MODULE_FORMAT_NATIVE && desc->format != ZE_MODULE_FORMAT_PISA) {
        return false;
    }

    L0::PNextRange exts{desc->pNext};
    if (exts.contains(ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC)) {
        return true;
    }

    if (desc->format != ZE_MODULE_FORMAT_NATIVE) {
        return false;
    }

    auto binary = std::span<const uint8_t>(desc->pInputModule, desc->inputSize);
    return ModulesPackageBinary::isModulesPackageBinary(binary);
}

ze_result_t ModulesPackage::performDynamicLink(uint32_t numModules,
                                               ze_module_handle_t *phModules,
                                               ze_module_build_log_handle_t *phLinkLog) {
    StackVec<ze_module_handle_t, 32> allUnits;
    allUnits.reserve(this->modules.size() + numModules);
    for (uint32_t i = 0; i < numModules; ++i) {
        auto *module = L0::Module::fromHandle(phModules[i]);
        if (false == module->isModulesPackage()) {
            allUnits.push_back(module->toHandle());
            continue;
        }

        auto package = static_cast<L0::ModulesPackage *>(module);
        std::ranges::transform(package->modules, std::back_inserter(allUnits), [](const auto &mod) { return mod->toHandle(); });
    }

    if (allUnits.empty()) {
        return ZE_RESULT_SUCCESS;
    }

    auto mod0 = Module::fromHandle(allUnits[0]);
    return mod0->performDynamicLink(static_cast<uint32_t>(allUnits.size()), allUnits.data(), phLinkLog);
}

ze_result_t ModulesPackage::inspectLinkage(ze_linkage_inspection_ext_desc_t *pInspectDesc,
                                           uint32_t numModules,
                                           ze_module_handle_t *phModules,
                                           ze_module_build_log_handle_t *phLog) {
    std::vector<ze_module_handle_t> allModules;
    allModules.reserve(numModules);
    gatherAllUnderlyingModuleHandles(std::span(phModules, numModules), allModules);
    return static_cast<ModuleImp *>(allModules[0])->inspectLinkage(pInspectDesc, static_cast<uint32_t>(allModules.size()), allModules.data(), phLog);
}

ze_result_t ModulesPackage::prepareDebugInfo() {
    auto lock = std::lock_guard(nativeBinaryPrepareLock);
    if (false == this->debugInfo.empty()) {
        return ZE_RESULT_SUCCESS;
    }

    std::vector<std::vector<uint8_t>> binaries;
    binaries.reserve(modules.size());
    ModulesPackageBinary modulesPackage;
    modulesPackage.units.reserve(modules.size());
    auto unitsErr = allModulesUnless<ReturnsFailure>([&](Module &mod) {
        size_t unitSize = 0;
        auto ret = mod.getDebugInfo(&unitSize, nullptr);
        if (ZE_RESULT_SUCCESS != ret) {
            return ret;
        }
        std::vector<uint8_t> binary;
        binary.resize(unitSize);
        ret = mod.getDebugInfo(&unitSize, binary.data());
        if (ZE_RESULT_SUCCESS != ret) {
            return ret;
        }
        binaries.push_back(std::move(binary));
        ModulesPackageBinary::Unit unit;
        unit.data = *binaries.rbegin();
        modulesPackage.units.push_back(std::move(unit));
        return ret;
    });
    if (ZE_RESULT_SUCCESS != unitsErr) {
        return unitsErr;
    }

    this->debugInfo = modulesPackage.encode();

    return ZE_RESULT_SUCCESS;
}

ze_result_t ModulesPackage::getDebugInfo(size_t *pDebugDataSize, uint8_t *pDebugData) {
    auto binariesStatus = prepareDebugInfo();
    if (ZE_RESULT_SUCCESS != binariesStatus) {
        return binariesStatus;
    }
    if ((0 == *pDebugDataSize) || (nullptr == pDebugData)) {
        *pDebugDataSize = debugInfo.size();
        return ZE_RESULT_SUCCESS;
    } else {
        if (*pDebugDataSize < debugInfo.size()) {
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
        memcpy_s(pDebugData, *pDebugDataSize, debugInfo.data(), debugInfo.size());
        return ZE_RESULT_SUCCESS;
    }
}

bool extractBuildOptionWithValue(std::string &outOption, std::string &srcOptionSet, NEO::ConstStringRef optionName) {
    const char optDelim = ' ';
    const char valDelim = '=';

    auto optInSrcPos = srcOptionSet.find(optionName.begin());
    if (std::string::npos == optInSrcPos) {
        return false;
    }

    std::string dstOptionStr(optionName);
    auto valInSrcPos = srcOptionSet.find(valDelim, optInSrcPos);
    auto optInSrcEndPos = srcOptionSet.find(optDelim, optInSrcPos);
    if (std::string::npos == valInSrcPos) {
        return false;
    }
    NEO::CompilerOptions::concatenateAppend(dstOptionStr, srcOptionSet.substr(valInSrcPos + 1, (optInSrcEndPos - (valInSrcPos + 1))));
    srcOptionSet.erase(optInSrcPos, (optInSrcEndPos + 1 - optInSrcPos));
    NEO::CompilerOptions::concatenateAppend(outOption, dstOptionStr);
    return true;
}

bool ModuleImp::verifyBuildOptions(std::string buildOptions) const {
    const auto &productHelper = this->device->getProductHelper();
    std::string grfOption;
    std::string registerFileSizeOption;
    bool grfOptionUsed{}, registerFileSizeOptionUsed{};
    grfOptionUsed |= (buildOptions.find(BuildOptions::optLargeRegisterFile.begin()) != std::string::npos);
    grfOptionUsed |= (buildOptions.find(BuildOptions::optAutoGrf.begin()) != std::string::npos);
    registerFileSizeOptionUsed |= extractBuildOptionWithValue(registerFileSizeOption, buildOptions, BuildOptions::registerFileSize);
    if (registerFileSizeOptionUsed && grfOptionUsed) {
        return false;
    } else if (registerFileSizeOptionUsed) {
        constexpr int autoDetectedBase = 0;
        const auto optionSplit = StringHelpers::split(registerFileSizeOption, " ");
        if ((optionSplit.size() < 2) || !std::isdigit(static_cast<unsigned char>(optionSplit[1][0]))) {
            return false;
        }
        char *parseEnd = nullptr;
        const auto inputRegisterFileSize = std::strtoull(optionSplit[1].c_str(), &parseEnd, autoDetectedBase);
        if (*parseEnd != '\0') {
            return false;
        }
        const auto registerFileSizes = productHelper.getSupportedNumGrfs(device->getNEODevice()->getReleaseHelper());
        if (std::find(registerFileSizes.begin(), registerFileSizes.end(), inputRegisterFileSize) == registerFileSizes.end()) {
            return false;
        }
    }

    return true;
}

} // namespace L0
