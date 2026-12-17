/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/test/common/test_macros/mock_method_macros.h"

#include "level_zero/sysman/source/shared/linux/nl_api/sysman_iaf_nl_api.h"
#include "level_zero/sysman/source/shared/linux/nl_api/sysman_nl_api.h"

#include <functional>
#include <map>

namespace L0 {
namespace Sysman {
namespace ult {

class alignas(8) MyNlattr {
  public:
    static constexpr uint32_t refNlattrSignature = 0x4E4C4154; // "NLAT" in ASCII
    uint32_t signature = refNlattrSignature;                   // Type signature to identify real MyNlattr objects
    uint16_t type = NLA_UNSPEC;                                // Attribute type
    uint16_t padding = 0;                                      // Explicit padding to make size 8-byte multiple
    uint64_t content = 0;
    MyNlattr *next = nullptr;
    MyNlattr *nested = nullptr;
    uint32_t payloadLength = 0;

    MyNlattr *addNext() {
        next = new MyNlattr;
        return next;
    }

    MyNlattr() = default;

    ~MyNlattr() {
        if (nested) {
            delete nested;
        }
        if (next) {
            delete next;
        }
    }

    static bool isValid(const void *ptr) {
        if (!ptr) {
            return false;
        }
        if (reinterpret_cast<uintptr_t>(ptr) % alignof(MyNlattr) != 0) {
            return false;
        }
        const MyNlattr *attr = static_cast<const MyNlattr *>(ptr);
        return attr->signature == refNlattrSignature;
    }
};

class MockNlApi : public L0::Sysman::NlApi {
  public:
    std::vector<struct nl_sock *> mockNlSocketAllocReturnValue{};
    std::vector<struct genl_ops *> mockGenlRegisterFamilyArgumentValue{};
    std::vector<struct nl_msg *> mockNlmsgAllocReturnValue{};
    std::vector<void *> mockGenlmsgPutReturnValue{};
    std::vector<int> mockGenlRegisterFamilyReturnValue{};
    std::vector<int> mockGenlConnectReturnValue{};
    std::vector<int> mockGenlOpsResolveReturnValue{};
    std::vector<int> mockGenCtrlResolveReturnValue{};
    std::vector<int> mockNlSocketModifyCbReturnValue{};
    std::vector<int> mockNlSocketModifyErrCbReturnValue{};
    std::vector<int> mockNlRecvmsgsDefaultReturnValue{};
    std::vector<int> mockGenlUnregisterFamilyReturnValue{};
    std::vector<int> mockGenlmsgParseReturnValue{};
    uint32_t genlCtrlResolveCalled = 0;
    uint32_t loadEntryPointsCalled = 0;
    std::vector<int> mockNlSendAutoReturnValue{};
    std::vector<bool> mockLoadEntryPointsReturnValue{};
    std::vector<bool> isMockGenlRegisterFamilyRepeatedCall{};
    std::vector<int> mockGenlCtrlResolveGrpReturnValue{};
    std::vector<int> mockNlSocketAddMembershipReturnValue{};
    std::vector<int> mockNlSocketDropMembershipReturnValue{};
    std::vector<int> mockNlSocketSetNonblockingReturnValue{};
    std::vector<int> mockNlSocketGetFdReturnValue{};
    bool isRepeated = false;
    bool readSingleError = false;
    bool isErrorCounterAvailable = false;
    bool queryErrorList = false;
    bool isErrorAvailable = false;
    bool queryNodeList = false;
    bool clearErrorCounter = false;
    bool setThreshold = false;
    bool getThreshold = false;
    int mockKernelError = 0;
    static constexpr uint32_t noPayloadLengthOverride = 0u;
    struct MockRetiredPageEntry {
        uint64_t address = 0;
        uint64_t size = 0;
        uint32_t status = 0;
        bool omitAddress = false;
        bool omitSize = false;
        bool omitStatus = false;
        uint32_t addressPayloadLengthOverride = noPayloadLengthOverride;
        uint32_t sizePayloadLengthOverride = noPayloadLengthOverride;
    };
    bool isDumpRequest = false;
    bool queryRetiredPages = false;
    bool queryMaxRetiredPages = false;
    bool omitRetiredPagesMax = false;
    uint64_t mockRetiredPagesMax = 100;
    uint32_t mockRetiredPagesMaxPayloadLengthOverride = noPayloadLengthOverride;
    std::vector<MockRetiredPageEntry> mockRetiredPages = {};
    bool callbackInvoked = false;
    bool receiveEventData = false;
    uint32_t eventNodeId = 0;
    uint32_t eventErrorId = 0;
    MyNlattr *eventAttrChain = nullptr;
    struct nl_sock *eventSocketPtr = nullptr; // Track the event socket for proper identification
    bool processingEventSocket = false;       // Flag to indicate we're currently processing event socket operation
    std::function<void()> beforeDrmReplyDelivery = nullptr;

    int genlUnregisterFamily(struct genl_ops *ops) override;
    int genlHandleMsg(struct nl_msg *msg, void *arg) override;
    int genlOpsResolve(struct nl_sock *sock, struct genl_ops *ops) override;
    int genlCtrlResolve(struct nl_sock *sock, const char *name) override;
    void *genlmsgPut(struct nl_msg *msg, uint32_t port, uint32_t seq, int family, int hdrlen, int flags, uint8_t cmd, uint8_t version) override;
    int genlmsgParse(struct nlmsghdr *nlh, int hdrlen, struct nlattr **attrs, int maxType, const struct nla_policy *policy) override;
    int nlRecvmsgsDefault(struct nl_sock *sock) override;
    void *nlaData(const struct nlattr *attr) override;
    char *nlaGetString(const struct nlattr *attr) override;
    uint32_t nlaGetU32(const struct nlattr *attr) override;
    uint64_t nlaGetU64(const struct nlattr *attr) override;
    uint8_t nlaGetU8(const struct nlattr *attr) override;
    int nlaIsNested(const struct nlattr *attr) override;
    int nlaLen(const struct nlattr *attr) override;
    struct nlattr *nlaNext(const struct nlattr *attr, int *remaining) override;
    int nlaOk(const struct nlattr *attr, int remaining) override;
    int nlaPutU16(struct nl_msg *msg, int id, uint16_t data) override;
    int nlaPutU32(struct nl_msg *msg, int id, uint32_t data) override;
    int nlaPutU64(struct nl_msg *msg, int id, uint64_t data) override;
    int nlaPutU8(struct nl_msg *msg, int id, uint8_t data) override;
    int nlaType(const struct nlattr *attr) override;
    struct nl_msg *nlmsgAlloc() override;
    struct nlattr *nlmsgAttrdata(const struct nlmsghdr *hdr, int attr) override;
    int nlmsgAttrlen(const struct nlmsghdr *hdr, int attr) override;
    void nlmsgFree(struct nl_msg *msg) override;
    int nlSendAuto(struct nl_sock *sock, struct nl_msg *msg) override;
    bool loadEntryPoints() override;
    int genlRegisterFamily(struct genl_ops *ops) override;
    struct nl_sock *nlSocketAlloc() override;
    int genlConnect(struct nl_sock *sock) override;
    int nlSocketModifyCb(struct nl_sock *sock, enum nl_cb_type type, enum nl_cb_kind kind, nl_recvmsg_msg_cb_t cb, void *arg) override;
    int nlSocketModifyErrCb(struct nl_sock *sock, enum nl_cb_kind kind, nl_recvmsg_err_cb_t cb, void *arg) override;
    struct nlattr *nlaNestStart(struct nl_msg *msg, int id) override;
    int nlaNestEnd(struct nl_msg *msg, struct nlattr *attr) override;

    struct nlmsghdr *nlmsgHdr(struct nl_msg *msg) override;
    int genlCtrlResolveGrp(struct nl_sock *sock, const char *family, const char *group) override;
    int nlSocketAddMembership(struct nl_sock *sock, int group) override;
    int nlSocketDropMembership(struct nl_sock *sock, int group) override;
    int nlSocketSetNonblocking(struct nl_sock *sock) override;
    int nlSocketGetFd(const struct nl_sock *sock) override;
    ADDMETHOD_NOBASE_VOIDRETURN(nlSocketDisableSeqCheck, (struct nl_sock * sock));
    ADDMETHOD_NOBASE_VOIDRETURN(nlSocketFree, (struct nl_sock * sock));

    struct {
        struct nlmsghdr hdr;
        struct nlmsgerr err;
    } mockNlmsghdr = {};
    struct nlmsghdr *nlmsgHdrResult = &mockNlmsghdr.hdr;
    uint32_t nlmsgHdrCalled = 0u;
    uint32_t mockThresholdValue = 100u;

    MockNlApi() = default;
    ~MockNlApi() override {
        if (eventAttrChain != nullptr) {
            delete eventAttrChain;
            eventAttrChain = nullptr;
        }
    }

    nl_recvmsg_msg_cb_t myValidCallback = nullptr;
    nl_recvmsg_msg_cb_t myAckCallback = nullptr;
    nl_recvmsg_msg_cb_t myFinishCallback = nullptr;
    nl_recvmsg_err_cb_t myErrorCallback = nullptr;
    void *myArgP = nullptr;

    static constexpr L0::Sysman::IafPortId testPortId{0x10000000U, 0x1U, 7};
    const uint64_t testGuid = 0x1234567887654321;

    const uint8_t linkSpeed12g = 1;
    const uint8_t linkSpeed25g = 2;
    const uint8_t linkSpeed53g = 4;
    const uint8_t linkSpeed90g = 8;

    const uint8_t linkWidth1x = 1;
    const uint8_t linkWidth2x = 2;
    const uint8_t linkWidth3x = 4;
    const uint8_t linkWidth4x = 8;

    bool useInvalidWidth = false;
    uint8_t linkSpeed = linkSpeed90g;
    bool addRxTxCounters = true;
    bool addRoutingGenStartEnd = true;
    bool addSubDeviceCount = true;
    bool addGUID = true;
    bool addPortZeroAndTypeDisconnected = false;
    enum iaf_fport_health fportHealth = IAF_FPORT_HEALTH_HEALTHY;
    uint8_t fportIssueLqi = 0;
    uint8_t fportIssueLwd = 0;
    uint8_t fportIssueRate = 0;
    uint8_t fportReasonFailed = 0;
    uint8_t fportReasonIsolated = 0;
    uint8_t fportReasonLinkDown = 0;
    uint8_t fportReasonDidNotTrain = 0;
    uint8_t fportReasonFlapping = 0;
    uint8_t testMultiPortThroughputCount = 1;

    const uint8_t testLinkWidthUnknown = -1;
    const uint8_t testLinkWidth1x = 1;
    const uint8_t testLinkWidth2x = 2;
    const uint8_t testLinkWidth3x = 3;
    const uint8_t testLinkWidth4x = 4;

    uint32_t genStart = 1U; // Any non-zero, non-maxint value
    uint32_t genEnd = 2U;   // Any non-zero, non-maxint value

    uint64_t rxCounter = 100000000UL; // Any non-zero, non-maxlongint value
    uint64_t txCounter = 200000000UL; // Any non-zero, non-maxlongint value

    bool cmdMakeContextNotPresent = false;
    bool cmdMakeContextNotMatch = false;
    uint8_t cmdMsgType = IAF_CMD_MSG_RESPONSE;
    uint8_t cmdRspRslt = IAF_CMD_RSP_SUCCESS;

    std::vector<uint32_t> testFabricIds;

  private:
    int cmdIndex = 0;
    std::map<int, uint64_t> attribs;
    struct genl_ops *pOps = nullptr;
    bool isNestedAttr = false;

    void validateId(bool checkFabricId, bool checkAttachId, bool checkPortNumber);
    MyNlattr *copyId(struct genl_info &info, MyNlattr *next, bool checkFabricId, bool checkAttachId, bool checkPortNumber);
    MyNlattr *addAttrib(struct genl_info &info, MyNlattr *next, uint16_t type, uint64_t content);
    MyNlattr *addNested(struct genl_info &info, MyNlattr *next, uint16_t type, MyNlattr *nested);
    MyNlattr *addDefaultAttribs(struct genl_info &info, MyNlattr *next);
    MyNlattr *addPort(struct genl_info &info, MyNlattr *next, zes_fabric_port_id_t *port);
    bool isDrmReplyRequested() const;
    void deliverDrmReplies(struct nl_msg *msg, nl_recvmsg_msg_cb_t validCallback, void *callbackArg);

    MyNlattr *drmReplyAttrChain = nullptr;
};

} // namespace ult
} // namespace Sysman
} // namespace L0
