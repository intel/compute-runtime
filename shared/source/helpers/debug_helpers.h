/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#ifndef NEO_DISABLE_SOURCE_FILE_PATHS
#define NEO_SOURCE_FILE_PATH __FILE__
#define NEO_FUNCTION_NAME __func__
#else
#define NEO_SOURCE_FILE_PATH ""
#define NEO_FUNCTION_NAME ""
#endif

#define UNRECOVERABLE_IF(expression)                             \
    if (expression) [[unlikely]] {                               \
        NEO::abortUnrecoverable(__LINE__, NEO_SOURCE_FILE_PATH); \
    }

#define UNREACHABLE(...) std::abort()

#if defined(MOCKABLE) || defined(_DEBUG)
#define OPTIONAL_UNRECOVERABLE_IF(expression) UNRECOVERABLE_IF(expression)
#else
#define OPTIONAL_UNRECOVERABLE_IF(expression) (void)0
#endif

#ifndef DEBUG_BREAK_IF
#ifdef _DEBUG
#define DEBUG_BREAK_IF(expression)           \
                                             \
    if (expression) [[unlikely]] {           \
        NEO::debugBreak(__LINE__, __FILE__); \
    }
#else
#define DEBUG_BREAK_IF(expression) (void)0
#endif // _DEBUG
#endif // !DEBUG_BREAK_IF

#ifndef FORCE_NOINLINE
#if defined(_MSC_VER)
#define FORCE_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define FORCE_NOINLINE __attribute__((noinline))
#else
#define FORCE_NOINLINE
#endif
#endif

#ifndef COLD_SECTION
#if defined(__GNUC__) || defined(__clang__)
#define COLD_SECTION FORCE_NOINLINE __attribute__((cold))
#else
#define COLD_SECTION FORCE_NOINLINE
#endif
#endif

#ifndef HOT_SECTION
#if defined(__GNUC__) || defined(__clang__)
#define HOT_SECTION __attribute__((hot))
#else
#define HOT_SECTION
#endif
#endif

namespace NEO {
COLD_SECTION void debugBreak(int line, const char *file);
[[noreturn]] COLD_SECTION void abortUnrecoverable(int line, const char *file);
} // namespace NEO
