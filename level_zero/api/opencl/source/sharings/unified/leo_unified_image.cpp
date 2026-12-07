/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sharings/unified/leo_unified_image.h"

#include "shared/source/helpers/get_info.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/mem_obj/leo_image.h"
#include "level_zero/core/source/context/context.h"

namespace NEO {
namespace LEO {

Image *UnifiedImage::createSharedUnifiedImage(Context *context, cl_mem_flags flags, const UnifiedSharingMemoryDescription &description,
                                              const cl_image_format *imageFormat, const cl_image_desc *imageDesc, cl_int *errcodeRet) {
    auto handleImport = createExternalMemoryImportDesc(description);

    ze_image_desc_t l0imageDesc{ZE_STRUCTURE_TYPE_IMAGE_DESC};

    l0imageDesc.miplevels = imageDesc->num_mip_levels;
    l0imageDesc.width = static_cast<uint32_t>(imageDesc->image_width);
    l0imageDesc.height = static_cast<uint32_t>(imageDesc->image_height ? imageDesc->image_height : 1u);
    l0imageDesc.depth = static_cast<uint32_t>(imageDesc->image_depth ? imageDesc->image_depth : 1u);
    l0imageDesc.arraylevels = static_cast<uint32_t>(imageDesc->image_array_size);
    l0imageDesc.pNext = &handleImport;

    l0imageDesc.type = Image::clToL0ImageType(imageDesc->image_type);
    Image::clToL0ImageFormat(l0imageDesc.format, imageFormat->image_channel_order, imageFormat->image_channel_data_type);

    ze_srgb_ext_desc_t srgbExtDesc{ZE_STRUCTURE_TYPE_SRGB_EXT_DESC, l0imageDesc.pNext, Image::isSRGB(imageFormat->image_channel_order)};
    l0imageDesc.pNext = &srgbExtDesc;

    ErrorCodeHelper err(errcodeRet, CL_SUCCESS);
    ze_image_handle_t imageHandle{};
    ze_result_t ret = zeImageCreate(context->getL0ContextHandle(),
                                    context->getL0Object()->getDevices().begin()->second,
                                    &l0imageDesc,
                                    &imageHandle);

    if (ret != ZE_RESULT_SUCCESS) {
        err.set(CL_INVALID_MEM_OBJECT);
        return nullptr;
    }

    auto image = createSharedImageObject(context, flags, imageHandle, nullptr, *imageFormat);

    image->setSharingHandler(new UnifiedImage(description.type));

    return image;
}

} // namespace LEO
} // namespace NEO
