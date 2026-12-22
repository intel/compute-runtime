/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <vector>

namespace NEO {
inline const std::vector<unsigned short> pvcXlDeviceIds{0x0BD0};
inline const std::vector<unsigned short> pvcXtFourHbmStacksPerTileDeviceIds{0x0BD5, 0x0BD6, 0x0B69};
inline const std::vector<unsigned short> pvcXtThreeHbmStacksPerTileDeviceIds{0x0BD7, 0x0BD8, 0x0BD9, 0x0BDA, 0x0BDB, 0x0B6E};
inline const std::vector<unsigned short> pvcXtDeviceIds = [] {
    auto deviceIds = pvcXtFourHbmStacksPerTileDeviceIds;
    deviceIds.insert(deviceIds.end(), pvcXtThreeHbmStacksPerTileDeviceIds.begin(), pvcXtThreeHbmStacksPerTileDeviceIds.end());
    return deviceIds;
}();
inline const std::vector<unsigned short> pvcXtVgDeviceIds{0x0BD4};
} // namespace NEO
