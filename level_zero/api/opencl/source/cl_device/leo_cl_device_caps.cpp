/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/compiler_interface/oclc_extensions.h"
#include "shared/source/compiler_interface/tokenized_string.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/string.h"
#include "shared/source/kernel/kernel_properties.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/os_interface/driver_info.h"
#include "shared/source/utilities/buffer_pool_allocator.inl"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/command_buffer/leo_command_buffer.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"

#include "driver_version.h"
#include "spirv/unified1/spirv.hpp"

#include <algorithm>

namespace NEO {
namespace LEO {

static constexpr cl_device_fp_config defaultFpFlags = static_cast<cl_device_fp_config>(CL_FP_ROUND_TO_NEAREST |
                                                                                       CL_FP_ROUND_TO_ZERO |
                                                                                       CL_FP_ROUND_TO_INF |
                                                                                       CL_FP_INF_NAN |
                                                                                       CL_FP_DENORM |
                                                                                       CL_FP_FMA);

static constexpr cl_device_fp_atomic_capabilities_ext defaultFpAtomicCapabilities = static_cast<cl_device_fp_atomic_capabilities_ext>(CL_DEVICE_GLOBAL_FP_ATOMIC_LOAD_STORE_EXT |
                                                                                                                                      CL_DEVICE_LOCAL_FP_ATOMIC_LOAD_STORE_EXT);

void ClDevice::setupFp64Flags() {
    auto &hwInfo = getHardwareInfo();

    if (debugManager.flags.OverrideDefaultFP64Settings.get() == 1) {
        deviceInfo.singleFpConfig = static_cast<cl_device_fp_config>(CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT);
        deviceInfo.doubleFpConfig = defaultFpFlags;
        deviceInfo.nativeVectorWidthDouble = 1;
        deviceInfo.preferredVectorWidthDouble = 1;
    } else if (debugManager.flags.OverrideDefaultFP64Settings.get() == -1) {
        if (hwInfo.capabilityTable.ftrSupportsFP64) {
            deviceInfo.doubleFpConfig = defaultFpFlags;
            deviceInfo.nativeVectorWidthDouble = 1;
            deviceInfo.preferredVectorWidthDouble = 1;
        } else {
            if (hwInfo.capabilityTable.ftrSupportsFP64Emulation) {
                if (debugManager.flags.NEO_FP64_EMULATION.get()) {
                    deviceInfo.doubleFpConfig = defaultFpFlags | CL_FP_SOFT_FLOAT;
                    deviceInfo.nativeVectorWidthDouble = 1;
                    deviceInfo.preferredVectorWidthDouble = 1;
                }
            } else {
                deviceInfo.doubleFpConfig = 0;
                deviceInfo.nativeVectorWidthDouble = 0;
                deviceInfo.preferredVectorWidthDouble = 0;
            }
        }

        deviceInfo.singleFpConfig = static_cast<cl_device_fp_config>(
            hwInfo.capabilityTable.ftrSupports64BitMath
                ? CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT
                : 0);
    }
}

void ClDevice::initializeCaps() {
    auto &hwInfo = getHardwareInfo();
    auto &rootDeviceEnvironment = getRootDeviceEnvironment();
    auto &compilerProductHelper = rootDeviceEnvironment.getHelper<CompilerProductHelper>();
    auto &productHelper = rootDeviceEnvironment.getHelper<ProductHelper>();
    auto &gfxCoreHelper = rootDeviceEnvironment.getHelper<GfxCoreHelper>();
    auto &sharedDeviceInfo = getSharedDeviceInfo();
    auto driverInfo = getDriverInfo();
    deviceExtensions = compilerProductHelper.getDeviceExtensions(hwInfo);

    driverVersion = NEO_OCL_DRIVER_VERSION;

    if (debugManager.flags.OverrideDeviceName.get() != "unk") {
        name.assign(debugManager.flags.OverrideDeviceName.get().c_str());
    } else {
        name = sharedDeviceInfo.name;
        if (driverInfo) {
            name.assign(driverInfo->getDeviceName(name).c_str());
        }
    }

    if (driverInfo) {
        driverVersion.assign(driverInfo->getVersion(driverVersion).c_str());
        sharingFactory.verifyExtensionSupport(driverInfo);
    }

    deviceInfo.name = name.c_str();
    deviceInfo.driverVersion = driverVersion.c_str();

    setupFp64Flags();

    deviceInfo.vendor = "Intel(R) Corporation";
    deviceInfo.profile = "FULL_PROFILE";
    deviceInfo.clVersion = "OpenCL 3.0 LEO ";
    deviceInfo.clCVersion = "OpenCL C 1.2 ";
    deviceInfo.numericClVersion = CL_MAKE_VERSION(3, 0, 0);
    deviceInfo.latestConformanceVersionPassed = "v2026-06-04-00";
    initializeOpenclCAllVersions();
    deviceInfo.spirVersions = "";
    initializeILsWithVersion();

    deviceInfo.independentForwardProgress = hwInfo.capabilityTable.supportsIndependentForwardProgress;

    auto simdSizeUsed = debugManager.flags.UseMaxSimdSizeToDeduceMaxWorkgroupSize.get()
                            ? CommonConstants::maximalSimdSize
                            : hwInfo.caps.minimalSimdSize;

    // calculate a maximum number of subgroups in a workgroup (for the required SIMD size)
    deviceInfo.maxNumOfSubGroups = static_cast<uint32_t>(sharedDeviceInfo.maxWorkGroupSize / simdSizeUsed);

    uint32_t fp32Caps = 0u;
    compilerProductHelper.getKernelFp32AtomicCapabilities(fp32Caps);
    deviceInfo.halfFpAtomicCapabilities = hwInfo.caps.kernelFp16AtomicCapabilities;
    deviceInfo.singleFpAtomicCapabilities = fp32Caps;

    const cl_device_fp_atomic_capabilities_ext optionalFP64AtomicCapabilities = static_cast<cl_device_fp_atomic_capabilities_ext>(
        CL_DEVICE_GLOBAL_FP_ATOMIC_ADD_EXT | CL_DEVICE_GLOBAL_FP_ATOMIC_MIN_MAX_EXT |
        CL_DEVICE_LOCAL_FP_ATOMIC_ADD_EXT | CL_DEVICE_LOCAL_FP_ATOMIC_MIN_MAX_EXT);

    deviceInfo.doubleFpAtomicCapabilities = deviceInfo.doubleFpConfig != 0u ? defaultFpAtomicCapabilities | optionalFP64AtomicCapabilities : 0;
    static_assert(CL_DEVICE_GLOBAL_FP_ATOMIC_LOAD_STORE_EXT == FpAtomicExtFlags::globalLoadStore, "Mismatch between internal and API - specific capabilities.");
    static_assert(CL_DEVICE_GLOBAL_FP_ATOMIC_ADD_EXT == FpAtomicExtFlags::globalAdd, "Mismatch between internal and API - specific capabilities.");
    static_assert(CL_DEVICE_GLOBAL_FP_ATOMIC_MIN_MAX_EXT == FpAtomicExtFlags::globalMinMax, "Mismatch between internal and API - specific capabilities.");
    static_assert(CL_DEVICE_LOCAL_FP_ATOMIC_LOAD_STORE_EXT == FpAtomicExtFlags::localLoadStore, "Mismatch between internal and API - specific capabilities.");
    static_assert(CL_DEVICE_LOCAL_FP_ATOMIC_ADD_EXT == FpAtomicExtFlags::localAdd, "Mismatch between internal and API - specific capabilities.");
    static_assert(CL_DEVICE_LOCAL_FP_ATOMIC_MIN_MAX_EXT == FpAtomicExtFlags::localMinMax, "Mismatch between internal and API - specific capabilities.");

    if (debugManager.flags.EnableNV12.get() && hwInfo.capabilityTable.supportsImages) {
        deviceInfo.nv12Extension = true;
    }
    if (debugManager.flags.EnablePackedYuv.get() && hwInfo.capabilityTable.supportsImages) {
        deviceInfo.packedYuvExtension = true;
    }

    auto sharingAllowed = (getNumGenericSubDevices() <= 1u) && hwInfo.capabilityTable.supportsImages;
    if (sharingAllowed) {
        deviceExtensions += sharingFactory.getExtensions(driverInfo);
    }

    PhysicalDevicePciBusInfo pciBusInfo{};
    if (driverInfo) {
        pciBusInfo = driverInfo->getPciBusInfo();
    }

    deviceInfo.pciBusInfo.pci_domain = pciBusInfo.pciDomain;
    deviceInfo.pciBusInfo.pci_bus = pciBusInfo.pciBus;
    deviceInfo.pciBusInfo.pci_device = pciBusInfo.pciDevice;
    deviceInfo.pciBusInfo.pci_function = pciBusInfo.pciFunction;

    if (isPciBusInfoValid()) {
        deviceExtensions += "cl_khr_pci_bus_info ";
    }

    if (CommandBuffer::isSupported()) {
        deviceExtensions += "cl_khr_command_buffer ";
    }

    if (isPeerAccessExtensionSupported()) {
        deviceExtensions += "cl_intel_peer_access ";
    }

    deviceExtensions += "cl_intel_level_zero_interop ";

    // LEO does not implement cl_intel_driver_diagnostics performance hints
    const std::string driverDiagnosticsExtension = "cl_intel_driver_diagnostics ";
    if (auto pos = deviceExtensions.find(driverDiagnosticsExtension); pos != std::string::npos) {
        deviceExtensions.erase(pos, driverDiagnosticsExtension.length());
    }

    deviceInfo.builtInKernels = "";

    deviceInfo.deviceType = CL_DEVICE_TYPE_GPU;
    deviceInfo.endianLittle = 1;
    deviceInfo.hostUnifiedMemory = (false == gfxCoreHelper.isLocalMemoryEnabled(hwInfo));
    deviceInfo.deviceAvailable = CL_TRUE;
    deviceInfo.compilerAvailable = CL_TRUE;
    if (!rootDeviceEnvironment.isExposeSingleDeviceMode()) {
        deviceInfo.partitionMaxSubDevices = getDevice().getNumSubDevices();
    }
    if (deviceInfo.partitionMaxSubDevices > 0) {
        deviceInfo.partitionProperties[0] = CL_DEVICE_PARTITION_BY_AFFINITY_DOMAIN;
        deviceInfo.partitionAffinityDomain = CL_DEVICE_AFFINITY_DOMAIN_NUMA | CL_DEVICE_AFFINITY_DOMAIN_NEXT_PARTITIONABLE;
    }
    deviceInfo.preferredVectorWidthChar = DeviceVectorWidthConstants::charWidth;
    deviceInfo.preferredVectorWidthShort = DeviceVectorWidthConstants::shortWidth;
    deviceInfo.preferredVectorWidthInt = DeviceVectorWidthConstants::intWidth;
    deviceInfo.preferredVectorWidthLong = DeviceVectorWidthConstants::longWidth;
    deviceInfo.preferredVectorWidthFloat = DeviceVectorWidthConstants::floatWidth;
    deviceInfo.preferredVectorWidthHalf = DeviceVectorWidthConstants::halfWidth;
    deviceInfo.nativeVectorWidthChar = DeviceVectorWidthConstants::charWidth;
    deviceInfo.nativeVectorWidthShort = DeviceVectorWidthConstants::shortWidth;
    deviceInfo.nativeVectorWidthInt = DeviceVectorWidthConstants::intWidth;
    deviceInfo.nativeVectorWidthLong = DeviceVectorWidthConstants::longWidth;
    deviceInfo.nativeVectorWidthFloat = DeviceVectorWidthConstants::floatWidth;
    deviceInfo.nativeVectorWidthHalf = DeviceVectorWidthConstants::halfWidth;
    deviceInfo.maxReadWriteImageArgs = hwInfo.capabilityTable.supportsImages ? 128 : 0;
    deviceInfo.executionCapabilities = CL_EXEC_KERNEL;

    // copy system info to prevent misaligned reads
    const auto systemInfo = hwInfo.gtSystemInfo;

    const auto subDevicesCount = std::max(getNumGenericSubDevices(), 1u);
    deviceInfo.globalMemCacheSize = systemInfo.L3CacheSizeInKb * MemoryConstants::kiloByte * subDevicesCount;

    deviceInfo.globalMemCacheType = CL_READ_WRITE_CACHE;
    deviceInfo.memBaseAddressAlign = 1024;
    deviceInfo.minDataTypeAlignSize = 128;

    deviceInfo.preferredInteropUserSync = 1u;

    // OpenCL 1.2 requires 128MB minimum

    deviceInfo.maxConstantBufferSize = sharedDeviceInfo.maxMemAllocSize;

    deviceInfo.maxWorkItemDimensions = 3;

    deviceInfo.maxComputUnits = systemInfo.EUCount * subDevicesCount;

    deviceInfo.maxConstantArgs = 8;
    deviceInfo.maxSliceCount = systemInfo.SliceCount;

    deviceInfo.singleFpConfig |= defaultFpFlags;

    deviceInfo.halfFpConfig = defaultFpFlags;

    PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "computeUnitsUsedForScratch: %d\n", sharedDeviceInfo.computeUnitsUsedForScratch);

    PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "hwInfo: {%d, %d}: (%d, %d, %d)\n",
                 systemInfo.EUCount,
                 systemInfo.ThreadCount,
                 systemInfo.MaxEuPerSubSlice,
                 systemInfo.MaxSlicesSupported,
                 systemInfo.MaxSubSlicesSupported);

    deviceInfo.localMemType = CL_LOCAL;

    deviceInfo.image3DMaxWidth = hwInfo.caps.max3dImageWidthOrHeight;
    deviceInfo.image3DMaxHeight = hwInfo.caps.max3dImageWidthOrHeight;

    // cl_khr_image2d_from_buffer
    deviceInfo.imagePitchAlignment = gfxCoreHelper.getPitchAlignmentForImage(rootDeviceEnvironment);
    deviceInfo.imageBaseAddressAlignment = 4;
    deviceInfo.queueOnHostProperties = CL_QUEUE_PROFILING_ENABLE | CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE;

    deviceInfo.pipeSupport = false;
    deviceInfo.maxPipeArgs = 0;
    deviceInfo.pipeMaxPacketSize = 0;
    deviceInfo.pipeMaxActiveReservations = 0;

    deviceInfo.atomicMemoryCapabilities = CL_DEVICE_ATOMIC_ORDER_RELAXED | CL_DEVICE_ATOMIC_SCOPE_WORK_GROUP | CL_DEVICE_ATOMIC_ORDER_ACQ_REL | CL_DEVICE_ATOMIC_ORDER_SEQ_CST |
                                          CL_DEVICE_ATOMIC_SCOPE_ALL_DEVICES | CL_DEVICE_ATOMIC_SCOPE_DEVICE;

    deviceInfo.atomicFenceCapabilities = CL_DEVICE_ATOMIC_ORDER_RELAXED | CL_DEVICE_ATOMIC_ORDER_ACQ_REL |
                                         CL_DEVICE_ATOMIC_SCOPE_WORK_GROUP | CL_DEVICE_ATOMIC_ORDER_SEQ_CST | CL_DEVICE_ATOMIC_SCOPE_ALL_DEVICES |
                                         CL_DEVICE_ATOMIC_SCOPE_DEVICE | CL_DEVICE_ATOMIC_SCOPE_WORK_ITEM;

    deviceInfo.nonUniformWorkGroupSupport = false;
    deviceInfo.workGroupCollectiveFunctionsSupport = true;
    deviceInfo.genericAddressSpaceSupport = true;

    deviceInfo.linkerAvailable = true;
    deviceInfo.svmCapabilities = CL_DEVICE_SVM_COARSE_GRAIN_BUFFER;
    auto reportFineGrained = hwInfo.capabilityTable.ftrSupportsCoherency;
    if (debugManager.flags.ForceFineGrainedSVMSupport.get() != -1) {
        reportFineGrained = !!debugManager.flags.ForceFineGrainedSVMSupport.get();
    }
    if (reportFineGrained) {
        deviceInfo.svmCapabilities |= static_cast<cl_device_svm_capabilities>(CL_DEVICE_SVM_FINE_GRAIN_BUFFER | CL_DEVICE_SVM_ATOMICS);
    }

    for (auto &engineGroup : this->getDevice().getRegularEngineGroups()) {
        cl_queue_family_properties_intel properties = {};
        properties.capabilities = getQueueFamilyCapabilities(engineGroup.engineGroupType);
        properties.count = static_cast<cl_uint>(engineGroup.engines.size());
        properties.properties = deviceInfo.queueOnHostProperties;
        getQueueFamilyName(properties.name, engineGroup.engineGroupType);
        deviceInfo.queueFamilyProperties.push_back(properties);
    }

    constexpr std::array<uint32_t, 4> supportedThreadArbitrationPolicies{CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_OLDEST_FIRST_INTEL, CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_ROUND_ROBIN_INTEL, CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_AFTER_DEPENDENCY_ROUND_ROBIN_INTEL, CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_STALL_BASED_ROUND_ROBIN_INTEL};
    for (const auto policy : supportedThreadArbitrationPolicies) {
        deviceInfo.supportedThreadArbitrationPolicies.push_back(policy);
    }

    deviceInfo.maxGlobalVariableSize = 64 * MemoryConstants::kiloByte;
    deviceInfo.globalVariablePreferredTotalSize = static_cast<size_t>(sharedDeviceInfo.maxMemAllocSize);

    deviceInfo.planarYuvMaxWidth = 16384;
    deviceInfo.planarYuvMaxHeight = hwInfo.caps.planarYuvMaxHeight;

    deviceInfo.internalDriverVersion = CL_DEVICE_DRIVER_VERSION_INTEL_NEO1;

    deviceInfo.preferredGlobalAtomicAlignment = MemoryConstants::cacheLineSize;
    deviceInfo.preferredLocalAtomicAlignment = MemoryConstants::cacheLineSize;
    deviceInfo.preferredPlatformAtomicAlignment = MemoryConstants::cacheLineSize;

    deviceInfo.preferredWorkGroupSizeMultiple = gfxCoreHelper.isFusedEuDispatchEnabled(hwInfo, false)
                                                    ? CommonConstants::maximalSimdSize * 2
                                                    : CommonConstants::maximalSimdSize;

    deviceInfo.hostMemCapabilities = productHelper.getHostMemCapabilities();
    deviceInfo.deviceMemCapabilities = productHelper.getDeviceMemCapabilities();

    const bool isKmdMigrationAvailable{getMemoryManager()->isKmdMigrationAvailable(getRootDeviceIndex())};
    deviceInfo.singleDeviceSharedMemCapabilities = productHelper.getSingleDeviceSharedMemCapabilities(isKmdMigrationAvailable);
    deviceInfo.crossDeviceSharedMemCapabilities = productHelper.getCrossDeviceSharedMemCapabilities();
    deviceInfo.sharedSystemMemCapabilities = productHelper.getSharedSystemMemCapabilities(&hwInfo);

    deviceInfo.integerDotCapabilities = CL_DEVICE_INTEGER_DOT_PRODUCT_INPUT_4x8BIT_KHR | CL_DEVICE_INTEGER_DOT_PRODUCT_INPUT_4x8BIT_PACKED_KHR;
    deviceInfo.integerDotAccelerationProperties8Bit = {
        CL_TRUE,  // signed_accelerated;
        CL_TRUE,  // unsigned_accelerated;
        CL_TRUE,  // mixed_signedness_accelerated;
        CL_TRUE,  // accumulating_saturating_signed_accelerated;
        CL_TRUE,  // accumulating_saturating_unsigned_accelerated;
        CL_TRUE}; // accumulating_saturating_mixed_signedness_accelerated;
    deviceInfo.integerDotAccelerationProperties4x8BitPacked = {
        CL_TRUE,  // signed_accelerated;
        CL_TRUE,  // unsigned_accelerated;
        CL_TRUE,  // mixed_signedness_accelerated;
        CL_TRUE,  // accumulating_saturating_signed_accelerated;
        CL_TRUE,  // accumulating_saturating_unsigned_accelerated;
        CL_TRUE}; // accumulating_saturating_mixed_signedness_accelerated;

    this->initializeOsSpecificCaps();
    deviceInfo.deviceExtensions = deviceExtensions.c_str();
    getOpenclCFeaturesList(hwInfo, deviceInfo.openclCFeatures);
}

void ClDevice::initializeExtensionsWithVersion() {
    const auto deviceExtensionsVector = CompilerOptions::tokenize(deviceExtensions);
    deviceInfo.extensionsWithVersion.reserve(deviceExtensionsVector.size());
    for (const auto &deviceExtension : deviceExtensionsVector) {
        const std::string extensionName = deviceExtension.str();
        cl_name_version deviceExtensionWithVersion;
        deviceExtensionWithVersion.version = getOclCExtensionVersion(extensionName, CL_MAKE_VERSION(1u, 0, 0));
        strcpy_s(deviceExtensionWithVersion.name, CL_NAME_VERSION_MAX_NAME_SIZE, extensionName.c_str());
        deviceInfo.extensionsWithVersion.push_back(deviceExtensionWithVersion);
    }
}

void ClDevice::initializeOpenclCAllVersions() {
    auto deviceOpenCLCVersions = this->getCompilerProductHelper().getDeviceOpenCLCVersions({3, 0});
    cl_name_version openClCVersion;
    strcpy_s(openClCVersion.name, CL_NAME_VERSION_MAX_NAME_SIZE, "OpenCL C");

    for (auto &ver : deviceOpenCLCVersions) {
        openClCVersion.version = CL_MAKE_VERSION(ver.major, ver.minor, 0);
        deviceInfo.openclCAllVersions.push_back(openClCVersion);
    }
}

void ClDevice::initializeILsWithVersion() {
    const auto ilsVector = CompilerOptions::tokenize(getSharedDeviceInfo().ilVersion);
    deviceInfo.ilsWithVersion.reserve(ilsVector.size());
    for (const auto &ilToken : ilsVector) {
        const std::string il = ilToken.str();
        size_t majorVersionPos = il.find_last_of('_');
        size_t minorVersionPos = il.find_last_of('.');
        if (majorVersionPos != std::string::npos && minorVersionPos != std::string::npos) {
            cl_name_version ilWithVersion;
            uint32_t majorVersion = static_cast<uint32_t>(std::stoul(il.substr(majorVersionPos + 1)));
            uint32_t minorVersion = static_cast<uint32_t>(std::stoul(il.substr(minorVersionPos + 1)));
            strcpy_s(ilWithVersion.name, CL_NAME_VERSION_MAX_NAME_SIZE, il.substr(0, majorVersionPos).c_str());
            ilWithVersion.version = CL_MAKE_VERSION(majorVersion, minorVersion, 0);
            deviceInfo.ilsWithVersion.push_back(ilWithVersion);
        }
    }
}

void ClDevice::initializeSpirvQueriesOnce() {
    std::call_once(spirvQueriesInitialized, [this]() {
        this->initializeSpirvQueries();
    });
}

void ClDevice::initializeSpirvQueries() {
    deviceInfo.spirvExtendedInstructionSets.push_back("OpenCL.std");

    const auto extVector = CompilerOptions::tokenize(deviceExtensions);
    const auto hasExtension = [&extVector](const char *extension) {
        return std::find(extVector.begin(), extVector.end(), extension) != extVector.end();
    };
    constexpr cl_device_fp_atomic_capabilities_ext fpAtomicAddMask = CL_DEVICE_GLOBAL_FP_ATOMIC_ADD_EXT | CL_DEVICE_LOCAL_FP_ATOMIC_ADD_EXT;
    constexpr cl_device_fp_atomic_capabilities_ext fpAtomicMinMaxMask = CL_DEVICE_GLOBAL_FP_ATOMIC_MIN_MAX_EXT | CL_DEVICE_LOCAL_FP_ATOMIC_MIN_MAX_EXT;

    deviceInfo.spirvCapabilities = getDevice().getSpirvBaseCapabilities();

    if (deviceInfo.maxReadWriteImageArgs != 0) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityImageReadWrite);
    }

    if (deviceInfo.genericAddressSpaceSupport == CL_TRUE) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGenericPointer);
    }

    if (deviceInfo.maxNumOfSubGroups != 0 || deviceInfo.workGroupCollectiveFunctionsSupport == CL_TRUE) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGroups);
    }

    if (deviceInfo.maxNumOfSubGroups != 0) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilitySubgroupDispatch);
    }

    if (hasExtension("cl_khr_fp16")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityFloat16);
    }

    if (hasExtension("cl_khr_fp64")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityFloat64);
    }

    if (hasExtension("cl_khr_int64_base_atomics") ||
        hasExtension("cl_khr_int64_extended_atomics")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityInt64Atomics);
    }

    if (hasExtension("cl_khr_mipmap_image") &&
        hasExtension("cl_khr_mipmap_image_writes")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityImageMipmap);
    }

    if (hasExtension("cl_khr_subgroup_ballot")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGroupNonUniformBallot);
    }

    if (hasExtension("cl_khr_subgroup_clustered_reduce")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGroupNonUniformClustered);
    }

    if (hasExtension("cl_khr_subgroup_named_barrier")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityNamedBarrier);
    }

    if (hasExtension("cl_khr_subgroup_non_uniform_arithmetic")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGroupNonUniformArithmetic);
    }

    if (hasExtension("cl_khr_subgroup_non_uniform_vote")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGroupNonUniform);
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGroupNonUniformVote);
    }

    if (hasExtension("cl_khr_subgroup_shuffle")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGroupNonUniformShuffle);
    }

    if (hasExtension("cl_khr_subgroup_shuffle_relative")) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGroupNonUniformShuffleRelative);
    }

    if (hasExtension("cl_ext_float_atomics")) {
        if (deviceInfo.singleFpAtomicCapabilities & fpAtomicAddMask) {
            deviceInfo.spirvCapabilities.push_back(spv::CapabilityAtomicFloat32AddEXT);
        }
        if (deviceInfo.singleFpAtomicCapabilities & fpAtomicMinMaxMask) {
            deviceInfo.spirvCapabilities.push_back(spv::CapabilityAtomicFloat32MinMaxEXT);
        }
        if (deviceInfo.halfFpAtomicCapabilities & fpAtomicAddMask) {
            deviceInfo.spirvCapabilities.push_back(spv::CapabilityAtomicFloat16AddEXT);
        }
        if (deviceInfo.halfFpAtomicCapabilities & fpAtomicMinMaxMask) {
            deviceInfo.spirvCapabilities.push_back(spv::CapabilityAtomicFloat16MinMaxEXT);
        }
        if (deviceInfo.doubleFpAtomicCapabilities & fpAtomicAddMask) {
            deviceInfo.spirvCapabilities.push_back(spv::CapabilityAtomicFloat64AddEXT);
        }
        if (deviceInfo.doubleFpAtomicCapabilities & fpAtomicMinMaxMask) {
            deviceInfo.spirvCapabilities.push_back(spv::CapabilityAtomicFloat64MinMaxEXT);
        }

        if (deviceInfo.singleFpAtomicCapabilities & fpAtomicAddMask ||
            deviceInfo.doubleFpAtomicCapabilities & fpAtomicAddMask) {
            deviceInfo.spirvExtensions.push_back("SPV_EXT_shader_atomic_float_add");
        }
        if (deviceInfo.halfFpAtomicCapabilities & fpAtomicAddMask) {
            deviceInfo.spirvExtensions.push_back("SPV_EXT_shader_atomic_float16_add");
        }
        if (deviceInfo.singleFpAtomicCapabilities & fpAtomicMinMaxMask ||
            deviceInfo.halfFpAtomicCapabilities & fpAtomicMinMaxMask ||
            deviceInfo.doubleFpAtomicCapabilities & fpAtomicMinMaxMask) {
            deviceInfo.spirvExtensions.push_back("SPV_EXT_shader_atomic_float_min_max");
        }
    }

    if (hasExtension("cl_khr_integer_dot_product") &&
        (deviceInfo.integerDotCapabilities & CL_DEVICE_INTEGER_DOT_PRODUCT_INPUT_4x8BIT_KHR)) {
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityDotProductInput4x8Bit);
    }

    if (hasExtension("cl_khr_expect_assume")) {
        deviceInfo.spirvExtensions.push_back("SPV_KHR_expect_assume");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityExpectAssumeKHR);
    }

    if (hasExtension("cl_khr_extended_bit_ops")) {
        deviceInfo.spirvExtensions.push_back("SPV_KHR_bit_instructions");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityBitInstructions);
    }

    if (hasExtension("cl_khr_integer_dot_product")) {
        deviceInfo.spirvExtensions.push_back("SPV_KHR_integer_dot_product");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityDotProduct);
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityDotProductInput4x8BitPacked);
    }

    if (hasExtension("cl_khr_kernel_clock")) {
        deviceInfo.spirvExtensions.push_back("SPV_KHR_shader_clock");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityShaderClockKHR);
    }

    if (hasExtension("cl_khr_spirv_linkonce_odr")) {
        deviceInfo.spirvExtensions.push_back("SPV_KHR_linkonce_odr");
    }

    if (hasExtension("cl_khr_spirv_no_integer_wrap_decoration")) {
        deviceInfo.spirvExtensions.push_back("SPV_KHR_no_integer_wrap_decoration");
    }

    if (hasExtension("cl_khr_subgroup_rotate")) {
        deviceInfo.spirvExtensions.push_back("SPV_KHR_subgroup_rotate");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGroupNonUniformRotateKHR);
    }

    if (hasExtension("cl_khr_work_group_uniform_arithmetic")) {
        deviceInfo.spirvExtensions.push_back("SPV_KHR_uniform_group_instructions");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityGroupUniformArithmeticKHR);
    }

    if (hasExtension("cl_intel_bfloat16_conversions")) {
        deviceInfo.spirvExtensions.push_back("SPV_INTEL_bfloat16_conversion");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilityBFloat16ConversionINTEL);
    }

    if (hasExtension("cl_intel_spirv_device_side_avc_motion_estimation")) {
        deviceInfo.spirvExtensions.push_back("SPV_INTEL_device_side_avc_motion_estimation");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilitySubgroupAvcMotionEstimationChromaINTEL);
        deviceInfo.spirvCapabilities.push_back(spv::CapabilitySubgroupAvcMotionEstimationINTEL);
        deviceInfo.spirvCapabilities.push_back(spv::CapabilitySubgroupAvcMotionEstimationIntraINTEL);
    }

    if (hasExtension("cl_intel_spirv_media_block_io")) {
        deviceInfo.spirvExtensions.push_back("SPV_INTEL_media_block_io");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilitySubgroupImageMediaBlockIOINTEL);
    }

    if (hasExtension("cl_intel_spirv_subgroups")) {
        deviceInfo.spirvExtensions.push_back("SPV_INTEL_subgroups");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilitySubgroupBufferBlockIOINTEL);
        deviceInfo.spirvCapabilities.push_back(spv::CapabilitySubgroupImageBlockIOINTEL);
        deviceInfo.spirvCapabilities.push_back(spv::CapabilitySubgroupShuffleINTEL);
    }

    if (hasExtension("cl_intel_split_work_group_barrier")) {
        deviceInfo.spirvExtensions.push_back("SPV_INTEL_split_barrier");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilitySplitBarrierINTEL);
    }

    if (hasExtension("cl_intel_subgroup_buffer_prefetch")) {
        deviceInfo.spirvExtensions.push_back("SPV_INTEL_subgroup_buffer_prefetch");
        deviceInfo.spirvCapabilities.push_back(spv::CapabilitySubgroupBufferPrefetchINTEL);
    }

    getDevice().initializeSpirvQueries();
    const auto &sharedDeviceInfo = getSharedDeviceInfo();
    for (const auto &ext : sharedDeviceInfo.spirvExtensions) {
        if (std::find_if(deviceInfo.spirvExtensions.begin(), deviceInfo.spirvExtensions.end(),
                         [&ext](const char *existing) { return ext == existing; }) == deviceInfo.spirvExtensions.end()) {
            deviceInfo.spirvExtensions.push_back(ext.c_str());
        }
    }
    for (const auto cap : sharedDeviceInfo.spirvCapabilities) {
        if (std::find(deviceInfo.spirvCapabilities.begin(), deviceInfo.spirvCapabilities.end(), cap) == deviceInfo.spirvCapabilities.end()) {
            deviceInfo.spirvCapabilities.push_back(cap);
        }
    }
}

} // namespace LEO
} // namespace NEO
