/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#ifdef ENABLE_DYNAMIC_MEMORY_TRACKING

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cinttypes>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cxxabi.h>
#include <dlfcn.h>
#include <exception>
#include <execinfo.h>
#include <iostream>
#include <new>
#include <unistd.h>

const bool enableBacktrace = true;
constexpr u_int32_t backtraceBufferSize = 256;

void collectBacktrace() {
    void *addresses[backtraceBufferSize];
    char **functions;
    auto pointersCount = backtrace(addresses, backtraceBufferSize);
    functions = backtrace_symbols(addresses, pointersCount);

    printf("\n backtrace collected -- START --\n");

    for (int symbolId = 0; symbolId < pointersCount; symbolId++) {
        Dl_info info{};
        char *realname = nullptr;
        if (dladdr(addresses[symbolId], &info) != 0 && info.dli_sname != nullptr) {
            int status = 0;
            realname = abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status);
        }
        if (realname) {
            printf("%s %s\n", info.dli_fname, realname);
        } else if (functions != nullptr) {
            printf("%s\n", functions[symbolId]);
        } else {
            printf("%p\n", addresses[symbolId]);
        }
        free(realname);
    }

    printf(" backtrace collected -- END --");

    free(functions);
}

static void *allocateNoThrow(size_t size) noexcept {
    if (enableBacktrace) {
        collectBacktrace();
    }

    return malloc(std::max<size_t>(size, 1u));
}

static void *allocateOrThrow(size_t size) {
    auto ptr = allocateNoThrow(size);
    if (ptr == nullptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

void *operator new(size_t size) {
    return allocateOrThrow(size);
}

void *operator new(size_t size, const std::nothrow_t &) noexcept {
    return allocateNoThrow(size);
}

void *operator new[](size_t size) {
    return allocateOrThrow(size);
}

void *operator new[](size_t size, const std::nothrow_t &) noexcept {
    return allocateNoThrow(size);
}

void operator delete(void *p) noexcept {
    free(p);
}

void operator delete[](void *p) noexcept {
    free(p);
}
void operator delete(void *p, size_t size) noexcept {
    free(p);
}

void operator delete[](void *p, size_t size) noexcept {
    free(p);
}

#endif
