/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/os_interface/fabric_info.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace NEO {

class Drm;

class DrmFabric {
  public:
    virtual ~DrmFabric() = default;

    virtual bool isAvailable() const = 0;

    virtual int exportHandle(int32_t dmabufFd, uint32_t boHandle, void *reservedHandleData) = 0;
    virtual int handleToFd(const void *reservedHandleData, int32_t &dmabufFd) = 0;
    virtual int handleClose(const void *reservedHandleData) = 0;
    virtual bool isRemoteReadAllowed(const void *reservedHandleData) { return true; }
    virtual bool isExporterRemote(const void *reservedHandleData) { return false; }

    virtual bool queryVertexList(std::vector<FabricVertexInfo> &vertices) { return false; }
    virtual bool queryEdgeList(std::vector<FabricEdgeInfo> &edges) { return false; }
    virtual bool queryEdgeProps(FabricEdgeInfo &edge) { return false; }

    static std::unique_ptr<DrmFabric> create(Drm &drm);
};

class DrmFabricStub : public DrmFabric {
  public:
    bool isAvailable() const override { return false; }
    int exportHandle(int32_t dmabufFd, uint32_t boHandle, void *reservedHandleData) override { return -1; }
    int handleToFd(const void *reservedHandleData, int32_t &dmabufFd) override { return -1; }
    int handleClose(const void *reservedHandleData) override { return -1; }
};

} // namespace NEO
