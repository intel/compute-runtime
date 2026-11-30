/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/constants.h"
#include "shared/source/os_interface/os_library.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/ult_hw_config.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_os_library.h"
#include "shared/test/common/test_macros/test.h"

#include "opencl/source/api/api.h"
#include "opencl/source/api/leo_forwarding.h"

#include <cstring>

namespace NEO {

static void resetL0Library() {
    leoTeardown();
    leoSetup();
}

namespace {
bool capturedPerformSelfLoad = false;
bool capturedLibraryNameEmpty = true;

OsLibrary *mockCapturingLoad(const OsLibraryCreateProperties &properties) {
    capturedPerformSelfLoad = properties.performSelfLoad;
    capturedLibraryNameEmpty = properties.libraryName.empty();
    return nullptr;
}
} // namespace

TEST(AdditionalExtension, whenCheckIsLEOEnabledWithFlagSetTo1ThenReturnTrue) {
    DebugManagerStateRestore restorer;
    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, mockCapturingLoad};
    resetL0Library();

    debugManager.flags.EnableLEO.set(1);
    EXPECT_TRUE(isLeoForcedOn());
    EXPECT_FALSE(isLeoForcedOff());

    leoTeardown();
}

TEST(AdditionalExtension, whenCheckIsLEOEnabledWithFlagSetTo0ThenReturnFalse) {
    DebugManagerStateRestore restorer;
    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, mockCapturingLoad};
    resetL0Library();

    debugManager.flags.EnableLEO.set(0);
    EXPECT_TRUE(isLeoForcedOff());
    EXPECT_FALSE(isLeoForcedOn());

    leoTeardown();
}

TEST(AdditionalExtension, whenCheckIsLEOEnabledWithDefaultFlagAndNoLibraryThenReturnFalse) {
    DebugManagerStateRestore restorer;
    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, mockCapturingLoad};
    resetL0Library();

    EXPECT_FALSE(isLeoForcedOn());
    EXPECT_FALSE(hasLeoPlatforms());

    leoTeardown();
}

static cl_int CL_API_CALL mockClGetPlatformIDs(cl_uint numEntries, cl_platform_id *platforms, cl_uint *numPlatforms) {
    if (numPlatforms) {
        *numPlatforms = 42u;
    }
    return CL_SUCCESS;
}

static cl_int CL_API_CALL mockClGetPlatformIDsNoPlatforms(cl_uint numEntries, cl_platform_id *platforms, cl_uint *numPlatforms) {
    if (numPlatforms) {
        *numPlatforms = 0u;
    }
    return CL_SUCCESS;
}

static cl_int CL_API_CALL mockClGetPlatformInfo(cl_platform_id platform, cl_platform_info paramName,
                                                size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet) {
    return CL_SUCCESS;
}

static void *CL_API_CALL mockClGetExtensionFunctionAddress(const char *funcName) {
    if (0 == strcmp(funcName, "clIcdGetPlatformIDsKHR")) {
        return reinterpret_cast<void *>(mockClGetPlatformIDs);
    }
    return reinterpret_cast<void *>(0x123);
}

static void *CL_API_CALL mockClGetExtensionFunctionAddressIcdOnly(const char *funcName) {
    if (0 == strcmp(funcName, "clIcdGetPlatformIDsKHR")) {
        return reinterpret_cast<void *>(mockClGetPlatformIDs);
    }
    return nullptr;
}

static void *CL_API_CALL mockClGetExtensionFunctionAddressNoPlatforms(const char *funcName) {
    if (0 == strcmp(funcName, "clIcdGetPlatformIDsKHR")) {
        return reinterpret_cast<void *>(mockClGetPlatformIDsNoPlatforms);
    }
    return nullptr;
}

static bool leoClHostMemAllocINTELCalled = false;

static void *CL_API_CALL mockLeoClHostMemAllocINTEL(cl_context context, const cl_mem_properties_intel *properties, size_t size, cl_uint alignment, cl_int *errcodeRet) {
    leoClHostMemAllocINTELCalled = true;
    return nullptr;
}

static void *CL_API_CALL mockClGetExtensionFunctionAddressWithHostMemAlloc(const char *funcName) {
    if (0 == strcmp(funcName, "clIcdGetPlatformIDsKHR")) {
        return reinterpret_cast<void *>(mockClGetPlatformIDs);
    }
    if (0 == strcmp(funcName, "clHostMemAllocINTEL")) {
        return reinterpret_cast<void *>(mockLeoClHostMemAllocINTEL);
    }
    return nullptr;
}

static cl_int CL_API_CALL mockClEnqueueMarkerWithSyncObjectINTEL(cl_command_queue commandQueue, cl_event *event, cl_context *context) {
    return CL_SUCCESS;
}

static cl_int CL_API_CALL mockClGetCLObjectInfoINTEL(cl_mem memObj, void *pResourceInfo) {
    return CL_SUCCESS;
}

static cl_int CL_API_CALL mockClGetCLEventInfoINTEL(cl_event event, void **pSyncInfoHandleRet, cl_context *pClContextRet) {
    return CL_SUCCESS;
}

static cl_int CL_API_CALL mockClReleaseGlSharedEventINTEL(cl_event event) {
    return CL_SUCCESS;
}

struct L0LibraryLoadTest : public ::testing::Test {
    void SetUp() override {
        resetL0Library();
    }
    void TearDown() override {
        leoTeardown();
    }
    DebugManagerStateRestore restorer;
};

TEST_F(L0LibraryLoadTest, givenEnableLEOWhenLoadingLibraryFailsThenForwardFunctionsReturnDefaults) {
    debugManager.flags.EnableLEO.set(1);

    auto savedLoadFunc = OsLibrary::loadFunc;
    OsLibrary::loadFunc = [](const OsLibraryCreateProperties &properties) -> OsLibrary * {
        return nullptr;
    };

    EXPECT_TRUE(isLeoForcedOn());
    EXPECT_FALSE(ensureLeoLibraryLoaded());

    cl_uint numPlatforms = 1u;
    auto retVal = forwardClGetPlatformIDs(0, nullptr, &numPlatforms);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(0u, numPlatforms);

    retVal = forwardClGetPlatformInfo(nullptr, 0, 0, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_PLATFORM, retVal);

    retVal = forwardClEnqueueMarkerWithSyncObjectINTEL(nullptr, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);

    retVal = forwardClGetCLObjectInfoINTEL(nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);

    retVal = forwardClGetCLEventInfoINTEL(nullptr, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);

    retVal = forwardClReleaseGlSharedEventINTEL(nullptr);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);

    OsLibrary::loadFunc = savedLoadFunc;
}

TEST_F(L0LibraryLoadTest, givenEnableLEOWhenLoadingLibrarySucceedsThenForwardFunctionsResolveAndForwardCalls) {
    debugManager.flags.EnableLEO.set(1);
    VariableBackup<bool> selfLoadBackup{&ultHwConfig.leoForwardingSelfLoad, false};

    auto mockLibrary = new MockOsLibraryCustom(nullptr, true);
    mockLibrary->procMap["clGetPlatformInfo"] = reinterpret_cast<void *>(mockClGetPlatformInfo);
    mockLibrary->procMap["clGetExtensionFunctionAddress"] = reinterpret_cast<void *>(mockClGetExtensionFunctionAddress);
    mockLibrary->procMap["clEnqueueMarkerWithSyncObjectINTEL"] = reinterpret_cast<void *>(mockClEnqueueMarkerWithSyncObjectINTEL);
    mockLibrary->procMap["clGetCLObjectInfoINTEL"] = reinterpret_cast<void *>(mockClGetCLObjectInfoINTEL);
    mockLibrary->procMap["clGetCLEventInfoINTEL"] = reinterpret_cast<void *>(mockClGetCLEventInfoINTEL);
    mockLibrary->procMap["clReleaseGlSharedEventINTEL"] = reinterpret_cast<void *>(mockClReleaseGlSharedEventINTEL);

    auto savedLoadFunc = OsLibrary::loadFunc;
    MockOsLibrary::loadLibraryNewObject = mockLibrary;
    OsLibrary::loadFunc = MockOsLibrary::load;

    EXPECT_TRUE(isLeoForcedOn());
    EXPECT_TRUE(ensureLeoLibraryLoaded());

    cl_uint numPlatforms = 0u;
    auto retVal = forwardClGetPlatformIDs(0, nullptr, &numPlatforms);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(42u, numPlatforms);

    retVal = forwardClGetPlatformInfo(nullptr, 0, 0, nullptr, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    retVal = forwardClEnqueueMarkerWithSyncObjectINTEL(nullptr, nullptr, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    retVal = forwardClGetCLObjectInfoINTEL(nullptr, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    retVal = forwardClGetCLEventInfoINTEL(nullptr, nullptr, nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    retVal = forwardClReleaseGlSharedEventINTEL(nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    OsLibrary::loadFunc = savedLoadFunc;
}

TEST_F(L0LibraryLoadTest, givenEnableLEOAndLoadedLibraryWhenExtensionFunctionGetsForeignObjectThenCallIsNotForwarded) {
    debugManager.flags.EnableLEO.set(1);
    VariableBackup<bool> selfLoadBackup{&ultHwConfig.leoForwardingSelfLoad, false};
    VariableBackup<bool> calledBackup{&leoClHostMemAllocINTELCalled, false};

    auto mockLibrary = new MockOsLibraryCustom(nullptr, true);
    mockLibrary->procMap["clGetExtensionFunctionAddress"] = reinterpret_cast<void *>(mockClGetExtensionFunctionAddressWithHostMemAlloc);

    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, MockOsLibrary::load};
    MockOsLibrary::loadLibraryNewObject = mockLibrary;

    ASSERT_TRUE(ensureLeoLibraryLoaded());
    ASSERT_TRUE(hasLeoPlatforms());

    uint64_t foreignContextStorage[64] = {};
    auto foreignContext = reinterpret_cast<cl_context>(foreignContextStorage);
    cl_int retVal = CL_SUCCESS;
    EXPECT_EQ(nullptr, clHostMemAllocINTEL(foreignContext, nullptr, MemoryConstants::pageSize, 0, &retVal));
    EXPECT_EQ(CL_INVALID_CONTEXT, retVal);
    EXPECT_FALSE(leoClHostMemAllocINTELCalled);
}

TEST_F(L0LibraryLoadTest, givenEnableLEOAndLoadedLibraryWhenGettingExtensionFunctionAddressThenNativeFunctionIsReturned) {
    debugManager.flags.EnableLEO.set(1);
    VariableBackup<bool> selfLoadBackup{&ultHwConfig.leoForwardingSelfLoad, false};

    auto mockLibrary = new MockOsLibraryCustom(nullptr, true);
    mockLibrary->procMap["clGetExtensionFunctionAddress"] = reinterpret_cast<void *>(mockClGetExtensionFunctionAddress);

    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, MockOsLibrary::load};
    MockOsLibrary::loadLibraryNewObject = mockLibrary;

    ASSERT_TRUE(ensureLeoLibraryLoaded());

    EXPECT_EQ(reinterpret_cast<void *>(clHostMemAllocINTEL), clGetExtensionFunctionAddress("clHostMemAllocINTEL"));
}

TEST_F(L0LibraryLoadTest, givenEnableLEOWhenLibraryLoadedButNotAllSymbolsResolvedThenUnresolvedForwardsReturnDefaults) {
    debugManager.flags.EnableLEO.set(1);
    VariableBackup<bool> selfLoadBackup{&ultHwConfig.leoForwardingSelfLoad, false};

    auto mockLibrary = new MockOsLibraryCustom(nullptr, true);
    mockLibrary->procMap["clGetExtensionFunctionAddress"] = reinterpret_cast<void *>(mockClGetExtensionFunctionAddressIcdOnly);

    auto savedLoadFunc = OsLibrary::loadFunc;
    MockOsLibrary::loadLibraryNewObject = mockLibrary;
    OsLibrary::loadFunc = MockOsLibrary::load;

    EXPECT_TRUE(isLeoForcedOn());
    EXPECT_TRUE(ensureLeoLibraryLoaded());

    cl_uint numPlatforms = 0u;
    auto retVal = forwardClGetPlatformIDs(0, nullptr, &numPlatforms);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(42u, numPlatforms);

    retVal = forwardClGetPlatformInfo(nullptr, 0, 0, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_PLATFORM, retVal);

    retVal = forwardClEnqueueMarkerWithSyncObjectINTEL(nullptr, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);

    retVal = forwardClGetCLObjectInfoINTEL(nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);

    retVal = forwardClGetCLEventInfoINTEL(nullptr, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);

    retVal = forwardClReleaseGlSharedEventINTEL(nullptr);
    EXPECT_EQ(CL_INVALID_OPERATION, retVal);

    OsLibrary::loadFunc = savedLoadFunc;
}

TEST_F(L0LibraryLoadTest, givenDefaultFlagWhenForwardingNotYetActivatedThenIsLEOEnabledReturnsFalseAndLibraryNotLoaded) {
    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, mockCapturingLoad};

    EXPECT_FALSE(hasLeoPlatforms());
    EXPECT_EQ(nullptr, l0ForwardingState->library.get());
}

TEST_F(L0LibraryLoadTest, givenDefaultFlagWhenGettingLeoPlatformsThenLibraryIsLoadedOnDemandAndHandlesAreReturned) {
    VariableBackup<bool> selfLoadBackup{&ultHwConfig.leoForwardingSelfLoad, false};
    auto mockLibrary = new MockOsLibraryCustom(nullptr, true);
    mockLibrary->procMap["clGetExtensionFunctionAddress"] = reinterpret_cast<void *>(mockClGetExtensionFunctionAddressIcdOnly);

    auto savedLoadFunc = OsLibrary::loadFunc;
    MockOsLibrary::loadLibraryNewObject = mockLibrary;
    OsLibrary::loadFunc = MockOsLibrary::load;

    EXPECT_EQ(nullptr, l0ForwardingState->library.get());

    auto leoPlatforms = getLeoPlatforms();

    EXPECT_NE(nullptr, l0ForwardingState->library.get());
    EXPECT_EQ(42u, leoPlatforms.size());

    OsLibrary::loadFunc = savedLoadFunc;
}

TEST_F(L0LibraryLoadTest, givenFlagZeroThenLeoIsForcedOffAndNoPlatformsAreReported) {
    debugManager.flags.EnableLEO.set(0);
    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, mockCapturingLoad};

    EXPECT_TRUE(isLeoForcedOff());
    EXPECT_FALSE(isLeoForcedOn());
    EXPECT_FALSE(hasLeoPlatforms());
}

TEST_F(L0LibraryLoadTest, givenLoadedLibraryWhenLeoIsResetThenLibraryIsUnloadedAgain) {
    auto mockLibrary = new MockOsLibraryCustom(nullptr, true);
    mockLibrary->procMap["clGetExtensionFunctionAddress"] = reinterpret_cast<void *>(mockClGetExtensionFunctionAddressIcdOnly);

    auto savedLoadFunc = OsLibrary::loadFunc;
    MockOsLibrary::loadLibraryNewObject = mockLibrary;
    OsLibrary::loadFunc = MockOsLibrary::load;

    EXPECT_TRUE(ensureLeoLibraryLoaded());

    resetL0Library();
    OsLibrary::loadFunc = [](const OsLibraryCreateProperties &properties) -> OsLibrary * { return nullptr; };
    EXPECT_FALSE(ensureLeoLibraryLoaded());

    OsLibrary::loadFunc = savedLoadFunc;
}

TEST_F(L0LibraryLoadTest, givenDefaultFlagWhenLibraryLoadFailsThenIsLEOEnabledReturnsFalse) {
    auto savedLoadFunc = OsLibrary::loadFunc;
    OsLibrary::loadFunc = [](const OsLibraryCreateProperties &properties) -> OsLibrary * {
        return nullptr;
    };

    EXPECT_FALSE(ensureLeoLibraryLoaded());

    OsLibrary::loadFunc = savedLoadFunc;
}

TEST_F(L0LibraryLoadTest, givenFlag1WhenLibraryReturnsNoPlatformsThenIsLEOEnabledStillReturnsTrueAndLibraryIsNotUnloaded) {
    debugManager.flags.EnableLEO.set(1);
    VariableBackup<bool> selfLoadBackup{&ultHwConfig.leoForwardingSelfLoad, false};

    auto mockLibrary = new MockOsLibraryCustom(nullptr, true);
    mockLibrary->procMap["clGetExtensionFunctionAddress"] = reinterpret_cast<void *>(mockClGetExtensionFunctionAddressNoPlatforms);

    auto savedLoadFunc = OsLibrary::loadFunc;
    MockOsLibrary::loadLibraryNewObject = mockLibrary;
    OsLibrary::loadFunc = MockOsLibrary::load;

    EXPECT_TRUE(isLeoForcedOn());
    EXPECT_TRUE(ensureLeoLibraryLoaded());
    EXPECT_NE(nullptr, l0ForwardingState->library.get());

    cl_uint numPlatforms = 5u;
    EXPECT_EQ(CL_SUCCESS, forwardClGetPlatformIDs(0, nullptr, &numPlatforms));
    EXPECT_EQ(0u, numPlatforms);

    OsLibrary::loadFunc = savedLoadFunc;
}

TEST_F(L0LibraryLoadTest, givenLeoForwardingSelfLoadEnabledWhenLoadingLibraryThenSelfLoadIsRequestedAndRealLibraryIsNotSearched) {
    debugManager.flags.EnableLEO.set(1);
    VariableBackup<bool> selfLoadBackup{&ultHwConfig.leoForwardingSelfLoad, true};
    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, mockCapturingLoad};
    capturedPerformSelfLoad = false;

    EXPECT_TRUE(isLeoForcedOn());
    ensureLeoLibraryLoaded();
    EXPECT_TRUE(capturedPerformSelfLoad);
}

TEST_F(L0LibraryLoadTest, givenLeoForwardingSelfLoadDisabledWhenLoadingLibraryThenRealLibraryIsRequested) {
    debugManager.flags.EnableLEO.set(1);
    VariableBackup<bool> selfLoadBackup{&ultHwConfig.leoForwardingSelfLoad, false};
    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, mockCapturingLoad};
    capturedPerformSelfLoad = true;
    capturedLibraryNameEmpty = true;

    EXPECT_TRUE(isLeoForcedOn());
    ensureLeoLibraryLoaded();
    EXPECT_FALSE(capturedPerformSelfLoad);
    EXPECT_FALSE(capturedLibraryNameEmpty);
}

TEST_F(L0LibraryLoadTest, givenSelfLoadWhenLibraryIsLoadedThenForwardFunctionsAreNotResolvedAndLeoDoesNotForwardToItself) {
    debugManager.flags.EnableLEO.set(1);
    VariableBackup<bool> selfLoadBackup{&ultHwConfig.leoForwardingSelfLoad, true};

    auto mockLibrary = new MockOsLibraryCustom(nullptr, true);
    mockLibrary->procMap["clGetExtensionFunctionAddress"] = reinterpret_cast<void *>(mockClGetExtensionFunctionAddressIcdOnly);
    mockLibrary->procMap["clGetPlatformInfo"] = reinterpret_cast<void *>(mockClGetPlatformInfo);

    auto savedLoadFunc = OsLibrary::loadFunc;
    MockOsLibrary::loadLibraryNewObject = mockLibrary;
    OsLibrary::loadFunc = MockOsLibrary::load;

    EXPECT_TRUE(isLeoForcedOn());
    EXPECT_TRUE(ensureLeoLibraryLoaded());
    EXPECT_EQ(nullptr, l0ForwardingState->clGetPlatformIDsFunc);

    cl_uint numPlatforms = 5u;
    auto retVal = forwardClGetPlatformIDs(0, nullptr, &numPlatforms);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(0u, numPlatforms);

    OsLibrary::loadFunc = savedLoadFunc;
}

TEST(AdditionalExtension, givenNoLeoForwardingStateWhenEnsuringLibraryIsLoadedThenReturnFalse) {
    leoTeardown();
    EXPECT_EQ(nullptr, l0ForwardingState);
    EXPECT_FALSE(ensureLeoLibraryLoaded());
}

} // namespace NEO
