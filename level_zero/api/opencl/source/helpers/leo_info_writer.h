/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/get_info.h"

#include "level_zero/api/opencl/source/helpers/leo_get_info_status_mapper.h"

#include <cstring>
#include <string>

namespace NEO {
namespace LEO {

class InfoWriter {
  public:
    InfoWriter(void *paramValue, size_t paramValueSize, size_t *paramValueSizeRet)
        : paramValue(paramValue), paramValueSize(paramValueSize), paramValueSizeRet(paramValueSizeRet) {}

    cl_int writeBytes(const void *src, size_t srcSize) const {
        const auto getInfoStatus = GetInfo::getInfo(this->paramValue, this->paramValueSize, src, srcSize);
        GetInfo::setParamValueReturnSize(this->paramValueSizeRet, srcSize, getInfoStatus);
        return changeGetInfoStatusToCLResultType(getInfoStatus);
    }

    template <typename DataType>
    cl_int writeValue(const DataType &value) const {
        return this->writeBytes(&value, sizeof(value));
    }

    cl_int writeString(const std::string &value) const {
        return this->writeBytes(value.c_str(), value.length() + 1);
    }

    cl_int writeString(const char *value) const {
        return this->writeBytes(value, strlen(value) + 1);
    }

  private:
    void *paramValue;
    size_t paramValueSize;
    size_t *paramValueSizeRet;
};

} // namespace LEO
} // namespace NEO
