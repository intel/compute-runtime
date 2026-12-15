/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "CL/cl.h"

namespace NEO {
namespace LEO {

class Context;
class Event;

cl_int memFree(Context &context, void *ptr, bool blocking);
cl_int setEventCallback(Event &event, cl_int commandExecCallbackType, void(CL_CALLBACK *funcNotify)(cl_event, cl_int, void *), void *userData);

} // namespace LEO
} // namespace NEO
