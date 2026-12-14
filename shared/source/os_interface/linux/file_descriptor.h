/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/os_interface/linux/sys_calls.h"

#include <utility>

namespace NEO {

class FileDescriptor : NonCopyableAndNonMovableClass {
  public:
    FileDescriptor(const char *file, int flags) : handle(SysCalls::open(file, flags)) {}
    explicit FileDescriptor(int fd) : handle(fd) {}

    ~FileDescriptor() {
        if (handle >= 0) {
            [[maybe_unused]] auto retVal = SysCalls::close(handle);
            DEBUG_BREAK_IF(retVal != 0);
        }
    }
    operator int() const {
        return handle;
    }

    int release() {
        return std::exchange(handle, -1);
    }

  protected:
    int handle;
};

static_assert(NEO::NonCopyableAndNonMovable<FileDescriptor>);

} // namespace NEO
