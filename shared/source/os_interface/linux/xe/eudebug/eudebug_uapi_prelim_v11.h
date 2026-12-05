/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#if defined(_XE_DRM_PRELIM_H_) || defined(_XE_DRM_PRELIM_V3_SNAPSHOT_H_) || defined(_XE_DRM_H_)
#error "Another xe uAPI header already included in this translation unit"
#endif

#include "drm.h"

#include <linux/limits.h>
#include <linux/types.h>
#include <sys/ioctl.h>

#ifndef __counted_by
#define __counted_by(m)
#endif

namespace NEO {
namespace EuDebugPrelimV11Uapi {
#include "third_party/uapi-eudebug/prelim-v11/xe_drm_prelim.h"
} // namespace EuDebugPrelimV11Uapi
} // namespace NEO
