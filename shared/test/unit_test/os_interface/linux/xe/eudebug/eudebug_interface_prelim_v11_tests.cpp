/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/linux/xe/eudebug/eudebug_interface_prelim_v11.h"
#include "shared/source/os_interface/linux/xe/eudebug/eudebug_uapi_prelim_v11.h"
#include "shared/test/common/test_macros/test.h"

#include <cstring>

using namespace NEO;
using namespace NEO::EuDebugPrelimV11Uapi;

TEST(EuDebugInterfacePrelimV11Test, whenGettingParamValueThenCorrectValueIsReturned) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_IOCTL_V2_XE_EUDEBUG_CONNECT), euDebugInterface.getParamValue(EuDebugParam::connect));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_INTERRUPT_ALL), euDebugInterface.getParamValue(EuDebugParam::euControlCmdInterruptAll));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_RESUME), euDebugInterface.getParamValue(EuDebugParam::euControlCmdResume));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_STOPPED), euDebugInterface.getParamValue(EuDebugParam::euControlCmdStopped));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_UNLOCK), euDebugInterface.getParamValue(EuDebugParam::euControlCmdUnlock));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE), euDebugInterface.getParamValue(EuDebugParam::eventBitCreate));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY), euDebugInterface.getParamValue(EuDebugParam::eventBitDestroy));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK), euDebugInterface.getParamValue(EuDebugParam::eventBitNeedAck));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_STATE_CHANGE), euDebugInterface.getParamValue(EuDebugParam::eventBitStateChange));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_EU_ATTENTION), euDebugInterface.getParamValue(EuDebugParam::eventTypeEuAttention));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE), euDebugInterface.getParamValue(EuDebugParam::eventTypeExecQueue));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::eventTypeExecQueuePlacements));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::eventTypeMetadata));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::eventTypeOpen));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::eventTypePagefault));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_SYNC_HOST), euDebugInterface.getParamValue(EuDebugParam::eventTypeSyncHost));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_READ), euDebugInterface.getParamValue(EuDebugParam::eventTypeRead));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_VM), euDebugInterface.getParamValue(EuDebugParam::eventTypeVm));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND), euDebugInterface.getParamValue(EuDebugParam::eventTypeVmBind));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::eventTypeVmBindOp));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA), euDebugInterface.getParamValue(EuDebugParam::eventTypeVmBindOpDebugData));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::eventTypeVmBindOpMetadata));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE), euDebugInterface.getParamValue(EuDebugParam::eventTypeVmBindUfence));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE), euDebugInterface.getParamValue(EuDebugParam::eventVmBindFlagUfence));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG), euDebugInterface.getParamValue(EuDebugParam::execQueueSetPropertyEuDebug));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE), euDebugInterface.getParamValue(EuDebugParam::execQueueSetPropertyValueEnable));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_PAGEFAULT_ENABLE), euDebugInterface.getParamValue(EuDebugParam::execQueueSetPropertyValuePageFaultEnable));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT), euDebugInterface.getParamValue(EuDebugParam::ioctlAckEvent));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_IOCTL_EU_CONTROL), euDebugInterface.getParamValue(EuDebugParam::ioctlEuControl));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT), euDebugInterface.getParamValue(EuDebugParam::ioctlReadEvent));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::ioctlReadMetadata));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN), euDebugInterface.getParamValue(EuDebugParam::ioctlVmOpen));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::metadataCreate));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::metadataDestroy));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::metadataElfBinary));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::metadataModuleArea));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::metadataProgramModule));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::metadataSbaArea));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::metadataSipArea));
    EXPECT_EQ(0u, euDebugInterface.getParamValue(EuDebugParam::vmBindOpExtensionsAttachDebug));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA), euDebugInterface.getParamValue(EuDebugParam::vmBindOpExtensionsAddDebugData));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA), euDebugInterface.getParamValue(EuDebugParam::vmBindOpExtensionsRemoveDebugData));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA), euDebugInterface.getParamValue(EuDebugParam::vmBindOpExtensionsDebugDataModuleArea));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SBA_AREA), euDebugInterface.getParamValue(EuDebugParam::vmBindOpExtensionsDebugDataSbaArea));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SIP_AREA), euDebugInterface.getParamValue(EuDebugParam::vmBindOpExtensionsDebugDataSipArea));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO), euDebugInterface.getParamValue(EuDebugParam::vmBindOpExtensionsDebugDataPseudoFlag));
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA), euDebugInterface.getParamValue(EuDebugParam::vmBindOpExtensionDebugDataName));
}

TEST(EuDebugInterfacePrelimV11Test, whenCheckingExecQueuePageFaultEnableSupportThenTrueIsReturned) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    EXPECT_TRUE(euDebugInterface.isExecQueuePageFaultEnableSupported());
}

TEST(EuDebugInterfacePrelimV11Test, whenGettingInterfaceTypeAndDefaultClientHandleThenUpstreamModelIsReturned) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    EXPECT_EQ(EuDebugInterfaceType::upstream, euDebugInterface.getInterfaceType());
    EXPECT_EQ(EuDebugInterfacePrelimV11::defaultClientHandle, euDebugInterface.getDefaultClientHandle());
}

TEST(EuDebugInterfacePrelimV11Test, givenPrelimSyncHostEventWhenConvertingToInterfaceTypeThenFieldsAreCorrect) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    prelim_drm_xe_eudebug_event_sync_host drmSyncHost = {};
    drmSyncHost.base.len = sizeof(drmSyncHost);
    drmSyncHost.base.type = PRELIM_DRM_XE_EUDEBUG_EVENT_SYNC_HOST;
    drmSyncHost.base.flags = PRELIM_DRM_XE_EUDEBUG_EVENT_STATE_CHANGE;
    drmSyncHost.base.seqno = 0x10;
    drmSyncHost.base.reserved = 0x20;
    drmSyncHost.exec_queue_handle = 0x30;
    drmSyncHost.lrc_handle = 0x40;

    auto event = euDebugInterface.toEuDebugEventSyncHost(&drmSyncHost);
    EXPECT_EQ(sizeof(drmSyncHost), event.base.len);
    EXPECT_EQ(static_cast<uint16_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_SYNC_HOST), event.base.type);
    EXPECT_EQ(static_cast<uint16_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_STATE_CHANGE), event.base.flags);
    EXPECT_EQ(0x10u, event.base.seqno);
    EXPECT_EQ(0x20u, event.base.reserved);
    EXPECT_EQ(EuDebugInterfacePrelimV11::defaultClientHandle, event.clientHandle);
    EXPECT_EQ(0x30u, event.execQueueHandle);
    EXPECT_EQ(0x40u, event.lrcHandle);
}

TEST(EuDebugInterfacePrelimV11Test, givenPrelimVmEventWhenConvertingThenAllFieldsAreCorrect) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    prelim_drm_xe_eudebug_event_vm drmVm = {};
    drmVm.vm_handle = 0x13;

    auto event = euDebugInterface.toEuDebugEventVm(&drmVm);
    EXPECT_EQ(0x13u, event.vmHandle);
    EXPECT_EQ(EuDebugInterfacePrelimV11::defaultClientHandle, event.clientHandle);
}

TEST(EuDebugInterfacePrelimV11Test, givenPrelimExecQueueEventWhenConvertingThenAllFieldsAreCorrect) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    constexpr uint32_t width = 3;
    alignas(prelim_drm_xe_eudebug_event_exec_queue) uint8_t storage[sizeof(prelim_drm_xe_eudebug_event_exec_queue) + width * sizeof(uint64_t)] = {};
    auto drmExecQueue = reinterpret_cast<prelim_drm_xe_eudebug_event_exec_queue *>(storage);
    drmExecQueue->vm_handle = 0x23;
    drmExecQueue->exec_queue_handle = 0x24;
    drmExecQueue->engine_class = 0x25;
    drmExecQueue->width = width;
    drmExecQueue->lrc_handle[0] = 0x26;
    drmExecQueue->lrc_handle[1] = 0x27;
    drmExecQueue->lrc_handle[2] = 0x28;

    auto event = euDebugInterface.toEuDebugEventExecQueue(drmExecQueue);
    EXPECT_EQ(0x23u, event->vmHandle);
    EXPECT_EQ(0x24u, event->execQueueHandle);
    EXPECT_EQ(0x25u, event->engineClass);
    EXPECT_EQ(width, event->width);
    EXPECT_EQ(0x26u, event->lrcHandle[0]);
    EXPECT_EQ(0x27u, event->lrcHandle[1]);
    EXPECT_EQ(0x28u, event->lrcHandle[2]);
    EXPECT_EQ(EuDebugInterfacePrelimV11::defaultClientHandle, event->clientHandle);
}

TEST(EuDebugInterfacePrelimV11Test, givenPrelimVmBindEventWhenConvertingThenAllFieldsAreCorrect) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    prelim_drm_xe_eudebug_event_vm_bind drmVmBind = {};
    drmVmBind.vm_handle = 0x33;
    drmVmBind.flags = PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE;
    drmVmBind.num_bind_ops = 0x34;

    auto event = euDebugInterface.toEuDebugEventVmBind(&drmVmBind);
    EXPECT_EQ(0x33u, event.vmHandle);
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE), event.flags);
    EXPECT_EQ(0x34u, event.numBinds);
    EXPECT_EQ(EuDebugInterfacePrelimV11::defaultClientHandle, event.clientHandle);
}

struct EuDebugInterfacePrelimV11DebugDataTest : public ::testing::Test {
    static constexpr char pathname[] = "/tmp/debug_data.elf";
    static constexpr size_t headerSize = offsetof(prelim_drm_xe_eudebug_event_vm_bind_op_debug_data, pathname);
    static constexpr size_t maxPathnameBytesInEvent = sizeof(EuDebugEventVmBindOpDebugData::pathName) + 8;

    void SetUp() override {
        drmEvent = reinterpret_cast<prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *>(storage);
        memcpy(drmEvent->pathname, pathname, sizeof(pathname));
    }

    EuDebugInterfacePrelimV11 euDebugInterface{};
    alignas(prelim_drm_xe_eudebug_event_vm_bind_op_debug_data) uint8_t storage[sizeof(prelim_drm_xe_eudebug_event_vm_bind_op_debug_data) + maxPathnameBytesInEvent] = {};
    prelim_drm_xe_eudebug_event_vm_bind_op_debug_data *drmEvent = nullptr;
};

TEST_F(EuDebugInterfacePrelimV11DebugDataTest, givenPseudoPathWhenConvertingThenAllFieldsAreCorrect) {
    drmEvent->base.len = headerSize;
    drmEvent->vm_bind_ref_seqno = 0x43;
    drmEvent->addr = 0x44;
    drmEvent->range = 0x45;
    drmEvent->flags = PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO;
    drmEvent->offset = 0x46;
    drmEvent->reserved = 0x47;
    drmEvent->pseudopath = PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SBA_AREA;

    auto event = euDebugInterface.toEuDebugEventVmBindOpDebugData(drmEvent);
    EXPECT_EQ(0x43u, event.vmBindRefSeqno);
    EXPECT_EQ(0x44u, event.addr);
    EXPECT_EQ(0x45u, event.range);
    EXPECT_EQ(static_cast<uint64_t>(PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO), event.flags);
    EXPECT_EQ(0x46u, event.offset);
    EXPECT_EQ(0x47u, event.reserved);
    EXPECT_EQ(static_cast<uint64_t>(PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SBA_AREA), event.pseudoPath);
    EXPECT_EQ(EuDebugInterfacePrelimV11::defaultClientHandle, event.clientHandle);
}

TEST_F(EuDebugInterfacePrelimV11DebugDataTest, givenPathnameWithinEventLengthWhenConvertingThenAllFieldsAndPathnameAreCopied) {
    drmEvent->base.len = headerSize + sizeof(pathname);
    drmEvent->vm_bind_ref_seqno = 0x51;
    drmEvent->addr = 0x52;
    drmEvent->range = 0x53;
    drmEvent->offset = 0x54;

    auto event = euDebugInterface.toEuDebugEventVmBindOpDebugData(drmEvent);
    EXPECT_EQ(0x51u, event.vmBindRefSeqno);
    EXPECT_EQ(0x52u, event.addr);
    EXPECT_EQ(0x53u, event.range);
    EXPECT_EQ(0u, event.flags);
    EXPECT_EQ(0x54u, event.offset);
    EXPECT_STREQ(pathname, event.pathName);
}

TEST_F(EuDebugInterfacePrelimV11DebugDataTest, givenPathnameLongerThanEventLengthWhenConvertingThenPathnameIsBoundedByEventLength) {
    drmEvent->base.len = headerSize + 4;

    auto event = euDebugInterface.toEuDebugEventVmBindOpDebugData(drmEvent);
    EXPECT_STREQ("/tmp", event.pathName);
}

TEST_F(EuDebugInterfacePrelimV11DebugDataTest, givenEventLengthShorterThanHeaderWhenConvertingThenPathnameIsEmpty) {
    drmEvent->base.len = sizeof(prelim_drm_xe_eudebug_event);

    auto event = euDebugInterface.toEuDebugEventVmBindOpDebugData(drmEvent);
    EXPECT_STREQ("", event.pathName);
}

TEST_F(EuDebugInterfacePrelimV11DebugDataTest, givenPathnameLongerThanPathMaxWhenConvertingThenPathnameIsTruncatedAndTerminated) {
    drmEvent->base.len = headerSize + maxPathnameBytesInEvent;
    memset(drmEvent->pathname, 'a', maxPathnameBytesInEvent);

    auto event = euDebugInterface.toEuDebugEventVmBindOpDebugData(drmEvent);
    EXPECT_EQ(sizeof(event.pathName) - 1, strnlen(event.pathName, sizeof(event.pathName)));
}

TEST(EuDebugInterfacePrelimV11Test, givenEventNotSupportedByV11WhenConvertingThenUnrecoverableIsHit) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    EXPECT_THROW(euDebugInterface.toEuDebugEventClient(nullptr), std::exception);
    EXPECT_THROW(euDebugInterface.toEuDebugEventExecQueuePlacements(nullptr), std::exception);
    EXPECT_THROW(euDebugInterface.toEuDebugEventMetadata(nullptr), std::exception);
    EXPECT_THROW(euDebugInterface.toEuDebugEventVmBindOp(nullptr), std::exception);
    EXPECT_THROW(euDebugInterface.toEuDebugEventVmBindOpMetadata(nullptr), std::exception);
    EXPECT_THROW(euDebugInterface.toEuDebugEventPageFault(nullptr), std::exception);
}

TEST(EuDebugInterfacePrelimV11Test, givenPrelimUfenceEventWhenConvertingThenAllFieldsAreCorrect) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    prelim_drm_xe_eudebug_event_vm_bind_ufence drmUfence = {};
    drmUfence.vm_bind_ref_seqno = 0x63;

    auto event = euDebugInterface.toEuDebugEventVmBindUfence(&drmUfence);
    EXPECT_EQ(0x63u, event.vmBindRefSeqno);
}

TEST(EuDebugInterfacePrelimV11Test, givenPrelimEuAttentionEventWhenConvertingThenAllFieldsAreCorrect) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    constexpr uint32_t bitmaskSize = 4;
    alignas(prelim_drm_xe_eudebug_event_eu_attention) uint8_t storage[sizeof(prelim_drm_xe_eudebug_event_eu_attention) + bitmaskSize] = {};
    auto drmAttention = reinterpret_cast<prelim_drm_xe_eudebug_event_eu_attention *>(storage);
    drmAttention->exec_queue_handle = 0x73;
    drmAttention->lrc_handle = 0x74;
    drmAttention->flags = 0x75;
    drmAttention->bitmask_size = bitmaskSize;
    drmAttention->bitmask[0] = 0x1;
    drmAttention->bitmask[1] = 0x2;
    drmAttention->bitmask[2] = 0x3;
    drmAttention->bitmask[3] = 0x4;

    auto event = euDebugInterface.toEuDebugEventEuAttention(drmAttention);
    EXPECT_EQ(0x73u, event->execQueueHandle);
    EXPECT_EQ(0x74u, event->lrcHandle);
    EXPECT_EQ(0x75u, event->flags);
    EXPECT_EQ(bitmaskSize, event->bitmaskSize);
    EXPECT_EQ(0x1u, event->bitmask[0]);
    EXPECT_EQ(0x2u, event->bitmask[1]);
    EXPECT_EQ(0x3u, event->bitmask[2]);
    EXPECT_EQ(0x4u, event->bitmask[3]);
    EXPECT_EQ(EuDebugInterfacePrelimV11::defaultClientHandle, event->clientHandle);
}

TEST(EuDebugInterfacePrelimV11Test, givenPrelimEuControlWhenConvertingThenAllFieldsAreCorrect) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    prelim_drm_xe_eudebug_eu_control drmEuControl = {};
    drmEuControl.cmd = PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_UNLOCK;
    drmEuControl.flags = 0x81;
    drmEuControl.seqno = 0x82;
    drmEuControl.exec_queue_handle = 0x83;
    drmEuControl.lrc_handle = 0x84;
    drmEuControl.reserved = 0x85;
    drmEuControl.bitmask_size = 0x86;
    drmEuControl.bitmask_ptr = 0x87;

    auto euControl = euDebugInterface.toEuDebugEuControl(&drmEuControl);
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_UNLOCK), euControl.cmd);
    EXPECT_EQ(0x81u, euControl.flags);
    EXPECT_EQ(0x82u, euControl.seqno);
    EXPECT_EQ(0x83u, euControl.execQueueHandle);
    EXPECT_EQ(0x84u, euControl.lrcHandle);
    EXPECT_EQ(0x86u, euControl.bitmaskSize);
    EXPECT_EQ(0x87u, euControl.bitmaskPtr);
    EXPECT_EQ(EuDebugInterfacePrelimV11::defaultClientHandle, euControl.clientHandle);

    auto wrappedDrmEuControl = euDebugInterface.toDrmEuDebugEuControl(euControl);
    auto convertedDrmEuControl = static_cast<prelim_drm_xe_eudebug_eu_control *>(wrappedDrmEuControl.get());
    EXPECT_EQ(static_cast<uint32_t>(PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_UNLOCK), convertedDrmEuControl->cmd);
    EXPECT_EQ(0x81u, convertedDrmEuControl->flags);
    EXPECT_EQ(0x82u, convertedDrmEuControl->seqno);
    EXPECT_EQ(0x83u, convertedDrmEuControl->exec_queue_handle);
    EXPECT_EQ(0x84u, convertedDrmEuControl->lrc_handle);
    EXPECT_EQ(0u, convertedDrmEuControl->reserved);
    EXPECT_EQ(0x86u, convertedDrmEuControl->bitmask_size);
    EXPECT_EQ(0x87u, convertedDrmEuControl->bitmask_ptr);
}

TEST(EuDebugInterfacePrelimV11Test, givenPrelimConnectWhenConvertingThenAllFieldsAreCorrect) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    prelim_v2_drm_xe_eudebug_connect drmConnect = {};
    drmConnect.extensions = 0x91;
    drmConnect.fd = 0x92;
    drmConnect.flags = 0x93;
    drmConnect.reserved = 0x94;

    auto connect = euDebugInterface.toEuDebugConnect(&drmConnect);
    EXPECT_EQ(0x91u, connect.extensions);
    EXPECT_EQ(0x93u, connect.flags);
    EXPECT_EQ(0u, connect.version);

    connect.pid = 0x95;
    auto wrappedDrmConnect = euDebugInterface.toDrmEuDebugConnect(connect);
    auto convertedDrmConnect = static_cast<prelim_v2_drm_xe_eudebug_connect *>(wrappedDrmConnect.get());
    EXPECT_EQ(0x91u, convertedDrmConnect->extensions);
    EXPECT_EQ(0x95u, convertedDrmConnect->fd);
    EXPECT_EQ(0x93u, convertedDrmConnect->flags);
    EXPECT_EQ(0u, convertedDrmConnect->reserved);
}

TEST(EuDebugInterfacePrelimV11Test, givenInterfaceVmOpenWhenConvertingToDrmVmOpenThenPrelimFieldsAreCorrect) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    EuDebugVmOpen vmOpen = {};
    vmOpen.extensions = 0xA1;
    vmOpen.clientHandle = 0xA2;
    vmOpen.vmHandle = 0xA3;
    vmOpen.flags = 0xA4;
    vmOpen.timeoutNs = 0xA5;

    auto wrappedDrmVmOpen = euDebugInterface.toDrmEuDebugVmOpen(vmOpen);
    auto drmVmOpen = static_cast<prelim_drm_xe_eudebug_vm_open *>(wrappedDrmVmOpen.get());
    EXPECT_EQ(0xA1u, drmVmOpen->extensions);
    EXPECT_EQ(0xA3u, drmVmOpen->vm_handle);
    EXPECT_EQ(0xA4u, drmVmOpen->flags);
    EXPECT_EQ(0xA5u, drmVmOpen->timeout_ns);
}

TEST(EuDebugInterfacePrelimV11Test, givenInterfaceAckEventWhenConvertingToDrmAckEventThenPrelimFieldsAreCorrect) {
    EuDebugInterfacePrelimV11 euDebugInterface{};

    EuDebugAckEvent ackEvent = {};
    ackEvent.type = 0xB1;
    ackEvent.flags = 0xB2;
    ackEvent.seqno = 0xB3;

    auto wrappedDrmAckEvent = euDebugInterface.toDrmEuDebugAckEvent(ackEvent);
    auto drmAckEvent = static_cast<prelim_drm_xe_eudebug_ack *>(wrappedDrmAckEvent.get());
    EXPECT_EQ(0u, drmAckEvent->type);
    EXPECT_EQ(0u, drmAckEvent->flags);
    EXPECT_EQ(0xB3u, drmAckEvent->seqno);
    EXPECT_EQ(0u, drmAckEvent->reserved);
}
