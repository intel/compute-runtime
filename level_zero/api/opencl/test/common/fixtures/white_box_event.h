/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/event/leo_event.h"

#include "CL/cl.h"

namespace NEO {
namespace LEO {
namespace ult {

struct WhiteBoxEvent : public Event {
    WhiteBoxEvent(cl_command_type commandType, CommandQueue *commandQueue) : Event(commandType, commandQueue) {}
    explicit WhiteBoxEvent(Context *context) : Event(context) {}
};

} // namespace ult
} // namespace LEO
} // namespace NEO
