/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/direct_submission/linux/drm_direct_submission.h"
#include "shared/source/direct_submission/os_agnostic_direct_submission.h"
#include "shared/source/direct_submission/windows/wddm_direct_submission.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/os_interface/os_interface.h"

namespace NEO {
template <typename GfxFamily, typename Dispatcher>
inline std::unique_ptr<DirectSubmissionHw<GfxFamily, Dispatcher>> DirectSubmissionHw<GfxFamily, Dispatcher>::create(const DirectSubmissionInputParams &inputParams) {
    const auto *osInterface = inputParams.rootDeviceEnvironment.osInterface.get();
    if (!osInterface) {
        return std::make_unique<OsAgnosticDirectSubmission<GfxFamily, Dispatcher>>(inputParams);
    }
    if (osInterface->getDriverModel()->getDriverModelType() == DriverModelType::drm) {
        return std::make_unique<DrmDirectSubmission<GfxFamily, Dispatcher>>(inputParams);
    }
    return std::make_unique<WddmDirectSubmission<GfxFamily, Dispatcher>>(inputParams);
}
} // namespace NEO
