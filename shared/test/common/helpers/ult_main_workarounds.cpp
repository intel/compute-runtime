/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/utilities/allocation_logger.h"
#include "shared/source/utilities/logger.h"
#include "shared/test/common/helpers/ult_main_helpers.h"

#include <cstdlib>
#include <ctime>
#include <mutex>
#include <sstream>

#if !defined(__linux__)
#include <iomanip>
#include <regex>
#endif

namespace NEO {

void applyUltMainWorkarounds() {
#if !defined(__linux__)
    std::regex dummyRegex{"dummyRegex"};   // these dummy objects are neededed to prevent false-positive
    std::wstringstream dummyWstringstream; // leaks when using instances of std::regex and std::wstringstream in tests
    dummyWstringstream << std::setw(4)     // in Windows Release builds
                       << std::setfill(L'0')
                       << std::hex << 5;
#endif
    {
        std::mutex mtx;
        std::unique_lock<std::mutex> stateLock(mtx);
    }
    {
        std::stringstream ss("1");
        int val;
        ss >> val;
    }

    // initialize rand
    srand(static_cast<unsigned int>(time(nullptr)));

    // Create loggers to prevent false memory leaks
    NEO::fileLoggerInstance();
    NEO::allocationLoggerInstance();
}

} // namespace NEO
