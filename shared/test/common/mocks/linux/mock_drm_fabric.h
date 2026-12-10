/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/os_interface/fabric_info.h"
#include "shared/source/os_interface/linux/drm_fabric.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace NEO {

struct MockDrmFabric : public DrmFabric {
    bool isAvailable() const override { return isAvailableResult; }

    int exportHandle(int32_t dmabufFd, uint32_t boHandle, void *reservedHandleData) override {
        exportHandleCalled++;
        lastDmabufFd = dmabufFd;
        lastBoHandle = boHandle;
        return exportHandleReturnValue;
    }

    int handleToFd(const void *reservedHandleData, int32_t &dmabufFd) override {
        handleToFdCalled++;
        if (handleToFdReturnValue == 0) {
            dmabufFd = handleToFdOutputFd;
        }
        return handleToFdReturnValue;
    }

    int handleClose(const void *reservedHandleData) override {
        handleCloseCalled++;
        return handleCloseReturnValue;
    }

    bool isRemoteReadAllowed(const void *reservedHandleData) override {
        isRemoteReadAllowedCalled++;
        return isRemoteReadAllowedResult;
    }

    bool isExporterRemote(const void *reservedHandleData) override {
        isExporterRemoteCalled++;
        return isExporterRemoteResult;
    }

    bool queryVertexList(std::vector<FabricVertexInfo> &vertices) override {
        queryVertexListCalled++;
        if (!queryVertexListResult) {
            return false;
        }
        vertices = vertexList;
        return true;
    }

    bool queryEdgeList(std::vector<FabricEdgeInfo> &edges) override {
        queryEdgeListCalled++;
        if (!queryEdgeListResult) {
            return false;
        }
        edges = edgeList;
        return true;
    }

    bool queryEdgeProps(FabricEdgeInfo &edge) override {
        queryEdgePropsCalled++;
        if (!queryEdgePropsResult) {
            return false;
        }
        if (propsCallIdx < propsList.size()) {
            const auto &props = propsList[propsCallIdx++];
            edge.bandwidth = props.bandwidth;
            edge.bandwidthUnit = props.bandwidthUnit;
            edge.latency = props.latency;
            edge.latencyUnit = props.latencyUnit;
            edge.duplexMode = props.duplexMode;
        }
        return true;
    }

    bool isAvailableResult = true;

    int exportHandleReturnValue = -1;
    uint32_t exportHandleCalled = 0;
    int32_t lastDmabufFd = -1;
    uint32_t lastBoHandle = 0;

    int handleToFdReturnValue = -1;
    int32_t handleToFdOutputFd = 1;
    uint32_t handleToFdCalled = 0;

    int handleCloseReturnValue = -1;
    uint32_t handleCloseCalled = 0;

    bool isRemoteReadAllowedResult = true;
    uint32_t isRemoteReadAllowedCalled = 0;

    bool isExporterRemoteResult = false;
    uint32_t isExporterRemoteCalled = 0;

    bool queryVertexListResult = true;
    uint32_t queryVertexListCalled = 0;
    std::vector<FabricVertexInfo> vertexList;

    bool queryEdgeListResult = true;
    uint32_t queryEdgeListCalled = 0;
    std::vector<FabricEdgeInfo> edgeList;

    bool queryEdgePropsResult = true;
    uint32_t queryEdgePropsCalled = 0;
    std::vector<FabricEdgeInfo> propsList;
    size_t propsCallIdx = 0;
};

} // namespace NEO
