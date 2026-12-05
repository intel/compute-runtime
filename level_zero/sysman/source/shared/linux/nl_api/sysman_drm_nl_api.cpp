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

#include <algorithm>
#include <array>
#include <cstdlib>
#include <errno.h>
#include <linux/netlink.h>

namespace L0 {
namespace Sysman {

extern "C" {

static int globalDrmHandleMsg(struct nl_msg *msg, void *arg) {
    auto *pOperation = reinterpret_cast<DrmNlApi::Operation *>(arg);
    return pOperation->drmNlApi->handleMsg(msg, *pOperation);
}

static int globalDrmHandleAck(struct nl_msg *msg, void *arg) {
    auto *pOperation = reinterpret_cast<DrmNlApi::Operation *>(arg);
    return pOperation->drmNlApi->handleAck(*pOperation);
}

static int globalDrmHandleFinish(struct nl_msg *msg, void *arg) {
    auto *pOperation = reinterpret_cast<DrmNlApi::Operation *>(arg);
    return pOperation->drmNlApi->handleFinish(msg, *pOperation);
}

static int globalDrmHandleError(struct sockaddr_nl *sender, struct nlmsgerr *error, void *arg) {
    auto *pOperation = reinterpret_cast<DrmNlApi::Operation *>(arg);
    return pOperation->drmNlApi->handleError(error, *pOperation);
}

static int globalDrmHandleEventMsg(struct nl_msg *msg, void *arg) {
    DrmNlApi *pDrmNlApi = reinterpret_cast<DrmNlApi *>(arg);
    return pDrmNlApi->handleEventMsg(msg);
}
}

struct ReplyPolicy {
    int maxAttr;
    const struct nla_policy *policy;
};

static constexpr int maxReplyAttr = std::max<int>({DRM_RAS_A_NODE_ATTRS_MAX, DRM_RAS_A_ERROR_COUNTER_ATTRS_MAX, DRM_RAS_A_RETIRED_PAGE_ATTRS_MAX});

static ReplyPolicy getReplyPolicy(const uint16_t cmdOp) {
    static const auto nodePolicy = [] {
        std::array<struct nla_policy, DRM_RAS_A_NODE_ATTRS_MAX + 1> policy = {};
        policy[DRM_RAS_A_NODE_ATTRS_NODE_ID].type = NLA_U32;
        policy[DRM_RAS_A_NODE_ATTRS_DEVICE_NAME].type = NLA_NUL_STRING;
        policy[DRM_RAS_A_NODE_ATTRS_NODE_NAME].type = NLA_NUL_STRING;
        policy[DRM_RAS_A_NODE_ATTRS_NODE_TYPE].type = NLA_U32;
        return policy;
    }();
    static const auto errorCounterPolicy = [] {
        std::array<struct nla_policy, DRM_RAS_A_ERROR_COUNTER_ATTRS_MAX + 1> policy = {};
        policy[DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID].type = NLA_U32;
        policy[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID].type = NLA_U32;
        policy[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME].type = NLA_NUL_STRING;
        policy[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_VALUE].type = NLA_U32;
        policy[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_THRESHOLD].type = NLA_U32;
        return policy;
    }();
    static const auto retiredPagePolicy = [] {
        std::array<struct nla_policy, DRM_RAS_A_RETIRED_PAGE_ATTRS_MAX + 1> policy = {};
        policy[DRM_RAS_A_RETIRED_PAGE_ATTRS_NODE_ID].type = NLA_U32;
        policy[DRM_RAS_A_RETIRED_PAGE_ATTRS_STATUS].type = NLA_U32;
        return policy;
    }();

    switch (cmdOp) {
    case DRM_RAS_CMD_LIST_NODES:
        return {DRM_RAS_A_NODE_ATTRS_MAX, nodePolicy.data()};
    case DRM_RAS_CMD_GET_RETIRED_PAGES:
    case DRM_RAS_CMD_GET_RETIRED_PAGES_INFO:
        return {DRM_RAS_A_RETIRED_PAGE_ATTRS_MAX, retiredPagePolicy.data()};
    default:
        return {DRM_RAS_A_ERROR_COUNTER_ATTRS_MAX, errorCounterPolicy.data()};
    }
}

DrmNlApi::DrmNlApi() {
    pNlApi.reset(new NlApi);
}

DrmNlApi::~DrmNlApi() {
    if (eventSubscribed) {
        cleanupEventSocket();
    }
}

ze_result_t DrmNlApi::getErrorCounter(const uint32_t &nodeId, const uint32_t &errorId, DrmErrorCounter &errorCounter) {
    return issueRequest(DRM_RAS_CMD_GET_ERROR_COUNTER, false, {{DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID, nodeId}, {DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID, errorId}}, reinterpret_cast<void *>(&errorCounter));
}

ze_result_t DrmNlApi::getErrorsList(const uint32_t &nodeId, std::vector<DrmErrorCounter> &errorList) {
    return issueRequest(DRM_RAS_CMD_GET_ERROR_COUNTER, true, {{DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID, nodeId}}, reinterpret_cast<void *>(&errorList));
}

ze_result_t DrmNlApi::setErrorThreshold(const uint32_t &nodeId, const uint32_t &errorId, const uint32_t &threshold) {
    return issueRequest(DRM_RAS_CMD_SET_ERROR_THRESHOLD, false, {{DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID, nodeId}, {DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID, errorId}, {DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_THRESHOLD, threshold}}, nullptr);
}

ze_result_t DrmNlApi::getErrorThreshold(const uint32_t &nodeId, const uint32_t &errorId, DrmErrorThreshold &threshold) {
    return issueRequest(DRM_RAS_CMD_GET_ERROR_THRESHOLD, false, {{DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID, nodeId}, {DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID, errorId}}, reinterpret_cast<void *>(&threshold));
}

ze_result_t DrmNlApi::clearErrorCounter(const uint32_t &nodeId, const uint32_t &errorId) {
    return issueRequest(DRM_RAS_CMD_CLEAR_ERROR_COUNTER, false, {{DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID, nodeId}, {DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID, errorId}}, nullptr);
}

ze_result_t DrmNlApi::getRetiredPages(const uint32_t &nodeId, std::vector<DrmRetiredPage> &pageList) {
    return issueRequest(DRM_RAS_CMD_GET_RETIRED_PAGES, true, {{DRM_RAS_A_RETIRED_PAGE_ATTRS_NODE_ID, nodeId}}, reinterpret_cast<void *>(&pageList));
}

ze_result_t DrmNlApi::getMaxRetiredPages(const uint32_t &nodeId, uint64_t &maxPages) {
    return issueRequest(DRM_RAS_CMD_GET_RETIRED_PAGES_INFO, false, {{DRM_RAS_A_RETIRED_PAGE_ATTRS_NODE_ID, nodeId}}, reinterpret_cast<void *>(&maxPages));
}

int DrmNlApi::handleMsg(struct nl_msg *msg, Operation &operation) {
    struct nlmsghdr *nlh = pNlApi->nlmsgHdr(msg);
    const ReplyPolicy replyPolicy = getReplyPolicy(operation.cmdOp);
    std::array<struct nlattr *, maxReplyAttr + 1> attrs = {};
    const int parseResult = pNlApi->genlmsgParse(nlh, 0, attrs.data(), replyPolicy.maxAttr, replyPolicy.policy);
    if (parseResult < 0) {
        operation.result = ZE_RESULT_ERROR_UNKNOWN;
        operation.done = true;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Reply to netlink command %d failed attribute validation (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, operation.cmdOp, parseResult, operation.result);
        return NL_STOP;
    }

    switch (operation.cmdOp) {
    case DRM_RAS_CMD_LIST_NODES:
        listNodesRsp(nlh, operation);
        break;
    case DRM_RAS_CMD_GET_ERROR_COUNTER:
        if (operation.isDump) {
            getErrorListRsp(nlh, operation);
        } else {
            getSingleErrorCounterRsp(attrs.data(), operation);
        }
        break;
    case DRM_RAS_CMD_GET_ERROR_THRESHOLD:
        getErrorThresholdRsp(attrs.data(), operation);
        break;
    case DRM_RAS_CMD_GET_RETIRED_PAGES:
        getRetiredPagesRsp(attrs.data(), operation);
        break;
    case DRM_RAS_CMD_GET_RETIRED_PAGES_INFO:
        getMaxRetiredPagesRsp(attrs.data(), operation);
        break;
    }
    return NL_OK;
}

int DrmNlApi::handleAck(Operation &operation) {
    const bool isAckOnlyCmd = (operation.cmdOp == DRM_RAS_CMD_CLEAR_ERROR_COUNTER) || (operation.cmdOp == DRM_RAS_CMD_SET_ERROR_THRESHOLD);
    if (isAckOnlyCmd) {
        operation.result = ZE_RESULT_SUCCESS;
    } else if (!operation.done) {
        operation.result = ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Netlink command %d was acknowledged without a reply and returning error:0x%x \n", NEO_FUNCTION_NAME, operation.cmdOp, operation.result);
    }
    operation.done = true;
    return NL_STOP;
}

int DrmNlApi::handleError(const struct nlmsgerr *error, Operation &operation) {
    const int errnoValue = std::abs(error->error);
    switch (errnoValue) {
    case EPERM:
    case EACCES:
        operation.result = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
        break;
    case ENOENT:
        // The kernel reports a stale family id, after a reload of the drm module, as ENOENT,
        // the same errno that the drm-ras commands return for an unknown node or error.
        familyId = unresolvedFamilyId;
        operation.result = ZE_RESULT_ERROR_INVALID_ARGUMENT;
        break;
    case ENODEV:
        operation.result = ZE_RESULT_ERROR_DEVICE_LOST;
        break;
    case EINVAL:
        operation.result = ZE_RESULT_ERROR_INVALID_ARGUMENT;
        break;
    case EOPNOTSUPP:
    case ENOSYS:
        operation.result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        break;
    case EBUSY:
        operation.result = ZE_RESULT_NOT_READY;
        break;
    default:
        operation.result = ZE_RESULT_ERROR_UNKNOWN;
        break;
    }
    operation.done = true;
    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Kernel rejected netlink command %d (errno:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, operation.cmdOp, errnoValue, operation.result);
    return NL_STOP;
}

int DrmNlApi::handleFinish(struct nl_msg *msg, Operation &operation) {
    struct nlmsghdr *nlh = pNlApi->nlmsgHdr(msg);
    if (nlh->nlmsg_len >= NLMSG_LENGTH(sizeof(int))) {
        const int dumpError = *static_cast<int *>(NLMSG_DATA(nlh));
        if (dumpError < 0) {
            operation.result = (dumpError == -EPERM) ? ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS : ZE_RESULT_ERROR_UNKNOWN;
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Netlink dump of command %d ended with an error (errno:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, operation.cmdOp, -dumpError, operation.result);
        }
    }
    operation.done = true;
    return NL_STOP;
}

ze_result_t DrmNlApi::listNodes(std::vector<DrmRasNode> &nodeList) {
    return issueRequest(DRM_RAS_CMD_LIST_NODES, true, {}, reinterpret_cast<void *>(&nodeList));
}

void DrmNlApi::listNodesRsp(const struct nlmsghdr *nlh, Operation &operation) {
    std::vector<DrmRasNode> *nodeList = reinterpret_cast<std::vector<DrmRasNode> *>(operation.pOutput);
    UNRECOVERABLE_IF(nodeList == nullptr);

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

    operation.done = true;
}

void DrmNlApi::getErrorListRsp(const struct nlmsghdr *nlh, Operation &operation) {
    std::vector<DrmErrorCounter> *errorList =
        reinterpret_cast<std::vector<DrmErrorCounter> *>(operation.pOutput);
    UNRECOVERABLE_IF(errorList == nullptr);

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

    operation.done = true;
}

void DrmNlApi::getSingleErrorCounterRsp(struct nlattr **attrs, Operation &operation) {
    DrmErrorCounter *errorCounter = reinterpret_cast<DrmErrorCounter *>(operation.pOutput);
    UNRECOVERABLE_IF(errorCounter == nullptr);

    if (attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID]) {
        errorCounter->nodeId = pNlApi->nlaGetU32(
            attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_NODE_ID]);
    }
    if (attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID]) {
        errorCounter->errorId = pNlApi->nlaGetU32(
            attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID]);
    }
    if (attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME]) {
        errorCounter->errorName = pNlApi->nlaGetString(
            attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME]);
    }
    if (attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_VALUE]) {
        errorCounter->errorValue = pNlApi->nlaGetU32(
            attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_VALUE]);
    }

    operation.done = true;
}

void DrmNlApi::getErrorThresholdRsp(struct nlattr **attrs, Operation &operation) {
    DrmErrorThreshold *threshold = reinterpret_cast<DrmErrorThreshold *>(operation.pOutput);
    UNRECOVERABLE_IF(threshold == nullptr);

    if (attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID]) {
        threshold->errorId = pNlApi->nlaGetU32(
            attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_ID]);
    }
    if (attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME]) {
        threshold->errorName = pNlApi->nlaGetString(
            attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_NAME]);
    }
    if (attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_THRESHOLD]) {
        threshold->threshold = pNlApi->nlaGetU32(
            attrs[DRM_RAS_A_ERROR_COUNTER_ATTRS_ERROR_THRESHOLD]);
    }

    operation.done = true;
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

void DrmNlApi::getRetiredPagesRsp(struct nlattr **attrs, Operation &operation) {
    std::vector<DrmRetiredPage> *pageList = reinterpret_cast<std::vector<DrmRetiredPage> *>(operation.pOutput);
    UNRECOVERABLE_IF(pageList == nullptr);

    const struct nlattr *address = attrs[DRM_RAS_A_RETIRED_PAGE_ATTRS_ADDRESS];
    const struct nlattr *size = attrs[DRM_RAS_A_RETIRED_PAGE_ATTRS_SIZE];
    const struct nlattr *status = attrs[DRM_RAS_A_RETIRED_PAGE_ATTRS_STATUS];

    if (address == nullptr || size == nullptr || status == nullptr) {
        operation.result = ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Retired page is missing its address, size or status and returning error:0x%x \n", NEO_FUNCTION_NAME, operation.result);
        return;
    }

    DrmRetiredPage page = {};
    if (!nlaGetUint(pNlApi.get(), address, page.address) || !nlaGetUint(pNlApi.get(), size, page.size)) {
        operation.result = ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Retired page address or size has an unexpected length and returning error:0x%x \n", NEO_FUNCTION_NAME, operation.result);
        return;
    }
    page.status = pNlApi->nlaGetU32(status);
    pageList->push_back(page);
}

void DrmNlApi::getMaxRetiredPagesRsp(struct nlattr **attrs, Operation &operation) {
    uint64_t *maxPages = reinterpret_cast<uint64_t *>(operation.pOutput);
    UNRECOVERABLE_IF(maxPages == nullptr);
    operation.done = true;

    const struct nlattr *maxPagesAttr = attrs[DRM_RAS_A_RETIRED_PAGE_ATTRS_MAX_PAGES];
    if (maxPagesAttr == nullptr) {
        operation.result = ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Retired pages info is missing its max pages and returning error:0x%x \n", NEO_FUNCTION_NAME, operation.result);
        return;
    }

    if (!nlaGetUint(pNlApi.get(), maxPagesAttr, *maxPages)) {
        operation.result = ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Retired pages info max pages has an unexpected length and returning error:0x%x \n", NEO_FUNCTION_NAME, operation.result);
    }
}

ze_result_t DrmNlApi::initSocketBase(struct nl_sock *&sock, int &resolvedFamilyId) {
    sock = pNlApi->nlSocketAlloc();
    if (nullptr == sock) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_socket_alloc() failed to allocate the netlink socket and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    int retval = pNlApi->genlConnect(sock);
    if (retval < 0) {
        freeNlSocket(sock);
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): genl_connect() failed to connect the netlink socket (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, retval, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    resolvedFamilyId = familyId;
    if (unresolvedFamilyId != resolvedFamilyId) {
        return ZE_RESULT_SUCCESS;
    }

    resolvedFamilyId = pNlApi->genlCtrlResolve(sock, DRM_RAS_FAMILY_NAME);
    if (resolvedFamilyId < 0) {
        freeNlSocket(sock);
        const ze_result_t result = (resolvedFamilyId == -NLE_OBJ_NOTFOUND) ? ZE_RESULT_ERROR_UNSUPPORTED_FEATURE : ZE_RESULT_ERROR_UNKNOWN;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): genl_ctrl_resolve() failed to resolve the %s netlink family (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, DRM_RAS_FAMILY_NAME, resolvedFamilyId, result);
        return result;
    }

    familyId = resolvedFamilyId;
    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::loadNlEntryPoints() {
    std::call_once(entryPointsLoadOnce, [this]() { entryPointsLoaded = pNlApi->loadEntryPoints(); });
    if (!entryPointsLoaded) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to load the libnl entry points and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }
    return ZE_RESULT_SUCCESS;
}

void DrmNlApi::freeNlSocket(struct nl_sock *&sock) {
    pNlApi->nlSocketFree(sock);
    sock = nullptr;
}

ze_result_t DrmNlApi::setRequestCallbacks(struct nl_sock *sock, Operation &operation) {
    struct RequestCallback {
        enum nl_cb_type type;
        nl_recvmsg_msg_cb_t callback;
        const char *name;
    };
    const std::array<RequestCallback, 3> requestCallbacks = {{{NL_CB_VALID, globalDrmHandleMsg, "valid message"},
                                                              {NL_CB_ACK, globalDrmHandleAck, "ACK"},
                                                              {NL_CB_FINISH, globalDrmHandleFinish, "dump finish"}}};

    for (const auto &requestCallback : requestCallbacks) {
        const int retval = pNlApi->nlSocketModifyCb(sock, requestCallback.type, NL_CB_CUSTOM, requestCallback.callback, reinterpret_cast<void *>(&operation));
        if (retval < 0) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_socket_modify_cb() failed to set the %s callback (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, requestCallback.name, retval, ZE_RESULT_ERROR_UNKNOWN);
            return ZE_RESULT_ERROR_UNKNOWN;
        }
    }

    const int retval = pNlApi->nlSocketModifyErrCb(sock, NL_CB_CUSTOM, globalDrmHandleError, reinterpret_cast<void *>(&operation));
    if (retval < 0) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_socket_modify_err_cb() failed to set the error callback (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, retval, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::allocMsg(const uint16_t &cmdOp, const int resolvedFamilyId, const bool isDump, struct nl_msg *&msg) {
    msg = pNlApi->nlmsgAlloc();
    if (nullptr == msg) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nlmsg_alloc() failed to allocate the message of netlink command %d and returning error:0x%x \n", NEO_FUNCTION_NAME, cmdOp, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    int flags = NLM_F_REQUEST | NLM_F_ACK;
    if (isDump) {
        flags |= NLM_F_DUMP;
    }

    if (nullptr == pNlApi->genlmsgPut(msg, NL_AUTO_PORT, NL_AUTO_SEQ, resolvedFamilyId, 0, flags, cmdOp, 1)) {
        pNlApi->nlmsgFree(msg);
        msg = nullptr;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): genlmsg_put() failed to add the header of netlink command %d and returning error:0x%x \n", NEO_FUNCTION_NAME, cmdOp, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t DrmNlApi::performTransaction(struct nl_sock *sock, struct nl_msg *msg, Operation &operation) {
    const int sendResult = pNlApi->nlSendAuto(sock, msg);
    pNlApi->nlmsgFree(msg);
    if (sendResult < 0) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_send_auto() failed to send netlink command %d (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, operation.cmdOp, sendResult, ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS);
        return ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    }

    while (!operation.done) {
        const int res = pNlApi->nlRecvmsgsDefault(sock);
        if (res < 0) {
            // libnl returns an error after handleError too; keep the result that handleError took from the errno
            if (operation.result == ZE_RESULT_SUCCESS) {
                operation.result = ZE_RESULT_ERROR_UNKNOWN;
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): nl_recvmsgs_default() failed to receive the reply to netlink command %d (libnl error:%d) and returning error:0x%x \n", NEO_FUNCTION_NAME, operation.cmdOp, res, operation.result);
            }
            operation.done = true;
        }
    }

    return operation.result;
}

ze_result_t DrmNlApi::issueRequest(const uint16_t cmdOp, const bool isDump, std::initializer_list<U32Attribute> attributes, void *pOutput) {
    ze_result_t result = loadNlEntryPoints();
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    struct nl_sock *sock = nullptr;
    int resolvedFamilyId = unresolvedFamilyId;
    result = initSocketBase(sock, resolvedFamilyId);
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }

    Operation operation(this, cmdOp, isDump, pOutput);
    result = setRequestCallbacks(sock, operation);
    if (ZE_RESULT_SUCCESS == result) {
        struct nl_msg *msg = nullptr;
        result = allocMsg(cmdOp, resolvedFamilyId, isDump, msg);
        if (ZE_RESULT_SUCCESS == result) {
            for (const auto &[attributeId, value] : attributes) {
                pNlApi->nlaPutU32(msg, attributeId, value);
            }
            result = performTransaction(sock, msg, operation);
        }
    }

    freeNlSocket(sock);
    return result;
}

ze_result_t DrmNlApi::subscribeToEvents() {
    const ze_result_t result = loadNlEntryPoints();
    if (ZE_RESULT_SUCCESS != result) {
        return result;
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
