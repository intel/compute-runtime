/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/program/leo_program.h"

#include "shared/source/compiler_interface/compiler_options.h"
#include "shared/source/compiler_interface/intermediate_representations.h"
#include "shared/source/device_binary_format/device_binary_formats.h"
#include "shared/source/device_binary_format/elf/elf_encoder.h"
#include "shared/source/device_binary_format/elf/ocl_elf.h"
#include "shared/source/device_binary_format/zebin/zebin_elf.h"
#include "shared/source/helpers/compiler_options_parser.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/utilities/span_helper.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/helpers/cl_to_l0_handles.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_get_info_status_mapper.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/module/internal_core_program_ext.h"
#include "level_zero/core/source/module/module_build_log.h"
#include "level_zero/ze_intel_gpu.h"

#include <algorithm>
#include <cstring>
#include <ranges>
#include <string_view>

namespace NEO {
namespace LEO {

namespace {

const char *optionsOrEmpty(const char *options) {
    return options ? options : "";
}

cl_int finishGetInfo(cl_int retVal, void *paramValue, size_t paramValueSize, const void *pSrc, size_t srcSize, size_t retSize, size_t *paramValueSizeRet) {
    auto getInfoStatus = GetInfoStatus::invalidValue;
    if (CL_SUCCESS == retVal) {
        getInfoStatus = GetInfo::getInfo(paramValue, paramValueSize, pSrc, srcSize);
        retVal = changeGetInfoStatusToCLResultType(getInfoStatus);
    }
    GetInfo::setParamValueReturnSize(paramValueSizeRet, retSize, getInfoStatus);
    return retVal;
}

size_t getGlobalVariablesTotalSize(L0::ModuleImp &moduleImp) {
    const auto &globalVariables = moduleImp.getTranslationUnit()->programInfo.globalVariables;
    return globalVariables.size + globalVariables.zeroInitSize;
}

} // namespace

Program::Program(Context *context, cl_uint count, const char **strings, const size_t *lengths) : Program(context) {
    for (cl_uint i = 0; i < count; ++i) {
        size_t size = (lengths && lengths[i] != 0) ? lengths[i] : strlen(strings[i]);
        this->source += std::string_view(strings[i], size);
    }
    source += '\0';
    this->createdFrom = CreatedFrom::source;
}

Program::Program(Context *context) : context(context) {
    // A program may be constructed with a null context on a validation-failure path
    // (e.g. clCreateProgramWithBinary with an invalid context still returns an object).
    if (this->context) {
        this->context->incRefInternal();
    }
}

Program::~Program() {
    this->resetModules();
    if (this->context) {
        this->context->decRefInternal();
    }
}

void Program::resetModules() {
    this->destroyModules();
    for (const auto &[rootDeviceIndex, deviceModule] : this->deviceModules) {
        if (deviceModule.buildLog) {
            zeModuleBuildLogDestroy(deviceModule.buildLog);
        }
    }
    this->deviceModules.clear();
}

void Program::destroyModules() {
    for (auto &[rootDeviceIndex, deviceModule] : this->deviceModules) {
        if (deviceModule.module) {
            zeModuleDestroy(deviceModule.module);
            deviceModule.module = nullptr;
        }
    }
}

ze_module_handle_t Program::getModuleHandle() const {
    auto moduleHandles = this->getModuleHandles();
    return moduleHandles.empty() ? nullptr : moduleHandles.front().second;
}

ze_module_handle_t Program::getModuleHandle(uint32_t rootDeviceIndex) const {
    return this->getDeviceModule(rootDeviceIndex).module;
}

Program::DeviceModule Program::getDeviceModule(uint32_t rootDeviceIndex) const {
    const auto it = this->deviceModules.find(rootDeviceIndex);
    return it == this->deviceModules.end() ? DeviceModule{} : it->second;
}

std::vector<ConstStringRef> Program::getUserKernelNames() const {
    auto moduleHandle = this->getModuleHandle();
    uint32_t numKernels = 0u;
    zeModuleGetKernelNames(moduleHandle, &numKernels, nullptr);
    std::vector<const char *> moduleKernelNames(numKernels, nullptr);
    zeModuleGetKernelNames(moduleHandle, &numKernels, moduleKernelNames.data());
    std::vector<ConstStringRef> kernelNames(moduleKernelNames.begin(), moduleKernelNames.end());
    std::erase_if(kernelNames, [](ConstStringRef name) { return NEO::Zebin::Elf::SectionNames::externalFunctions == name; });
    return kernelNames;
}

bool Program::isValidCallback(void(CL_CALLBACK *funcNotify)(cl_program program, void *userData), void *userData) {
    return funcNotify != nullptr || userData == nullptr;
}

void Program::invokeCallback(void(CL_CALLBACK *funcNotify)(cl_program program, void *userData), void *userData) {
    if (funcNotify != nullptr) {
        (*funcNotify)(this, userData);
    }
}

/**
 * @brief Copy the IR (SPIR-V or LLVM BC) out of the underlying L0 module into the Program.
 * Keeps the Program self-contained so the link path never reaches into L0::ModuleImp internals.
 */
cl_int Program::populateIrBinaryFromModule() {
    auto l0Module = L0::Module::fromHandle(this->getModuleHandle());
    if (nullptr == l0Module) {
        return CL_INVALID_OPERATION;
    }
    size_t irSize = 0u;
    if (ZE_RESULT_SUCCESS != l0Module->getIrBinary(&irSize, nullptr) || 0u == irSize) {
        return CL_INVALID_OPERATION;
    }
    this->irBinary.resize(irSize);
    if (ZE_RESULT_SUCCESS != l0Module->getIrBinary(&irSize, this->irBinary.data())) {
        this->irBinary.clear();
        return CL_INVALID_OPERATION;
    }
    this->isSpirv = NEO::isSpirVBitcode(this->irBinary);
    return CL_SUCCESS;
}

cl_int Program::createFromIr(std::span<const uint8_t> ir, cl_program_binary_type binaryType, CreatedFrom irCreatedFrom) {
    this->irBinary.assign(ir.begin(), ir.end());
    this->setProgramBinaryType(binaryType);
    this->createdFrom = irCreatedFrom;
    this->isSpirv = NEO::isSpirVBitcode(ir);
    return CL_SUCCESS;
}

std::vector<uint8_t> Program::packIrBinary() const {
    const bool hasIrBinaryType = CL_PROGRAM_BINARY_TYPE_COMPILED_OBJECT == this->programBinaryType ||
                                 CL_PROGRAM_BINARY_TYPE_LIBRARY == this->programBinaryType;
    if (false == hasIrBinaryType || this->irBinary.empty()) {
        return {};
    }
    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEncoder;
    elfEncoder.getElfFileHeader().type = (CL_PROGRAM_BINARY_TYPE_LIBRARY == this->programBinaryType) ? NEO::Elf::ET_OPENCL_LIBRARY : NEO::Elf::ET_OPENCL_OBJECTS;
    if (this->isSpirv) {
        elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, this->irBinary);
    } else {
        elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_LLVM_BINARY, NEO::Elf::SectionNamesOpenCl::llvmObject, this->irBinary);
    }
    if (false == this->options.empty()) {
        elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_OPTIONS, NEO::Elf::SectionNamesOpenCl::buildOptions, reinterpretSpan<const uint8_t>(this->options));
    }
    return elfEncoder.encode();
}

cl_int Program::createFromBinaryOrIl(cl_device_id device, size_t length, const unsigned char *binary) {
    auto deviceHandle = NEO::LEO::ConvertTo::zeDeviceHandle(device);
    if (!deviceHandle) {
        return CL_INVALID_DEVICE;
    }

    const std::span<const uint8_t> archive(binary, length);
    const bool isSpirV = NEO::isSpirVBitcode(archive);
    if (isSpirV || NEO::isLlvmBitcode(archive)) {
        return this->createFromIr(archive, isSpirV ? CL_PROGRAM_BINARY_TYPE_COMPILED_OBJECT : CL_PROGRAM_BINARY_TYPE_LIBRARY, CreatedFrom::il);
    }
    if (false == isAnyDeviceBinaryFormat(archive)) {
        return CL_INVALID_BINARY;
    }

    if (NEO::isDeviceBinaryFormat<NEO::DeviceBinaryFormat::oclElf>(archive)) {
        std::string decodeErrors;
        std::string decodeWarnings;
        const auto oclElf = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::oclElf>(archive, {}, {}, decodeErrors, decodeWarnings);
        const bool isCompiledObject = (NEO::DeviceBinaryFormat::oclCompiledObject == oclElf.format);
        const bool isLibrary = (NEO::DeviceBinaryFormat::oclLibrary == oclElf.format);
        if (isCompiledObject || isLibrary) {
            if (oclElf.intermediateRepresentation.empty()) {
                return CL_INVALID_BINARY;
            }
            this->options = oclElf.buildOptions.str();
            this->createdFromIrBinary = true;
            this->allowNonUniform = NEO::isNonUniformWorkGroupAllowed(this->options);
            return this->createFromIr(oclElf.intermediateRepresentation, isLibrary ? CL_PROGRAM_BINARY_TYPE_LIBRARY : CL_PROGRAM_BINARY_TYPE_COMPILED_OBJECT, CreatedFrom::binary);
        }
    }

    const auto rootDeviceIndex = L0::Device::fromHandle(deviceHandle)->getNEODevice()->getRootDeviceIndex();
    ze_module_desc_t moduleDescription = {ZE_STRUCTURE_TYPE_MODULE_DESC, nullptr, ZE_MODULE_FORMAT_NATIVE, length, binary, nullptr, nullptr};
    ze_module_handle_t moduleHandle{};
    ze_module_build_log_handle_t buildLogHandle{};
    ze_result_t ret = zeModuleCreate(this->context->getL0ContextHandle(), deviceHandle, &moduleDescription, &moduleHandle, &buildLogHandle);
    if (ZE_RESULT_SUCCESS == ret) {
        this->deviceModules[rootDeviceIndex].module = moduleHandle;
        this->populateIrBinaryFromModule();
        this->programBinaryType = CL_PROGRAM_BINARY_TYPE_EXECUTABLE;
        this->allowNonUniform = NEO::isNonUniformWorkGroupAllowed(this->getL0Object(rootDeviceIndex)->getTranslationUnit()->options);
        this->setBuildStatus(CL_BUILD_SUCCESS);
    } else {
        this->programBinaryType = CL_PROGRAM_BINARY_TYPE_NONE;
    }
    this->deviceModules[rootDeviceIndex].buildLog = buildLogHandle;
    this->createdFrom = CreatedFrom::binary;
    return L0ToClResultMapper(ret);
}

cl_int Program::mapModuleBuildResult(ze_result_t ret, cl_int buildFailureCode) {
    // A module build/link failure is reported with the API-specific code (build vs compile vs link);
    // any other L0 error keeps its generic mapping.
    if (ZE_RESULT_ERROR_MODULE_BUILD_FAILURE == ret || ZE_RESULT_ERROR_MODULE_LINK_FAILURE == ret) {
        return buildFailureCode;
    }
    return L0ToClResultMapper(ret);
}

cl_int Program::buildModulesForContextDevices(ze_module_desc_t &moduleDescription, cl_int buildFailureCode) {
    this->resetModules();
    ze_result_t ret = ZE_RESULT_SUCCESS;
    for (auto clDevice : this->context->getClDevices()) {
        const auto rootDeviceIndex = clDevice->getRootDeviceIndex();
        ze_module_handle_t moduleHandle{};
        ze_module_build_log_handle_t buildLogHandle{};
        ret = zeModuleCreate(this->context->getL0ContextHandle(), clDevice->getL0Handle(), &moduleDescription, &moduleHandle, &buildLogHandle);
        this->deviceModules[rootDeviceIndex].buildLog = buildLogHandle;
        if (ZE_RESULT_SUCCESS != ret) {
            this->destroyModules();
            this->programBinaryType = CL_PROGRAM_BINARY_TYPE_NONE;
            return mapModuleBuildResult(ret, buildFailureCode);
        }
        this->deviceModules[rootDeviceIndex].module = moduleHandle;
    }
    // Binary type is owned by the caller: this loop only manages module/build-log handles.
    return CL_SUCCESS;
}

/**
 * @brief Use l0 api to compile to IR. Set binary type. Store IR in Program.
 */
cl_int Program::compileFromSourceWithHeaders(const char *options, cl_uint numInputHeaders,
                                             const cl_program *inputHeaders, const char **headerIncludeNames) {
    L0::ze_module_program_headers_exp_desc_t headersDesc{};
    std::vector<const char *> headersSources(numInputHeaders);
    std::vector<size_t> headerSourceSizes(numInputHeaders);
    if (numInputHeaders > 0) {
        for (uint32_t i = 0; i < numInputHeaders; ++i) {
            auto program = NEO::LEO::castToObject<NEO::LEO::Program>(inputHeaders[i]);
            if (program == nullptr) {
                return CL_INVALID_PROGRAM;
            }
            auto headerSource = program->getSource();
            if (headerSource.data() == nullptr) {
                return CL_INVALID_OPERATION;
            }
            headersSources[i] = headerSource.data();
            headerSourceSizes[i] = headerSource.size();
        }

        headersDesc.count = numInputHeaders;
        headersDesc.headerSources = headersSources.data();
        headersDesc.headerSourceSizes = headerSourceSizes.data();
        headersDesc.headerNames = headerIncludeNames;
    }

    ze_module_desc_t moduleDescription = this->getSourceModuleDesc(options);
    // pNext is set to the headers descriptor unconditionally (even with zero headers): its presence
    // is what selects L0 compile-mode (source -> IR) over build-mode (source -> gen binary).
    moduleDescription.pNext = &headersDesc;

    cl_int ret = buildModulesForContextDevices(moduleDescription, CL_COMPILE_PROGRAM_FAILURE);
    if (CL_SUCCESS != ret) {
        return ret;
    }
    const bool isLibrary = NEO::CompilerOptions::contains(this->options, NEO::CompilerOptions::createLibrary);
    // IR is copied out, but the L0 module(s) are kept in deviceModules (released on the next
    // rebuild via resetModules, or at ~Program). Set the binary type only after IR capture
    // succeeds so a failed capture leaves the program in a consistent NONE state.
    return this->captureIrAs(isLibrary ? CL_PROGRAM_BINARY_TYPE_LIBRARY : CL_PROGRAM_BINARY_TYPE_COMPILED_OBJECT);
}

cl_int Program::captureIrAs(cl_program_binary_type binaryType) {
    const cl_int ret = this->populateIrBinaryFromModule();
    this->programBinaryType = (CL_SUCCESS == ret) ? binaryType : CL_PROGRAM_BINARY_TYPE_NONE;
    return ret;
}

/**
 * @brief Directly build from opencl c source to gen binary. This is used in clBuildProgram.
 * The source is not wrapped in elf but passed directly (otherwise fcl is skipped and -cmc flag not handled).
 */
cl_int Program::buildFromSource(const char *options) {
    ze_module_desc_t moduleDescription = this->getSourceModuleDesc(options);

    return buildModulesForContextDevices(moduleDescription, CL_BUILD_PROGRAM_FAILURE);
}

ze_module_desc_t Program::getSourceModuleDesc(const char *options) const {
    return {ZE_STRUCTURE_TYPE_MODULE_DESC, nullptr, ZE_MODULE_FORMAT_OCLC, this->source.length(), reinterpret_cast<const uint8_t *>(this->source.data()), options, nullptr};
}

Program::ModuleConstants::ModuleConstants(const specConstValuesMap &specConstantsValues) {
    DEBUG_BREAK_IF(specConstantsValues.size() > std::numeric_limits<uint32_t>::max());
    const auto specIds = specConstantsValues | std::views::keys;
    const auto specValues = specConstantsValues | std::views::values;
    this->ids.assign(specIds.begin(), specIds.end());
    this->values.assign(specValues.begin(), specValues.end());
    this->valuesPtrs.reserve(this->values.size());
    for (const auto &value : this->values) {
        this->valuesPtrs.push_back(&value);
    }
    this->desc.numConstants = static_cast<uint32_t>(this->ids.size());
    this->desc.pConstantIds = this->ids.data();
    this->desc.pConstantValues = this->valuesPtrs.data();
}

std::string Program::computeOclCContractInternalOptions(const std::string &buildOptions) const {
    std::string internalOptions;
    NEO::appendExtensionsToInternalOptions(this->context->getClDevice()->getHardwareInfo(), buildOptions, internalOptions);
    return internalOptions;
}

/**
 * @brief Use l0 api to link spirv to gen binary.
 */
cl_int Program::buildFromIL(const char *options) {
    const std::string oclCContractInternalOptions = computeOclCContractInternalOptions(optionsOrEmpty(options));
    L0::ze_module_ocl_extensions_exp_desc_t oclExtensionsDesc;
    oclExtensionsDesc.pInternalBuildOptions = oclCContractInternalOptions.c_str();

    ze_module_desc_t moduleDescription = {ZE_STRUCTURE_TYPE_MODULE_DESC, &oclExtensionsDesc, ZE_MODULE_FORMAT_IL_SPIRV, this->irBinary.size(), this->irBinary.data(), options, nullptr};

    std::unique_lock lock(this->specializationConstantsMutex);
    const ModuleConstants moduleConstants(this->specConstantsValues);
    lock.unlock();
    moduleDescription.pConstants = &moduleConstants.desc;

    return buildModulesForContextDevices(moduleDescription, CL_BUILD_PROGRAM_FAILURE);
}

cl_int Program::build(const char *options,
                      void(CL_CALLBACK *funcNotify)(cl_program program, void *userData), void *userData) {
    if (this->hasAttachedKernels()) [[unlikely]] {
        return CL_INVALID_OPERATION;
    }

    if (this->createdFrom == CreatedFrom::binary && false == this->createdFromIrBinary) [[unlikely]] {
        // A program created from a native binary is already built; nothing to do.
        const cl_int retVal = this->requireModulesLinkedFullyForBuild();
        this->invokeCallback(funcNotify, userData);
        return retVal;
    }

    if (options || this->createdFrom != CreatedFrom::binary) {
        this->options = optionsOrEmpty(options);
    }
    const char *buildOptions = (this->createdFrom == CreatedFrom::binary && nullptr == options) ? this->options.c_str() : options;
    this->setBuildStatus(CL_BUILD_ERROR);
    cl_int retVal = CL_INVALID_OPERATION;
    if (this->createdFrom == CreatedFrom::source) {
        retVal = this->buildFromSource(buildOptions);
    } else if (this->createdFrom == CreatedFrom::il || this->createdFrom == CreatedFrom::binary) {
        retVal = this->buildFromIL(buildOptions);
    }
    if (CL_SUCCESS == retVal) {
        this->programBinaryType = CL_PROGRAM_BINARY_TYPE_EXECUTABLE;
        retVal = this->requireModulesLinkedFullyForBuild();
    }
    return this->finishBuild(retVal, buildOptions, funcNotify, userData);
}

cl_int Program::compile(const char *options, cl_uint numInputHeaders,
                        const cl_program *inputHeaders, const char **headerIncludeNames,
                        void(CL_CALLBACK *funcNotify)(cl_program program, void *userData), void *userData) {
    if (this->hasAttachedKernels()) [[unlikely]] {
        return CL_INVALID_OPERATION;
    }

    if (this->createdFrom == CreatedFrom::binary) [[unlikely]] {
        // A program created from a native binary is already a compiled object; nothing to do.
        this->invokeCallback(funcNotify, userData);
        return CL_SUCCESS;
    }

    this->options = optionsOrEmpty(options);
    this->setBuildStatus(CL_BUILD_ERROR);
    cl_int retVal = CL_INVALID_OPERATION;
    if (this->createdFrom == CreatedFrom::source) {
        retVal = this->compileFromSourceWithHeaders(options, numInputHeaders, inputHeaders, headerIncludeNames);
    } else if (this->createdFrom == CreatedFrom::il) {
        // An IL program is already a compiled object - only capture its specialization constants.
        auto lock = std::lock_guard(this->specializationConstantsMutex);
        this->compiledSpecConstantsValues = this->specConstantsValues;
        retVal = CL_SUCCESS;
    }
    return this->finishBuild(retVal, options, funcNotify, userData);
}

cl_int Program::finishBuild(cl_int retVal, const char *options,
                            void(CL_CALLBACK *funcNotify)(cl_program program, void *userData), void *userData) {
    if (CL_SUCCESS == retVal) {
        this->allowNonUniform = NEO::isNonUniformWorkGroupAllowed(optionsOrEmpty(options));
        this->setBuildStatus(CL_BUILD_SUCCESS);
    }
    this->invokeCallback(funcNotify, userData);
    return retVal;
}

/**
 * @brief Use l0 api to link the input programs' IR (SPIR-V and/or LLVM BC) into this program.
 * Produces a gen binary, or an LLVM BC library when -create_library is requested (its IR is
 * captured so the library can itself be a link input later). Used in clLinkProgram.
 */
cl_int Program::link(const char *options, cl_uint numInputPrograms, const cl_program *inputPrograms) {
    if (options) {
        this->options = options;
    }

    // Every linkable program (created from IL, source-compiled, or a previously linked library)
    // exposes its IR uniformly through getIrBinary(); programs without IR (executables / native
    // binaries) are not linkable.
    std::vector<const uint8_t *> spirvBinaries;
    std::vector<size_t> spirvBinariesSizes;
    std::vector<ModuleConstants> spirvModuleConstants;
    std::vector<const uint8_t *> llvmbcBinaries;
    std::vector<size_t> llvmbcBinariesSizes;
    bool allInputsAllowNonUniform = true;
    for (uint32_t i = 0; i < numInputPrograms; ++i) {
        auto inProgram = NEO::LEO::castToObject<NEO::LEO::Program>(inputPrograms[i]);
        if (nullptr == inProgram) {
            return CL_INVALID_PROGRAM;
        }
        allInputsAllowNonUniform = allInputsAllowNonUniform && inProgram->getAllowNonUniform();
        const auto irBinary = inProgram->getIrBinary();
        if (irBinary.empty()) [[unlikely]] {
            return CL_INVALID_OPERATION;
        }
        if (inProgram->getIsSpirv()) {
            spirvBinaries.push_back(irBinary.data());
            spirvBinariesSizes.push_back(irBinary.size());
            spirvModuleConstants.push_back(inProgram->getCompiledModuleConstants());
        } else {
            llvmbcBinaries.push_back(irBinary.data());
            llvmbcBinariesSizes.push_back(irBinary.size());
        }
    }

    ze_module_desc_t moduleDesc = {ZE_STRUCTURE_TYPE_MODULE_DESC};
    moduleDesc.format = ZE_MODULE_FORMAT_IL_SPIRV;
    moduleDesc.pBuildFlags = options;
    ze_module_program_exp_desc_t moduleProgDesc = {ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC};
    moduleProgDesc.inputSizes = spirvBinariesSizes.data();
    moduleProgDesc.pInputModules = spirvBinaries.data();
    moduleProgDesc.count = static_cast<uint32_t>(spirvBinaries.size());
    std::vector<const ze_module_constants_t *> spirvModuleConstantsDescs;
    spirvModuleConstantsDescs.reserve(spirvModuleConstants.size());
    for (const auto &moduleConstants : spirvModuleConstants) {
        spirvModuleConstantsDescs.push_back(&moduleConstants.desc);
    }
    moduleProgDesc.pConstants = spirvModuleConstantsDescs.data();
    moduleDesc.pNext = &moduleProgDesc;
    L0::ze_module_program_llvmbc_exp_desc_t llvmBcDesc;
    if (!llvmbcBinaries.empty()) {
        llvmBcDesc.inputSizes = llvmbcBinariesSizes.data();
        llvmBcDesc.pInputModules = llvmbcBinaries.data();
        llvmBcDesc.count = static_cast<uint32_t>(llvmbcBinaries.size());
        moduleProgDesc.pNext = &llvmBcDesc;
    }

    const std::string oclCContractInternalOptions = computeOclCContractInternalOptions(optionsOrEmpty(options));
    L0::ze_module_ocl_extensions_exp_desc_t oclExtensionsDesc;
    oclExtensionsDesc.pInternalBuildOptions = oclCContractInternalOptions.c_str();
    oclExtensionsDesc.pNext = moduleDesc.pNext;
    moduleDesc.pNext = &oclExtensionsDesc;

    // buildModulesForContextDevices runs the per-device zeModuleCreate loop and captures build logs;
    // this function owns the binary type (LIBRARY for -create_library, otherwise EXECUTABLE, below).
    const cl_int ret = buildModulesForContextDevices(moduleDesc, CL_LINK_PROGRAM_FAILURE);
    if (CL_SUCCESS != ret) {
        return ret;
    }
    this->allowNonUniform = allInputsAllowNonUniform;

    if (nullptr == options || false == NEO::CompilerOptions::contains(options, NEO::CompilerOptions::createLibrary)) {
        return this->linkModulesFully();
    }
    // A library output (LLVM BC) can itself be a link input later; copy its IR into the
    // Program so it is read uniformly via getIrBinary(), like every other linkable program.
    return this->captureIrAs(CL_PROGRAM_BINARY_TYPE_LIBRARY);
}

// zeModuleCreate accepts modules with unresolved imports
bool Program::areModulesLinkedFully() const {
    return std::ranges::all_of(this->getModuleHandles(), [](const auto &entry) { return L0::Module::fromHandle(entry.second)->isLinkedFully(); });
}

cl_int Program::linkModulesFully() {
    if (false == this->areModulesLinkedFully()) {
        this->programBinaryType = CL_PROGRAM_BINARY_TYPE_NONE;
        return CL_LINK_PROGRAM_FAILURE;
    }
    this->programBinaryType = CL_PROGRAM_BINARY_TYPE_EXECUTABLE;
    return CL_SUCCESS;
}

cl_int Program::requireModulesLinkedFullyForBuild() {
    if (this->areModulesLinkedFully()) {
        return CL_SUCCESS;
    }
    this->programBinaryType = CL_PROGRAM_BINARY_TYPE_NONE;
    this->setBuildStatus(CL_BUILD_ERROR);
    return CL_BUILD_PROGRAM_FAILURE;
}

cl_int Program::setProgramSpecializationConstant(cl_uint specId, size_t specSize, const void *specValue) {
    if (CreatedFrom::il != this->createdFrom) {
        return CL_INVALID_PROGRAM;
    }

    if (nullptr == specValue ||
        0u == specSize ||
        specSize > sizeof(uint64_t)) {
        return CL_INVALID_VALUE;
    }

    uint64_t value = 0u;
    memcpy_s(&value, sizeof(value), specValue, specSize);
    auto lock = std::lock_guard(this->specializationConstantsMutex);
    specConstantsValues[specId] = value;
    return CL_SUCCESS;
}

Program::ModuleConstants Program::getCompiledModuleConstants() {
    auto lock = std::lock_guard(this->specializationConstantsMutex);
    return ModuleConstants(this->compiledSpecConstantsValues);
}

cl_int Program::getDeviceBinary(uint32_t rootDeviceIndex, std::span<const uint8_t> packedIrBinary, size_t *outSize, unsigned char *outBinary) {
    if (CL_PROGRAM_BINARY_TYPE_EXECUTABLE == this->programBinaryType) {
        // outBinary is null for a size query; the native binary call accepts that.
        return L0ToClResultMapper(zeModuleGetNativeBinary(this->getModuleHandle(rootDeviceIndex), outSize, outBinary));
    }
    *outSize = packedIrBinary.size();
    if (outBinary && false == packedIrBinary.empty()) {
        memcpy_s(outBinary, packedIrBinary.size(), packedIrBinary.data(), packedIrBinary.size());
    }
    return CL_SUCCESS;
}

cl_int Program::getInfo(cl_program_info paramName, size_t paramValueSize,
                        void *paramValue, size_t *paramValueSizeRet) {
    cl_int retVal = CL_SUCCESS;
    const void *pSrc = nullptr;
    size_t srcSize = GetInfo::invalidSourceSize;
    StackVec<size_t, 1> binarySizes;
    const auto &clDevices = context->getClDevices();
    const auto clDevicesSize = static_cast<cl_uint>(clDevices.size());
    auto requiredSize = clDevicesSize * sizeof(unsigned char *);
    size_t retSize = 0;
    cl_uint refCount = 0;
    cl_context clContext = context;
    cl_uint clFalse = CL_FALSE;
    std::vector<cl_device_id> devicesToExpose;
    size_t numKernels = 0u;
    std::string kernelNames;

    switch (paramName) {
    case CL_PROGRAM_CONTEXT:
        pSrc = &clContext;
        retSize = srcSize = sizeof(clContext);
        break;

    case CL_PROGRAM_NUM_DEVICES:
        pSrc = &clDevicesSize;
        retSize = srcSize = sizeof(clDevicesSize);
        break;

    case CL_PROGRAM_DEVICES:
        devicesToExpose.assign(clDevices.begin(), clDevices.end());
        pSrc = devicesToExpose.data();
        retSize = srcSize = devicesToExpose.size() * sizeof(cl_device_id);
        break;

    case CL_PROGRAM_REFERENCE_COUNT:
        refCount = static_cast<cl_uint>(this->getReference());
        retSize = srcSize = sizeof(refCount);
        pSrc = &refCount;
        break;

    case CL_PROGRAM_SOURCE:
        pSrc = source.c_str();
        retSize = srcSize = strlen(source.c_str()) + 1;
        break;
    case CL_PROGRAM_IL:
        if (CreatedFrom::il != createdFrom) {
            if (paramValueSizeRet) {
                *paramValueSizeRet = 0;
            }
            return CL_SUCCESS;
        }
        pSrc = irBinary.data();
        retSize = srcSize = irBinary.size();
        break;
    case CL_PROGRAM_DEBUG_INFO_SIZES_INTEL:
        break;

    case CL_PROGRAM_BINARIES: {
        if (!paramValue) {
            retSize = requiredSize;
            srcSize = 0u;
            break;
        }
        if (paramValueSize < requiredSize) {
            retVal = CL_INVALID_VALUE;
            break;
        }
        auto outputBinaries = reinterpret_cast<unsigned char **>(paramValue);
        const auto packedIrBinary = this->packIrBinary();
        size_t scratchSize = 0u;
        for (auto i = 0u; i < clDevicesSize; i++) {
            if (outputBinaries[i] == nullptr) {
                continue;
            }
            auto rootDeviceIndex = clDevices[i]->getRootDeviceIndex();
            if (cl_int binaryResult = this->getDeviceBinary(rootDeviceIndex, packedIrBinary, &scratchSize, outputBinaries[i]); CL_SUCCESS != binaryResult) {
                return binaryResult;
            }
        }
        GetInfo::setParamValueReturnSize(paramValueSizeRet, requiredSize, GetInfoStatus::success);
        return CL_SUCCESS;
    }
    case CL_PROGRAM_BINARY_SIZES: {
        binarySizes.resize(clDevicesSize, 0u);
        const auto packedIrBinary = this->packIrBinary();
        for (auto i = 0u; i < clDevicesSize; i++) {
            auto rootDeviceIndex = clDevices[i]->getRootDeviceIndex();
            this->getDeviceBinary(rootDeviceIndex, packedIrBinary, &binarySizes[i], nullptr);
        }

        pSrc = binarySizes.data();
        retSize = srcSize = binarySizes.size() * sizeof(size_t);
        break;
    }

    case CL_PROGRAM_DEBUG_INFO_INTEL:
        retVal = CL_INVALID_VALUE;
        break;
    case CL_PROGRAM_NUM_KERNELS:
        if (nullptr == this->getModuleHandle()) {
            retVal = CL_INVALID_PROGRAM_EXECUTABLE;
        } else {
            numKernels = getUserKernelNames().size();
            pSrc = &numKernels;
            retSize = srcSize = sizeof(numKernels);
        }
        break;
    case CL_PROGRAM_KERNEL_NAMES:
        if (nullptr == this->getModuleHandle()) {
            retVal = CL_INVALID_PROGRAM_EXECUTABLE;
        } else {
            kernelNames = ConstStringRef(";").join(getUserKernelNames());
            retSize = srcSize = kernelNames.length() + 1;
            pSrc = kernelNames.c_str();
        }
        break;

    case CL_PROGRAM_SCOPE_GLOBAL_CTORS_PRESENT:
    case CL_PROGRAM_SCOPE_GLOBAL_DTORS_PRESENT:
        retSize = srcSize = sizeof(clFalse);
        pSrc = &clFalse;
        break;

    default:
        retVal = CL_INVALID_VALUE;
        break;
    }

    return finishGetInfo(retVal, paramValue, paramValueSize, pSrc, srcSize, retSize, paramValueSizeRet);
}

cl_int Program::getBuildInfo(const ClDevice &device, cl_program_build_info paramName, size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet) {
    cl_int retVal = CL_SUCCESS;
    const void *pSrc = nullptr;
    size_t srcSize = GetInfo::invalidSourceSize;
    size_t retSize = 0;
    size_t globalVariablesSize = 0;

    const auto rootDeviceIndex = device.getRootDeviceIndex();
    auto l0Module = L0::Module::fromHandle(this->getModuleHandle(rootDeviceIndex));

    switch (paramName) {
    case CL_PROGRAM_BUILD_STATUS:
        srcSize = retSize = sizeof(cl_build_status);
        pSrc = &buildStatus;
        break;

    case CL_PROGRAM_BUILD_OPTIONS:
        srcSize = retSize = strlen(options.c_str()) + 1;
        pSrc = options.c_str();
        break;
    case CL_PROGRAM_BUILD_LOG: {
        const auto l0BuildLog = L0::ModuleBuildLog::fromHandle(this->getDeviceModule(rootDeviceIndex).buildLog);
        const char *buildLog = l0BuildLog ? l0BuildLog->getBuildLog() : "";
        pSrc = buildLog;
        srcSize = retSize = strlen(buildLog) + 1;
        break;
    }
    case CL_PROGRAM_BINARY_TYPE:
        srcSize = retSize = sizeof(cl_program_binary_type);
        pSrc = &programBinaryType;
        break;
    case CL_PROGRAM_BUILD_GLOBAL_VARIABLE_TOTAL_SIZE: {
        if (CL_BUILD_SUCCESS != buildStatus || nullptr == l0Module) {
            return CL_INVALID_PROGRAM;
        }
        std::vector<ze_module_handle_t> underlyingModuleHandles;
        L0::ModulesPackage::gatherAllUnderlyingModuleHandles(std::span(&l0Module, 1), underlyingModuleHandles);
        for (const auto underlyingModuleHandle : underlyingModuleHandles) {
            globalVariablesSize += getGlobalVariablesTotalSize(*static_cast<L0::ModuleImp *>(L0::Module::fromHandle(underlyingModuleHandle)));
        }
        srcSize = retSize = sizeof(globalVariablesSize);
        pSrc = &globalVariablesSize;
        break;
    }
    default:
        retVal = CL_INVALID_VALUE;
        break;
    }

    return finishGetInfo(retVal, paramValue, paramValueSize, pSrc, srcSize, retSize, paramValueSizeRet);
}

} // namespace LEO
} // namespace NEO
