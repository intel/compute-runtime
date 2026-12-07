/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/extensions/public/cl_gl_private_intel.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_sharing.h"
#include <level_zero/ze_api.h>

#include "CL/cl_gl.h"

namespace NEO {
namespace LEO {

class Context;
class Image;
class GlTexture : public GlSharing {
  public:
    static Image *createSharedGlTexture(Context *context, cl_mem_flags flags, cl_GLenum target, cl_GLint miplevel, cl_GLuint texture,
                                        cl_int *errcodeRet);
    void synchronizeObject(UpdateData &updateData) override;
    cl_int getGlTextureInfo(cl_gl_texture_info paramName, size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet) const;

    static bool setClImageFormat(int glFormat, cl_image_format &clImgFormat);
    static cl_mem_object_type getClMemObjectType(cl_GLenum glType);
    static cl_gl_object_type getClGlObjectType(cl_GLenum glType);
    static cl_GLenum getBaseTargetType(cl_GLenum target);

  protected:
    GlTexture(GLSharingFunctions *sharingFunctions, unsigned int glObjectType, unsigned int glObjectId, CL_GL_RESOURCE_INFO texInfo,
              cl_GLenum target, cl_GLint miplevel)
        : GlSharing(sharingFunctions, glObjectType, glObjectId), target(target), miplevel(miplevel), textureInfo(texInfo) {};

    static Image *createImage(Context *context, cl_mem_flags flags, ze_image_desc_t imageDesc, cl_image_format imageFormat, ze_result_t &result);

    void releaseResource(MemObj *memObject, uint32_t rootDeviceIndex) override;

    cl_GLenum target;
    cl_GLint miplevel;
    CL_GL_RESOURCE_INFO textureInfo;
};

} // namespace LEO
} // namespace NEO
