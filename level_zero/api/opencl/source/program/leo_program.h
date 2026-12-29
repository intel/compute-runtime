/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/utilities/const_stringref.h"

#include "level_zero/api/opencl/source/api/leo_cl_types.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/core/source/module/module_imp.h"

#include <atomic>
#include <map>
#include <ranges>
#include <span>
#include <vector>

namespace NEO {
namespace LEO {

class Program;

template <>
struct OpenCLObjectMapper<_cl_program> {
    using DerivedType = Program;
};

class Program : public BaseObject<_cl_program> {
    /**
     * OpenCL program compilation / linking / build paths:
     *
     *
     *   [OpenCL C] ---compile---> [SPIR-V] ---.
     *                                         |
     *   import [SPIR-V]  -- (as link input) --+--- N x [SPIR-V]  (any number,
     *   import [LLVM BC] -- (as link input) --+--- N x [LLVM BC]  any mix)
     *                                         |         |
     *                                         |         +--- link -----------> [Gen Binary]
     *                                         |         |
     *                                         |         +--- link (lib) -----> [LLVM BC Library]
     *                                         |                                      |
     *                                         '---------- (reusable as link input) --'
     *
     *   import [Gen Binary] ------------------------> [Gen Binary]
     *
     *   [OpenCL C] ---build---> ([SPIR-V])* --------> [Gen Binary]
     *                              ^ impl detail
     *
     *   * SPIR-V is an internal implementation detail of the build path;
     *     it is not exposed to the caller.
     */
  public:
    static constexpr cl_ulong objectMagic = 0x5651C89100AAACFELL;
    enum class CreatedFrom {
        source,
        il,
        binary,
        unknown
    };

    Program(Context *context, cl_uint count, const char **strings, const size_t *lengths);
    Program(Context *context);
    Program() = delete;
    ~Program() override;

    cl_int getInfo(cl_program_info paramName, size_t paramValueSize,
                   void *paramValue, size_t *paramValueSizeRet);

    cl_int getBuildInfo(const ClDevice &device, cl_program_build_info paramName,
                        size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet);

    cl_int createFromBinaryOrIl(cl_device_id device, size_t length, const unsigned char *binary);
    cl_int buildFromSource(const char *options);
    cl_int compileFromSourceWithHeaders(const char *options, cl_uint numInputHeaders,
                                        const cl_program *inputHeaders, const char **headerIncludeNames);
    cl_int buildFromIL(const char *options);
    cl_int link(const char *options, cl_uint numInputPrograms, const cl_program *inputPrograms);
    cl_int setProgramSpecializationConstant(cl_uint specId, size_t specSize, const void *specValue);
    void setProgramBinaryType(cl_program_binary_type programBinaryType) { this->programBinaryType = programBinaryType; }
    void setBuildStatus(cl_build_status buildStatus) { this->buildStatus = buildStatus; }
    void setBuildLogHandle(uint32_t rootDeviceIndex, ze_module_build_log_handle_t buildLogHandle) { this->deviceModules[rootDeviceIndex].buildLog = buildLogHandle; }
    void setModuleHandle(uint32_t rootDeviceIndex, ze_module_handle_t moduleHandle) { this->deviceModules[rootDeviceIndex].module = moduleHandle; }
    void retainForKernel() { this->attachedKernelsCount++; }
    void releaseForKernel() {
        UNRECOVERABLE_IF(0u == this->attachedKernelsCount);
        this->attachedKernelsCount--;
    }
    bool hasAttachedKernels() const { return 0u != this->attachedKernelsCount; }

    CreatedFrom getCreatedFrom() const { return this->createdFrom; }
    Context *getContext() const { return this->context; }
    std::string_view getSource() const { return this->source; }
    std::span<const uint8_t> getIrBinary() const { return this->irBinary; }
    bool getIsSpirv() const { return this->isSpirv; }
    bool getAllowNonUniform() const { return this->allowNonUniform; }
    ze_module_handle_t getModuleHandle() const;
    ze_module_handle_t getModuleHandle(uint32_t rootDeviceIndex) const;
    auto getModuleHandles() const {
        return this->deviceModules |
               std::views::filter([](const auto &entry) { return nullptr != entry.second.module; }) |
               std::views::transform([](const auto &entry) { return std::pair{entry.first, entry.second.module}; });
    }
    std::vector<ConstStringRef> getUserKernelNames() const;
    L0::ModuleImp *getL0Object() const { return static_cast<L0::ModuleImp *>(L0::Module::fromHandle(this->getModuleHandle())); }
    L0::ModuleImp *getL0Object(uint32_t rootDeviceIndex) const { return static_cast<L0::ModuleImp *>(L0::Module::fromHandle(this->getModuleHandle(rootDeviceIndex))); }
    static bool isValidCallback(void(CL_CALLBACK *funcNotify)(cl_program program, void *userData), void *userData);
    void invokeCallback(void(CL_CALLBACK *funcNotify)(cl_program program, void *userData), void *userData);

    // clBuildProgram / clCompileProgram: dispatch on createdFrom, drive the CL_BUILD_ERROR ->
    // CL_BUILD_SUCCESS transition, and invoke the notify callback once.
    cl_int build(const char *options,
                 void(CL_CALLBACK *funcNotify)(cl_program program, void *userData), void *userData);
    cl_int compile(const char *options, cl_uint numInputHeaders,
                   const cl_program *inputHeaders, const char **headerIncludeNames,
                   void(CL_CALLBACK *funcNotify)(cl_program program, void *userData), void *userData);

  protected:
    struct DeviceModule {
        ze_module_handle_t module = nullptr;
        ze_module_build_log_handle_t buildLog = nullptr;
    };

    // ze_module_constants_t together with the arrays it points at; L0 takes each value by pointer.
    struct ModuleConstants : NonCopyableClass {
        explicit ModuleConstants(const specConstValuesMap &specConstantsValues);
        std::vector<uint32_t> ids;
        std::vector<uint64_t> values;
        std::vector<const void *> valuesPtrs;
        ze_module_constants_t desc{};
    };
    ModuleConstants getCompiledModuleConstants();

    // buildFailureCode is the CL error this build action reports when L0 fails the module build/link
    // (clBuildProgram/clCompileProgram/clLinkProgram each have a distinct one); other L0 errors map
    // through the generic L0ToClResultMapper.
    cl_int buildModulesForContextDevices(ze_module_desc_t &moduleDescription, cl_int buildFailureCode);
    ze_module_desc_t getSourceModuleDesc(const char *options) const;
    // Builds the OpenCL-C contract options carried in ze_module_ocl_extensions_exp_desc_t.
    std::string computeOclCContractInternalOptions(const std::string &buildOptions) const;
    static cl_int mapModuleBuildResult(ze_result_t ret, cl_int buildFailureCode);
    cl_int populateIrBinaryFromModule();
    cl_int captureIrAs(cl_program_binary_type binaryType);
    bool areModulesLinkedFully() const;
    cl_int createFromIr(std::span<const uint8_t> ir, cl_program_binary_type binaryType, CreatedFrom irCreatedFrom);
    cl_int finishBuild(cl_int retVal, const char *options,
                       void(CL_CALLBACK *funcNotify)(cl_program program, void *userData), void *userData);
    std::vector<uint8_t> packIrBinary() const;
    cl_int linkModulesFully();
    cl_int requireModulesLinkedFullyForBuild();
    // Reads the per-device program binary (native gen binary for EXECUTABLE, IR otherwise).
    // outSize always receives the size; when outBinary is non-null the bytes are copied out.
    cl_int getDeviceBinary(uint32_t rootDeviceIndex, std::span<const uint8_t> packedIrBinary, size_t *outSize, unsigned char *outBinary);
    void resetModules();
    void destroyModules();
    DeviceModule getDeviceModule(uint32_t rootDeviceIndex) const;

    specConstValuesMap specConstantsValues;
    // Snapshot taken by clCompileProgram; clLinkProgram uses it instead of the current values.
    specConstValuesMap compiledSpecConstantsValues;
    std::mutex specializationConstantsMutex;
    std::string source{};
    std::string options{};
    Context *context = nullptr;
    std::map<uint32_t, DeviceModule> deviceModules{};
    std::vector<uint8_t> irBinary;
    cl_program_binary_type programBinaryType = CL_PROGRAM_BINARY_TYPE_NONE;
    CreatedFrom createdFrom = CreatedFrom::unknown;
    cl_build_status buildStatus = CL_BUILD_NONE;
    bool isSpirv = false;
    bool allowNonUniform = false;
    bool createdFromIrBinary = false;
    std::atomic<uint32_t> attachedKernelsCount = 0u;
};

static_assert(NEO::NonCopyableAndNonMovable<Program>);

} // namespace LEO
} // namespace NEO
