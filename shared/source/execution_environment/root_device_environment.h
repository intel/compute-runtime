/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/built_ins/sip_kernel_type.h"
#include "shared/source/helpers/device_bitfield.h"
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/helpers/options.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>

namespace NEO {
class AssertHandler;
class AubCenter;
class BindlessHeapsHelper;
class BuiltIns;
class CompilerInterface;
class FrontEndController;
class SipExternalLib;
class Debugger;
class Device;
class ExecutionEnvironment;
class GmmClientContext;
class GmmHelper;
class GmmPageTableMngr;
class HwDeviceId;
class MemoryManager;
class MemoryOperationsHandler;
class OSInterface;
class OSTime;
class SipKernel;
class SWTagsManager;
class ProductHelper;
class GfxCoreHelper;
class ApiGfxCoreHelper;
class CompilerProductHelper;
class GraphicsAllocation;
class ReleaseHelper;
class AILConfiguration;
class HostFunctionWorker;

struct AllocationProperties;
struct HardwareInfo;

struct RootDeviceEnvironment : NonCopyableClass {

  protected:
    std::unique_ptr<HardwareInfo> hwInfo;

  public:
    RootDeviceEnvironment(ExecutionEnvironment &executionEnvironment, uint32_t index);
    RootDeviceEnvironment(ExecutionEnvironment &executionEnvironment) : RootDeviceEnvironment(executionEnvironment, 0) {}
    MOCKABLE_VIRTUAL ~RootDeviceEnvironment();

    MOCKABLE_VIRTUAL const HardwareInfo *getHardwareInfo() const;
    HardwareInfo *getMutableHardwareInfo() const;
    uint32_t getRootDeviceIndex() const;
    void setHwInfoAndInitHelpers(const HardwareInfo *hwInfo);
    void setHwInfo(const HardwareInfo *hwInfo);
    bool isWddmOnLinux() const;

    MOCKABLE_VIRTUAL void initAubCenter(bool localMemoryEnabled, const std::string &aubFileName, CommandStreamReceiverType csrType);
    MOCKABLE_VIRTUAL bool initOsInterface(std::unique_ptr<HwDeviceId> &&hwDeviceId, uint32_t rootDeviceIndex);
    void initOsTime();
    void initGmm();
    void initDebuggerL0(Device *neoDevice);
    void initWaitUtils();
    MOCKABLE_VIRTUAL void initDummyAllocation();
    void setDummyBlitProperties(uint32_t rootDeviceIndex);

    MOCKABLE_VIRTUAL void prepareForCleanup() const;
    MOCKABLE_VIRTUAL bool initAilConfiguration();
    GmmHelper *getGmmHelper() const;
    GmmClientContext *getGmmClientContext() const;
    MOCKABLE_VIRTUAL CompilerInterface *getCompilerInterface();
    SipExternalLib *getSipExternalLibInterface();
    BuiltIns *getBuiltIns();
    BindlessHeapsHelper *getBindlessHeapsHelper() const;
    AssertHandler *getAssertHandler(Device *neoDevice);
    void createBindlessHeapsHelper(Device *rootDevice, bool availableDevices);

    FrontEndController *getFrontEndController() const;
    void createFrontEndController(Device *rootDevice);
    bool setNumberOfCcs(uint32_t numberOfCcs);
    uint32_t getNumberOfCcs() const;
    bool isNumberOfCcsLimited() const;
    void setNumberOfCcsExposedByKmd(uint32_t numberOfCcs);
    uint32_t getNumberOfCcsExposedByKmd() const;
    void initProductHelper();
    void initHelpers();
    void initGfxCoreHelper();
    void initializeGfxCoreHelperFromHwInfo();
    void initializeGfxCoreHelperFromProductHelper(bool hwQueuesSupported);
    void initApiGfxCoreHelper();
    void initCompilerProductHelper();
    void initReleaseHelper();
    void initAilConfigurationHelper();
    const ReleaseHelper &getReleaseHelper() const;
    AILConfiguration *getAILConfigurationHelper() const;
    template <typename HelperType>
    HelperType &getHelper() const;
    const ProductHelper &getProductHelper() const;
    bool isLowPriorityContextGroupSupported() const;
    bool isRootLowPriorityContextGroupSupported(const DeviceBitfield &rootDeviceBitfield) const;
    DeviceBitfield getRootDeviceBitfield() const;
    uint32_t getContextGroupContextsCountForAggregatedProcesses() const;
    GraphicsAllocation *getDummyAllocation() const;
    void releaseDummyAllocation();

    void setExposeSingleDeviceMode(bool singleDeviceMode) {
        exposeSingleDevice = singleDeviceMode;
    }
    bool isExposeSingleDeviceMode() const {
        return exposeSingleDevice;
    }

    void setHighPriorityCopyContextInUse() {
        highPriorityCopyContextInUse = true;
    }
    bool isHighPriorityCopyContextInUse() const {
        return highPriorityCopyContextInUse;
    }

    HostFunctionWorker *getOrCreateHostFunctionScheduler(int32_t threadsInThreadPoolLimit);

    std::unique_ptr<SipKernel> sipKernels[static_cast<uint32_t>(SipKernelType::count)];
    std::unique_ptr<GmmHelper> gmmHelper;
    std::unique_ptr<OSInterface> osInterface;
    std::unique_ptr<MemoryOperationsHandler> memoryOperationsInterface;
    std::unique_ptr<AubCenter> aubCenter;
    std::unique_ptr<OSTime> osTime;

    std::unique_ptr<CompilerInterface> compilerInterface;
    std::unique_ptr<SipExternalLib> sipExternalLib;
    bool sipExternalLibLookupDone = false;
    std::unique_ptr<BuiltIns> builtins;
    std::unique_ptr<Debugger> debugger;
    std::unique_ptr<SWTagsManager> tagsManager;
    std::unique_ptr<ApiGfxCoreHelper> apiGfxCoreHelper;
    std::unique_ptr<GfxCoreHelper> gfxCoreHelper;
    std::unique_ptr<ProductHelper> productHelper;
    std::unique_ptr<CompilerProductHelper> compilerProductHelper;
    std::unique_ptr<ReleaseHelper> releaseHelper;
    std::unique_ptr<AILConfiguration> ailConfiguration;
    std::unique_ptr<BindlessHeapsHelper> bindlessHeapsHelper;
    std::unique_ptr<FrontEndController> frontEndController;
    std::unique_ptr<HostFunctionWorker> hostFunctionScheduler;
    std::unique_ptr<AssertHandler> assertHandler;

    ExecutionEnvironment &executionEnvironment;

    DeviceBitfield deviceAffinityMask = DeviceBitfield{}.set();

  protected:
    struct DummyAllocationDeleter {
        void operator()(GraphicsAllocation *allocation) const;
        ExecutionEnvironment &executionEnvironment;
    };
    std::unique_ptr<GraphicsAllocation, DummyAllocationDeleter> dummyAllocation{nullptr, DummyAllocationDeleter{executionEnvironment}};

    uint32_t numberOfCcsExposedByKmd = 0;
    bool limitedNumberOfCcs = false;
    bool isWddmOnLinuxEnable = false;
    bool exposeSingleDevice = false;
    std::atomic<bool> highPriorityCopyContextInUse = false;
    std::once_flag isDummyAllocationInitialized;
    std::unique_ptr<AllocationProperties> dummyBlitProperties;
    const uint32_t index;

  private:
    std::mutex mtx;
};

static_assert(NEO::NonCopyable<RootDeviceEnvironment>);

} // namespace NEO
