/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/root_device_environment.h"

#include "shared/source/ail/ail_configuration.h"
#include "shared/source/assert_handler/assert_handler.h"
#include "shared/source/aub/aub_center.h"
#include "shared/source/built_ins/built_ins.h"
#include "shared/source/built_ins/sip.h"
#include "shared/source/command_container/implicit_scaling.h"
#include "shared/source/command_stream/front_end_controller.h"
#include "shared/source/compiler_interface/compiler_interface.h"
#include "shared/source/compiler_interface/default_cache_config.h"
#include "shared/source/debugger/debugger.h"
#include "shared/source/debugger/debugger_l0.h"
#include "shared/source/device/device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/gmm_helper/client_context/gmm_client_context.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/page_table_mngr.h"
#include "shared/source/helpers/api_gfx_core_helper.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/bindless_heaps_helper.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/host_function/host_function_scheduler.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/os_time.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/program/print_formatter.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/source/sip_external_lib/sip_external_lib.h"
#include "shared/source/utilities/software_tags_manager.h"
#include "shared/source/utilities/wait_util.h"

#include <algorithm>

namespace NEO {

RootDeviceEnvironment::RootDeviceEnvironment(ExecutionEnvironment &executionEnvironment, uint32_t index) : executionEnvironment(executionEnvironment), index(index) {
    hwInfo = std::make_unique<HardwareInfo>();

    if (debugManager.flags.EnableSWTags.get()) {
        tagsManager = std::make_unique<SWTagsManager>();
    }
}

RootDeviceEnvironment::~RootDeviceEnvironment() = default;

void RootDeviceEnvironment::DummyAllocationDeleter::operator()(GraphicsAllocation *allocation) const {
    executionEnvironment.memoryManager->freeGraphicsMemory(allocation);
}

uint32_t RootDeviceEnvironment::getRootDeviceIndex() const {
    return this->index;
}

void RootDeviceEnvironment::initAubCenter(bool localMemoryEnabled, const std::string &aubFileName, CommandStreamReceiverType csrType) {
    if (!aubCenter) {
        UNRECOVERABLE_IF(!getGmmHelper());
        aubCenter.reset(new AubCenter(*this, localMemoryEnabled, aubFileName, csrType));
    }
    if (aubCenter->getAubManager() == nullptr) {
        printToStderr("ERROR: Simulation mode detected but Aubstream is not available.\n");
        UNRECOVERABLE_IF(true);
    }
}

void RootDeviceEnvironment::initDebuggerL0(Device *neoDevice) {

    DEBUG_BREAK_IF(this->debugger.get() != nullptr);

    this->getMutableHardwareInfo()->capabilityTable.fusedEuEnabled = false;
    this->getMutableHardwareInfo()->capabilityTable.ftrRenderCompressedBuffers = false;
    this->getMutableHardwareInfo()->capabilityTable.ftrRenderCompressedImages = false;

    this->debugger = DebuggerL0::create(neoDevice);
}

void RootDeviceEnvironment::initWaitUtils() {
    WaitUtils::init(WaitUtils::WaitpkgUse::tpause, *hwInfo);
}

const HardwareInfo *RootDeviceEnvironment::getHardwareInfo() const {
    return hwInfo.get();
}

HardwareInfo *RootDeviceEnvironment::getMutableHardwareInfo() const {
    return hwInfo.get();
}

void RootDeviceEnvironment::setHwInfoAndInitHelpers(const HardwareInfo *hwInfo) {
    setHwInfo(hwInfo);
    initHelpers();
}

void RootDeviceEnvironment::setHwInfo(const HardwareInfo *hwInfo) {
    *this->hwInfo = *hwInfo;
    if (debugManager.flags.DisableSupportForL0Debugger.get() == 1) {
        this->hwInfo->capabilityTable.l0DebuggerSupported = false;
    }
}

GmmHelper *RootDeviceEnvironment::getGmmHelper() const {
    return gmmHelper.get();
}
GmmClientContext *RootDeviceEnvironment::getGmmClientContext() const {
    return gmmHelper->getClientContext();
}

void RootDeviceEnvironment::prepareForCleanup() const {
    if (osInterface && osInterface->getDriverModel()) {
        osInterface->getDriverModel()->isDriverAvailable();
    }
}

bool RootDeviceEnvironment::initAilConfiguration() {
    if (ailConfiguration == nullptr) {
        return (false == debugManager.flags.EnableAIL.get());
    }

    auto result = ailConfiguration->initProcessExecutableName();
    if (result != true) {
        return false;
    }

    ailConfiguration->apply(*hwInfo);

    return true;
}

bool RootDeviceEnvironment::initGmm() {
    if (gmmHelper) {
        return true;
    }
    auto gmmClientContext = GmmHelper::createGmmContextWrapperFunc(*this);
    if (!gmmClientContext) {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "Failed to initialize gmmlib.\n");
        executionEnvironment.setDependencyUnavailableError(true);
        return false;
    }
    gmmHelper = std::make_unique<GmmHelper>(*this, std::move(gmmClientContext));
    return true;
}

void RootDeviceEnvironment::initOsTime() {
    if (!osTime) {
        osTime = OSTime::create(osInterface.get());
        osTime->setDeviceTimerResolution();
    }
}

BindlessHeapsHelper *RootDeviceEnvironment::getBindlessHeapsHelper() const {
    return bindlessHeapsHelper.get();
}

const ProductHelper &RootDeviceEnvironment::getProductHelper() const {
    return *productHelper;
}

bool RootDeviceEnvironment::isLowPriorityContextGroupSupported() const {
    return this->getHelper<GfxCoreHelper>().areSecondaryContextsSupported() && this->getProductHelper().isLowPriorityContextGroupSupported() &&
           (this->osInterface == nullptr || this->osInterface->isLowPriorityContextGroupSupported());
}

bool RootDeviceEnvironment::isRootLowPriorityContextGroupSupported(const DeviceBitfield &rootDeviceBitfield) const {
    const bool implicitScalingEnabled = ImplicitScalingHelper::isImplicitScalingEnabled(rootDeviceBitfield, this->getHelper<GfxCoreHelper>().platformSupportsImplicitScaling(*this));
    return this->isLowPriorityContextGroupSupported() && !implicitScalingEnabled;
}

DeviceBitfield RootDeviceEnvironment::getRootDeviceBitfield() const {
    DeviceBitfield rootDeviceBitfield = maxNBitValue(GfxCoreHelper::getSubDevicesCount(this->getHardwareInfo()));
    if (!this->isExposeSingleDeviceMode()) {
        rootDeviceBitfield &= this->deviceAffinityMask;
    }
    return rootDeviceBitfield;
}

uint32_t RootDeviceEnvironment::getContextGroupContextsCountForAggregatedProcesses() const {
    auto contextCount = this->getHelper<GfxCoreHelper>().getContextGroupContextsCount();
    const auto numProcesses = this->osInterface ? this->osInterface->getAggregatedProcessCount() : 1u;

    if (numProcesses > 1) {
        contextCount = std::max(contextCount / numProcesses, 2u);
    }
    return contextCount;
}

void RootDeviceEnvironment::createBindlessHeapsHelper(Device *rootDevice, bool availableDevices) {
    bindlessHeapsHelper = std::make_unique<BindlessHeapsHelper>(rootDevice, availableDevices);
}

FrontEndController *RootDeviceEnvironment::getFrontEndController() const {
    return frontEndController.get();
}

void RootDeviceEnvironment::createFrontEndController(Device *rootDevice) {
    frontEndController = std::make_unique<FrontEndController>(rootDevice);
    if (!frontEndController->initialize()) {
        frontEndController.reset();
    }
}

CompilerInterface *RootDeviceEnvironment::getCompilerInterface() {
    if (this->compilerInterface.get() == nullptr) {
        std::lock_guard<std::mutex> autolock(this->mtx);
        if (this->compilerInterface.get() == nullptr) {
            auto cache = std::make_unique<CompilerCache>(getDefaultCompilerCacheConfig());
            this->compilerInterface.reset(CompilerInterface::createInstance(std::move(cache), true));
        }
    }
    return this->compilerInterface.get();
}

SipExternalLib *RootDeviceEnvironment::getSipExternalLibInterface() {
    std::lock_guard<std::mutex> autolock(this->mtx);
    if (!this->sipExternalLibLookupDone && SipKernel::isExternalLibRequired(*gfxCoreHelper)) {
        this->sipExternalLibLookupDone = true;
        if (this->sipExternalLib == nullptr) {
            this->sipExternalLib.reset(SipExternalLib::getSipExternalLibInstance());
        }
    }
    return this->sipExternalLib.get();
}

void RootDeviceEnvironment::initHelpers() {
    initProductHelper();
    initGfxCoreHelper();
    initializeGfxCoreHelperFromProductHelper(true);
    initializeGfxCoreHelperFromHwInfo();
    initApiGfxCoreHelper();
    initCompilerProductHelper();
    initReleaseHelper();
    initAilConfigurationHelper();
    initWaitUtils();
}

void RootDeviceEnvironment::initializeGfxCoreHelperFromHwInfo() {
    if (gfxCoreHelper != nullptr) {
        gfxCoreHelper->initializeDefaultHpCopyEngine(*this->getHardwareInfo());
    }
}

void RootDeviceEnvironment::initializeGfxCoreHelperFromProductHelper(bool hwQueuesSupported) {
    if (this->productHelper) {
        gfxCoreHelper->initializeFromProductHelper(*this->productHelper.get(), hwQueuesSupported);
    }
}

void RootDeviceEnvironment::initGfxCoreHelper() {
    if (gfxCoreHelper == nullptr) {
        gfxCoreHelper = GfxCoreHelper::create(this->getHardwareInfo()->platform.eRenderCoreFamily);
    }
}

void RootDeviceEnvironment::initProductHelper() {
    if (productHelper == nullptr) {
        productHelper = ProductHelper::create(this->getHardwareInfo()->platform.eProductFamily);
    }
}
void RootDeviceEnvironment::initCompilerProductHelper() {
    if (compilerProductHelper == nullptr) {
        compilerProductHelper = CompilerProductHelper::create(this->getHardwareInfo()->platform.eProductFamily);
    }
}

void RootDeviceEnvironment::initReleaseHelper() {
    if (releaseHelper == nullptr) {
        releaseHelper = ReleaseHelper::create(this->getHardwareInfo()->ipVersion);
    }
}

void RootDeviceEnvironment::initAilConfigurationHelper() {
    if (ailConfiguration == nullptr && debugManager.flags.EnableAIL.get()) {
        ailConfiguration = AILConfiguration::create(this->getHardwareInfo()->platform.eProductFamily);
    }
}

const ReleaseHelper &RootDeviceEnvironment::getReleaseHelper() const {
    UNRECOVERABLE_IF(releaseHelper == nullptr);
    return *releaseHelper;
}

AILConfiguration *RootDeviceEnvironment::getAILConfigurationHelper() const {
    return ailConfiguration.get();
}

BuiltIns *RootDeviceEnvironment::getBuiltIns() {
    if (this->builtins.get() == nullptr) {
        std::lock_guard<std::mutex> autolock(this->mtx);
        if (this->builtins.get() == nullptr) {
            this->builtins = std::make_unique<BuiltIns>();
        }
    }
    return this->builtins.get();
}

bool RootDeviceEnvironment::setNumberOfCcs(uint32_t numberOfCcs) {
    if (numberOfCcs == 0) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error: Invalid number of CCS - %u\n", numberOfCcs);
        return false;
    }

    hwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled = std::min(hwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled, numberOfCcs);
    limitedNumberOfCcs = true;
    if (aubCenter) {
        aubCenter->getAubManager()->setCCSMode(hwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled);
    }

    return true;
}

uint32_t RootDeviceEnvironment::getNumberOfCcs() const {
    return hwInfo->gtSystemInfo.CCSInfo.NumberOfCCSEnabled;
}

bool RootDeviceEnvironment::isNumberOfCcsLimited() const {
    return limitedNumberOfCcs;
}

void RootDeviceEnvironment::setNumberOfCcsExposedByKmd(uint32_t numberOfCcs) {
    this->numberOfCcsExposedByKmd = numberOfCcs;
}

uint32_t RootDeviceEnvironment::getNumberOfCcsExposedByKmd() const {
    return std::max(this->numberOfCcsExposedByKmd, getNumberOfCcs());
}

void RootDeviceEnvironment::initDummyAllocation() {
    std::call_once(isDummyAllocationInitialized, [this]() {
        this->dummyAllocation.reset(this->executionEnvironment.memoryManager->allocateGraphicsMemoryWithProperties(
            *this->dummyBlitProperties.get()));
    });
}

void RootDeviceEnvironment::setDummyBlitProperties(uint32_t rootDeviceIndex) {
    size_t size = 32 * MemoryConstants::kiloByte;
    this->dummyBlitProperties = std::make_unique<AllocationProperties>(rootDeviceIndex, size, NEO::AllocationType::buffer, getRootDeviceBitfield());
}

GraphicsAllocation *RootDeviceEnvironment::getDummyAllocation() const {
    return dummyAllocation.get();
}

void RootDeviceEnvironment::releaseDummyAllocation() {
    dummyAllocation.reset();
}

HostFunctionWorker *RootDeviceEnvironment::getOrCreateHostFunctionScheduler(int32_t threadsInThreadPoolLimit) {
    std::lock_guard<std::mutex> autolock(this->mtx);
    if (this->hostFunctionScheduler == nullptr) {
        this->hostFunctionScheduler = std::make_unique<HostFunctionScheduler>(threadsInThreadPoolLimit);
    }
    return this->hostFunctionScheduler.get();
}

AssertHandler *RootDeviceEnvironment::getAssertHandler(Device *neoDevice) {
    if (this->assertHandler.get() == nullptr) {
        std::lock_guard<std::mutex> autolock(this->mtx);
        if (this->assertHandler.get() == nullptr) {
            this->assertHandler = std::make_unique<AssertHandler>(neoDevice);
        }
    }
    return this->assertHandler.get();
}

bool RootDeviceEnvironment::isWddmOnLinux() const {
    return isWddmOnLinuxEnable;
}

template <typename HelperType>
HelperType &RootDeviceEnvironment::getHelper() const {
    if constexpr (std::is_same_v<HelperType, CompilerProductHelper>) {
        UNRECOVERABLE_IF(compilerProductHelper == nullptr);
        return *compilerProductHelper;
    } else if constexpr (std::is_same_v<HelperType, ProductHelper>) {
        UNRECOVERABLE_IF(productHelper == nullptr);
        return *productHelper;
    } else {
        static_assert(std::is_same_v<HelperType, GfxCoreHelper>, "Only CompilerProductHelper, ProductHelper and GfxCoreHelper are supported");
        UNRECOVERABLE_IF(gfxCoreHelper == nullptr);
        return *gfxCoreHelper;
    }
}

template ProductHelper &RootDeviceEnvironment::getHelper() const;
template CompilerProductHelper &RootDeviceEnvironment::getHelper() const;
template GfxCoreHelper &RootDeviceEnvironment::getHelper() const;

} // namespace NEO
