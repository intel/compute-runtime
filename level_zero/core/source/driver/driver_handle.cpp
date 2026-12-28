/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/driver/driver_handle.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/sleep.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/memory_manager/unified_memory_pooling.h"
#include "shared/source/memory_manager/usm_pool_params.h"
#include "shared/source/os_interface/device_factory.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/os_library.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/staging_buffer_manager.h"

#include "level_zero/core/source/builtin/builtin_functions_lib.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver.h"
#include "level_zero/core/source/driver/experimental_extensions.h"
#include "level_zero/core/source/driver/extension_function_address.h"
#include "level_zero/core/source/driver/extension_injector.h"
#include "level_zero/core/source/driver/host_pointer_manager.h"
#include "level_zero/core/source/fabric/fabric.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/helpers/default_descriptors.h"
#include "level_zero/core/source/helpers/properties_parser.h"
#include "level_zero/core/source/image/image.h"
#include "level_zero/core/source/image/image_allocation_cache.h"
#include "level_zero/driver_experimental/zex_common.h"

#include "driver_version.h"

#include <algorithm>
#include <chrono>
#include <optional>
#include <thread>
#include <vector>

namespace L0 {

DriverHandle::DriverHandle() = default;

ze_result_t DriverHandle::createContext(const ze_context_desc_t *desc,
                                        uint32_t numDevices,
                                        ze_device_handle_t *phDevices,
                                        ze_context_handle_t *phContext) {
    Context *context = new Context(this);

    if (desc->pNext) {
        const ze_base_desc_t *extendedDesc = reinterpret_cast<const ze_base_desc_t *>(desc->pNext);
        std::optional<uint32_t> powerHint;
        if (extendedDesc->stype == ZE_STRUCTURE_TYPE_POWER_SAVING_HINT_EXP_DESC) {
            powerHint = reinterpret_cast<const ze_context_power_saving_hint_exp_desc_t *>(extendedDesc)->hint;
        } else if (extendedDesc->stype == ZE_STRUCTURE_TYPE_POWER_SAVING_HINT_EXT_DESC) {
            powerHint = reinterpret_cast<const ze_context_power_saving_hint_ext_desc_t *>(extendedDesc)->hint;
        }
        if (powerHint.has_value()) {
            if (powerHint.value() <= ZE_POWER_SAVING_HINT_TYPE_MAX) {
                context->setPowerHint(static_cast<uint8_t>(powerHint.value()));
            } else {
                delete context;
                return ZE_RESULT_ERROR_INVALID_ENUMERATION;
            }
        }
    }

    this->enableIpcHandleSharingByDefault = context->settings.enableIpcHandleSharingByDefault;

    *phContext = context->toHandle();
    context->initDeviceHandles(numDevices, phDevices);
    if (numDevices == 0) {
        for (auto device : this->devices) {
            auto neoDevice = device->getNEODevice();
            context->getDevices().emplace(neoDevice->getRootDeviceIndex(), device->toHandle());
            context->rootDeviceIndices.pushUnique(neoDevice->getRootDeviceIndex());
            context->deviceBitfields.emplace(neoDevice->getRootDeviceIndex(),
                                             neoDevice->getDeviceBitfield());
            context->addDeviceHandle(device->toHandle());
        }
    } else {
        for (uint32_t i = 0; i < numDevices; i++) {
            auto neoDevice = Device::fromHandle(phDevices[i])->getNEODevice();
            context->getDevices().emplace(neoDevice->getRootDeviceIndex(), phDevices[i]);
            context->rootDeviceIndices.pushUnique(neoDevice->getRootDeviceIndex());
            context->deviceBitfields.emplace(neoDevice->getRootDeviceIndex(),
                                             neoDevice->getDeviceBitfield());
        }
    }
    context->registerDeferredDeleterClient();

    return ZE_RESULT_SUCCESS;
}

NEO::MemoryManager *DriverHandle::getMemoryManager() {
    return this->memoryManager;
}

void DriverHandle::setMemoryManager(NEO::MemoryManager *memoryManager) {
    this->memoryManager = memoryManager;
}

NEO::SVMAllocsManager *DriverHandle::getSvmAllocsManager() {
    return this->svmAllocsManager;
}

NEO::StagingBufferManager *DriverHandle::getStagingBufferManager() {
    return this->stagingBufferManager.get();
}

ze_result_t DriverHandle::getApiVersion(ze_api_version_t *version) {
    *version = static_cast<ze_api_version_t>(ZE_MAKE_VERSION(NEO_L0_VERSION_MAJOR, NEO_L0_VERSION_MINOR));
    return ZE_RESULT_SUCCESS;
}

ze_result_t DriverHandle::getProperties(ze_driver_properties_t *properties) {
    uint32_t versionBuild = static_cast<uint32_t>(NEO_VERSION_BUILD);
    if (NEO::debugManager.flags.OverrideVersionBuild.get() > -1) {
        versionBuild = static_cast<uint32_t>(NEO::debugManager.flags.OverrideVersionBuild.get());
    }

    properties->driverVersion = DriverHandle::initialDriverVersionValue + versionBuild;
    if (NEO::debugManager.flags.OverrideDriverVersion.get() > -1) {
        properties->driverVersion = static_cast<uint32_t>(NEO::debugManager.flags.OverrideDriverVersion.get());
    }

    uint64_t uniqueId = (properties->driverVersion) | (uuidTimestamp & 0xFFFFFFFF00000000);
    memcpy_s(properties->uuid.id, sizeof(uniqueId), &uniqueId, sizeof(uniqueId));

    auto pNext = reinterpret_cast<ze_base_properties_t *>(properties->pNext);
    if (properties->stype != ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES) {
        pNext = nullptr;
    }
    while (pNext) {
        if (pNext->stype == ZE_STRUCTURE_TYPE_DRIVER_DDI_HANDLES_EXT_PROPERTIES && NEO::debugManager.flags.EnableDdiHandlesExtension.get()) {
            ze_driver_ddi_handles_ext_properties_t *pDdiHandlesExtProperties = reinterpret_cast<ze_driver_ddi_handles_ext_properties_t *>(pNext);
            pDdiHandlesExtProperties->flags = ze_driver_ddi_handle_ext_flag_t::ZE_DRIVER_DDI_HANDLE_EXT_FLAG_DDI_HANDLE_EXT_SUPPORTED;
        }
        pNext = reinterpret_cast<ze_base_properties_t *>(pNext->pNext);
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t DriverHandle::getIPCProperties(ze_driver_ipc_properties_t *pIPCProperties) {
    pIPCProperties->flags = ZE_IPC_PROPERTY_FLAG_MEMORY | ZE_IPC_PROPERTY_FLAG_EVENT_POOL;
    if (isFabricAccessSupported()) {
        pIPCProperties->flags |= ZE_IPC_PROPERTY_FLAG_FABRIC_ACCESSIBLE;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t DriverHandle::getExtensionFunctionAddress(const char *pFuncName, void **pfunc) {
    *pfunc = ExtensionFunctionAddressHelper::getExtensionFunctionAddress(pFuncName);
    if (*pfunc) {
        return ZE_RESULT_SUCCESS;
    }
    return ZE_RESULT_ERROR_INVALID_ARGUMENT;
}

std::vector<std::pair<std::string, uint32_t>> DriverHandle::getStandardExtensions() const {
    auto extensions = this->standardExtensions;

    for (const auto device : this->devices) {
        if (device->getNEODevice()->getHardwareInfo().caps.bFloat16ConversionSupported) {
            extensions.emplace_back(ZE_BFLOAT16_CONVERSIONS_EXT_NAME, ZE_BFLOAT16_CONVERSIONS_EXT_VERSION_1_0);
            break;
        }
    }

    NEO::OSInterface *osInterface = this->devices[0]->getOsInterface();
    if (osInterface && osInterface->getDriverModel()->getDriverModelType() == NEO::DriverModelType::drm) {
        extensions.emplace_back(ZE_CACHE_RESERVATION_EXT_NAME, ZE_CACHE_RESERVATION_EXT_VERSION_1_0);
        // Range IPC is implemented on drm only; wddm has no working transport yet.
        extensions.emplace_back(ZE_IPC_PHYS_MEM_HANDLE_RANGE_EXT_NAME, ZE_IPC_PHYS_MEM_HANDLE_RANGE_EXT_VERSION_1_0);
    }

    if (Device::isIgcaTargetPropertiesEnabled()) {
        extensions.emplace_back(ZE_IGCA_TARGET_EXT_NAME, ZE_IGCA_TARGET_EXT_VERSION_1_0);
    }

    return extensions;
}

std::vector<std::pair<std::string, uint32_t>> DriverHandle::getExperimentalExtensions() const {
    auto extensions = this->experimentalExtensions;

    for (const auto device : this->devices) {
        if (device->getNEODevice()->getRootDeviceEnvironment().getBindlessHeapsHelper()) {
            extensions.emplace_back(ZE_BINDLESS_IMAGE_EXP_NAME, ZE_BINDLESS_IMAGE_EXP_VERSION_1_0);
            break;
        }
    }

    if (this->devices[0]->getL0GfxCoreHelper().synchronizedDispatchSupported() && this->devices[0]->isImplicitScalingCapable()) {
        extensions.emplace_back(ZE_SYNCHRONIZED_DISPATCH_EXP_NAME, ZE_SYNCHRONIZED_DISPATCH_EXP_VERSION_1_0);
    }

    const auto &rootDeviceEnvironment = this->devices[0]->getNEODevice()->getRootDeviceEnvironment();
    if (this->devices[0]->getProductHelper().isInterruptSupported(rootDeviceEnvironment)) {
        extensions.emplace_back(ZEX_INTEL_EVENT_SYNC_MODE_EXP_NAME, ZEX_INTEL_EVENT_SYNC_MODE_EXP_VERSION_1_0);
    }

    ExtensionInjectorHelper::addAdditionalExtensions(extensions, this->devices[0]);

    return extensions;
}

ze_result_t DriverHandle::getExtensionProperties(uint32_t *pCount,
                                                 ze_driver_extension_properties_t *pExtensionProperties) {
    auto extensions = getStandardExtensions();
    if (!ExperimentalExtensions::areDisabled()) {
        auto experimental = getExperimentalExtensions();
        extensions.insert(extensions.end(), experimental.begin(), experimental.end());
    }

    auto extensionCount = static_cast<uint32_t>(extensions.size());

    if (nullptr == pExtensionProperties) {
        *pCount = extensionCount;
        return ZE_RESULT_SUCCESS;
    }

    *pCount = std::min(extensionCount, *pCount);

    for (uint32_t i = 0; i < *pCount; i++) {
        const auto &extension = extensions[i];
        strncpy_s(pExtensionProperties[i].name, ZE_MAX_EXTENSION_NAME,
                  extension.first.c_str(), extension.first.length());
        pExtensionProperties[i].version = extension.second;
    }

    return ZE_RESULT_SUCCESS;
}

DriverHandle::~DriverHandle() {
    if (memoryManager != nullptr) {
        memoryManager->peekExecutionEnvironment().markCleanupInProgress();
    }
    if (this->imageAllocationCache) {
        this->imageAllocationCache->cleanup();
    }
    if (memoryManager != nullptr) {
        if (this->svmAllocsManager) {
            this->svmAllocsManager->cleanupUSMAllocCaches();
            this->usmHostMemAllocPoolFacade.cleanup();
        }
    }

    shutdownIpcSocketServer();

    for (auto &device : this->devices) {
        // release temporary pointers before default context destruction
        device->bcsSplitReleaseResources();
        if (device->getNEODevice()) {
            device->getNEODevice()->cleanupUsmAllocationPool();
        }
    }

    if (this->defaultContext) {
        L0::Context::fromHandle(this->defaultContext)->destroy();
        this->defaultContext = nullptr;
    }
    if (this->svmAllocsManager) {
        this->svmAllocsManager->setPeerAllocationsCallbacks(nullptr, nullptr);
    }

    if (memoryManager != nullptr) {
        memoryManager->peekExecutionEnvironment().prepareForCleanup();
    }

    this->stagingBufferManager.reset();
    for (auto &device : this->devices) {
        if (device->getBuiltinFunctionsLib()) {
            device->getBuiltinFunctionsLib()->ensureInitCompletion();
        }
        delete device;
    }

    for (auto &fabricVertex : this->fabricVertices) {
        delete fabricVertex;
    }
    this->fabricVertices.clear();

    for (auto &edge : this->fabricEdges) {
        delete edge;
    }
    this->fabricEdges.clear();

    for (auto &edge : this->fabricIndirectEdges) {
        delete edge;
    }
    this->fabricIndirectEdges.clear();

    if (this->svmAllocsManager) {
        delete this->svmAllocsManager;
        this->svmAllocsManager = nullptr;
    }
}

void DriverHandle::updateRootDeviceBitFields(std::unique_ptr<NEO::Device> &neoDevice) {
    const auto rootDeviceIndex = neoDevice->getRootDeviceIndex();
    auto entry = this->deviceBitfields.find(rootDeviceIndex);
    UNRECOVERABLE_IF(entry == this->deviceBitfields.end());
    entry->second = neoDevice->getDeviceBitfield();
}

ze_result_t DriverHandle::initialize(std::vector<std::unique_ptr<NEO::Device>> neoDevices) {
    this->pid = NEO::SysCalls::getCurrentProcessId();

    for (auto &neoDevice : neoDevices) {
        ze_result_t returnValue = ZE_RESULT_SUCCESS;

        if (this->memoryManager == nullptr) {
            this->memoryManager = neoDevice->getMemoryManager();
            if (this->memoryManager == nullptr) {
                return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
            }
        }

        if (this->svmAllocsManager == nullptr) {
            this->svmAllocsManager = new NEO::SVMAllocsManager(this->memoryManager);
        }

        const auto rootDeviceIndex = neoDevice->getRootDeviceIndex();

        this->rootDeviceIndices.pushUnique(rootDeviceIndex);

        this->deviceBitfields.emplace(rootDeviceIndex, neoDevice->getDeviceBitfield());

        auto pNeoDevice = neoDevice.release();

        auto device = Device::create(this, pNeoDevice, false, &returnValue);
        this->devices.push_back(device);

        if (returnValue != ZE_RESULT_SUCCESS) {
            return returnValue;
        }
    }

    this->numDevices = static_cast<uint32_t>(this->devices.size());

    if (this->numDevices == 0) {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }

    std::vector<NEO::Device *> rootDevices;
    for (auto device : this->devices) {
        rootDevices.push_back(device->getNEODevice());
    }
    this->svmAllocsManager->initUsmAllocationsCaches(rootDevices);
    if (this->numDevices == 1) {
        this->imageAllocationCache = ImageAllocationCache::create(*this->devices[0]->getNEODevice());
    } else {
        this->svmAllocsManager->setPeerAllocationsCallbacks(this->getPeerAllocationsFn(), [this](const void *ptr) {
            Context::fromHandle(this->defaultContext)->freePeerAllocationsFromAll(ptr, false);
        });
    }

    uuidTimestamp = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());

    if (NEO::debugManager.flags.EnableHostPointerImport.get() != 0) {
        createHostPointerManager();
    }

    for (auto &device : this->devices) {
        if (device->getBuiltinFunctionsLib()) {
            device->getBuiltinFunctionsLib()->ensureInitCompletion();
        }
    }

    this->enableIpcHandleSharingByDefault = Context::isIPCHandleSharingSupportedByDefault();

    setupDevicesToExpose();
    uint32_t deviceIdentifier = 0u;
    for (auto &deviceToExpose : this->devicesToExpose) {
        Device::fromHandle(deviceToExpose)->setIdentifier(deviceIdentifier++);
    }
    this->createContext(&DefaultDescriptors::contextDesc, static_cast<uint32_t>(this->devicesToExpose.size()), this->devicesToExpose.data(), &defaultContext);
    this->stagingBufferManager = std::make_unique<NEO::StagingBufferManager>(svmAllocsManager, this->rootDeviceIndices, this->deviceBitfields, false);

    if (ExperimentalExtensions::areDisabled()) {
        for (const auto &extension : getExperimentalExtensions()) {
            ExperimentalExtensions::printBlocked("extension", extension.first.c_str());
        }
    }
    return ZE_RESULT_SUCCESS;
}

DriverHandle *DriverHandle::create(std::vector<std::unique_ptr<NEO::Device>> devices, ze_result_t *returnValue) {
    DriverHandle *driverHandle = new DriverHandle;

    driverHandle->enableProgramDebugging = static_cast<NEO::DebuggingMode>(NEO::debugManager.flags.ZET_ENABLE_PROGRAM_DEBUGGING.get());
    driverHandle->enableSysman = NEO::debugManager.flags.ZES_ENABLE_SYSMAN.get();
    driverHandle->enablePciIdDeviceOrder = NEO::debugManager.flags.ZE_ENABLE_PCI_ID_DEVICE_ORDER.get();

    ze_result_t res = driverHandle->initialize(std::move(devices));
    if (res != ZE_RESULT_SUCCESS) {
        delete driverHandle;
        *returnValue = res;
        return nullptr;
    }

    driverHandle->getMemoryManager()->setForceNonSvmForExternalHostPtr(true);

    return driverHandle;
}

void DriverHandle::initHostUsmAllocPoolOnce() {
    std::call_once(this->hostUsmPoolOnceFlag, [this]() {
        this->initHostUsmAllocPool();
    });
}

NEO::UsmMemAllocPool::CustomCleanupFn DriverHandle::getPoolCleanupFn() {
    return [this](const void *ptr) {
        auto context = Context::fromHandle(this->defaultContext);
        context->releasePooledIpcHandles(ptr);
        context->freePeerAllocationsFromAll(ptr, false);
    };
}

namespace {
void collectPeerAllocations(DriverHandle &driverHandle, Device *device, const void *ptr, StackVec<NEO::GraphicsAllocation *, 4> &peerAllocations) {
    if (auto peerAllocation = driverHandle.findPeerAllocation(device, ptr)) {
        peerAllocations.push_back(peerAllocation);
    }
    for (auto &subDevice : device->subDevices) {
        if (subDevice->getPeerAllocationsOwner() != subDevice) {
            continue;
        }
        collectPeerAllocations(driverHandle, subDevice, ptr, peerAllocations);
    }
}

bool isAccessedByAnyPeer(const std::vector<Device *> &devices, NEO::Device &device) {
    return std::any_of(devices.begin(), devices.end(), [&device](Device *peerDevice) {
        return peerDevice->getNEODevice() != &device && peerDevice->getNEODevice()->canAccessPeer(&device);
    });
}
} // namespace

NEO::PeerAllocationsFn DriverHandle::getPeerAllocationsFn() {
    return [this](const void *ptr) {
        StackVec<NEO::GraphicsAllocation *, 4> peerAllocations;
        for (auto device : this->devices) {
            collectPeerAllocations(*this, device, ptr, peerAllocations);
        }
        return peerAllocations;
    };
}

uint64_t DriverHandle::getRecycledDeviceMemorySize(NEO::Device &device) {
    return this->svmAllocsManager->getRecycledDeviceMemorySize(device) + device.getDeviceUsmMemAllocPoolFacade().getEmptyPoolsSize();
}

static std::chrono::milliseconds getRecycledDeviceMemoryReleaseTimeout() {
    constexpr std::chrono::milliseconds defaultTimeout{100};
    const auto timeoutMs = NEO::debugManager.flags.RecycledDeviceMemoryReleaseTimeoutMs.get();
    return timeoutMs >= 0 ? std::chrono::milliseconds{timeoutMs} : defaultTimeout;
}

bool DriverHandle::releaseRecycledDeviceMemory(NEO::Device &device) {
    auto &rootDevice = *device.getRootDevice();
    const bool imagesCached = this->imageAllocationCache && !this->imageAllocationCache->isEmpty();
    if (this->getRecycledDeviceMemorySize(rootDevice) == 0u && this->svmAllocsManager->getNumDeferFreeAllocs() == 0u && !imagesCached) {
        return false;
    }
    auto &poolsFacade = rootDevice.getDeviceUsmMemAllocPoolFacade();
    constexpr uint32_t yieldsBeforeSleeping = 64u;
    constexpr auto sleepDuration = std::chrono::microseconds(100);
    const auto releaseDeadline = std::chrono::steady_clock::now() + getRecycledDeviceMemoryReleaseTimeout();
    for (uint32_t attempt = 0u;; attempt++) {
        poolsFacade.trimAllEmptyPools();
        this->svmAllocsManager->trimUSMDeviceAllocCacheOfRootDevice(rootDevice.getRootDeviceIndex());
        this->svmAllocsManager->freeSVMAllocDeferImpl();
        const bool released = this->getRecycledDeviceMemorySize(rootDevice) == 0u && this->svmAllocsManager->getNumInFlightDeferFreeAllocs() == 0u;
        if (released || std::chrono::steady_clock::now() >= releaseDeadline) {
            break;
        }
        if (attempt < yieldsBeforeSleeping) {
            std::this_thread::yield();
        } else {
            NEO::sleep(sleepDuration);
        }
    }
    if (imagesCached) {
        this->imageAllocationCache->trim();
    }
    return true;
}

void DriverHandle::initDeviceUsmAllocPoolOnce() {
    std::call_once(this->deviceUsmPoolOnceFlag, [this]() {
        for (auto &device : this->devices) {
            this->initDeviceUsmAllocPool(*device->getNEODevice());
        }
    });
}

void DriverHandle::initHostUsmAllocPool() {
    auto usmHostAllocPoolingEnabled = NEO::ApiSpecificConfig::isHostUsmPoolingEnabled();
    for (auto device : this->devices) {
        usmHostAllocPoolingEnabled &= device->getNEODevice()->getProductHelper().isHostUsmPoolAllocatorSupported() &&
                                      nullptr == device->getL0Debugger() &&
                                      NEO::DeviceFactory::isHwModeSelected();
    }
    usmHostAllocPoolingEnabled = NEO::UsmMemAllocPoolsFacade::poolingEnabled(InternalMemoryType::hostUnifiedMemory, usmHostAllocPoolingEnabled);
    if (usmHostAllocPoolingEnabled) {
        this->usmHostMemAllocPoolFacade.initialize(InternalMemoryType::hostUnifiedMemory, rootDeviceIndices, deviceBitfields,
                                                   this->devices[0]->getNEODevice(), this->svmAllocsManager,
                                                   {getPoolCleanupFn(), false, false});
    }
}

void DriverHandle::initDeviceUsmAllocPool(NEO::Device &device) {
    auto &hwInfo = device.getHardwareInfo();
    auto &l0GfxCoreHelper = device.getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
    const bool compressionEnabledByDefault = l0GfxCoreHelper.usmCompressionSupported(hwInfo) && l0GfxCoreHelper.forceDefaultUsmCompressionSupport();

    const bool enabled = NEO::UsmMemAllocPoolsFacade::poolingEnabled(InternalMemoryType::deviceUnifiedMemory,
                                                                     NEO::ApiSpecificConfig::isDeviceUsmPoolingEnabled() &&
                                                                         device.getProductHelper().isDeviceUsmPoolAllocatorSupported() &&
                                                                         nullptr == device.getL0Debugger() &&
                                                                         NEO::DeviceFactory::isHwModeSelected() &&
                                                                         (this->numDevices <= 1 || device.getProductHelper().isMultiDeviceUsmPoolAllocatorSupported()));

    if (enabled) {
        const bool uncompressedPool = isAccessedByAnyPeer(this->devices, device);
        device.getDeviceUsmMemAllocPoolFacade().initialize(InternalMemoryType::deviceUnifiedMemory, rootDeviceIndices, deviceBitfields,
                                                           &device, this->svmAllocsManager,
                                                           {getPoolCleanupFn(), true, compressionEnabledByDefault, getPeerAllocationsFn(), uncompressedPool});
    }
}

void DriverHandle::initUsmPooling() {
    if (NEO::debugManager.flags.EnableUsmPoolLazyInit.get() != -1) {
        this->lazyInitUsmPools = 1 == NEO::debugManager.flags.EnableUsmPoolLazyInit.get();
    }
    if (!this->lazyInitUsmPools) {
        this->initHostUsmAllocPoolOnce();
        this->initDeviceUsmAllocPoolOnce();
    }
}

NEO::UsmPoolLookupResult DriverHandle::getHostUsmPoolOwningPtr(const void *ptr) {
    return usmHostMemAllocPoolFacade.getPoolContainingAlloc(ptr);
}

NEO::UsmPoolLookupResult DriverHandle::getUsmPoolOwningPtr(const void *ptr, NEO::SvmAllocationData *svmData) {
    NEO::UsmMemAllocPoolsFacade *facade = nullptr;
    if (InternalMemoryType::hostUnifiedMemory == svmData->memoryType) {
        facade = &this->usmHostMemAllocPoolFacade;
    } else if (InternalMemoryType::deviceUnifiedMemory == svmData->memoryType) {
        facade = &svmData->device->getDeviceUsmMemAllocPoolFacade();
    } else {
        return {};
    }
    if (false == facade->ownsPool(svmData->usmPool)) {
        return {};
    }
    return svmData->usmPool->lookupAlloc(ptr);
}

void DriverHandle::setupDevicesToExpose() {

    // If the user has requested FLAT or COMBINED device hierarchy model, then report all the sub devices as devices.
    bool exposeSubDevices = (this->devices.size() && this->devices[0]->getNEODevice()->getExecutionEnvironment()->getDeviceHierarchyMode() != NEO::DeviceHierarchyMode::composite);

    uint32_t numDevices = 0;
    if (exposeSubDevices) {
        for (auto &device : this->devices) {

            if (device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()]->isExposeSingleDeviceMode()) {
                numDevices += 1;
                continue;
            }

            numDevices += (device->numSubDevices > 0 ? device->numSubDevices : 1u);
        }
    } else {
        numDevices = this->numDevices;
    }
    this->devicesToExpose.clear();
    this->devicesToExpose.reserve(numDevices);

    for (auto device : devices) {
        if (device->numSubDevices > 0 && exposeSubDevices) {

            if (device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()]->isExposeSingleDeviceMode()) {
                this->devicesToExpose.push_back(device);
                continue;
            }

            for (auto subdevice : device->subDevices) {
                this->devicesToExpose.push_back(subdevice);
            }
        } else {
            this->devicesToExpose.push_back(device);
        }
    }
}

ze_result_t DriverHandle::getDevice(uint32_t *pCount, ze_device_handle_t *phDevices) {
    uint32_t numDevices = static_cast<uint32_t>(this->devicesToExpose.size());
    if (*pCount == 0) {
        *pCount = numDevices;
        return ZE_RESULT_SUCCESS;
    }

    if (phDevices == nullptr) {
        return ZE_RESULT_ERROR_INVALID_NULL_HANDLE;
    }

    auto numDevicesToReturn = std::min(numDevices, *pCount);

    memcpy_s(phDevices, numDevicesToReturn * sizeof(ze_device_handle_t), this->devicesToExpose.data(), numDevicesToReturn * sizeof(ze_device_handle_t));

    *pCount = numDevicesToReturn;
    return ZE_RESULT_SUCCESS;
}

bool DriverHandle::findAllocationDataForRange(const void *buffer,
                                              size_t size,
                                              NEO::SvmAllocationData *&allocData) {
    uint64_t baseAddress = castToUint64(buffer);
    NEO::SvmAllocationData *beginAllocData = svmAllocsManager->getSVMAlloc(buffer);
    if (!beginAllocData) {
        allocData = nullptr;
        return false;
    }
    // for size <= 1 we do not need to do bounds checking as pointer is confirmed to be valid
    if (size <= 1 || (baseAddress + size <= beginAllocData->gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress() + beginAllocData->size)) {
        allocData = beginAllocData;
        return true;
    }

    // we have base allocation, but it doesn't cover whole size, it means we deal with virtual memory pointers, check if we have whole range covered

    bool allocationRangeCovered = false;
    // If memory accessed is part of a virtual reservation, then return the first allocation data within the range.
    auto allocDataVec = findAllocationsWithinRange(buffer, size, &allocationRangeCovered);
    for (const auto &mappedAllocationData : allocDataVec) {
        if (mappedAllocationData->virtualReservationData) {
            allocData = mappedAllocationData;
            return true;
        }
    }
    return false;
}

std::vector<NEO::SvmAllocationData *> DriverHandle::findAllocationsWithinRange(const void *buffer,
                                                                               size_t size,
                                                                               bool *allocationRangeCovered) {
    std::vector<NEO::SvmAllocationData *> allocDataArray;
    const char *baseAddress = reinterpret_cast<const char *>(buffer);
    // Check if the host buffer overlaps any existing allocation
    NEO::SvmAllocationData *beginAllocData = svmAllocsManager->getSVMAlloc(buffer);
    NEO::SvmAllocationData *endAllocData = svmAllocsManager->getSVMAlloc(static_cast<const void *>(baseAddress + size - 1));

    // Add the allocation that matches the beginning address
    if (beginAllocData) {
        allocDataArray.push_back(beginAllocData);
    }
    // Add the allocation that matches the end address range if there was no beginning allocation
    // or the beginning allocation does not match the ending allocation
    if (endAllocData) {
        if ((beginAllocData && (beginAllocData->gpuAllocations.getDefaultGraphicsAllocation() != endAllocData->gpuAllocations.getDefaultGraphicsAllocation())) ||
            !beginAllocData) {
            allocDataArray.push_back(endAllocData);
        }
    }

    // Return true if the whole range requested is covered by the same allocation
    if (beginAllocData && endAllocData &&
        (beginAllocData->gpuAllocations.getDefaultGraphicsAllocation() == endAllocData->gpuAllocations.getDefaultGraphicsAllocation())) {
        *allocationRangeCovered = true;
    } else {
        *allocationRangeCovered = false;
    }
    return allocDataArray;
}

void DriverHandle::createHostPointerManager() {
    hostPointerManager = std::make_unique<HostPointerManager>(getMemoryManager());
}

ze_result_t DriverHandle::importExternalPointer(void *ptr, size_t size) {
    if (hostPointerManager.get() != nullptr) {
        auto ret = hostPointerManager->createHostPointerMultiAllocation(this->devices,
                                                                        ptr,
                                                                        size);
        return ret;
    }

    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t DriverHandle::releaseImportedPointer(void *ptr) {
    if (hostPointerManager.get() != nullptr) {
        bool ret = hostPointerManager->freeHostPointerAllocation(ptr);
        return ret ? ZE_RESULT_SUCCESS : ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t DriverHandle::getHostPointerBaseAddress(void *ptr, void **baseAddress) {
    if (hostPointerManager.get() != nullptr) {
        auto hostPointerData = hostPointerManager->getHostPointerAllocation(ptr);
        if (hostPointerData != nullptr) {
            if (baseAddress != nullptr) {
                *baseAddress = hostPointerData->basePtr;
            }
            return ZE_RESULT_SUCCESS;
        }
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

NEO::GraphicsAllocation *DriverHandle::findHostPointerAllocation(void *ptr, size_t size, uint32_t rootDeviceIndex) {
    if (hostPointerManager.get() != nullptr) {
        HostPointerData *hostData = hostPointerManager->getHostPointerAllocation(ptr);
        if (hostData != nullptr) {
            size_t foundEndSize = reinterpret_cast<size_t>(hostData->basePtr) + hostData->size;
            size_t inputEndSize = reinterpret_cast<size_t>(ptr) + size;
            if (foundEndSize >= inputEndSize) {
                return hostData->hostPtrAllocations.getGraphicsAllocation(rootDeviceIndex);
            }
            return nullptr;
        }

        if (NEO::debugManager.flags.ForceHostPointerImport.get() == 1) {
            importExternalPointer(ptr, size);
            return hostPointerManager->getHostPointerAllocation(ptr)->hostPtrAllocations.getGraphicsAllocation(rootDeviceIndex);
        }
        return nullptr;
    }

    return nullptr;
}

NEO::GraphicsAllocation *DriverHandle::getDriverSystemMemoryAllocation(void *ptr,
                                                                       size_t size,
                                                                       uint32_t rootDeviceIndex,
                                                                       uintptr_t *gpuAddress) {
    NEO::SvmAllocationData *allocData = nullptr;
    bool allocFound = findAllocationDataForRange(ptr, size, allocData);
    if (allocFound) {
        if (gpuAddress != nullptr) {
            *gpuAddress = reinterpret_cast<uintptr_t>(ptr);
        }
        return allocData->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
    }
    auto allocation = findHostPointerAllocation(ptr, size, rootDeviceIndex);
    if (allocation != nullptr) {
        if (gpuAddress != nullptr) {
            uintptr_t offset = reinterpret_cast<uintptr_t>(ptr) -
                               reinterpret_cast<uintptr_t>(allocation->getUnderlyingBuffer());
            *gpuAddress = static_cast<uintptr_t>(allocation->getGpuAddress()) + offset;
        }
    }
    return allocation;
}

bool DriverHandle::isRemoteResourceNeeded(const NEO::SvmAllocationData &allocData, Device *device) {
    return this->getMemoryManager()->isRemoteResourceNeeded(allocData, device->getNEODevice());
}

void *DriverHandle::importFdHandle(NEO::Device *neoDevice,
                                   ze_ipc_memory_flags_t flags,
                                   uint64_t handle,
                                   NEO::AllocationType allocationType,
                                   bool isHostIpcAllocation,
                                   void *basePointer,
                                   NEO::GraphicsAllocation **pAlloc,
                                   NEO::SvmAllocationData &importedAllocData,
                                   bool compressedMemory,
                                   uint64_t physicalOffset) {
    const bool uncachedBias = ((flags & ZE_DEVICE_MEM_ALLOC_FLAG_BIAS_UNCACHED) != 0) ||
                              ((flags & ZE_IPC_MEMORY_FLAG_BIAS_UNCACHED) != 0);
    return this->getMemoryManager()->importFdHandle(neoDevice,
                                                    this->getSvmAllocsManager(),
                                                    handle,
                                                    allocationType,
                                                    isHostIpcAllocation,
                                                    basePointer,
                                                    pAlloc,
                                                    importedAllocData,
                                                    compressedMemory,
                                                    uncachedBias,
                                                    physicalOffset);
}

void *DriverHandle::importFdHandles(NEO::Device *neoDevice, ze_ipc_memory_flags_t flags, const std::vector<NEO::osHandle> &handles, void *basePtr, NEO::GraphicsAllocation **pAlloc, NEO::SvmAllocationData &importedAllocData, bool compressedMemory, const std::vector<uint64_t> &physicalOffsets) {
    const bool uncachedBias = (flags & (static_cast<ze_ipc_memory_flags_t>(ZE_DEVICE_MEM_ALLOC_FLAG_BIAS_UNCACHED) |
                                        static_cast<ze_ipc_memory_flags_t>(ZE_IPC_MEMORY_FLAG_BIAS_UNCACHED))) != 0;
    return this->getMemoryManager()->importFdHandles(neoDevice,
                                                     this->getSvmAllocsManager(),
                                                     handles,
                                                     basePtr,
                                                     pAlloc,
                                                     importedAllocData,
                                                     compressedMemory,
                                                     uncachedBias,
                                                     physicalOffsets);
}

bool DriverHandle::isRemoteImageNeeded(Image *image, Device *device) {
    return (image->getAllocation()->getRootDeviceIndex() != device->getRootDeviceIndex());
}

bool DriverHandle::isPeerAccessRefused(Device *device, NEO::SvmAllocationData *allocData) const {
    auto neoDevice = device->getNEODevice();
    auto ownerAllocation = allocData->gpuAllocations.getDefaultGraphicsAllocation();
    return ownerAllocation != nullptr && neoDevice->isAnyPeerAccessDisabled() && !neoDevice->isPeerAccessEnabled(ownerAllocation->getRootDeviceIndex());
}

bool DriverHandle::isPeerAccessRefused(Device *device, const void *ptr, size_t size) {
    NEO::SvmAllocationData *allocData = nullptr;
    return device->getNEODevice()->isAnyPeerAccessDisabled() && findAllocationDataForRange(ptr, size, allocData) &&
           isRemoteResourceNeeded(*allocData, device) && isPeerAccessRefused(device, allocData);
}

ze_result_t DriverHandle::getPeerImage(Device *device, Image *image, Image **peerImage) {
    if (image->getImageDesc().type == ZE_IMAGE_TYPE_BUFFER) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    auto imageAllocPtr = reinterpret_cast<const void *>(image->getAllocation()->getGpuAddress());

    std::unique_lock<NEO::SpinLock> lock(device->peerImageAllocationsMutex);

    if (auto it = device->peerImageAllocations.find(imageAllocPtr); it != device->peerImageAllocations.end()) {
        *peerImage = it->second;
    } else {
        uint64_t handle = 0;

        int ret = image->getAllocation()->peekInternalHandle(this->getMemoryManager(), handle, nullptr);
        if (ret < 0) {
            return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
        }

        ze_image_desc_t desc = image->getImageDesc();
        ze_external_memory_import_fd_t externalMemoryImportDesc = {};

        externalMemoryImportDesc.stype = ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMPORT_FD;
        externalMemoryImportDesc.fd = static_cast<int>(handle);
        externalMemoryImportDesc.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
        externalMemoryImportDesc.pNext = nullptr;
        desc.pNext = &externalMemoryImportDesc;

        ze_result_t result = Image::create(device, &desc, peerImage);

        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
        device->peerImageAllocations.emplace(imageAllocPtr, *peerImage);
    }

    return ZE_RESULT_SUCCESS;
}

NEO::GraphicsAllocation *DriverHandle::getPeerAllocation(Device *device,
                                                         NEO::SvmAllocationData *allocData,
                                                         void *basePtr,
                                                         uintptr_t *peerGpuAddress,
                                                         NEO::SvmAllocationData **peerAllocData,
                                                         bool decompressP2PAllocation) {
    if (isPeerAccessRefused(device, allocData)) {
        return nullptr;
    }

    auto peerAllocationsOwner = device->getPeerAllocationsOwner();
    return getPeerAllocation(peerAllocationsOwner, peerAllocationsOwner->peerAllocations, allocData, basePtr, peerGpuAddress, peerAllocData, decompressP2PAllocation);
}

NEO::GraphicsAllocation *DriverHandle::getCounterPeerAllocation(Device *device, NEO::GraphicsAllocation &graphicsAllocation) {
    NEO::SvmAllocationData allocData(graphicsAllocation.getRootDeviceIndex());
    allocData.gpuAllocations.addAllocation(&graphicsAllocation);

    auto peerAllocationsOwner = device->getPeerAllocationsOwner();
    return getPeerAllocation(peerAllocationsOwner, peerAllocationsOwner->peerCounterAllocations, &allocData, reinterpret_cast<void *>(graphicsAllocation.getGpuAddress()), nullptr, nullptr, false);
}

NEO::GraphicsAllocation *DriverHandle::getPeerAllocation(Device *device,
                                                         NEO::SvmMapBasedAllocationTracker &storage,
                                                         NEO::SvmAllocationData *allocData,
                                                         void *basePtr,
                                                         uintptr_t *peerGpuAddress,
                                                         NEO::SvmAllocationData **peerAllocData,
                                                         bool decompressP2PAllocation) {
    NEO::PeerAllocationDeps deps{};

    // Check if reserved handle data is available as a fallback for peer access
    auto *alloc = allocData->gpuAllocations.getDefaultGraphicsAllocation();
    if (alloc != nullptr) {
        uint32_t allocOwnerRootDeviceIndex = alloc->getRootDeviceIndex();
        Device *allocOwnerDevice = nullptr;
        for (auto dev : this->devices) {
            if (dev->getNEODevice()->getRootDeviceIndex() == allocOwnerRootDeviceIndex) {
                allocOwnerDevice = dev;
                break;
            }
        }

        if (allocOwnerDevice != nullptr) {
            deps.reservedHandleDataAvailable = peerReservedHandleDataAvailable(allocOwnerDevice, device);
        }
    }

    deps.importFd = [this](NEO::Device *peerDevice, uint64_t handle, NEO::AllocationType allocationType,
                           void *basePointer, NEO::GraphicsAllocation **pAlloc,
                           NEO::SvmAllocationData &importedAllocData, bool compressedMemory) {
        ze_ipc_memory_flags_t flags = {};
        return this->importFdHandle(peerDevice, flags, handle, allocationType, false,
                                    basePointer, pAlloc, importedAllocData, compressedMemory, 0u);
    };
    deps.importFds = [this](NEO::Device *peerDevice, const std::vector<NEO::osHandle> &handles,
                            void *basePointer, NEO::GraphicsAllocation **pAlloc,
                            NEO::SvmAllocationData &importedAllocData, bool compressedMemory) {
        ze_ipc_memory_flags_t flags = {};
        return this->importFdHandles(peerDevice, flags, handles, basePointer, pAlloc,
                                     importedAllocData, compressedMemory, {});
    };
    deps.decompressP2P = [device, this](NEO::GraphicsAllocation *alloc) {
        auto &l0GfxCoreHelper = device->getNEODevice()->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
        l0GfxCoreHelper.p2pDecompressBufferIfRequired(alloc, this);
    };

    return this->getMemoryManager()->getOrImportPeerAllocation(device->getNEODevice(),
                                                               this->getSvmAllocsManager(),
                                                               storage,
                                                               allocData,
                                                               basePtr,
                                                               peerGpuAddress,
                                                               peerAllocData,
                                                               decompressP2PAllocation,
                                                               deps);
}

NEO::GraphicsAllocation *DriverHandle::findPeerAllocation(Device *device, const void *ptr) {
    auto peerAllocationsOwner = device->getPeerAllocationsOwner();
    std::unique_lock<NEO::SpinLock> lock(peerAllocationsOwner->peerAllocations.mutex);
    auto peerAllocationIt = peerAllocationsOwner->peerAllocations.allocations.find(ptr);
    if (peerAllocationIt == peerAllocationsOwner->peerAllocations.allocations.end()) {
        return nullptr;
    }
    return peerAllocationIt->second.gpuAllocations.getDefaultGraphicsAllocation();
}

NEO::GraphicsAllocation *DriverHandle::resolveMemoryAllocation(Device *device, void *ptr, size_t size, bool allowImport) {
    auto allocation = this->getDriverSystemMemoryAllocation(ptr, size, device->getNEODevice()->getRootDeviceIndex(), nullptr);
    if (allocation != nullptr) {
        return allocation;
    }
    NEO::SvmAllocationData *allocData = nullptr;
    void *basePtr = ptr;
    if (this->findAllocationDataForRange(ptr, size, allocData)) {
        basePtr = reinterpret_cast<void *>(allocData->gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress());
    }
    if (allowImport && allocData != nullptr && isPeerAccessRefused(device, allocData)) {
        return nullptr;
    }
    allocation = this->findPeerAllocation(device, basePtr);
    if (allocation != nullptr || !allowImport || allocData == nullptr) {
        return allocation;
    }
    return this->getPeerAllocation(device, allocData, basePtr, nullptr, nullptr, false);
}

std::pair<NEO::GraphicsAllocation *, void *> DriverHandle::importNTHandle(ze_device_handle_t hDevice, const SharedHandleType &sharedHandle, size_t size, NEO::AllocationType allocationType, bool isHostIpcAllocation, uint32_t parentProcessId, bool compressedMemory, uint64_t physicalOffset, NEO::SvmAllocationData &importedAllocData) {
    auto neoDevice = Device::fromHandle(hDevice)->getNEODevice();

    NEO::MemoryManager::OsHandleData osHandleData{sharedHandle.ntHandle};
    osHandleData.parentProcessId = parentProcessId;
    osHandleData.physicalOffset = physicalOffset;
    NEO::AllocationProperties properties{neoDevice->getRootDeviceIndex(),
                                         size,
                                         allocationType,
                                         neoDevice->getDeviceBitfield()};
    properties.flags.preferCompressed = compressedMemory;
    NEO::GraphicsAllocation *alloc = nullptr;
    if (sharedHandle.ntHandleName != nullptr) {
        NEO::MemoryManager::AllocationStatus status;
        alloc = this->getMemoryManager()->createGraphicsAllocationFromSharedName(sharedHandle.ntHandleName, sharedHandle.externalMemoryType, osHandleData, properties, false, status);
    } else {
        alloc = this->getMemoryManager()->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, false, nullptr);
    }

    if (alloc == nullptr) {
        return {nullptr, nullptr};
    }

    importedAllocData.gpuAllocations.addAllocation(alloc);
    importedAllocData.cpuAllocation = nullptr;
    importedAllocData.size = alloc->getUnderlyingBufferSize();
    importedAllocData.memoryType =
        isHostIpcAllocation ? InternalMemoryType::hostUnifiedMemory : InternalMemoryType::deviceUnifiedMemory;
    importedAllocData.device = neoDevice;
    importedAllocData.isImportedAllocation = true;
    alloc->setIsImported();

    importedAllocData.setAllocId(++this->getSvmAllocsManager()->allocationsCounter);

    return {alloc, reinterpret_cast<void *>(alloc->getGpuAddress())};
}

void DriverHandle::initializeVertexes() {
    FabricVertex::discoverFabricVertices(this->devices, this->fabricVertices);

    FabricEdge::createEdgesFromVertices(this->fabricVertices, this->fabricEdges, this->fabricIndirectEdges);
}

ze_result_t DriverHandle::fabricVertexGetExp(uint32_t *pCount, ze_fabric_vertex_handle_t *phVertices) {

    if (fabricVertices.empty()) {
        this->initializeVertexes();
    }

    bool exposeSubDevices = this->devices[0]->getNEODevice()->getExecutionEnvironment()->getDeviceHierarchyMode() != NEO::DeviceHierarchyMode::composite;

    if (*pCount == 0) {
        if (exposeSubDevices) {
            for (auto &vertex : this->fabricVertices) {
                *pCount += std::max(static_cast<uint32_t>(vertex->subVertices.size()), 1u);
            }
        } else {
            *pCount = static_cast<uint32_t>(this->fabricVertices.size());
        }
        return ZE_RESULT_SUCCESS;
    }

    uint32_t i = 0;
    for (auto vertex : this->fabricVertices) {
        if (vertex->subVertices.size() > 0 && exposeSubDevices) {
            for (auto subVertex : vertex->subVertices) {
                phVertices[i++] = subVertex->toHandle();
                if (i == *pCount) {
                    return ZE_RESULT_SUCCESS;
                }
            }
        } else {
            phVertices[i++] = vertex->toHandle();
            if (i == *pCount) {
                return ZE_RESULT_SUCCESS;
            }
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t DriverHandle::fabricEdgeGetExp(ze_fabric_vertex_handle_t hVertexA, ze_fabric_vertex_handle_t hVertexB,
                                           uint32_t *pCount, ze_fabric_edge_handle_t *phEdges) {

    FabricVertex *queryVertexA = FabricVertex::fromHandle(hVertexA);
    FabricVertex *queryVertexB = FabricVertex::fromHandle(hVertexB);
    uint32_t maxEdges = 0, edgeUpdateIndex = 0;
    bool updateEdges = false;

    if (*pCount == 0) {
        maxEdges = static_cast<uint32_t>(fabricEdges.size() + fabricIndirectEdges.size());
    } else {
        maxEdges = std::min<uint32_t>(*pCount, static_cast<uint32_t>(fabricEdges.size() + fabricIndirectEdges.size()));
    }

    if (phEdges != nullptr) {
        updateEdges = true;
    }

    for (const auto &edge : fabricEdges) {
        if (edgeUpdateIndex >= maxEdges) {
            break;
        }
        // Direct physical fabric connections are bi-directional
        if ((edge->vertexA == queryVertexA && edge->vertexB == queryVertexB) ||
            (edge->vertexA == queryVertexB && edge->vertexB == queryVertexA)) {

            if (updateEdges == true) {
                phEdges[edgeUpdateIndex] = edge->toHandle();
            }
            ++edgeUpdateIndex;
        }
    }

    for (const auto &edge : fabricIndirectEdges) {
        if (edgeUpdateIndex >= maxEdges) {
            break;
        }
        // Logical multi-hop edges might not be symmetric
        if (edge->vertexA == queryVertexA && edge->vertexB == queryVertexB) {
            if (updateEdges == true) {
                phEdges[edgeUpdateIndex] = edge->toHandle();
            }
            ++edgeUpdateIndex;
        }
    }

    *pCount = edgeUpdateIndex;
    return ZE_RESULT_SUCCESS;
}

uint32_t DriverHandle::getEventMaxPacketCount(uint32_t numDevices, ze_device_handle_t *deviceHandles) const {
    uint32_t maxCount = 0;

    if (numDevices == 0) {
        for (auto device : this->devices) {
            auto deviceMaxCount = device->getEventMaxPacketCount();
            maxCount = std::max(maxCount, deviceMaxCount);
        }
    } else {
        for (uint32_t i = 0; i < numDevices; i++) {
            auto deviceMaxCount = Device::fromHandle(deviceHandles[i])->getEventMaxPacketCount();
            maxCount = std::max(maxCount, deviceMaxCount);
        }
    }

    return maxCount;
}

int DriverHandle::setErrorDescription(const std::string &str) {
    return this->devices[0]->getNEODevice()->getExecutionEnvironment()->setErrorDescription(str);
}

ze_result_t DriverHandle::getErrorDescription(const char **ppString) {
    this->devices[0]->getNEODevice()->getExecutionEnvironment()->getErrorDescription(ppString);
    return ZE_RESULT_SUCCESS;
}

ze_result_t DriverHandle::clearErrorDescription() {
    return static_cast<ze_result_t>(this->devices[0]->getNEODevice()->getExecutionEnvironment()->clearErrorDescription());
}

bool DriverHandle::tryGetCachedImportHandle(uint64_t cacheID, uint64_t &importHandle) {
    std::lock_guard<std::mutex> lock(opaqueHandleImportCacheMutex);
    auto cacheIt = opaqueHandleImportCache.find(cacheID);
    if (cacheIt != opaqueHandleImportCache.end()) {
        int dupFd = duplicateFd(cacheIt->second.fd);
        if (dupFd < 0) {
            return false;
        }
        cacheIt->second.refCount++;
        importHandle = static_cast<uint64_t>(dupFd);
        return true;
    }
    return false;
}

void DriverHandle::setCachedImportHandle(uint64_t cacheID, uint64_t importHandle) {
    std::lock_guard<std::mutex> lock(opaqueHandleImportCacheMutex);
    int dupFd = duplicateFd(static_cast<int>(importHandle));
    if (dupFd >= 0) {
        opaqueHandleImportCache[cacheID] = CachedImportEntry{dupFd, 1};
    }
}

void DriverHandle::clearCachedImportHandle(uint64_t cacheID) {
    std::lock_guard<std::mutex> lock(opaqueHandleImportCacheMutex);
    auto it = opaqueHandleImportCache.find(cacheID);
    if (it != opaqueHandleImportCache.end()) {
        it->second.refCount--;
        if (it->second.refCount == 0) {
            closeFd(it->second.fd);
            opaqueHandleImportCache.erase(it);
        }
    }
}

} // namespace L0
