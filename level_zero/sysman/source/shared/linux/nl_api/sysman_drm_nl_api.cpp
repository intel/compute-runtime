/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/shared/linux/nl_api/sysman_drm_nl_api.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/debug_helpers.h"

#include "level_zero/sysman/source/shared/linux/zes_os_sysman_driver_imp.h"

#include <errno.h>
#include <linux/netlink.h>

namespace L0 {
namespace Sysman {

extern "C" {

static int globalDrmHandleMsg(struct nl_msg *msg, void *arg) {
    DrmNlApi *pDrmNlApi = reinterpret_cast<DrmNlApi *>(arg);
    return pDrmNlApi->handleMsg(msg);
}

static int globalDrmHandleAck(struct nl_msg *msg, void *arg) {
    DrmNlApi *pDrmNlApi = reinterpret_cast<DrmNlApi *>(arg);
    return pDrmNlApi->handleAck(msg);
}

static int globalDrmHandleFinish(struct nl_msg *msg, void *arg) {
    DrmNlApi *pDrmNlApi = reinterpret_cast<DrmNlApi *>(arg);
    return pDrmNlApi->handleFinish(msg);
}

static int globalDrmHandleEventMsg(struct nl_msg *msg, void *arg) {
    DrmNlApi *pDrmNlApi = reinterpret_cast<DrmNlApi *>(arg);
    return pDrmNlApi->handleEventMsg(msg);
}

static int drmNlOperationReadAll(struct nl_cache_ops *ops, struct genl_cmd *cmd, struct genl_info *info, void *arg) {
    DrmNlApi *drmNlApi = reinterpret_cast<DrmNlApi *>(arg);
    drmNlApi->getErrorListRsp(ops, cmd, info);
    return NL_OK;
}

static int drmNlOperationListNodes(struct nl_cache_ops *ops, struct genl_cmd *cmd, struct genl_info *info, void *arg) {
    DrmNlApi *drmNlApi = reinterpret_cast<DrmNlApi *>(arg);
    drmNlApi->listNodesRsp(ops, cmd, info);
    return NL_OK;
}

static int drmNlOperationGetThreshold(struct nl_cache_ops *ops, struct genl_cmd *cmd, struct genl_info *info, void *arg) {
    DrmNlApi *drmNlApi = reinterpret_cast<DrmNlApi *>(arg);
    drmNlApi->getErrorThresholdRsp(ops, cmd, info);
    return NL_OK;
}

static int drmNlOperationGetRetiredPages(struct nl_cache_ops *ops, struct genl_cmd *cmd, struct genl_info *info, void *arg) {
    DrmNlApi *drmNlApi = reinterpret_cast<DrmNlApi *>(arg);
    drmNlApi->getRetiredPagesRsp(ops, cmd, info);
    return NL_OK;
}

static int drmNlOperationGetMaxRetiredPages(struct nl_cache_ops *ops, struct genl_cmd *cmd, struct genl_info *info, void *arg) {
    DrmNlApi *drmNlApi = reinterpret_cast<DrmNlApi *>(arg);
    drmNlApi->getMaxRetiredPagesRsp(ops, cmd, info);
    return NL_OK;
}
}

DrmNlApi::DrmNlApi() {
    pNlApi.reset(new NlApi);
    UNRECOVERABLE_IF(pNlApi.get() == nullptr);
    setupNlOperations();
    currentOperation = std::make_unique<Operation>(0, nullptr);
}

DrmNlApi::~DrmNlApi() {
    if (eventSubscribed) {
        cleanupEventSocket();
    }
    if (nullptr != nlSock) {
        pNlApi->nlSocketFree(nlSock);
        nlSock = nullptr;
    }
}

ze_result_t DrmNlApi::getErrorCounter(const uint32_t &nodeId,
                                      const uint32_t &errorId,
                                      DrmErrorCounter &errorCounter) {
    return issueRequestReadOne(DRM_RAS_CMD_GET_ERROR_COUNTER, nodeId, errorId, reinterpret_cast<void *>(&errorCounter));
}

ze_result_t DrmNlApi::getErrorsList(const uint32_t &nodeId,
                                    std::vector<DrmErrorCounter> &errorList) {
    return issueRequestQueryErrors(DRM_RAS_CMD_GET_ERROR_COUNTER, nodeId, reinterpret_cast<void *>(&errorList));
}

ze_result_t DrmNlApi::setErrorThreshold(const uint32_t &nodeId,
                                        const uint32_t &errorId,
                                        const uint32_t &threshold) {
    return issueRequestSetThreshold(nodeId, errorId, threshold);
}

ze_result_t DrmNlApi::getErrorThreshold(const uint32_t &nodeId,
                                        const uint32_t &errorId,
                                        DrmErrorThreshold &threshold) {
    return issueRequestGetThreshold(nodeId, errorId, reinterpret_cast<void *>(&threshold));
}

ze_result_t DrmNlApi::clearErrorCounter(const uint32_t &nodeId, const uint32_t &errorId) {
    return issueRequestClearErrorCounter(nodeId, errorId);
}

ze_result_t DrmNlApi::getRetiredPages(const uint32_t &nodeId, std::vector<DrmRetiredPage> &pageList) {
    return issueRequestRetiredPages(DRM_RAS_CMD_GET_RETIRED_PAGES, true, nodeId, reinterpret_cast<void *>(&pageList));
}

ze_result_t DrmNlApi::getMaxRetiredPages(const uint32_t &nodeId, uint64_t &maxPages) {
    return issueRequestRetiredPages(DRM_RAS_CMD_GET_RETIRED_PAGES_INFO, false, nodeId, reinterpret_cast<void *>(&maxPages));
}

int DrmNlApi::handleMsg(struct nl_msg *msg) {
    return pNlApi->genlHandleMsg(msg, reinterpret_cast<void *>(this));
}

int DrmNlApi::handleAck(struct nl_msg *msg) {
    auto isAckOnlyCmd = [](uint16_t cmdOp) {
        return cmdOp == DRM_RAS_CMD_CLEAR_ERROR_COUNTER || cmdOp == DRM_RAS_CMD_SET_ERROR_THRESHOLD;
    };

    struct nlmsghdr *nlh = pNlApi->nlmsgHdr(msg);
    if (!nlh) {
        if (currentOperation && isAckOnlyCmd(currentOperation->cmdOp)) {
            currentOperation->result = ZE_RESULT_ERROR_UNKNOWN;
            currentOperation->done = true;
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Netlink ACK of command %d has no message header and returning error:0x%x \n", NEO_FUNCTION_NAME, currentOperation->cmdOp, currentOperation->result);
        }
        return NL_STOP;
    }

    if (nlh->nlmsg_type == NLMSG_ERROR) {
        if (nlh->nlmsg_len < NLMSG_LENGTH(sizeof(struct nlmsgerr))) {
            if (currentOperation && isAckOnlyCmd(currentOperation->cmdOp)) {
                currentOperation->result = ZE_RESULT_ERROR_UNKNOWN;
                currentOperation->done = true;
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Netlink ACK of command %d is too short to carry an error code and returning error:0x%x \n", NEO_FUNCTION_NAME, currentOperation->cmdOp, currentOperation->result);
            }
            return NL_STOP;
        }
        auto *err = static_cast<struct nlmsgerr *>(NLMSG_DATA(nlh));
        if (currentOperation && isAckOnlyCmd(currentOperation->cmdOp)) {
            if (err->error == 0) {
                currentOperation->result = ZE_RESULT_SUCCESS;
            } else {
                switch (-err->error) {
                case EPERM:
                case EACCES:
                    currentOperation->result = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
                    break;
                case ENOENT:
                    currentOperation->result = ZE_RESULT_ERROR_INVALID_ARGUMENT;
                    break;
                case ENODEV:
                    currentOperation->result = ZE_RESULT_ERROR_DEVICE_LOST;
                    break;
                case EINVAL:
                    currentOperation->result = ZE_RESULT_ERROR_INVALID_ARGUMENT;
                    break;
                case EOPNOTSUPP:
                case ENOSYS:
                    currentOperation->result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
                    break;
                case EBUSY:
                    currentOperation->result = ZE_RESULT_NOT_READY;
                    break;
                default:
                    currentOperation->result = ZE_RESULT_ERROR_UNKNOWN;
                    break;
                }
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Kernel rejected netlink command %d (errno:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, currentOperation->cmdOp, -err->error, currentOperation->result);
            }
            currentOperation->done = true;
        }
    }
    return NL_STOP;
}

int DrmNlApi::handleFinish(struct nl_msg *msg) {
    struct nlmsghdr *nlh = pNlApi->nlmsgHdr(msg);
    if (nlh->nlmsg_len >= NLMSG_LENGTH(sizeof(int))) {
        const int dumpError = *static_cast<int *>(NLMSG_DATA(nlh));
        if (dumpError < 0) {
            currentOperation->result = (dumpError == -EPERM) ? ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS : ZE_RESULT_ERROR_UNKNOWN;
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Netlink dump of command %d ended with an error (errno:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, currentOperation->cmdOp, -dumpError, currentOperation->result);
        }
    }
    currentOperation->done = true;
    return NL_STOP;
}

ze_result_t DrmNlApi::listNodes(std::vector<DrmRasNode> &nodeList) {
    return issueRequestListNodes(reinterpret_cast<void *>(&nodeList));
}

ze_result_t DrmNlApi::issueRequestListNodes(void *pOutput) {
    ze_result_t result = initConnection();
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    struct nl_msg *msg;
    result = allocMsg(DRM_RAS_CMD_LIST_NODES, true, msg);
    if (ZE_RESULT_SUCCESS == result) {
        result = performTransaction(DRM_RAS_CMD_LIST_NODES, msg, pOutput, false);
    }

    cleanupConnection();
    return result;
}

ze_result_t DrmNlApi::listNodesRsp(struct nl_cache_ops *ops,
                                   struct genl_cmd *cmd,
                                   struct genl_info *info) {
    std::vector<DrmRasNode> *nodeList = reinterpret_cast<std::vector<DrmRasNode> *>(currentOperation->pOutput);
    UNRECOVERABLE_IF(nodeList == nullptr);

    const struct nlmsghdr *nlh = info->nlh;
    auto nla = pNlApi->nlmsgAttrdata(nlh, GENL_HDRLEN);
    auto rem = pNlApi->nlmsgAttrlen(nlh, GENL_HDRLEN);

    DrmRasNode currentNode = {};
    while (pNlApi->nlaOk(nla, rem)) {
        switch (pNlApi->nlaType(nla)) {
        case DRM_RAS_A_NODE_ATTRS_NODE_ID:
            currentNode.nodeId = pNlApi->nlaGetU32(nla);
            break;
        case DRM_RAS_A_NODE_ATTRS_DEVICE_NAME:
            currentNode.deviceName = pNlApi->nlaGetString(nla);
            break;
        case DRM_RAS_A_NODE_ATTRS_NODE_NAME:
            currentNode.nodeName = pNlApi->nlaGetString(nla);
            break;
        case DRM_RAS_A_NODE_ATTRS_NODE_TYPE:
            currentNode.nodeType = pNlApi->nlaGetU32(nla);
            nodeList->push_back(currentNode);
            currentNode = {};
            break;
        }
        nla = pNlApi->nlaNext(nla, &rem);
    }

    currentOperation->done = true;
    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::getErrorListRsp(struct nl_cache_ops *ops, struct genl_cmd *cmd, struct genl_info *info) {
    if (currentOperation->parseSingleErrorCounter) {
        return getSingleErrorCounterRsp(ops, cmd, info);
    }

    std::vector<DrmErrorCounter> *errorList =
        reinterpret_cast<std::vector<DrmErrorCounter> *>(currentOperation->pOutput);
    UNRECOVERABLE_IF(errorList == nullptr);

    const struct nlmsghdr *nlh = info->nlh;
    auto nla = pNlApi->nlmsgAttrdata(nlh, GENL_HDRLEN);
    auto rem = pNlApi->nlmsgAttrlen(nlh, GENL_HDRLEN);

    // FLAT structure - one message = one error counter
    DrmErrorCounter currentError = {};
    while (pNlApi->nlaOk(nla, rem)) {
        switch (pNlApi->nlaType(nla)) {
        case DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID:
            currentError.nodeId = pNlApi->nlaGetU32(nla);
            break;
        case DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID:
            currentError.errorId = pNlApi->nlaGetU32(nla);
            break;
        case DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME:
            currentError.errorName = pNlApi->nlaGetString(nla);
            break;
        case DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_VALUE:
            currentError.errorValue = pNlApi->nlaGetU32(nla);
            // When we get VALUE, error counter is complete
            errorList->push_back(currentError);
            currentError = {};
            break;
        }
        nla = pNlApi->nlaNext(nla, &rem);
    }

    currentOperation->done = true;
    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::getSingleErrorCounterRsp(struct nl_cache_ops *ops, struct genl_cmd *cmd, struct genl_info *info) {
    DrmErrorCounter *errorCounter = reinterpret_cast<DrmErrorCounter *>(currentOperation->pOutput);
    UNRECOVERABLE_IF(errorCounter == nullptr);

    if (info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID]) {
        errorCounter->nodeId = pNlApi->nlaGetU32(
            info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID]);
    }
    if (info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID]) {
        errorCounter->errorId = pNlApi->nlaGetU32(
            info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID]);
    }
    if (info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME]) {
        errorCounter->errorName = pNlApi->nlaGetString(
            info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME]);
    }
    if (info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_VALUE]) {
        errorCounter->errorValue = pNlApi->nlaGetU32(
            info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_VALUE]);
    }

    currentOperation->done = true;
    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::getErrorThresholdRsp(struct nl_cache_ops *ops, struct genl_cmd *cmd, struct genl_info *info) {
    DrmErrorThreshold *threshold = reinterpret_cast<DrmErrorThreshold *>(currentOperation->pOutput);
    UNRECOVERABLE_IF(threshold == nullptr);

    if (info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID]) {
        threshold->errorId = pNlApi->nlaGetU32(
            info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID]);
    }
    if (info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME]) {
        threshold->errorName = pNlApi->nlaGetString(
            info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME]);
    }
    if (info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_THRESHOLD]) {
        threshold->threshold = pNlApi->nlaGetU32(
            info->attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_THRESHOLD]);
    }

    currentOperation->done = true;
    return ZE_RESULT_SUCCESS;
}

static bool nlaGetUint(NlApi *pNlApi, const struct nlattr *nla, uint64_t &value) {
    const int length = pNlApi->nlaLen(nla);
    if (length == sizeof(uint32_t)) {
        value = pNlApi->nlaGetU32(nla);
        return true;
    }
    if (length == sizeof(uint64_t)) {
        value = pNlApi->nlaGetU64(nla);
        return true;
    }
    return false;
}

ze_result_t DrmNlApi::getRetiredPagesRsp(struct nl_cache_ops *ops, struct genl_cmd *cmd, struct genl_info *info) {
    std::vector<DrmRetiredPage> *pageList = reinterpret_cast<std::vector<DrmRetiredPage> *>(currentOperation->pOutput);
    UNRECOVERABLE_IF(pageList == nullptr);

    const struct nlattr *address = info->attrs[DRM_RAS_A_RETIRED_PAGE_ATTRS_ADDRESS];
    const struct nlattr *size = info->attrs[DRM_RAS_A_RETIRED_PAGE_ATTRS_SIZE];
    const struct nlattr *status = info->attrs[DRM_RAS_A_RETIRED_PAGE_ATTRS_STATUS];

    if (address == nullptr || size == nullptr || status == nullptr) {
        currentOperation->result = ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Retired page is missing its address, size or status and returning error:0x%x \n", NEO_FUNCTION_NAME, currentOperation->result);
        return currentOperation->result;
    }

    DrmRetiredPage page = {};
    if (!nlaGetUint(pNlApi.get(), address, page.address) || !nlaGetUint(pNlApi.get(), size, page.size)) {
        currentOperation->result = ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Retired page address or size has an unexpected length and returning error:0x%x \n", NEO_FUNCTION_NAME, currentOperation->result);
        return currentOperation->result;
    }
    page.status = pNlApi->nlaGetU32(status);
    pageList->push_back(page);

    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::getMaxRetiredPagesRsp(struct nl_cache_ops *ops, struct genl_cmd *cmd, struct genl_info *info) {
    uint64_t *maxPages = reinterpret_cast<uint64_t *>(currentOperation->pOutput);
    UNRECOVERABLE_IF(maxPages == nullptr);
    currentOperation->done = true;

    const struct nlattr *maxPagesAttr = info->attrs[DRM_RAS_A_RETIRED_PAGE_ATTRS_MAX_PAGES];
    if (maxPagesAttr == nullptr) {
        currentOperation->result = ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Retired pages info is missing its max pages and returning error:0x%x \n", NEO_FUNCTION_NAME, currentOperation->result);
        return currentOperation->result;
    }

    if (!nlaGetUint(pNlApi.get(), maxPagesAttr, *maxPages)) {
        currentOperation->result = ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Retired pages info max pages has an unexpected length and returning error:0x%x \n", NEO_FUNCTION_NAME, currentOperation->result);
        return currentOperation->result;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::initSocketBase(struct nl_sock *&sock, int &resolvedFamilyId) {
    sock = pNlApi->nlSocketAlloc();
    if (nullptr == sock) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_socket_alloc() failed to allocate the netlink socket and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    int retval = pNlApi->genlConnect(sock);
    if (retval < 0) {
        pNlApi->nlSocketFree(sock);
        sock = nullptr;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): genl_connect() failed to connect the netlink socket (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, retval, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    resolvedFamilyId = pNlApi->genlCtrlResolve(sock, DRM_RAS_FAMILY_NAME);
    if (resolvedFamilyId < 0) {
        pNlApi->nlSocketFree(sock);
        sock = nullptr;
        const ze_result_t result = (resolvedFamilyId == -NLE_OBJ_NOTFOUND) ? ZE_RESULT_ERROR_UNSUPPORTED_FEATURE : ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): genl_ctrl_resolve() failed to resolve the %s netlink family (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, DRM_RAS_FAMILY_NAME, resolvedFamilyId, result);
        return result;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::initConnection() {

    if (!isInitDone) {
        if (!pNlApi->loadEntryPoints()) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to load the libnl entry points and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);
            return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
        }
        isInitDone = true;
    }

    int resolvedFamilyId = 0;
    ze_result_t result = initSocketBase(nlSock, resolvedFamilyId);
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    int retval = pNlApi->genlRegisterFamily(&ops);
    if (retval != 0) {
        freeNlSocket(nlSock);
        result = (-NLE_EXIST == retval) ? ZE_RESULT_NOT_READY : ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): genl_register_family() failed to register the netlink operations (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, retval, result);
        return result;
    }
    isDrmRasFamilyRegistered = true;

    retval = pNlApi->genlOpsResolve(nlSock, &ops);
    if (retval < 0) {
        cleanupConnection();
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): genl_ops_resolve() failed to resolve the netlink operations (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, retval, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    familyId = resolvedFamilyId;

    retval = pNlApi->nlSocketModifyCb(nlSock, NL_CB_VALID, NL_CB_CUSTOM,
                                      globalDrmHandleMsg, reinterpret_cast<void *>(this));
    if (retval < 0) {
        cleanupConnection();
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_socket_modify_cb() failed to set the valid message callback (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, retval, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    retval = pNlApi->nlSocketModifyCb(nlSock, NL_CB_ACK, NL_CB_CUSTOM,
                                      globalDrmHandleAck, reinterpret_cast<void *>(this));
    if (retval < 0) {
        cleanupConnection();
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_socket_modify_cb() failed to set the ACK callback (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, retval, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    retval = pNlApi->nlSocketModifyCb(nlSock, NL_CB_FINISH, NL_CB_CUSTOM,
                                      globalDrmHandleFinish, reinterpret_cast<void *>(this));
    if (retval < 0) {
        cleanupConnection();
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_socket_modify_cb() failed to set the dump finish callback (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, retval, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    return ZE_RESULT_SUCCESS;
}

void DrmNlApi::freeNlSocket(struct nl_sock *&sock) {
    pNlApi->nlSocketFree(sock);
    sock = nullptr;
}

void DrmNlApi::cleanupConnection() {
    freeNlSocket(nlSock);

    pNlApi->genlUnregisterFamily(&ops);
    isDrmRasFamilyRegistered = false;

    familyId = 0;
    eventGroupId = -1;
    eventSubscribed = false;
}

ze_result_t DrmNlApi::allocMsg(const uint16_t &cmdOp, const bool useDumpFlags, struct nl_msg *&msg) {
    msg = pNlApi->nlmsgAlloc();
    if (nullptr == msg) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nlmsg_alloc() failed to allocate the message of netlink command %d and returning error:0x%x \n", NEO_FUNCTION_NAME, cmdOp, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    int flags = NLM_F_REQUEST | NLM_F_ACK;
    if (useDumpFlags) {
        flags |= NLM_F_ROOT | NLM_F_MATCH;
    }

    if (nullptr == pNlApi->genlmsgPut(msg, NL_AUTO_PORT, NL_AUTO_SEQ, familyId, 0, flags, cmdOp, 1)) {
        pNlApi->nlmsgFree(msg);
        msg = nullptr;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): genlmsg_put() failed to add the header of netlink command %d and returning error:0x%x \n", NEO_FUNCTION_NAME, cmdOp, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::performTransaction(const uint16_t &cmdOp, struct nl_msg *msg, void *pOutput, const bool parseSingleErrorCounter) {
    UNRECOVERABLE_IF(currentOperation == nullptr);
    currentOperation->cmdOp = cmdOp;
    currentOperation->pOutput = pOutput;
    currentOperation->parseSingleErrorCounter = parseSingleErrorCounter;
    currentOperation->done = false;
    currentOperation->result = ZE_RESULT_SUCCESS;

    const int sendResult = pNlApi->nlSendAuto(nlSock, msg);
    if (sendResult < 0) {
        pNlApi->nlmsgFree(msg);
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_send_auto() failed to send netlink command %d (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, cmdOp, sendResult, ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS);
        return ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    }
    pNlApi->nlmsgFree(msg);

    while (!currentOperation->done) {
        int res = pNlApi->nlRecvmsgsDefault(nlSock);
        if (res < 0) {
            currentOperation->result = (res == -NLE_PERM) ? ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS : ZE_RESULT_ERROR_UNKNOWN;
            currentOperation->done = true;
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_recvmsgs_default() failed to receive the reply to netlink command %d (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, cmdOp, res, currentOperation->result);
        }
    }

    return currentOperation->result;
}

ze_result_t DrmNlApi::issueRequestReadOne(const uint16_t cmdOp, const uint32_t &nodeId, const uint32_t &errorId, void *pOutput) {
    ze_result_t result = initConnection();
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    struct nl_msg *msg;
    result = allocMsg(cmdOp, false, msg);
    if (ZE_RESULT_SUCCESS == result) {
        pNlApi->nlaPutU32(msg, DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID, nodeId);
        pNlApi->nlaPutU32(msg, DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID, errorId);
        result = performTransaction(cmdOp, msg, pOutput, true);
    }

    cleanupConnection();
    return result;
}

ze_result_t DrmNlApi::issueRequestQueryErrors(const uint16_t &cmdOp, const uint32_t &nodeId, void *pOutput) {
    ze_result_t result = initConnection();
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    struct nl_msg *msg;
    result = allocMsg(cmdOp, true, msg);
    if (ZE_RESULT_SUCCESS == result) {
        pNlApi->nlaPutU32(msg, DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID, nodeId);
        result = performTransaction(cmdOp, msg, pOutput, false);
    }

    cleanupConnection();
    return result;
}

ze_result_t DrmNlApi::issueRequestSetThreshold(const uint32_t &nodeId, const uint32_t &errorId, const uint32_t &threshold) {
    ze_result_t result = initConnection();
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    struct nl_msg *msg;
    result = allocMsg(DRM_RAS_CMD_SET_ERROR_THRESHOLD, false, msg);
    if (ZE_RESULT_SUCCESS == result) {
        pNlApi->nlaPutU32(msg, DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID, nodeId);
        pNlApi->nlaPutU32(msg, DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID, errorId);
        pNlApi->nlaPutU32(msg, DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_THRESHOLD, threshold);
        result = performTransaction(DRM_RAS_CMD_SET_ERROR_THRESHOLD, msg, nullptr, false);
    }

    cleanupConnection();
    return result;
}

ze_result_t DrmNlApi::issueRequestGetThreshold(const uint32_t &nodeId, const uint32_t &errorId, void *pOutput) {
    ze_result_t result = initConnection();
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    struct nl_msg *msg;
    result = allocMsg(DRM_RAS_CMD_GET_ERROR_THRESHOLD, false, msg);
    if (ZE_RESULT_SUCCESS == result) {
        pNlApi->nlaPutU32(msg, DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID, nodeId);
        pNlApi->nlaPutU32(msg, DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID, errorId);
        result = performTransaction(DRM_RAS_CMD_GET_ERROR_THRESHOLD, msg, pOutput, false);
    }

    cleanupConnection();
    return result;
}

ze_result_t DrmNlApi::issueRequestClearErrorCounter(const uint32_t &nodeId, const uint32_t &errorId) {
    ze_result_t result = initConnection();
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    struct nl_msg *msg;
    result = allocMsg(DRM_RAS_CMD_CLEAR_ERROR_COUNTER, false, msg);
    if (ZE_RESULT_SUCCESS == result) {
        pNlApi->nlaPutU32(msg, DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID, nodeId);
        pNlApi->nlaPutU32(msg, DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID, errorId);
        result = performTransaction(DRM_RAS_CMD_CLEAR_ERROR_COUNTER, msg, nullptr, false);
    }

    cleanupConnection();
    return result;
}

ze_result_t DrmNlApi::issueRequestRetiredPages(const uint16_t cmdOp, const bool isDump, const uint32_t &nodeId, void *pOutput) {
    ze_result_t result = initConnection();
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    struct nl_msg *msg;
    result = allocMsg(cmdOp, isDump, msg);
    if (ZE_RESULT_SUCCESS == result) {
        pNlApi->nlaPutU32(msg, DRM_RAS_A_RETIRED_PAGE_ATTRS_NODE_ID, nodeId);
        result = performTransaction(cmdOp, msg, pOutput, false);
    }

    cleanupConnection();
    return result;
}

void DrmNlApi::setupNlOperations() {
    // Setup node attribute policy
    memset(nodePolicy, 0, sizeof(nla_policy) * (DRM_RAS_A_NODE_ATTRS_MAX + 1));
    nodePolicy[DRM_RAS_A_NODE_ATTRS_NODE_ID].type = NLA_U32;
    nodePolicy[DRM_RAS_A_NODE_ATTRS_DEVICE_NAME].type = NLA_NUL_STRING;
    nodePolicy[DRM_RAS_A_NODE_ATTRS_NODE_NAME].type = NLA_NUL_STRING;
    nodePolicy[DRM_RAS_A_NODE_ATTRS_NODE_TYPE].type = NLA_U32;

    // Setup error counter attribute policy, shared by the error counter and the error threshold commands
    memset(errorPolicy, 0, sizeof(nla_policy) * (DRM_RAS_A_ERROR_COUNTER_ATTRS_MAX + 1));
    errorPolicy[DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID].type = NLA_U32;
    errorPolicy[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID].type = NLA_U32;
    errorPolicy[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME].type = NLA_NUL_STRING;
    errorPolicy[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_VALUE].type = NLA_U32;
    errorPolicy[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_THRESHOLD].type = NLA_U32;

    // Setup error event attribute policy
    memset(eventPolicy, 0, sizeof(nla_policy) * (DRM_RAS_A_ERROR_EVENT_ATTRS_MAX + 1));
    eventPolicy[DRM_RAS_A_ERROR_EVENT_ATTRS_DEVICE_NAME].type = NLA_NUL_STRING;
    eventPolicy[DRM_RAS_A_ERROR_EVENT_ATTRS_NODE_ID].type = NLA_U32;
    eventPolicy[DRM_RAS_A_ERROR_EVENT_ATTRS_NODE_NAME].type = NLA_NUL_STRING;
    eventPolicy[DRM_RAS_A_ERROR_EVENT_ATTRS_ERROR_ID].type = NLA_U32;
    eventPolicy[DRM_RAS_A_ERROR_EVENT_ATTRS_ERROR_NAME].type = NLA_NUL_STRING;
    eventPolicy[DRM_RAS_A_ERROR_EVENT_ATTRS_ERROR_VALUE].type = NLA_U32;

    memset(retiredPagePolicy, 0, sizeof(nla_policy) * (DRM_RAS_A_RETIRED_PAGE_ATTRS_MAX + 1));
    retiredPagePolicy[DRM_RAS_A_RETIRED_PAGE_ATTRS_NODE_ID].type = NLA_U32;
    retiredPagePolicy[DRM_RAS_A_RETIRED_PAGE_ATTRS_STATUS].type = NLA_U32;

    // Setup commands
    memset(newCmds, 0, sizeof(newCmds));

    newCmds[0].c_id = DRM_RAS_CMD_LIST_NODES;
    newCmds[0].c_name = const_cast<char *>("LIST_NODES");
    newCmds[0].c_maxattr = DRM_RAS_A_NODE_ATTRS_MAX;
    newCmds[0].c_attr_policy = nodePolicy;
    newCmds[0].c_msg_parser = &drmNlOperationListNodes;

    newCmds[1].c_id = DRM_RAS_CMD_GET_ERROR_COUNTER;
    newCmds[1].c_name = const_cast<char *>("GET_ERROR_COUNTER");
    newCmds[1].c_maxattr = DRM_RAS_A_ERROR_COUNTER_ATTRS_MAX;
    newCmds[1].c_attr_policy = errorPolicy;
    newCmds[1].c_msg_parser = &drmNlOperationReadAll;

    newCmds[2].c_id = DRM_RAS_CMD_CLEAR_ERROR_COUNTER;
    newCmds[2].c_name = const_cast<char *>("CLEAR_ERROR_COUNTER");
    newCmds[2].c_maxattr = DRM_RAS_A_ERROR_COUNTER_ATTRS_MAX;
    newCmds[2].c_attr_policy = errorPolicy;
    newCmds[2].c_msg_parser = nullptr; // ACK-only command, no data parser needed

    newCmds[3].c_id = DRM_RAS_CMD_ERROR_EVENT;
    newCmds[3].c_name = const_cast<char *>("ERROR_EVENT");
    newCmds[3].c_maxattr = DRM_RAS_A_ERROR_EVENT_ATTRS_MAX;
    newCmds[3].c_attr_policy = eventPolicy;
    newCmds[3].c_msg_parser = nullptr; // Events parsed in handleEventMsg

    newCmds[4].c_id = DRM_RAS_CMD_GET_ERROR_THRESHOLD;
    newCmds[4].c_name = const_cast<char *>("GET_ERROR_THRESHOLD");
    newCmds[4].c_maxattr = DRM_RAS_A_ERROR_COUNTER_ATTRS_MAX;
    newCmds[4].c_attr_policy = errorPolicy;
    newCmds[4].c_msg_parser = &drmNlOperationGetThreshold;

    newCmds[5].c_id = DRM_RAS_CMD_SET_ERROR_THRESHOLD;
    newCmds[5].c_name = const_cast<char *>("SET_ERROR_THRESHOLD");
    newCmds[5].c_maxattr = DRM_RAS_A_ERROR_COUNTER_ATTRS_MAX;
    newCmds[5].c_attr_policy = errorPolicy;
    newCmds[5].c_msg_parser = nullptr; // SET has no reply payload; ACK is handled by NL_CB_ACK

    newCmds[6].c_id = DRM_RAS_CMD_GET_RETIRED_PAGES;
    newCmds[6].c_name = const_cast<char *>("GET_RETIRED_PAGES");
    newCmds[6].c_maxattr = DRM_RAS_A_RETIRED_PAGE_ATTRS_MAX;
    newCmds[6].c_attr_policy = retiredPagePolicy;
    newCmds[6].c_msg_parser = &drmNlOperationGetRetiredPages;

    newCmds[7].c_id = DRM_RAS_CMD_GET_RETIRED_PAGES_INFO;
    newCmds[7].c_name = const_cast<char *>("GET_RETIRED_PAGES_INFO");
    newCmds[7].c_maxattr = DRM_RAS_A_RETIRED_PAGE_ATTRS_MAX;
    newCmds[7].c_attr_policy = retiredPagePolicy;
    newCmds[7].c_msg_parser = &drmNlOperationGetMaxRetiredPages;

    ops.o_name = const_cast<char *>(DRM_RAS_FAMILY_NAME);
    ops.o_hdrsize = 0U;
    ops.o_cmds = newCmds;
    ops.o_ncmds = numNlCmds;
}

ze_result_t DrmNlApi::subscribeToEvents() {
    if (!isInitDone) {
        if (!pNlApi->loadEntryPoints()) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to load the libnl entry points and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);
            return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
        }
        isInitDone = true;
    }

    return initEventSocket();
}

ze_result_t DrmNlApi::unsubscribeFromEvents() {
    if (!eventSubscribed) {
        return ZE_RESULT_SUCCESS;
    }

    cleanupEventSocket();
    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::pollEvent(DrmRasEvent &event) {
    if (!eventSubscribed) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Netlink RAS events are not subscribed and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNINITIALIZED);
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }

    eventReady = false;

    int res = pNlApi->nlRecvmsgsDefault(nlEventSock);
    if (res < 0) {
        const ze_result_t result = (res == -NLE_PERM) ? ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS : ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_recvmsgs_default() failed to receive a netlink RAS event (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, res, result);
        return result;
    }

    // eventReady is set to true by handleEventMsg when a RAS multicast event
    // is received and parsed successfully during nlRecvmsgsDefault above.
    if (eventReady) {
        event = pendingEvent;
        return ZE_RESULT_SUCCESS;
    }

    // This is returned when nlRecvmsgsDefault succeeds but no RAS event was parsed
    // e.g. a non-event netlink message (ACK, NOOP) was received on the event socket.
    return ZE_RESULT_NOT_READY;
}

int DrmNlApi::getEventSocketFd() const {
    if (!eventSubscribed || nlEventSock == nullptr) {
        return -1;
    }
    return pNlApi->nlSocketGetFd(nlEventSock);
}

int DrmNlApi::handleEventMsg(struct nl_msg *msg) {
    struct nlmsghdr *nlh = pNlApi->nlmsgHdr(msg);
    if (!nlh) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Netlink RAS event has no message header and stopping its processing \n", NEO_FUNCTION_NAME);
        return NL_STOP;
    }

    parseEventMessage(msg, pendingEvent);
    eventReady = true;

    return NL_OK;
}

ze_result_t DrmNlApi::initEventSocket() {
    int famId = 0;
    ze_result_t result = initSocketBase(nlEventSock, famId);
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    int retval = pNlApi->nlSocketSetNonblocking(nlEventSock);
    if (retval < 0) {
        cleanupEventSocket();
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_socket_set_nonblocking() failed on the netlink event socket (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, retval, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    eventGroupId = pNlApi->genlCtrlResolveGrp(nlEventSock, DRM_RAS_FAMILY_NAME, DRM_RAS_MCGRP_ERROR_REPORT);
    if (eventGroupId < 0) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): genl_ctrl_resolve_grp() failed to resolve the %s multicast group (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, DRM_RAS_MCGRP_ERROR_REPORT, eventGroupId, ZE_RESULT_ERROR_UNKNOWN);
        cleanupEventSocket();
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    retval = pNlApi->nlSocketAddMembership(nlEventSock, eventGroupId);
    if (retval < 0) {
        cleanupEventSocket();
        result = (retval == -NLE_PERM) ? ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS : ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_socket_add_membership() failed to join the %s multicast group (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, DRM_RAS_MCGRP_ERROR_REPORT, retval, result);
        return result;
    }

    retval = pNlApi->nlSocketModifyCb(nlEventSock, NL_CB_VALID, NL_CB_CUSTOM,
                                      globalDrmHandleEventMsg, reinterpret_cast<void *>(this));
    if (retval < 0) {
        cleanupEventSocket();
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_socket_modify_cb() failed to set the event message callback (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, retval, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    // Disable sequence number checking for multicast events
    // Multicast messages don't have matching sequence numbers with requests
    pNlApi->nlSocketDisableSeqCheck(nlEventSock);

    eventSubscribed = true;
    return ZE_RESULT_SUCCESS;
}

void DrmNlApi::cleanupEventSocket() {
    if (nlEventSock != nullptr) {
        if (eventGroupId >= 0) {
            pNlApi->nlSocketDropMembership(nlEventSock, eventGroupId);
        }
        freeNlSocket(nlEventSock);
    }
    eventGroupId = -1;
    eventSubscribed = false;
    eventReady = false;
}

ze_result_t DrmNlApi::parseEventMessage(struct nl_msg *msg, DrmRasEvent &event) {
    struct nlmsghdr *nlh = pNlApi->nlmsgHdr(msg);
    if (!nlh) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Netlink RAS event has no message header and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    auto nla = pNlApi->nlmsgAttrdata(nlh, GENL_HDRLEN);
    auto rem = pNlApi->nlmsgAttrlen(nlh, GENL_HDRLEN);

    event = {};
    while (pNlApi->nlaOk(nla, rem)) {
        switch (pNlApi->nlaType(nla)) {
        case DRM_RAS_A_ERROR_EVENT_ATTRS_NODE_ID:
            event.nodeId = pNlApi->nlaGetU32(nla);
            break;
        case DRM_RAS_A_ERROR_EVENT_ATTRS_ERROR_ID:
            event.errorId = pNlApi->nlaGetU32(nla);
            break;
        }
        nla = pNlApi->nlaNext(nla, &rem);
    }

    return ZE_RESULT_SUCCESS;
}

DrmNlApi *LinuxSysmanDriverImp::createDrmNlApi() {
    return new DrmNlApi();
}

void LinuxSysmanDriverImp::destroyDrmNlApi(DrmNlApi *pDrmNl) {
    if (pDrmNl != nullptr && pDrmNl->isSubscribedToEvents()) {
        pDrmNl->unsubscribeFromEvents();
    }
    delete pDrmNl;
}

} // namespace Sysman
} // namespace L0
