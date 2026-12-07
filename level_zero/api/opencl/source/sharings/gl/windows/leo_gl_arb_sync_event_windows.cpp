/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/device/device.h"
#include "shared/source/os_interface/gl_wrapper.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/windows/gdi_interface.h"
#include "shared/source/os_interface/windows/os_context_win.h"
#include "shared/source/os_interface/windows/sys_calls.h"
#include "shared/source/os_interface/windows/wddm/wddm.h"

#include "level_zero/api/opencl/extensions/public/cl_gl_private_intel.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/event/leo_event.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_arb_sync_event.h"
#include "level_zero/api/opencl/source/sharings/gl/windows/leo_gl_sharing_windows.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/event/event.h"

#include <atomic>
#include <cstdio>
#include <limits>

namespace NEO {
namespace LEO {

namespace {

char *createArbSyncEventName() {
    static std::atomic<uint32_t> synchCounter{0};
    const uint32_t id = synchCounter++;
    constexpr int maxDigitsForId = std::numeric_limits<uint32_t>::digits10;
    static const char prefix[] = "NEO_SYNC_";
    constexpr int nameMaxLen = sizeof(prefix) + maxDigitsForId + 1;
    char *name = new char[nameMaxLen];

    snprintf(name, nameMaxLen, "%s_%d", prefix, id);

    return name;
}

void destroySync(NEO::Gdi &gdi, D3DKMT_HANDLE sync) {
    if (!sync) {
        return;
    }
    D3DKMT_DESTROYSYNCHRONIZATIONOBJECT destroySyncInfo = {};
    destroySyncInfo.hSyncObject = sync;
    [[maybe_unused]] NTSTATUS status = gdi.destroySynchronizationObject(&destroySyncInfo);
    DEBUG_BREAK_IF(STATUS_SUCCESS != status);
}

void destroyEvent(HANDLE event) {
    if (!event) {
        return;
    }

    [[maybe_unused]] auto ret = NEO::SysCalls::closeHandle(event);
    DEBUG_BREAK_IF(TRUE != ret);
}

NEO::EngineControl &getDefaultEngine(Event &event) {
    return event.getL0Object()->getDevice()->getNEODevice()->getDefaultEngine();
}

NEO::OSInterface &getOsInterface(Event &event) {
    return *getDefaultEngine(event).commandStreamReceiver->getOSInterface();
}

} // namespace

void cleanupArbSyncObject(NEO::OSInterface &osInterface, CL_GL_SYNC_INFO *glSyncInfo) {
    if (nullptr == glSyncInfo) {
        return;
    }

    auto gdi = osInterface.getDriverModel()->as<NEO::Wddm>()->getGdi();
    UNRECOVERABLE_IF(nullptr == gdi);

    destroySync(*gdi, glSyncInfo->serverSynchronizationObject);
    destroySync(*gdi, glSyncInfo->clientSynchronizationObject);
    destroySync(*gdi, glSyncInfo->submissionSynchronizationObject);
    destroyEvent(glSyncInfo->event);
    destroyEvent(glSyncInfo->submissionEvent);

    delete[] glSyncInfo->eventName;
    delete[] glSyncInfo->submissionEventName;
}

bool setupArbSyncObject(GLSharingFunctions &sharing, NEO::OSInterface &osInterface, CL_GL_SYNC_INFO &glSyncInfo) {
    auto &sharingFunctions = static_cast<GLSharingFunctionsWindows &>(sharing);

    glSyncInfo.hContextToBlock = sharingFunctions.getGLContextHandle();
    const D3DKMT_HANDLE glDevice = sharingFunctions.getGLDeviceHandle();
    auto wddm = osInterface.getDriverModel()->as<NEO::Wddm>();

    D3DKMT_CREATESYNCHRONIZATIONOBJECT serverSyncInitInfo = {};
    serverSyncInitInfo.hDevice = glDevice;
    serverSyncInitInfo.Info.Type = D3DDDI_SEMAPHORE;
    serverSyncInitInfo.Info.Semaphore.MaxCount = 32;
    serverSyncInitInfo.Info.Semaphore.InitialCount = 0;
    NTSTATUS serverSyncInitStatus = wddm->getGdi()->createSynchronizationObject(&serverSyncInitInfo);
    glSyncInfo.serverSynchronizationObject = serverSyncInitInfo.hSyncObject;

    glSyncInfo.eventName = createArbSyncEventName();
    glSyncInfo.event = SysCalls::createEvent(nullptr, TRUE, FALSE, glSyncInfo.eventName);

    D3DKMT_CREATESYNCHRONIZATIONOBJECT2 clientSyncInitInfo = {};
    clientSyncInitInfo.hDevice = glDevice;
    clientSyncInitInfo.Info.Type = D3DDDI_CPU_NOTIFICATION;
    clientSyncInitInfo.Info.CPUNotification.Event = glSyncInfo.event;
    NTSTATUS clientSyncInitStatus = wddm->getGdi()->createSynchronizationObject2(&clientSyncInitInfo);
    glSyncInfo.clientSynchronizationObject = clientSyncInitInfo.hSyncObject;

    D3DKMT_CREATESYNCHRONIZATIONOBJECT2 submissionSyncEventInfo = {};
    glSyncInfo.submissionEventName = createArbSyncEventName();
    glSyncInfo.submissionEvent = SysCalls::createEvent(nullptr, TRUE, FALSE, glSyncInfo.submissionEventName);

    submissionSyncEventInfo.hDevice = glDevice;
    submissionSyncEventInfo.Info.Type = D3DDDI_CPU_NOTIFICATION;
    submissionSyncEventInfo.Info.CPUNotification.Event = glSyncInfo.submissionEvent;
    auto submissionSyncInitStatus = wddm->getGdi()->createSynchronizationObject2(&submissionSyncEventInfo);

    glSyncInfo.submissionSynchronizationObject = submissionSyncEventInfo.hSyncObject;
    glSyncInfo.waitCalled = false;

    bool setupFailed =
        (glSyncInfo.event == nullptr) ||
        (glSyncInfo.submissionEvent == nullptr) ||
        (STATUS_SUCCESS != serverSyncInitStatus) ||
        (STATUS_SUCCESS != clientSyncInitStatus) ||
        (STATUS_SUCCESS != submissionSyncInitStatus);

    if (setupFailed) {
        DEBUG_BREAK_IF(true);
        cleanupArbSyncObject(osInterface, &glSyncInfo);
        return false;
    }

    return true;
}

void signalArbSyncObject(NEO::OsContext &osContext, CL_GL_SYNC_INFO &glSyncInfo, bool signalAtSubmission) {
    auto &osContextWin = static_cast<OsContextWin &>(osContext);
    auto wddm = osContextWin.getWddm();

    D3DKMT_SIGNALSYNCHRONIZATIONOBJECT signalServerClientSyncInfo = {};
    signalServerClientSyncInfo.hContext = osContextWin.getWddmContextHandle();
    signalServerClientSyncInfo.Flags.SignalAtSubmission = signalAtSubmission;
    signalServerClientSyncInfo.ObjectHandleArray[0] = glSyncInfo.serverSynchronizationObject;
    signalServerClientSyncInfo.ObjectHandleArray[1] = glSyncInfo.clientSynchronizationObject;
    signalServerClientSyncInfo.ObjectCount = 2;
    [[maybe_unused]] NTSTATUS status = wddm->getGdi()->signalSynchronizationObject(&signalServerClientSyncInfo);
    if (STATUS_SUCCESS != status) {
        DEBUG_BREAK_IF(true);
        return;
    }

    D3DKMT_SIGNALSYNCHRONIZATIONOBJECT signalSubmissionSyncInfo = {};
    signalSubmissionSyncInfo.hContext = osContextWin.getWddmContextHandle();
    signalSubmissionSyncInfo.Flags.SignalAtSubmission = 1; // Don't wait for GPU to complete processing command buffer
    signalSubmissionSyncInfo.ObjectHandleArray[0] = glSyncInfo.submissionSynchronizationObject;
    signalSubmissionSyncInfo.ObjectCount = 1;
    status = wddm->getGdi()->signalSynchronizationObject(&signalSubmissionSyncInfo);
    DEBUG_BREAK_IF(STATUS_SUCCESS != status);

    if (signalAtSubmission) {
        // GL reads GL_SYNC_STATUS from this event with a zero timeout, and KMD sets it asynchronously
        [[maybe_unused]] auto ret = SysCalls::setEvent(glSyncInfo.event);
        DEBUG_BREAK_IF(TRUE != ret);
    }
}

void serverWaitForArbSyncObject(NEO::OSInterface &osInterface, CL_GL_SYNC_INFO &glSyncInfo, bool cpuSync) {
    auto wddm = osInterface.getDriverModel()->as<Wddm>();

    D3DKMT_WAITFORSYNCHRONIZATIONOBJECT waitForSyncInfo = {};
    waitForSyncInfo.hContext = glSyncInfo.hContextToBlock;
    waitForSyncInfo.ObjectCount = 1;
    waitForSyncInfo.ObjectHandleArray[0] = glSyncInfo.serverSynchronizationObject;

    NTSTATUS status = wddm->getGdi()->waitForSynchronizationObject(&waitForSyncInfo);
    if (status != STATUS_SUCCESS) {
        DEBUG_BREAK_IF(true);
        return;
    }

    if (cpuSync) {
        [[maybe_unused]] auto ret = SysCalls::waitForSingleObject(glSyncInfo.submissionEvent, INFINITE);
        if (ret != WAIT_OBJECT_0) {
            DEBUG_BREAK_IF(true);
            return;
        }
    }

    glSyncInfo.waitCalled = true;
}

GlArbSyncEvent::GlArbSyncEvent(Event &ev) : baseEvent(&ev), glSyncInfo(std::make_unique<CL_GL_SYNC_INFO>()) {
    ev.getContext()->getSharing<GLSharingFunctionsWindows>()->glArbSyncObjectSetup(getOsInterface(ev), *this->glSyncInfo);
}

GlArbSyncEvent::~GlArbSyncEvent() {
    this->baseEvent->getContext()->getSharing<GLSharingFunctionsWindows>()->glArbSyncObjectCleanup(getOsInterface(*this->baseEvent), this->glSyncInfo.get());
}

GlArbSyncEvent *GlArbSyncEvent::create(Event &baseEvent) {
    auto arbSyncEvent = new GlArbSyncEvent(baseEvent);
    baseEvent.setGlArbSyncEvent(arbSyncEvent);

    auto alreadyCompletedData = std::make_unique<bool>(baseEvent.queryAndUpdateEventStatus() == CL_COMPLETE);

    clSetEventCallback(&baseEvent, CL_COMPLETE, GlArbSyncEvent::unblockGlArbEvent, alreadyCompletedData.release());

    return arbSyncEvent;
}

void GlArbSyncEvent::unblockGlArbEvent(cl_event event, cl_int status, void *userData) {
    std::unique_ptr<bool> alreadyCompletedData(static_cast<bool *>(userData));

    auto pEvent = NEO::LEO::castToObject<NEO::LEO::Event>(event);

    // Commands waiting on a failed user event still complete, only the context is marked as terminated
    if (status < 0 || pEvent->getContext()->isTerminated()) {
        return;
    }

    auto &defaultEngine = getDefaultEngine(*pEvent);
    if (*alreadyCompletedData) {
        auto lock = defaultEngine.commandStreamReceiver->obtainUniqueOwnership();
        defaultEngine.commandStreamReceiver->stopDirectSubmission(true, true);
    }

    auto sharingFunctions = pEvent->getContext()->getSharing<GLSharingFunctionsWindows>();
    auto &syncInfo = *pEvent->getGlArbSyncEvent()->getSyncInfo();
    sharingFunctions->glArbSyncObjectSignal(*defaultEngine.osContext, syncInfo, true);
    sharingFunctions->glArbSyncObjectWaitServer(*defaultEngine.commandStreamReceiver->getOSInterface(), syncInfo, *alreadyCompletedData);
}

} // namespace LEO
} // namespace NEO

extern "C" CL_API_ENTRY cl_int CL_API_CALL
clGetCLEventInfoINTEL(cl_event event, PCL_GL_SYNC_INFO *pSyncInfoHandleRet, cl_context *pClContextRet) {
    if ((nullptr == pSyncInfoHandleRet) || (nullptr == pClContextRet)) {
        return CL_INVALID_ARG_VALUE;
    }

    auto neoEvent = NEO::LEO::castToObject<NEO::LEO::Event>(event);
    if (nullptr == neoEvent) {
        return CL_INVALID_EVENT;
    }

    if (neoEvent->getCommandType() != CL_COMMAND_RELEASE_GL_OBJECTS) {
        *pSyncInfoHandleRet = nullptr;
        *pClContextRet = static_cast<cl_context>(neoEvent->getContext());
        return CL_SUCCESS;
    }

    auto sharing = neoEvent->getContext()->getSharing<NEO::LEO::GLSharingFunctionsWindows>();
    if (sharing == nullptr) {
        return CL_INVALID_OPERATION;
    }

    auto arbSyncEvent = sharing->getOrCreateGlArbSyncEvent(*neoEvent);
    if (nullptr == arbSyncEvent) {
        return CL_OUT_OF_RESOURCES;
    }

    *pSyncInfoHandleRet = arbSyncEvent->getSyncInfo();
    *pClContextRet = static_cast<cl_context>(neoEvent->getContext());

    return CL_SUCCESS;
}

extern "C" CL_API_ENTRY cl_int CL_API_CALL
clReleaseGlSharedEventINTEL(cl_event event) {
    auto neoEvent = NEO::LEO::castToObject<NEO::LEO::Event>(event);
    if (nullptr == neoEvent) {
        return CL_INVALID_EVENT;
    }
    neoEvent->release();

    return CL_SUCCESS;
}
