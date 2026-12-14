/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/os_interface/os_library.h"

#include "level_zero/api/opencl/source/sharings/leo_sharing.h"

#include "CL/cl.h"
#include "CL/cl_gl.h"
#include "leo_gl_types.h"

#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

struct _tagCLGLSyncInfo;
using CL_GL_SYNC_INFO = struct _tagCLGLSyncInfo;
using PCL_GL_SYNC_INFO = CL_GL_SYNC_INFO *;

namespace NEO {
class DriverModel;
class GraphicsAllocation;
class OSInterface;
class OsContext;
} // namespace NEO

namespace NEO {
namespace LEO {

using OSInterface = NEO::OSInterface;
using OsContext = NEO::OsContext;

using PFNglGetString = const GLubyte *(APIENTRY *)(GLenum name);
using PFNglGetStringi = const GLubyte *(APIENTRY *)(GLenum name, GLuint index);
using PFNglGetIntegerv = void(APIENTRY *)(GLenum pname, GLint *params);

class GLSharingFunctions : public SharingFunctions {
  public:
    static const uint32_t sharingId;

    static cl_int getSupportedFormats(cl_mem_flags flags,
                                      cl_mem_object_type imageType,
                                      size_t numEntries,
                                      cl_GLenum *formats,
                                      uint32_t *numImageFormats);

    static std::unique_ptr<GLSharingFunctions> create();
    virtual bool isHandleCompatible(const NEO::DriverModel &driverModel, uint32_t handle) const { return true; }
    virtual bool isGlHdcHandleMissing(uint32_t handle) const { return false; }
    virtual void initGLFunctions() = 0;
    bool isOpenGlSharingSupported() const;

    std::mutex mutex;
    std::vector<std::pair<unsigned int, GraphicsAllocation *>> graphicsAllocationsForGlBufferReuse;

  protected:
    bool isOpenGlExtensionSupported(const unsigned char *pExtensionString) const;

    PFNglGetString glGetString = nullptr;
    PFNglGetStringi glGetStringi = nullptr;
    PFNglGetIntegerv glGetIntegerv = nullptr;
};

class GlSharing : public SharingHandler {
  public:
    GlSharing(GLSharingFunctions *sharingFunctions, unsigned int glObjectType, unsigned int glObjectId)
        : sharingFunctions(sharingFunctions), clGlObjectType(glObjectType), clGlObjectId(glObjectId) {};
    void getGlObjectInfo(unsigned int *pClGlObjectType, unsigned int *pClGlObjectId) const {
        if (pClGlObjectType) {
            *pClGlObjectType = this->clGlObjectType;
        }
        if (pClGlObjectId) {
            *pClGlObjectId = this->clGlObjectId;
        }
    }
    static const std::unordered_map<GLenum, const cl_image_format> glToCLFormats;

  protected:
    int synchronizeHandler(UpdateData &updateData) override;
    GLSharingFunctions *sharingFunctions = nullptr;
    unsigned int clGlObjectType = 0u;
    unsigned int clGlObjectId = 0u;
};

} // namespace LEO
} // namespace NEO
