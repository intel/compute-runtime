/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/helpers/leo_properties_helper.h"

#include "CL/cl.h"

namespace NEO {
namespace LEO {
namespace ult {

TEST(MapInfoTests, givenDefaultConstructionWhenCreateMapInfoThenAllFieldsAreZero) {
    MapInfo info;
    EXPECT_EQ(nullptr, info.ptr);
    EXPECT_EQ(0u, info.ptrLength);
    EXPECT_FALSE(info.readOnly);
}

TEST(MapInfoTests, givenParameterizedConstructionWhenCreateMapInfoThenFieldsAreSet) {
    void *ptr = reinterpret_cast<void *>(0x1000);
    MemObjSizeArray size = {8, 4, 2};
    MemObjOffsetArray offset = {1, 2, 3};
    MapInfo info(ptr, 64, size, offset);
    EXPECT_EQ(ptr, info.ptr);
    EXPECT_EQ(64u, info.ptrLength);
    EXPECT_EQ(size, info.size);
    EXPECT_EQ(offset, info.offset);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
