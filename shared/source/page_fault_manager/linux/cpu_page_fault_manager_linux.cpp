/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/page_fault_manager/linux/cpu_page_fault_manager_linux.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/page_fault_manager/linux/tbx_page_fault_manager_linux.h"

#include <algorithm>
#include <sys/mman.h>

namespace NEO {
namespace {
// Read only with more than one previous handler: the first access in a thread can allocate memory, which is not safe in a signal handler.
constinit thread_local int handlerIndex = 0;

bool isPageFaultHandlerWrapper(const struct sigaction &handler) {
    return (handler.sa_flags & SA_SIGINFO) && handler.sa_sigaction == PageFaultManagerLinux::pageFaultHandlerWrapper;
}
} // namespace

std::unique_ptr<CpuPageFaultManager> CpuPageFaultManager::create() {
    auto pageFaultManager = [&]() -> std::unique_ptr<CpuPageFaultManager> {
        if (debugManager.isTbxPageFaultManagerEnabled()) {
            return TbxPageFaultManager::create();
        }
        return std::make_unique<PageFaultManagerLinux>();
    }();

    pageFaultManager->selectGpuDomainHandler();
    return pageFaultManager;
}

constinit std::atomic<PageFaultManagerLinux *> PageFaultManagerLinux::activePageFaultManager{nullptr};

PageFaultManagerLinux::PageFaultManagerLinux() {
    PageFaultManagerLinux::registerFaultHandler();
}

PageFaultManagerLinux::~PageFaultManagerLinux() {
    auto expectedPageFaultManager = this;
    auto wasActivePageFaultManager = activePageFaultManager.compare_exchange_strong(expectedPageFaultManager, nullptr);

    if (wasActivePageFaultManager && !previousHandlerRestored) {
        auto &previousPageFaultHandler = previousPageFaultHandlers[0];

        struct sigaction defaultPageFaultHandler = {};
        defaultPageFaultHandler.sa_handler = SIG_DFL;

        auto retVal = sigaction(SIGSEGV, isPageFaultHandlerWrapper(previousPageFaultHandler) ? &defaultPageFaultHandler : &previousPageFaultHandler, nullptr);
        UNRECOVERABLE_IF(retVal != 0);
        previousPageFaultHandlers.clear();
    }
}

bool PageFaultManagerLinux::checkFaultHandlerFromPageFaultManager() {
    struct sigaction currentPageFaultHandler = {};
    sigaction(SIGSEGV, NULL, &currentPageFaultHandler);
    return (currentPageFaultHandler.sa_sigaction == pageFaultHandlerWrapper);
}

void PageFaultManagerLinux::registerFaultHandler() {
    struct sigaction previousPageFaultHandler = {};
    auto retVal = sigaction(SIGSEGV, nullptr, &previousPageFaultHandler);
    UNRECOVERABLE_IF(retVal != 0);

    auto compareHandler = [&ph = previousPageFaultHandler](const struct sigaction &h) -> bool {
        return (h.sa_flags & SA_SIGINFO) ? (h.sa_sigaction == ph.sa_sigaction) : (h.sa_handler == ph.sa_handler);
    };
    if (std::find_if(previousPageFaultHandlers.begin(),
                     previousPageFaultHandlers.end(),
                     compareHandler) == previousPageFaultHandlers.end()) {
        previousPageFaultHandlers.push_back(previousPageFaultHandler);
    }

    activePageFaultManager.store(this);

    struct sigaction pageFaultManagerHandler = {};
    pageFaultManagerHandler.sa_flags = SA_SIGINFO | (previousPageFaultHandler.sa_flags & SA_ONSTACK);
    pageFaultManagerHandler.sa_sigaction = pageFaultHandlerWrapper;

    retVal = sigaction(SIGSEGV, &pageFaultManagerHandler, &previousPageFaultHandler);
    UNRECOVERABLE_IF(retVal != 0);

    previousHandlerRestored = false;
}

void PageFaultManagerLinux::pageFaultHandlerWrapper(int signal, siginfo_t *info, void *context) {
    auto pageFaultManager = activePageFaultManager.load();
    if (pageFaultManager == nullptr) {
        return;
    }

    auto handlePageFault = pageFaultManager->previousPageFaultHandlers.size() == 1 || handlerIndex == 0;
    if (!pageFaultManager->verifyAndHandlePageFault(info->si_addr, handlePageFault)) {
        pageFaultManager->callPreviousHandler(signal, info, context);
    }
}

void PageFaultManagerLinux::allowCPUMemoryAccess(void *ptr, size_t size) {
    auto retVal = mprotect(ptr, size, PROT_READ | PROT_WRITE);
    UNRECOVERABLE_IF(retVal != 0);
}

void PageFaultManagerLinux::protectCPUMemoryAccess(void *ptr, size_t size) {
    auto retVal = mprotect(ptr, size, PROT_NONE);
    UNRECOVERABLE_IF(retVal != 0);
}

void PageFaultManagerLinux::protectCpuMemoryFromWrites(void *ptr, size_t size) {
    auto retVal = mprotect(ptr, size, PROT_READ);
    UNRECOVERABLE_IF(retVal != 0);
}

void PageFaultManagerLinux::callPreviousHandler(int signal, siginfo_t *info, void *context) {
    const auto handlersCount = static_cast<int>(previousPageFaultHandlers.size());
    if (handlersCount == 1) {
        UNRECOVERABLE_IF(isPageFaultHandlerWrapper(previousPageFaultHandlers[0]));
        invokePreviousHandler(previousPageFaultHandlers[0], signal, info, context);
        return;
    }

    handlerIndex++;
    UNRECOVERABLE_IF(handlerIndex <= 0 || handlerIndex > handlersCount);
    invokePreviousHandler(previousPageFaultHandlers[handlersCount - handlerIndex], signal, info, context);
    handlerIndex--;
}

void PageFaultManagerLinux::invokePreviousHandler(const struct sigaction &previousPageFaultHandler, int signal, siginfo_t *info, void *context) {
    if (previousPageFaultHandler.sa_flags & SA_SIGINFO) {
        previousPageFaultHandler.sa_sigaction(signal, info, context);
    } else if (previousPageFaultHandler.sa_handler == SIG_DFL) {
        auto retVal = sigaction(SIGSEGV, &previousPageFaultHandler, nullptr);
        UNRECOVERABLE_IF(retVal != 0);
        previousHandlerRestored = true;
        previousPageFaultHandlers.clear();
    } else if (previousPageFaultHandler.sa_handler != SIG_IGN) {
        previousPageFaultHandler.sa_handler(signal);
    }
}

void PageFaultManagerLinux::allowCPUMemoryEvictionImpl(bool evict, void *ptr, CommandStreamReceiver &csr, OSInterface *osInterface) {}

} // namespace NEO
