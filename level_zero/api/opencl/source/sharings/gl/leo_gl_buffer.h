/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/non_copyable_or_moveable.h"

#include "level_zero/api/opencl/source/sharings/gl/leo_gl_sharing.h"

#include "CL/cl_gl.h"

struct _tagCLGLBufferInfo;

namespace NEO {
class GmmHelper;

namespace LEO {

class Buffer;
class Context;

class GlBuffer : public GlSharing, NEO::NonCopyableAndNonMovableClass {
  public:
    static Buffer *createSharedGlBuffer(Context *context, cl_mem_flags flags, unsigned int bufferId, cl_int *errcodeRet);
    void synchronizeObject(UpdateData &updateData) override;
    void releaseReusedGraphicsAllocation() override;

  protected:
    GlBuffer(GLSharingFunctions *sharingFunctions, unsigned int glObjectId)
        : GlSharing(sharingFunctions, CL_GL_OBJECT_BUFFER, glObjectId) {};
    ~GlBuffer() override;
    void releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) override;

    void resolveGraphicsAllocationChange(osHandle currentSharedHandle, UpdateData *updateData) override;
    void popGraphicsAllocationFromReuse(GraphicsAllocation *graphicsAllocation);

    static Buffer *createBuffer(Context *context, cl_mem_flags flags, GLSharingFunctions *sharingFunctions, unsigned int bufferId, _tagCLGLBufferInfo &bufferInfo, cl_int *errcodeRet);
    static GraphicsAllocation *createGraphicsAllocation(Context *context, unsigned int bufferId, _tagCLGLBufferInfo &bufferInfo);
    static GraphicsAllocation *importGraphicsAllocation(Context &context, const _tagCLGLBufferInfo &bufferInfo);
    static void setGmmFromExternalResource(GraphicsAllocation &graphicsAllocation, GmmHelper &gmmHelper, const void *pGmmResInfo);
};

static_assert(NEO::NonCopyableAndNonMovable<GlBuffer>);

} // namespace LEO
} // namespace NEO
