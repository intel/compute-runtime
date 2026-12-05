/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/page_fault_manager/cpu_page_fault_manager.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/memory_properties_helpers.h"
#include "shared/source/helpers/options.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/utilities/spinlock.h"

#include <algorithm>

namespace NEO {

void CpuPageFaultManager::insertAllocation(void *ptr, size_t size, SVMAllocsManager *unifiedMemoryManager, void *cmdQ, const MemoryProperties &memoryProperties) {
    auto initialPlacement = MemoryPropertiesHelper::getUSMInitialPlacement(memoryProperties);
    const auto domain = (initialPlacement == GraphicsAllocation::UsmInitialPlacement::CPU) ? AllocationDomain::cpu : AllocationDomain::none;

    std::unique_lock<RecursiveSpinLock> lock{mtx};
    PageFaultData faultData{};
    faultData.size = size;
    faultData.unifiedMemoryManager = unifiedMemoryManager;
    faultData.cmdQ = cmdQ;
    faultData.domain = domain;
    this->memoryData.emplace(ptr, faultData);
    unifiedMemoryManager->nonGpuDomainAllocs.push_back(ptr);
    if (initialPlacement != GraphicsAllocation::UsmInitialPlacement::CPU) {
        this->protectCPUMemoryAccess(ptr, size);
    }
}

void CpuPageFaultManager::removeAllocation(void *ptr) {
    std::unique_lock<RecursiveSpinLock> lock{mtx};
    auto alloc = memoryData.find(ptr);
    if (alloc != memoryData.end()) {
        auto &pageFaultData = alloc->second;
        if (pageFaultData.domain == AllocationDomain::gpu) {
            allowCPUMemoryAccess(ptr, pageFaultData.size);
        } else {
            auto &cpuAllocs = pageFaultData.unifiedMemoryManager->nonGpuDomainAllocs;
            if (auto it = std::find(cpuAllocs.begin(), cpuAllocs.end(), ptr); it != cpuAllocs.end()) {
                cpuAllocs.erase(it);
            }
        }
        this->memoryData.erase(ptr);
    }
}

void CpuPageFaultManager::moveAllocationToGpuDomain(void *ptr) {
    std::unique_lock<RecursiveSpinLock> lock{mtx};
    auto alloc = memoryData.find(ptr);
    if (alloc != memoryData.end()) {
        auto &pageFaultData = alloc->second;
        if (pageFaultData.domain == AllocationDomain::cpu || pageFaultData.domain == AllocationDomain::none) {
            this->migrateStorageToGpuDomain(ptr, pageFaultData);

            auto &cpuAllocs = pageFaultData.unifiedMemoryManager->nonGpuDomainAllocs;
            if (auto it = std::find(cpuAllocs.begin(), cpuAllocs.end(), ptr); it != cpuAllocs.end()) {
                cpuAllocs.erase(it);
            }
        }
    }
}

void CpuPageFaultManager::moveAllocationsWithinUMAllocsManagerToGpuDomain(SVMAllocsManager *unifiedMemoryManager) {
    std::unique_lock<RecursiveSpinLock> lock{mtx};
    for (auto allocPtr : unifiedMemoryManager->nonGpuDomainAllocs) {
        auto &pageFaultData = this->memoryData[allocPtr];
        this->migrateStorageToGpuDomain(allocPtr, pageFaultData);
    }
    unifiedMemoryManager->nonGpuDomainAllocs.clear();
}

inline void CpuPageFaultManager::migrateStorageToGpuDomain(void *ptr, PageFaultData &pageFaultData) {
    if (pageFaultData.domain == AllocationDomain::cpu) {
        this->setCpuAllocEvictable(false, ptr, pageFaultData.unifiedMemoryManager);
        this->allowCPUMemoryEviction(false, ptr, pageFaultData);

        if (debugManager.flags.RegisterPageFaultHandlerOnMigration.get()) {
            if (this->checkFaultHandlerFromPageFaultManager() == false) {
                this->registerFaultHandler();
            }
        }

        const auto transferToGpu = [&]() {
            this->transferToGpu(ptr, pageFaultData.cmdQ);
        };

        if (debugManager.flags.PrintUmdSharedMigration.get()) {
            const auto start = std::chrono::steady_clock::now();
            transferToGpu();
            const auto elapsedTime = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
            PRINT_STRING(true, stdout, "UMD transferred shared allocation 0x%llx (%zu B) from CPU to GPU (%f us)\n", reinterpret_cast<unsigned long long int>(ptr), pageFaultData.size, elapsedTime / 1e3);
        } else {
            transferToGpu();
        }

        this->protectCPUMemoryAccess(ptr, pageFaultData.size);
    }
    pageFaultData.domain = AllocationDomain::gpu;
}

void CpuPageFaultManager::handlePageFault(void *ptr, PageFaultData &faultData) {
    gpuDomainHandler(this, ptr, faultData);
    this->setAubWritable(true, ptr, faultData.unifiedMemoryManager);
}

bool CpuPageFaultManager::verifyAndHandlePageFault(void *ptr, bool handleFault) {
    std::unique_lock<RecursiveSpinLock> lock{mtx};
    auto allocPtr = getFaultData(memoryData, ptr, handleFault);
    if (allocPtr == nullptr) {
        return false;
    }
    if (handleFault) {
        handlePageFault(allocPtr, memoryData[allocPtr]);
    }
    return true;
}

void CpuPageFaultManager::setGpuDomainHandler(gpuDomainHandlerFunc gpuHandlerFuncPtr) {
    this->gpuDomainHandler = gpuHandlerFuncPtr;
}

void CpuPageFaultManager::beginHostFunctionContext() {
    hostFunctionActive = true;
}

void CpuPageFaultManager::endHostFunctionContext() {
    hostFunctionActive = false;
    delete hostFunctionAllocationsToMigrate;
    hostFunctionAllocationsToMigrate = nullptr;
}

void CpuPageFaultManager::uploadTbxAllocationsDuringHostFunction() {
}

void CpuPageFaultManager::transferAndUnprotectMemory(CpuPageFaultManager *pageFaultHandler, void *allocPtr, PageFaultData &pageFaultData) {
    pageFaultHandler->migrateStorageToCpuDomain(allocPtr, pageFaultData);
    pageFaultHandler->allowCPUMemoryAccess(allocPtr, pageFaultData.size);
    pageFaultHandler->setCpuAllocEvictable(true, allocPtr, pageFaultData.unifiedMemoryManager);
    pageFaultHandler->allowCPUMemoryEviction(true, allocPtr, pageFaultData);
}

void CpuPageFaultManager::unprotectAndTransferMemory(CpuPageFaultManager *pageFaultHandler, void *allocPtr, PageFaultData &pageFaultData) {
    pageFaultHandler->allowCPUMemoryAccess(allocPtr, pageFaultData.size);
    pageFaultHandler->migrateStorageToCpuDomain(allocPtr, pageFaultData);
}

inline void CpuPageFaultManager::migrateStorageToCpuDomain(void *ptr, PageFaultData &pageFaultData) {
    if (pageFaultData.domain == AllocationDomain::gpu) {
        const auto transferToCpu = [&]() {
            this->transferToCpu(ptr, pageFaultData.size, pageFaultData.cmdQ);
        };

        if (debugManager.flags.PrintUmdSharedMigration.get()) {
            const auto start = std::chrono::steady_clock::now();
            transferToCpu();
            const auto elapsedTime = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
            PRINT_STRING(true, stdout, "UMD transferred shared allocation 0x%llx (%zu B) from GPU to CPU (%f us)\n", reinterpret_cast<unsigned long long int>(ptr), pageFaultData.size, elapsedTime / 1e3);
        } else {
            transferToCpu();
        }
        pageFaultData.unifiedMemoryManager->nonGpuDomainAllocs.push_back(ptr);

        if (hostFunctionActive) {
            if (hostFunctionAllocationsToMigrate == nullptr) {
                hostFunctionAllocationsToMigrate = new std::vector<void *>{ptr};
            } else {
                hostFunctionAllocationsToMigrate->push_back(ptr);
            }
        }
    }
    pageFaultData.domain = AllocationDomain::cpu;
}

void CpuPageFaultManager::migrateHostFunctionSharedAllocationsToGpuDomain() {

    if (hostFunctionAllocationsToMigrate == nullptr) {
        return;
    }

    for (auto ptr : *hostFunctionAllocationsToMigrate) {
        moveAllocationToGpuDomain(ptr);
    }
    hostFunctionAllocationsToMigrate->clear();
}

void CpuPageFaultManager::selectGpuDomainHandler() {
    if (debugManager.flags.SetCommandStreamReceiver.get() > static_cast<int32_t>(CommandStreamReceiverType::hardware) || debugManager.flags.NEO_CAL_ENABLED.get()) {
        this->gpuDomainHandler = &CpuPageFaultManager::unprotectAndTransferMemory;
    }
}

void CpuPageFaultManager::setAubWritable(bool writable, void *ptr, SVMAllocsManager *unifiedMemoryManager) {
    UNRECOVERABLE_IF(ptr == nullptr);
    auto svmAllocData = unifiedMemoryManager->getSVMAlloc(ptr);
    UNRECOVERABLE_IF(svmAllocData == nullptr);
    auto gpuAlloc = svmAllocData->gpuAllocations.getDefaultGraphicsAllocation();

    if (svmAllocData->cpuAllocation) {
        svmAllocData->cpuAllocation->setAubWritable(writable, GraphicsAllocation::allBanks);
        svmAllocData->cpuAllocation->setTbxWritable(writable, GraphicsAllocation::allBanks);
    }
    gpuAlloc->setAubWritable(writable, GraphicsAllocation::allBanks);
    gpuAlloc->setTbxWritable(writable, GraphicsAllocation::allBanks);
}

void CpuPageFaultManager::setCpuAllocEvictable(bool evictable, void *ptr, SVMAllocsManager *unifiedMemoryManager) {
    UNRECOVERABLE_IF(ptr == nullptr);
    auto svmAllocData = unifiedMemoryManager->getSVMAlloc(ptr);
    UNRECOVERABLE_IF(svmAllocData == nullptr);
    svmAllocData->cpuAllocation->setEvictable(evictable);
}

} // namespace NEO
