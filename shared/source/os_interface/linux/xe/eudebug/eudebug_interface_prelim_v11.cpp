/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/linux/xe/eudebug/eudebug_interface_prelim_v11.h"

#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/string.h"
#include "shared/source/os_interface/linux/xe/eudebug/eudebug_uapi_prelim_v11.h"

#include <algorithm>
#include <cstring>

using namespace NEO::EuDebugPrelimV11Uapi;

namespace NEO {
uint32_t EuDebugInterfacePrelimV11::getParamValue(EuDebugParam param) const {
    switch (param) {
    case EuDebugParam::connect:
        return PRELIM_DRM_IOCTL_V2_XE_EUDEBUG_CONNECT;
    case EuDebugParam::euControlCmdInterruptAll:
        return PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_INTERRUPT_ALL;
    case EuDebugParam::euControlCmdResume:
        return PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_RESUME;
    case EuDebugParam::euControlCmdStopped:
        return PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_STOPPED;
    case EuDebugParam::euControlCmdUnlock:
        return PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_UNLOCK;
    case EuDebugParam::eventBitCreate:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE;
    case EuDebugParam::eventBitDestroy:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY;
    case EuDebugParam::eventBitNeedAck:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK;
    case EuDebugParam::eventBitStateChange:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_STATE_CHANGE;
    case EuDebugParam::eventTypeEuAttention:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_EU_ATTENTION;
    case EuDebugParam::eventTypeExecQueue:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE;
    case EuDebugParam::eventTypeExecQueuePlacements:
        return 0;
    case EuDebugParam::eventTypeMetadata:
        return 0;
    case EuDebugParam::eventTypeOpen:
        return 0;
    case EuDebugParam::eventTypePagefault:
        return 0;
    case EuDebugParam::eventTypeSyncHost:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_SYNC_HOST;
    case EuDebugParam::eventTypeRead:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_READ;
    case EuDebugParam::eventTypeVm:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_VM;
    case EuDebugParam::eventTypeVmBind:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND;
    case EuDebugParam::eventTypeVmBindOp:
        return 0;
    case EuDebugParam::eventTypeVmBindOpMetadata:
        return 0;
    case EuDebugParam::eventTypeVmBindUfence:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE;
    case EuDebugParam::eventVmBindFlagUfence:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE;
    case EuDebugParam::execQueueSetPropertyEuDebug:
        return PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG;
    case EuDebugParam::execQueueSetPropertyValueEnable:
        return PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE;
    case EuDebugParam::execQueueSetPropertyValuePageFaultEnable:
        return PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_PAGEFAULT_ENABLE;
    case EuDebugParam::ioctlAckEvent:
        return PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT;
    case EuDebugParam::ioctlEuControl:
        return PRELIM_DRM_XE_EUDEBUG_IOCTL_EU_CONTROL;
    case EuDebugParam::ioctlReadEvent:
        return PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT;
    case EuDebugParam::ioctlReadMetadata:
        return 0;
    case EuDebugParam::ioctlVmOpen:
        return PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN;
    case EuDebugParam::metadataCreate:
        return 0;
    case EuDebugParam::metadataDestroy:
        return 0;
    case EuDebugParam::metadataElfBinary:
        return 0;
    case EuDebugParam::metadataModuleArea:
        return 0;
    case EuDebugParam::metadataProgramModule:
        return 0;
    case EuDebugParam::metadataSbaArea:
        return 0;
    case EuDebugParam::metadataSipArea:
        return 0;
    case EuDebugParam::vmBindOpExtensionsAttachDebug:
        return 0;
    case EuDebugParam::eventTypeVmBindOpDebugData:
        return PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA;
    case EuDebugParam::vmBindOpExtensionsAddDebugData:
        return PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA;
    case EuDebugParam::vmBindOpExtensionsRemoveDebugData:
        return PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA;
    case EuDebugParam::vmBindOpExtensionsDebugDataModuleArea:
        return PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA;
    case EuDebugParam::vmBindOpExtensionsDebugDataSbaArea:
        return PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SBA_AREA;
    case EuDebugParam::vmBindOpExtensionsDebugDataSipArea:
        return PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SIP_AREA;
    case EuDebugParam::vmBindOpExtensionsDebugDataPseudoFlag:
        return PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO;
    case EuDebugParam::vmBindOpExtensionDebugDataName:
        return PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA;
    }
    return 0;
}

bool EuDebugInterfacePrelimV11::isExecQueuePageFaultEnableSupported() {
    return true;
}

EuDebugInterfaceType EuDebugInterfacePrelimV11::getInterfaceType() const {
    return EuDebugInterfaceType::upstream;
}

uint64_t EuDebugInterfacePrelimV11::getDefaultClientHandle() const {
    return defaultClientHandle;
}

std::unique_ptr<EuDebugEventEuAttention, void (*)(EuDebugEventEuAttention *)> EuDebugInterfacePrelimV11::toEuDebugEventEuAttention(const void *drmType) {
    const prelim_drm_xe_eudebug_event_eu_attention *event = static_cast<const prelim_drm_xe_eudebug_event_eu_attention *>(drmType);
    EuDebugEventEuAttention *pEuAttentionEvent = static_cast<EuDebugEventEuAttention *>(malloc(sizeof(EuDebugEventEuAttention) + event->bitmask_size * sizeof(uint8_t)));

    pEuAttentionEvent->base.len = event->base.len;
    pEuAttentionEvent->base.type = event->base.type;
    pEuAttentionEvent->base.flags = event->base.flags;
    pEuAttentionEvent->base.seqno = event->base.seqno;
    pEuAttentionEvent->base.reserved = event->base.reserved;

    memcpy(pEuAttentionEvent->bitmask, event->bitmask, event->bitmask_size * sizeof(uint8_t));
    pEuAttentionEvent->bitmaskSize = event->bitmask_size;
    pEuAttentionEvent->flags = event->flags;
    pEuAttentionEvent->lrcHandle = event->lrc_handle;
    pEuAttentionEvent->execQueueHandle = event->exec_queue_handle;
    pEuAttentionEvent->clientHandle = defaultClientHandle;

    auto deleter = [](EuDebugEventEuAttention *ptr) {
        free(ptr);
    };

    return std::unique_ptr<EuDebugEventEuAttention, void (*)(EuDebugEventEuAttention *)>(pEuAttentionEvent, deleter);
}

EuDebugEventClient EuDebugInterfacePrelimV11::toEuDebugEventClient(const void *drmType) {
    UNRECOVERABLE_IF(true);
    return {};
}

EuDebugEventVm EuDebugInterfacePrelimV11::toEuDebugEventVm(const void *drmType) {
    const prelim_drm_xe_eudebug_event_vm *event = static_cast<const prelim_drm_xe_eudebug_event_vm *>(drmType);
    EuDebugEventVm euVmEvent = {};

    euVmEvent.base.len = event->base.len;
    euVmEvent.base.type = event->base.type;
    euVmEvent.base.flags = event->base.flags;
    euVmEvent.base.seqno = event->base.seqno;
    euVmEvent.base.reserved = event->base.reserved;
    euVmEvent.vmHandle = event->vm_handle;
    euVmEvent.clientHandle = defaultClientHandle;

    return euVmEvent;
}

std::unique_ptr<EuDebugEventExecQueue, void (*)(EuDebugEventExecQueue *)> EuDebugInterfacePrelimV11::toEuDebugEventExecQueue(const void *drmType) {
    const prelim_drm_xe_eudebug_event_exec_queue *event = static_cast<const prelim_drm_xe_eudebug_event_exec_queue *>(drmType);
    EuDebugEventExecQueue *pExecQueueEvent = static_cast<EuDebugEventExecQueue *>(malloc(sizeof(EuDebugEventExecQueue) + event->width * sizeof(uint64_t)));

    pExecQueueEvent->base.len = event->base.len;
    pExecQueueEvent->base.type = event->base.type;
    pExecQueueEvent->base.flags = event->base.flags;
    pExecQueueEvent->base.seqno = event->base.seqno;
    pExecQueueEvent->base.reserved = event->base.reserved;

    pExecQueueEvent->execQueueHandle = event->exec_queue_handle;
    pExecQueueEvent->engineClass = event->engine_class;
    pExecQueueEvent->width = event->width;
    pExecQueueEvent->vmHandle = event->vm_handle;
    pExecQueueEvent->clientHandle = defaultClientHandle;
    memcpy(pExecQueueEvent->lrcHandle, event->lrc_handle, event->width * sizeof(uint64_t));

    auto deleter = [](EuDebugEventExecQueue *ptr) {
        free(ptr);
    };

    return std::unique_ptr<EuDebugEventExecQueue, void (*)(EuDebugEventExecQueue *)>(pExecQueueEvent, deleter);
}

std::unique_ptr<EuDebugEventExecQueuePlacements, void (*)(EuDebugEventExecQueuePlacements *)> EuDebugInterfacePrelimV11::toEuDebugEventExecQueuePlacements(const void *drmType) {

    UNRECOVERABLE_IF(true);
    return std::unique_ptr<EuDebugEventExecQueuePlacements, void (*)(EuDebugEventExecQueuePlacements *)>(nullptr, [](EuDebugEventExecQueuePlacements *ptr) {});
}

EuDebugEventMetadata EuDebugInterfacePrelimV11::toEuDebugEventMetadata(const void *drmType) {

    UNRECOVERABLE_IF(true);
    return {};
}

EuDebugEventVmBind EuDebugInterfacePrelimV11::toEuDebugEventVmBind(const void *drmType) {
    const prelim_drm_xe_eudebug_event_vm_bind *event = static_cast<const prelim_drm_xe_eudebug_event_vm_bind *>(drmType);
    EuDebugEventVmBind vmBindEvent = {};

    vmBindEvent.base.len = event->base.len;
    vmBindEvent.base.type = event->base.type;
    vmBindEvent.base.flags = event->base.flags;
    vmBindEvent.base.seqno = event->base.seqno;
    vmBindEvent.base.reserved = event->base.reserved;
    vmBindEvent.flags = event->flags;
    vmBindEvent.numBinds = event->num_bind_ops;
    vmBindEvent.vmHandle = event->vm_handle;
    vmBindEvent.clientHandle = defaultClientHandle;

    return vmBindEvent;
}

NEO::EuDebugEventVmBindOp EuDebugInterfacePrelimV11::toEuDebugEventVmBindOp(const void *drmType) {

    UNRECOVERABLE_IF(true);
    return {};
}

EuDebugEventVmBindOpMetadata EuDebugInterfacePrelimV11::toEuDebugEventVmBindOpMetadata(const void *drmType) {

    UNRECOVERABLE_IF(true);
    return {};
}

EuDebugEventVmBindUfence EuDebugInterfacePrelimV11::toEuDebugEventVmBindUfence(const void *drmType) {
    const prelim_drm_xe_eudebug_event_vm_bind_ufence *event = static_cast<const prelim_drm_xe_eudebug_event_vm_bind_ufence *>(drmType);
    EuDebugEventVmBindUfence vmBindUfenceEvent = {};

    vmBindUfenceEvent.base.len = event->base.len;
    vmBindUfenceEvent.base.type = event->base.type;
    vmBindUfenceEvent.base.flags = event->base.flags;
    vmBindUfenceEvent.base.seqno = event->base.seqno;
    vmBindUfenceEvent.base.reserved = event->base.reserved;

    vmBindUfenceEvent.vmBindRefSeqno = event->vm_bind_ref_seqno;

    return vmBindUfenceEvent;
}

std::unique_ptr<EuDebugEventPageFault, void (*)(EuDebugEventPageFault *)> EuDebugInterfacePrelimV11::toEuDebugEventPageFault(const void *drmType) {
    UNRECOVERABLE_IF(true);
    return std::unique_ptr<EuDebugEventPageFault, void (*)(EuDebugEventPageFault *)>(nullptr, [](EuDebugEventPageFault *ptr) {});
}

EuDebugEventSyncHost EuDebugInterfacePrelimV11::toEuDebugEventSyncHost(const void *drmType) {
    const prelim_drm_xe_eudebug_event_sync_host *event = static_cast<const prelim_drm_xe_eudebug_event_sync_host *>(drmType);
    EuDebugEventSyncHost syncHostEvent = {};

    syncHostEvent.base.len = event->base.len;
    syncHostEvent.base.type = event->base.type;
    syncHostEvent.base.flags = event->base.flags;
    syncHostEvent.base.seqno = event->base.seqno;
    syncHostEvent.base.reserved = event->base.reserved;
    syncHostEvent.clientHandle = defaultClientHandle;
    syncHostEvent.execQueueHandle = event->exec_queue_handle;
    syncHostEvent.lrcHandle = event->lrc_handle;

    return syncHostEvent;
}

EuDebugEuControl EuDebugInterfacePrelimV11::toEuDebugEuControl(const void *drmType) {
    const prelim_drm_xe_eudebug_eu_control *euControl = static_cast<const prelim_drm_xe_eudebug_eu_control *>(drmType);
    EuDebugEuControl control = {};

    control.bitmaskPtr = euControl->bitmask_ptr;
    control.bitmaskSize = euControl->bitmask_size;
    control.cmd = euControl->cmd;
    control.flags = euControl->flags;
    control.execQueueHandle = euControl->exec_queue_handle;
    control.lrcHandle = euControl->lrc_handle;
    control.seqno = euControl->seqno;
    control.clientHandle = defaultClientHandle;

    return control;
}

EuDebugEventVmBindOpDebugData EuDebugInterfacePrelimV11::toEuDebugEventVmBindOpDebugData(const void *drmType) {
    const prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *event = static_cast<const prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *>(drmType);
    EuDebugEventVmBindOpDebugData vmBindDebugDataEvent = {};

    vmBindDebugDataEvent.base.len = event->base.len;
    vmBindDebugDataEvent.base.type = event->base.type;
    vmBindDebugDataEvent.base.flags = event->base.flags;
    vmBindDebugDataEvent.base.seqno = event->base.seqno;
    vmBindDebugDataEvent.base.reserved = event->base.reserved;

    vmBindDebugDataEvent.clientHandle = defaultClientHandle;
    vmBindDebugDataEvent.vmBindRefSeqno = event->vm_bind_ref_seqno;
    vmBindDebugDataEvent.addr = event->addr;
    vmBindDebugDataEvent.range = event->range;
    vmBindDebugDataEvent.flags = event->flags;
    vmBindDebugDataEvent.offset = event->offset;
    vmBindDebugDataEvent.reserved = event->reserved;

    if (event->flags & PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO) {
        vmBindDebugDataEvent.pseudoPath = event->pseudopath;
    } else {
        constexpr size_t pathnameOffset = offsetof(prelim_drm_xe_eudebug_event_vm_bind_op_debug_data, pathname);
        const size_t pathnameSizeInEvent = event->base.len > pathnameOffset ? event->base.len - pathnameOffset : 0;
        strncpy_s(vmBindDebugDataEvent.pathName, sizeof(vmBindDebugDataEvent.pathName), event->pathname, std::min(pathnameSizeInEvent, sizeof(vmBindDebugDataEvent.pathName) - 1));
    }

    return vmBindDebugDataEvent;
}

EuDebugConnect EuDebugInterfacePrelimV11::toEuDebugConnect(const void *drmType) {
    const prelim_v2_drm_xe_eudebug_connect *event = static_cast<const prelim_v2_drm_xe_eudebug_connect *>(drmType);
    EuDebugConnect connectEvent = {};

    connectEvent.extensions = event->extensions;
    connectEvent.flags = event->flags;
    connectEvent.version = 0;

    return connectEvent;
}

std::unique_ptr<void, void (*)(void *)> EuDebugInterfacePrelimV11::toDrmEuDebugConnect(const EuDebugConnect &connect) {
    struct prelim_v2_drm_xe_eudebug_connect *pDrmConnect = new prelim_v2_drm_xe_eudebug_connect();

    pDrmConnect->extensions = connect.extensions;
    pDrmConnect->flags = connect.flags;
    pDrmConnect->fd = connect.pid;

    auto deleter = [](void *ptr) {
        delete static_cast<prelim_v2_drm_xe_eudebug_connect *>(ptr);
    };
    return std::unique_ptr<void, void (*)(void *)>(pDrmConnect, deleter);
}

std::unique_ptr<void, void (*)(void *)> EuDebugInterfacePrelimV11::toDrmEuDebugEuControl(const EuDebugEuControl &euControl) {
    struct prelim_drm_xe_eudebug_eu_control *pDrmEuControl = new prelim_drm_xe_eudebug_eu_control();

    pDrmEuControl->bitmask_ptr = euControl.bitmaskPtr;
    pDrmEuControl->bitmask_size = euControl.bitmaskSize;
    pDrmEuControl->cmd = euControl.cmd;
    pDrmEuControl->flags = euControl.flags;
    pDrmEuControl->exec_queue_handle = euControl.execQueueHandle;
    pDrmEuControl->lrc_handle = euControl.lrcHandle;
    pDrmEuControl->seqno = euControl.seqno;

    auto deleter = [](void *ptr) {
        delete static_cast<prelim_drm_xe_eudebug_eu_control *>(ptr);
    };
    return std::unique_ptr<void, void (*)(void *)>(pDrmEuControl, deleter);
}

std::unique_ptr<void, void (*)(void *)> EuDebugInterfacePrelimV11::toDrmEuDebugVmOpen(const EuDebugVmOpen &vmOpen) {
    struct prelim_drm_xe_eudebug_vm_open *pDrmVmOpen = new prelim_drm_xe_eudebug_vm_open();

    pDrmVmOpen->extensions = vmOpen.extensions;
    pDrmVmOpen->flags = vmOpen.flags;
    pDrmVmOpen->timeout_ns = vmOpen.timeoutNs;
    pDrmVmOpen->vm_handle = vmOpen.vmHandle;

    auto deleter = [](void *ptr) {
        delete static_cast<prelim_drm_xe_eudebug_vm_open *>(ptr);
    };
    return std::unique_ptr<void, void (*)(void *)>(pDrmVmOpen, deleter);
}

std::unique_ptr<void, void (*)(void *)> EuDebugInterfacePrelimV11::toDrmEuDebugAckEvent(const EuDebugAckEvent &ackEvent) {
    struct prelim_drm_xe_eudebug_ack *pDrmAckEvent = new prelim_drm_xe_eudebug_ack();

    pDrmAckEvent->type = 0;
    pDrmAckEvent->flags = 0;
    pDrmAckEvent->seqno = ackEvent.seqno;

    auto deleter = [](void *ptr) {
        delete static_cast<prelim_drm_xe_eudebug_ack *>(ptr);
    };
    return std::unique_ptr<void, void (*)(void *)>(pDrmAckEvent, deleter);
}

static_assert(sizeof(EuDebugEventVmBindOpDebugData::pathName) == sizeof(prelim_drm_xe_vm_bind_op_ext_debug_data::pathname));

static_assert(offsetof(EuDebugEvent, len) == offsetof(prelim_drm_xe_eudebug_event, len));
static_assert(offsetof(EuDebugEvent, type) == offsetof(prelim_drm_xe_eudebug_event, type));
static_assert(offsetof(EuDebugEvent, flags) == offsetof(prelim_drm_xe_eudebug_event, flags));
static_assert(offsetof(EuDebugEvent, seqno) == offsetof(prelim_drm_xe_eudebug_event, seqno));
static_assert(offsetof(EuDebugEvent, reserved) == offsetof(prelim_drm_xe_eudebug_event, reserved));

static_assert(sizeof(XeUserExtension) == sizeof(drm_xe_user_extension));
static_assert(offsetof(XeUserExtension, nextExtension) == offsetof(drm_xe_user_extension, next_extension));
static_assert(offsetof(XeUserExtension, name) == offsetof(drm_xe_user_extension, name));
static_assert(offsetof(XeUserExtension, pad) == offsetof(drm_xe_user_extension, pad));

static_assert(sizeof(VmBindOpExtDebugData) == sizeof(prelim_drm_xe_vm_bind_op_ext_debug_data));
static_assert(offsetof(VmBindOpExtDebugData, base) == offsetof(prelim_drm_xe_vm_bind_op_ext_debug_data, base));
static_assert(offsetof(VmBindOpExtDebugData, addr) == offsetof(prelim_drm_xe_vm_bind_op_ext_debug_data, addr));
static_assert(offsetof(VmBindOpExtDebugData, range) == offsetof(prelim_drm_xe_vm_bind_op_ext_debug_data, range));
static_assert(offsetof(VmBindOpExtDebugData, flags) == offsetof(prelim_drm_xe_vm_bind_op_ext_debug_data, flags));
static_assert(offsetof(VmBindOpExtDebugData, offset) == offsetof(prelim_drm_xe_vm_bind_op_ext_debug_data, offset));
static_assert(offsetof(VmBindOpExtDebugData, reserved) == offsetof(prelim_drm_xe_vm_bind_op_ext_debug_data, reserved));
static_assert(offsetof(VmBindOpExtDebugData, pseudopath) == offsetof(prelim_drm_xe_vm_bind_op_ext_debug_data, pseudopath));
static_assert(offsetof(VmBindOpExtDebugData, pathname) == offsetof(prelim_drm_xe_vm_bind_op_ext_debug_data, pathname));

} // namespace NEO
