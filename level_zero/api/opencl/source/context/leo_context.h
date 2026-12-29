/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/device_bitfield.h"
#include "shared/source/utilities/stackvec.h"

#include "level_zero/api/opencl/source/api/leo_cl_types.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/sharings/leo_sharing.h"

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace L0 {
struct CommandList;
struct Context;
struct Device;
} // namespace L0

namespace NEO {
class SVMAllocsManager;
enum class EngineGroupType : uint32_t;

namespace LEO {

namespace InternalCmdListFunctions {
using CreateImmediateFunc = L0::CommandList *(*)(L0::Device * device, const ze_command_queue_desc_t *desc, bool internalUsage, NEO::EngineGroupType engineGroupType, ze_result_t &resultValue);
extern CreateImmediateFunc createImmediate;
} // namespace InternalCmdListFunctions

class Context;
class MemObj;
class RegularEventsManager;

template <>
struct OpenCLObjectMapper<_cl_context> {
    using DerivedType = Context;
};

class Context : public BaseObject<_cl_context> {
  public:
    static constexpr cl_ulong objectMagic = 0xA4234321DC002130LL;

    using CallbackT = void(CL_CALLBACK *)(cl_context, void *);

    Context(const cl_context_properties *properties, ze_context_handle_t contextHandle, cl_uint numDevices, const cl_device_id *devices, bool externalHandle);
    ~Context() override;

    cl_int initialize();

    cl_int getInfo(cl_context_info paramName, size_t paramValueSize,
                   void *paramValue, size_t *paramValueSizeRet);

    cl_int getMemAllocInfo(const void *ptr,
                           cl_mem_info_intel paramName,
                           size_t paramValueSize,
                           void *paramValue,
                           size_t *paramValueSizeRet);

    const void *getOsContextInfo(cl_context_info paramName, size_t &srcParamSize) const;

    cl_int getSupportedImageFormats(
        cl_mem_flags flags,
        cl_mem_object_type imageType,
        cl_uint numEntries,
        cl_image_format *imageFormats,
        cl_uint *numImageFormatsReturned);

    ze_event_handle_t obtainRegularEvent(bool timestamp, bool deferCacheFlushToHostSync);
    void returnRegularEvent(ze_event_handle_t event, bool timestamp);
    void returnUnsubmittedRegularEvent(ze_event_handle_t event, bool timestamp);

    void registerCallback(CallbackT func, void *userData) {
        auto lock = this->takeOwnership();
        this->callbacks.emplace_back(func, userData);
    }

    template <typename Sharing>
    Sharing *getSharing() {
        return static_cast<Sharing *>(this->sharingFunctions[Sharing::sharingId].get());
    }

    template <typename Sharing>
    void registerSharing(Sharing *sharing) {
        UNRECOVERABLE_IF(!sharing);
        this->sharingFunctions[Sharing::sharingId].reset(sharing);
    }

    uint32_t getDefaultRootDeviceIndex() const { return this->clDevices[0]->getRootDeviceIndex(); }
    ze_result_t getInternalCopyCmdList(uint32_t rootDeviceIndex, ze_command_list_handle_t &cmdList) { return this->getInternalCmdList(InternalCmdListType::copy, rootDeviceIndex, cmdList); }
    ze_result_t getInternalCopyCmdList(ze_command_list_handle_t &cmdList) { return this->getInternalCopyCmdList(this->getDefaultRootDeviceIndex(), cmdList); }
    ze_result_t getInternalComputeCmdList(uint32_t rootDeviceIndex, ze_command_list_handle_t &cmdList) { return this->getInternalCmdList(InternalCmdListType::compute, rootDeviceIndex, cmdList); }
    ze_result_t getInternalComputeCmdList(ze_command_list_handle_t &cmdList) { return this->getInternalComputeCmdList(this->getDefaultRootDeviceIndex(), cmdList); }

    [[nodiscard]] std::unique_lock<std::mutex> lockInternalCopy() { return this->lockInternalCmdList(InternalCmdListType::copy); }
    [[nodiscard]] std::unique_lock<std::mutex> lockInternalCompute() { return this->lockInternalCmdList(InternalCmdListType::compute); }

    bool isTerminated() const { return this->executionTerminated; }
    void terminateExecution() { this->executionTerminated = true; }
    bool getInteropUserSyncEnabled() const { return this->interopUserSync; }

    ClDevice *getClDevice() const { return this->clDevices[0]; }
    const std::vector<ClDevice *> &getClDevices() const { return this->clDevices; }
    bool isDeviceAssociated(const ClDevice &clDevice) const;
    ClDevice *findClDevice(ze_device_handle_t l0Device) const;
    ClDevice *getClDeviceByRootDeviceIndex(uint32_t rootDeviceIndex) const;

    const RootDeviceIndicesContainer &getRootDeviceIndices() const { return this->rootDeviceIndices; }
    const std::map<uint32_t, DeviceBitfield> &getDeviceBitfields() const { return this->deviceBitfields; }
    bool isSingleDeviceContext() const { return this->rootDeviceIndices.size() == 1u; }

    ze_context_handle_t getL0ContextHandle() const { return this->contextHandle; }
    L0::Context *getL0Object() const;
    SVMAllocsManager *getSvmAllocsManager() const;

    void destroyImageHandles(std::vector<ze_image_handle_t> &&imageHandles, MemObj *parentMemObj);
    void destroyCompletedImageHandles();
    void destroyPendingImageHandles();
    bool hasPendingImageDestroys() const { return this->numPendingImageDestroys != 0u; }

  protected:
    struct PendingImageDestroy {
        std::vector<ze_image_handle_t> imageHandles;
        MemObj *parentMemObj = nullptr;
    };

    bool areImageHandlesInUse(const std::vector<ze_image_handle_t> &imageHandles) const;
    void waitForImageHandlesCompletion(const std::vector<ze_image_handle_t> &imageHandles) const;
    void waitAndDestroyImageHandles(const PendingImageDestroy &pendingImageDestroy) const;
    static void destroyImageHandlesNow(const PendingImageDestroy &pendingImageDestroy);

    void setInteropUserSyncEnabled(bool enabled) { this->interopUserSync = enabled; }
    enum class InternalCmdListType : uint32_t {
        compute,
        copy,
        count
    };

    struct InternalCmdLists {
        std::map<uint32_t, ze_command_list_handle_t> handles;
        std::mutex submissionMtx;
    };

    ze_result_t getInternalCmdList(InternalCmdListType type, uint32_t rootDeviceIndex, ze_command_list_handle_t &cmdList);
    [[nodiscard]] std::unique_lock<std::mutex> lockInternalCmdList(InternalCmdListType type) { return std::unique_lock(this->getInternalCmdLists(type).submissionMtx); }
    InternalCmdLists &getInternalCmdLists(InternalCmdListType type) { return this->internalCmdLists[static_cast<size_t>(type)]; }
    std::map<uint32_t, ze_command_list_handle_t> &getInternalCmdListHandles(InternalCmdListType type) { return this->getInternalCmdLists(type).handles; }

    std::vector<std::pair<CallbackT, void *>> callbacks{};

    std::vector<std::unique_ptr<SharingFunctions>> sharingFunctions{};
    cl_bool preferD3dSharedResources = 0u;

    std::unique_ptr<RegularEventsManager> regularEventsManager;

    std::vector<cl_context_properties> contextProperties{};

    std::vector<ClDevice *> clDevices{};
    RootDeviceIndicesContainer rootDeviceIndices{};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{};
    Platform *platform = nullptr;
    ze_context_handle_t contextHandle = nullptr;
    std::array<InternalCmdLists, static_cast<size_t>(InternalCmdListType::count)> internalCmdLists{};
    std::mutex pendingImageDestroysMtx;
    std::vector<PendingImageDestroy> pendingImageDestroys;
    std::atomic<size_t> numPendingImageDestroys = 0u;
    std::mutex internalCmdListsCreationMtx;

    bool interopUserSync = false;
    std::atomic<bool> executionTerminated = false;
    bool externalHandle = false;
};

static_assert(NEO::NonCopyableAndNonMovable<Context>);

} // namespace LEO
} // namespace NEO
