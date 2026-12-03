<!---

Copyright (C) 2026 Intel Corporation

SPDX-License-Identifier: MIT

-->

# Image Allocation Device Extension

* [Overview](#Overview)
* [Definitions](#Definitions)
* [Known Issues and Limitations](#Known-Issues-and-Limitations)

# Overview

An application that receives an image handle from another component, for example from an OpenCL image through `CL_IMAGE_L0_HANDLE_INTEL`, does not know the device that the image was created on.
This extension allows users to query the device handle of an image with `zeImageGetAllocPropertiesExt`.

# Definitions

## Interfaces

```cpp
#ifndef ZE_INTEL_IMAGE_ALLOCATION_DEVICE_EXP_NAME
/// @brief Image allocation device query extension name
#define ZE_INTEL_IMAGE_ALLOCATION_DEVICE_EXP_NAME "ZE_intel_experimental_image_allocation_device"
#endif // ZE_INTEL_IMAGE_ALLOCATION_DEVICE_EXP_NAME

#define ZE_INTEL_STRUCTURE_TYPE_IMAGE_ALLOCATION_DEVICE_EXP_PROPERTIES static_cast<ze_structure_type_ext_t>(0x00030047)

typedef struct _ze_intel_image_allocation_device_exp_properties_t {
    ze_structure_type_ext_t stype; ///< [in] type of this structure
    void *pNext;                   ///< [in,out][optional] must be null or a pointer to an extension-specific
                                   ///< structure (i.e. contains stype and pNext).
    ze_device_handle_t hDevice;    ///< [out] device handle of the image
} ze_intel_image_allocation_device_exp_properties_t;
```

`hDevice` is the device handle that was passed to `zeImageCreate`, or to `zeImageViewCreateExt` for an image view.
When the image was created on a sub-device, the sub-device handle is returned.

## Programming example

```cpp
    ze_intel_image_allocation_device_exp_properties_t deviceProps = {ZE_INTEL_STRUCTURE_TYPE_IMAGE_ALLOCATION_DEVICE_EXP_PROPERTIES};
    ze_image_allocation_ext_properties_t allocProps = {ZE_STRUCTURE_TYPE_IMAGE_ALLOCATION_EXT_PROPERTIES};
    allocProps.pNext = &deviceProps;

    SUCCESS_OR_TERMINATE(zeImageGetAllocPropertiesExt(context, image, &allocProps));

    ze_device_handle_t imageDevice = deviceProps.hDevice;
```

# Known Issues and Limitations

None.
