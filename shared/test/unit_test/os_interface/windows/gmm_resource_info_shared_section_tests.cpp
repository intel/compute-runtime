/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/resource_info.h"
#include "shared/test/common/mocks/mock_gmm_client_context.h"
#include "shared/test/common/mocks/windows/mock_shared_section.h"

#include "gtest/gtest.h"

using namespace NEO;

namespace {
struct GmmResourceInfoFromSharedSection : GmmResourceInfo {
    GmmResourceInfoFromSharedSection(GmmClientContext *clientContext, const SharedSection &sharedSection) : GmmResourceInfo(clientContext, sharedSection) {}
};

struct RecordingGmmClientContext : MockGmmClientContext {
    GMM_RESOURCE_INFO *createResInfoObject(GMM_RESCREATE_PARAMS *pCreateParams) override {
        this->createResInfoObjectCalled++;
        this->createParams = *pCreateParams;
        this->createdResourceInfo = MockGmmClientContext::createResInfoObject(pCreateParams);
        return this->createdResourceInfo;
    }

    uint32_t createResInfoObjectCalled = 0u;
    GMM_RESCREATE_PARAMS createParams = {};
    GMM_RESOURCE_INFO *createdResourceInfo = nullptr;
};
} // namespace

TEST(GmmResourceInfoSharedSectionTest, givenSharedSectionWhenResourceInfoIsCreatedFromItThenSectionGmmParamsAreUsedAndResultIsAdopted) {
    MockSharedSection section(nullptr);
    section.gmmParams.Type = RESOURCE_2D;
    section.gmmParams.Format = GMM_FORMAT_R8G8B8A8_UNORM;
    section.gmmParams.BaseWidth64 = 64u;
    section.gmmParams.BaseHeight = 32u;
    RecordingGmmClientContext clientContext;

    GmmResourceInfoFromSharedSection resourceInfo(&clientContext, section);

    EXPECT_EQ(1u, clientContext.createResInfoObjectCalled);
    EXPECT_EQ(RESOURCE_2D, clientContext.createParams.Type);
    EXPECT_EQ(GMM_FORMAT_R8G8B8A8_UNORM, clientContext.createParams.Format);
    EXPECT_EQ(64u, clientContext.createParams.BaseWidth64);
    EXPECT_EQ(32u, clientContext.createParams.BaseHeight);
    EXPECT_EQ(clientContext.createdResourceInfo, resourceInfo.peekHandle());
}
