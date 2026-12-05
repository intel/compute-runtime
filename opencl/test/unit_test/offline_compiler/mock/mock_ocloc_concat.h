/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/offline_compiler/source/ocloc_concat.h"
#include "shared/source/device_binary_format/ar/ar_decoder.h"

#include <span>

namespace NEO {
class MockOclocConcat : public OclocConcat {
  public:
    MockOclocConcat(OclocArgHelper *argHelper) : OclocConcat(argHelper) {};

    using OclocConcat::checkIfFatBinariesExist;
    using OclocConcat::fatBinaryName;
    using OclocConcat::fileNamesToConcat;
    using OclocConcat::parseArguments;

    Ar::Ar decodeAr(std::span<const uint8_t> arFile, std::string &outErrors, std::string &outWarnings) override {
        if (shouldFailDecodingAr) {
            outErrors.append(decodeArErrorMessage.str());
            return {};
        }
        return OclocConcat::decodeAr(arFile, outErrors, outWarnings);
    }

    bool shouldFailDecodingAr = false;
    static constexpr ConstStringRef decodeArErrorMessage = "Error while decoding AR file\n";
};

} // namespace NEO
