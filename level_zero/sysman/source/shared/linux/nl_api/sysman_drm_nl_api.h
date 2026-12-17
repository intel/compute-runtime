/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include "level_zero/sysman/source/shared/linux/nl_api/sysman_drm_ras_types.h"
#include "level_zero/sysman/source/shared/linux/nl_api/sysman_nl_api.h"
#include <level_zero/zes_api.h>

#include "third_party/uapi/drm-next/drm/drm_ras.h"

#include <atomic>
#include <initializer_list>
#include <linux/types.h>
#include <mutex>
#include <utility>
#include <vector>

namespace L0 {
namespace Sysman {

class DrmNlApi {
  public:
    DrmNlApi();
    virtual ~DrmNlApi();

    MOCKABLE_VIRTUAL ze_result_t listNodes(std::vector<DrmRasNode> &nodeList);
    MOCKABLE_VIRTUAL ze_result_t getErrorCounter(const uint32_t &nodeId, const uint32_t &errorId, DrmErrorCounter &errorCounter);
    MOCKABLE_VIRTUAL ze_result_t getErrorsList(const uint32_t &nodeId, std::vector<DrmErrorCounter> &errorList);
    MOCKABLE_VIRTUAL ze_result_t setErrorThreshold(const uint32_t &nodeId, const uint32_t &errorId, const uint32_t &threshold);
    MOCKABLE_VIRTUAL ze_result_t getErrorThreshold(const uint32_t &nodeId, const uint32_t &errorId, DrmErrorThreshold &threshold);
    MOCKABLE_VIRTUAL ze_result_t clearErrorCounter(const uint32_t &nodeId, const uint32_t &errorId);
    MOCKABLE_VIRTUAL ze_result_t getRetiredPages(const uint32_t &nodeId, std::vector<DrmRetiredPage> &pageList);
    MOCKABLE_VIRTUAL ze_result_t getMaxRetiredPages(const uint32_t &nodeId, uint64_t &maxPages);

    MOCKABLE_VIRTUAL ze_result_t subscribeToEvents();
    MOCKABLE_VIRTUAL ze_result_t unsubscribeFromEvents();
    MOCKABLE_VIRTUAL ze_result_t pollEvent(DrmRasEvent &event);
    MOCKABLE_VIRTUAL int getEventSocketFd() const;
    MOCKABLE_VIRTUAL bool isSubscribedToEvents() const { return eventSubscribed; }

    struct Operation {
        Operation(DrmNlApi *drmNlApi, uint16_t cmdOp, bool isDump, void *pOutput) : drmNlApi(drmNlApi), pOutput(pOutput), cmdOp(cmdOp), isDump(isDump) {}
        DrmNlApi *drmNlApi;
        void *pOutput;
        ze_result_t result = ZE_RESULT_SUCCESS;
        uint16_t cmdOp;
        bool isDump;
        bool done = false;
    };

    int handleMsg(struct nl_msg *msg, Operation &operation);
    int handleAck(Operation &operation);
    int handleFinish(struct nl_msg *msg, Operation &operation);
    int handleError(const struct nlmsgerr *error, Operation &operation);
    int handleEventMsg(struct nl_msg *msg);
    void listNodesRsp(const struct nlmsghdr *nlh, Operation &operation);
    void getErrorListRsp(const struct nlmsghdr *nlh, Operation &operation);
    void getSingleErrorCounterRsp(struct nlattr **attrs, Operation &operation);
    void getErrorThresholdRsp(struct nlattr **attrs, Operation &operation);
    void getRetiredPagesRsp(struct nlattr **attrs, Operation &operation);
    void getMaxRetiredPagesRsp(struct nlattr **attrs, Operation &operation);

  protected:
    using U32Attribute = std::pair<int, uint32_t>;
    static constexpr int unresolvedFamilyId = -1;

    ze_result_t loadNlEntryPoints();
    ze_result_t parseEventMessage(struct nl_msg *msg, DrmRasEvent &event);
    ze_result_t initEventSocket();
    void cleanupEventSocket();

    std::unique_ptr<NlApi> pNlApi;
    struct nl_sock *nlEventSock = nullptr;
    std::atomic<int> familyId{unresolvedFamilyId};
    int eventGroupId = -1;
    bool eventReady = false;
    std::once_flag entryPointsLoadOnce;
    bool entryPointsLoaded = false;
    bool eventSubscribed = false;

  private:
    ze_result_t initSocketBase(struct nl_sock *&sock, int &resolvedFamilyId);
    void freeNlSocket(struct nl_sock *&sock);
    ze_result_t setRequestCallbacks(struct nl_sock *sock, Operation &operation);
    ze_result_t allocMsg(const uint16_t &cmdOp, const int resolvedFamilyId, const bool useDumpFlags, struct nl_msg *&msg);
    ze_result_t issueRequest(const uint16_t cmdOp, const bool isDump, std::initializer_list<U32Attribute> attributes, void *pOutput);
    ze_result_t performTransaction(struct nl_sock *sock, struct nl_msg *msg, Operation &operation);

    DrmRasEvent pendingEvent = {};
};

} // namespace Sysman
} // namespace L0
