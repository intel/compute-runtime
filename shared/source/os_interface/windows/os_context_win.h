/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/windows/wddm/wddm.h"
#include "shared/source/os_interface/windows/wddm_residency_controller.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include <mutex>

namespace NEO {

class Wddm;

struct HardwareQueue {
    D3DKMT_HANDLE handle = 0;
    D3DKMT_HANDLE progressFenceHandle = 0;
    VOID *progressFenceCpuVA = nullptr;
    D3DGPU_VIRTUAL_ADDRESS progressFenceGpuVA = 0;
};

struct MonitoredFenceKmdWaitData {
    // An asynchronous KMD wait can outlive the API timeout, so keep its event across calls.
    // The mutex prevents resetting or closing the event while another thread is waiting.
    std::mutex mutex;
    HANDLE eventHandle = nullptr;
    uint64_t pendingFenceValue = 0;
};

class OsContextWin : public OsContext {
  public:
    OsContextWin() = delete;
    ~OsContextWin() override;

    OsContextWin(Wddm &wddm, uint32_t rootDeviceIndex, uint32_t contextId, const EngineDescriptor &engineDescriptor);

    D3DKMT_HANDLE getWddmContextHandle() const { return wddmContextHandle; }
    void setWddmContextHandle(D3DKMT_HANDLE wddmContextHandle) { this->wddmContextHandle = wddmContextHandle; }
    uint32_t getPhysicalAdapterIndex() const { return physicalAdapterIndex; }
    void setPhysicalAdapterIndex(uint32_t physicalAdapterIndex) { this->physicalAdapterIndex = physicalAdapterIndex; }
    HardwareQueue getHwQueue() const { return hardwareQueue; }
    void setHwQueue(HardwareQueue hardwareQueue) { this->hardwareQueue = hardwareQueue; }
    bool isDirectSubmissionSupported() const override;
    bool isExternalSemaphoreGpuWaitSupported() const override { return true; }
    Wddm *getWddm() const { return &wddm; }
    MOCKABLE_VIRTUAL WddmResidencyController &getResidencyController();
    static OsContext *create(OSInterface *osInterface, uint32_t rootDeviceIndex, uint32_t contextId, const EngineDescriptor &engineDescriptor);
    MonitoredFence &getMonitoredFence() { return monitoredFence; }
    const MonitoredFence &getMonitoredFence() const { return monitoredFence; }
    MonitoredFenceKmdWaitData &getMonitoredFenceKmdWaitData() { return monitoredFenceKmdWaitData; }
    void releaseMonitoredFenceKmdWaitEvent();
    void resetMonitoredFenceParams(D3DKMT_HANDLE &handle, uint64_t *cpuAddress, D3DGPU_VIRTUAL_ADDRESS &gpuAddress);
    bool wasAllocationUsedSinceLastTrim(uint64_t fenceValue) { return fenceValue > lastTrimFenceValue; }
    void updateLastTrimFenceValue() { lastTrimFenceValue = *monitoredFence.cpuAddress; }
    uint64_t getLastTrimFenceValue() const { return this->lastTrimFenceValue; };
    void reInitializeContext() override;
    void getDeviceLuidArray(std::vector<uint8_t> &luidData, size_t arraySize);
    uint32_t getDeviceNodeMask();
    uint64_t getOfflineDumpContextId(uint32_t deviceIndex) const override;
    void prepareLatePreemptionStart(CREATECONTEXT_PVTDATA &privateData);
    void stopLatePreemptionStartWait();
    bool checkLatePreemptionStartSupport();

    HANDLE latePreemptionStartEventHandle = 0;
    HANDLE latePreemptionStartWaitObjectHandle = 0;
    D3DKMT_HANDLE latePreemptionStartSyncObjectHandle = 0;

  protected:
    bool initializeContext() override;

    HardwareQueue hardwareQueue;

    MonitoredFence monitoredFence = {};
    MonitoredFenceKmdWaitData monitoredFenceKmdWaitData;
    uint64_t lastTrimFenceValue = 0u;

    Wddm &wddm;
    D3DKMT_HANDLE wddmContextHandle = 0;
    uint32_t physicalAdapterIndex = 0u;
};
} // namespace NEO
