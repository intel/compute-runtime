/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include <cstdint>
#include <string>

namespace aub_stream {

struct TbxConnectionOptions {
    std::string host;
    uint16_t port{};
    bool frontdoor{};
};

class TbxConnection {
  public:
    virtual ~TbxConnection() = default;
    TbxConnection() = default;
    TbxConnection(const TbxConnection &) = delete;
    TbxConnection &operator=(const TbxConnection &) = delete;
    TbxConnection(TbxConnection &&) = delete;
    TbxConnection &operator=(TbxConnection &&) = delete;

    static TbxConnection *create(const TbxConnectionOptions &options);

    virtual bool readMMIO(uint32_t offset, uint32_t &value) = 0;
};

} // namespace aub_stream
