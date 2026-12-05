/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/linux/drm_fabric.h"

#include "gtest/gtest.h"

namespace NEO {

TEST(DrmFabricStubTest, givenDrmFabricStubWhenIsAvailableCalledThenReturnsFalse) {
    DrmFabricStub fabricStub;

    EXPECT_FALSE(fabricStub.isAvailable());
}

TEST(DrmFabricStubTest, givenDrmFabricStubWhenExportHandleCalledThenReturnsMinusOne) {
    DrmFabricStub fabricStub;
    uint8_t handleData[32] = {0};

    int result = fabricStub.exportHandle(123, 456u, handleData);

    EXPECT_EQ(-1, result);
}

TEST(DrmFabricStubTest, givenDrmFabricStubWhenHandleCloseCalledThenReturnsMinusOne) {
    DrmFabricStub fabricStub;
    uint8_t handleData[32] = {1, 2, 3};

    int result = fabricStub.handleClose(handleData);

    EXPECT_EQ(-1, result);
}

TEST(DrmFabricStubTest, givenDrmFabricStubWhenIsRemoteReadAllowedCalledThenReturnsTrue) {
    DrmFabricStub fabricStub;
    uint8_t handleData[32] = {1, 2, 3};

    EXPECT_TRUE(fabricStub.isRemoteReadAllowed(handleData));
}

TEST(DrmFabricStubTest, givenDrmFabricStubWhenIsExporterRemoteCalledThenReturnsFalse) {
    DrmFabricStub fabricStub;
    uint8_t handleData[32] = {1, 2, 3};

    EXPECT_FALSE(fabricStub.isExporterRemote(handleData));
}

TEST(DrmFabricStubTest, givenDrmFabricStubWhenHandleToFdCalledThenReturnsMinusOne) {
    DrmFabricStub fabricStub;
    uint8_t handleData[32] = {1, 2, 3};
    int32_t outFd = 0;

    int result = fabricStub.handleToFd(handleData, outFd);

    EXPECT_EQ(-1, result);
    EXPECT_EQ(0, outFd);
}

TEST(DrmFabricStubTest, givenDrmFabricStubWhenQueryVertexListCalledThenReturnsFalse) {
    DrmFabricStub fabricStub;
    std::vector<FabricVertexInfo> vertices;
    vertices.push_back({});

    bool result = fabricStub.queryVertexList(vertices);

    EXPECT_FALSE(result);
}

TEST(DrmFabricBaseTest, givenDrmFabricBaseClassWhenQueryVertexListCalledThenReturnsFalseAndDoesNotModifyVector) {
    DrmFabricStub fabricStub;
    std::vector<FabricVertexInfo> vertices;
    const std::size_t initialSize = 0u;

    bool result = fabricStub.queryVertexList(vertices);

    EXPECT_FALSE(result);
    EXPECT_EQ(initialSize, vertices.size());
}

TEST(DrmFabricBaseTest, givenDrmFabricStubWhenQueryEdgeListCalledThenReturnsFalse) {
    DrmFabricStub fabricStub;
    std::vector<FabricEdgeInfo> edges;

    bool result = fabricStub.queryEdgeList(edges);

    EXPECT_FALSE(result);
    EXPECT_TRUE(edges.empty());
}

TEST(DrmFabricBaseTest, givenDrmFabricStubWhenQueryEdgePropsCalledThenReturnsFalse) {
    DrmFabricStub fabricStub;
    FabricEdgeInfo edge{};

    bool result = fabricStub.queryEdgeProps(edge);

    EXPECT_FALSE(result);
}

} // namespace NEO
