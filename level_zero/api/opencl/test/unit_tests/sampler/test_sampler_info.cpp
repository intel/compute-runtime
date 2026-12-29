/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/sampler/leo_sampler.h"
#include "level_zero/api/opencl/test/common/fixtures/capturing_context.h"
#include "level_zero/api/opencl/test/common/fixtures/mock_l0_sampler.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"
#include "level_zero/core/source/sampler/sampler.h"

#include "CL/cl.h"
#include "CL/cl_ext.h"

#include <bit>
#include <limits>
#include <map>
#include <memory>
#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

struct SamplerDescCapturingContext : public CapturingContext {
    using CapturingContext::CapturingContext;

    ze_result_t createSampler(ze_device_handle_t hDevice, const ze_sampler_desc_t *pDesc, ze_sampler_handle_t *phSampler) override {
        if (createSamplerResult != ZE_RESULT_SUCCESS) {
            return createSamplerResult;
        }
        createdSamplers.push_back(std::make_unique<MockL0Sampler>(pDesc->addressMode, pDesc->filterMode, pDesc->isNormalized));
        capturedLodDescs.push_back(*static_cast<const L0::ze_sampler_lod_ext_desc_t *>(pDesc->pNext));
        *phSampler = createdSamplers.back()->toHandle();
        return ZE_RESULT_SUCCESS;
    }

    std::vector<std::unique_ptr<MockL0Sampler>> createdSamplers;
    std::vector<L0::ze_sampler_lod_ext_desc_t> capturedLodDescs;
    ze_result_t createSamplerResult = ZE_RESULT_SUCCESS;
};

struct SamplerInfoFixture : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        capturingContext = std::make_unique<SamplerDescCapturingContext>(driverHandle.get(), clDevice->getL0Handle());
        leoContext = std::make_unique<Context>(nullptr, capturingContext->toHandle(), 1, &clDeviceId, true);
    }

    void TearDown() override {
        sampler.reset();
        l0Samplers.clear();
        leoContext.reset();
        capturingContext.reset();
        Test<OclFixture>::TearDown();
    }

    MockL0Sampler *addL0Sampler() {
        l0Samplers.push_back(std::make_unique<MockL0Sampler>(ZE_SAMPLER_ADDRESS_MODE_NONE, ZE_SAMPLER_FILTER_MODE_NEAREST, false));
        return l0Samplers.back().get();
    }

    Sampler *createSampler(const SamplerDesc &desc, std::vector<cl_sampler_properties> properties) {
        std::map<uint32_t, ze_sampler_handle_t> handles{};
        handles[clDevice->getRootDeviceIndex()] = addL0Sampler()->toHandle();
        sampler = std::make_unique<Sampler>(leoContext.get(), std::move(handles), desc, std::move(properties));
        return sampler.get();
    }

    Sampler *createSampler() {
        return createSampler(SamplerDesc{}, {});
    }

    Sampler *createSamplerWithMultiDeviceHandles(std::map<uint32_t, ze_sampler_handle_t> handles) {
        sampler = std::make_unique<Sampler>(leoContext.get(), std::move(handles), SamplerDesc{}, std::vector<cl_sampler_properties>{});
        return sampler.get();
    }

    ClDevice *clDevice = nullptr;
    std::unique_ptr<SamplerDescCapturingContext> capturingContext;
    std::unique_ptr<Context> leoContext;
    std::vector<std::unique_ptr<MockL0Sampler>> l0Samplers{};
    std::unique_ptr<Sampler> sampler{};
};

TEST_F(SamplerInfoFixture, givenSamplerWhenQueryingContextThenOwningContextIsReturned) {
    auto sampler = createSampler();

    cl_context queried = nullptr;
    size_t retSize = 0;
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_CONTEXT, sizeof(queried), &queried, &retSize));
    EXPECT_EQ(sizeof(cl_context), retSize);
    EXPECT_EQ(static_cast<cl_context>(leoContext.get()), queried);
}

TEST_F(SamplerInfoFixture, givenSamplerDescWhenQueryingSamplerStateThenStoredClValuesAreReturned) {
    SamplerDesc desc{};
    desc.normalizedCoords = CL_FALSE;
    desc.addressingMode = CL_ADDRESS_MIRRORED_REPEAT;
    desc.filterMode = CL_FILTER_LINEAR;
    auto sampler = createSampler(desc, {});

    cl_bool normalized = CL_TRUE;
    cl_addressing_mode addressingMode = 0;
    cl_filter_mode filterMode = 0;
    size_t retSize = 0;
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_NORMALIZED_COORDS, sizeof(normalized), &normalized, &retSize));
    EXPECT_EQ(sizeof(cl_bool), retSize);
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_ADDRESSING_MODE, sizeof(addressingMode), &addressingMode, &retSize));
    EXPECT_EQ(sizeof(cl_addressing_mode), retSize);
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_FILTER_MODE, sizeof(filterMode), &filterMode, &retSize));
    EXPECT_EQ(sizeof(cl_filter_mode), retSize);

    EXPECT_EQ(static_cast<cl_bool>(CL_FALSE), normalized);
    EXPECT_EQ(static_cast<cl_addressing_mode>(CL_ADDRESS_MIRRORED_REPEAT), addressingMode);
    EXPECT_EQ(static_cast<cl_filter_mode>(CL_FILTER_LINEAR), filterMode);
}

TEST_F(SamplerInfoFixture, givenNewSamplerWhenQueryingReferenceCountThenReturnsOne) {
    auto sampler = createSampler();

    cl_uint refCount = 0;
    size_t retSize = 0;
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_REFERENCE_COUNT, sizeof(refCount), &refCount, &retSize));
    EXPECT_EQ(sizeof(cl_uint), retSize);
    EXPECT_EQ(1u, refCount);
}

TEST_F(SamplerInfoFixture, givenRetainedSamplerWhenQueryingReferenceCountThenItReflectsTheRetain) {
    auto sampler = createSampler();
    sampler->retain();

    cl_uint refCount = 0;
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_REFERENCE_COUNT, sizeof(refCount), &refCount, nullptr));
    EXPECT_EQ(2u, refCount);

    sampler->release();
}

TEST_F(SamplerInfoFixture, givenNoPropertiesWhenQueryingPropertiesThenNothingIsReturned) {
    auto sampler = createSampler();

    size_t retSize = 123u;
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_PROPERTIES, 0, nullptr, &retSize));
    EXPECT_EQ(0u, retSize);
}

TEST_F(SamplerInfoFixture, givenPropertiesWhenQueryingPropertiesThenTheyAreReturnedNullTerminated) {
    const cl_sampler_properties properties[] = {CL_SAMPLER_NORMALIZED_COORDS, CL_TRUE,
                                                CL_SAMPLER_ADDRESSING_MODE, CL_ADDRESS_REPEAT,
                                                0};
    cl_int errcode = CL_INVALID_VALUE;
    auto sampler = castToObject<Sampler>(clCreateSamplerWithProperties(leoContext.get(), properties, &errcode));
    ASSERT_EQ(CL_SUCCESS, errcode);
    this->sampler.reset(sampler);

    size_t retSize = 0;
    ASSERT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_PROPERTIES, 0, nullptr, &retSize));
    ASSERT_EQ(5u * sizeof(cl_sampler_properties), retSize);

    std::vector<cl_sampler_properties> stored(retSize / sizeof(cl_sampler_properties));
    ASSERT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_PROPERTIES, retSize, stored.data(), nullptr));
    EXPECT_EQ(static_cast<cl_sampler_properties>(CL_SAMPLER_NORMALIZED_COORDS), stored[0]);
    EXPECT_EQ(static_cast<cl_sampler_properties>(CL_TRUE), stored[1]);
    EXPECT_EQ(static_cast<cl_sampler_properties>(CL_SAMPLER_ADDRESSING_MODE), stored[2]);
    EXPECT_EQ(static_cast<cl_sampler_properties>(CL_ADDRESS_REPEAT), stored[3]);
    EXPECT_EQ(static_cast<cl_sampler_properties>(0), stored[4]);
}

TEST_F(SamplerInfoFixture, givenEmptyPropertiesListWhenQueryingPropertiesThenOnlyTerminatorIsStored) {
    const cl_sampler_properties properties[] = {0};
    cl_int errcode = CL_INVALID_VALUE;
    auto sampler = castToObject<Sampler>(clCreateSamplerWithProperties(leoContext.get(), properties, &errcode));
    ASSERT_EQ(CL_SUCCESS, errcode);
    this->sampler.reset(sampler);

    size_t retSize = 0;
    ASSERT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_PROPERTIES, 0, nullptr, &retSize));
    ASSERT_EQ(sizeof(cl_sampler_properties), retSize);

    cl_sampler_properties stored = 0xDEAD;
    ASSERT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_PROPERTIES, retSize, &stored, nullptr));
    EXPECT_EQ(static_cast<cl_sampler_properties>(0), stored);
}

TEST_F(SamplerInfoFixture, givenSamplerDescWhenQueryingMipmapStateThenStoredValuesAreReturned) {
    SamplerDesc desc{};
    desc.mipFilterMode = CL_FILTER_LINEAR;
    desc.lodMin = 0.5f;
    desc.lodMax = 3.0f;
    auto sampler = createSampler(desc, {});

    cl_filter_mode mipFilterMode = 0;
    cl_float lodMin = 0.0f;
    cl_float lodMax = 0.0f;
    size_t retSize = 0;
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_MIP_FILTER_MODE, sizeof(mipFilterMode), &mipFilterMode, &retSize));
    EXPECT_EQ(sizeof(cl_filter_mode), retSize);
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_LOD_MIN, sizeof(lodMin), &lodMin, &retSize));
    EXPECT_EQ(sizeof(cl_float), retSize);
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_LOD_MAX, sizeof(lodMax), &lodMax, &retSize));
    EXPECT_EQ(sizeof(cl_float), retSize);

    EXPECT_EQ(static_cast<cl_filter_mode>(CL_FILTER_LINEAR), mipFilterMode);
    EXPECT_EQ(0.5f, lodMin);
    EXPECT_EQ(3.0f, lodMax);
}

TEST_F(SamplerInfoFixture, givenUnknownParamWhenQueryingSamplerInfoThenReturnsInvalidValue) {
    auto sampler = createSampler();

    size_t retSize = 77u;
    EXPECT_EQ(CL_INVALID_VALUE, sampler->getInfo(0xDEAD0000u, 0, nullptr, &retSize));
    EXPECT_EQ(77u, retSize);
}

TEST_F(SamplerInfoFixture, givenTooSmallBufferWhenQueryingSamplerInfoThenReturnsInvalidValue) {
    auto sampler = createSampler();

    cl_addressing_mode addressingMode = 0;
    EXPECT_EQ(CL_INVALID_VALUE, sampler->getInfo(CL_SAMPLER_ADDRESSING_MODE, sizeof(cl_addressing_mode) - 1u, &addressingMode, nullptr));
}

TEST_F(SamplerInfoFixture, givenLargerBufferWhenQueryingSamplerInfoThenItStillSucceeds) {
    SamplerDesc desc{};
    desc.addressingMode = CL_ADDRESS_MIRRORED_REPEAT;
    auto sampler = createSampler(desc, {});

    cl_ulong oversized = 0;
    size_t retSize = 0;
    EXPECT_EQ(CL_SUCCESS, sampler->getInfo(CL_SAMPLER_ADDRESSING_MODE, sizeof(oversized), &oversized, &retSize));
    EXPECT_EQ(sizeof(cl_addressing_mode), retSize);
    EXPECT_EQ(static_cast<cl_addressing_mode>(CL_ADDRESS_MIRRORED_REPEAT), static_cast<cl_addressing_mode>(oversized));
}

TEST_F(SamplerInfoFixture, givenMultiDeviceSamplerWhenQueryingHandleByRootDeviceIndexThenMatchingHandleIsReturned) {
    auto firstL0Sampler = addL0Sampler();
    auto secondL0Sampler = addL0Sampler();
    auto thirdL0Sampler = addL0Sampler();

    std::map<uint32_t, ze_sampler_handle_t> handles{};
    handles[0] = firstL0Sampler->toHandle();
    handles[1] = secondL0Sampler->toHandle();
    handles[2] = thirdL0Sampler->toHandle();
    auto sampler = createSamplerWithMultiDeviceHandles(std::move(handles));

    EXPECT_EQ(firstL0Sampler->toHandle(), sampler->getL0Handle(0));
    EXPECT_EQ(secondL0Sampler->toHandle(), sampler->getL0Handle(1));
    EXPECT_EQ(thirdL0Sampler->toHandle(), sampler->getL0Handle(2));
}

TEST_F(SamplerInfoFixture, givenMultiDeviceSamplerWhenQueryingHandleForUnknownRootDeviceIndexThenFirstHandleIsReturned) {
    auto firstL0Sampler = addL0Sampler();
    auto secondL0Sampler = addL0Sampler();

    std::map<uint32_t, ze_sampler_handle_t> handles{};
    handles[3] = firstL0Sampler->toHandle();
    handles[7] = secondL0Sampler->toHandle();
    auto sampler = createSamplerWithMultiDeviceHandles(std::move(handles));

    EXPECT_EQ(firstL0Sampler->toHandle(), sampler->getL0Handle(42));
}

TEST_F(SamplerInfoFixture, givenMultiDeviceSamplerWhenDestroyedThenEveryUnderlyingSamplerIsDestroyed) {
    auto firstL0Sampler = addL0Sampler();
    auto secondL0Sampler = addL0Sampler();
    auto thirdL0Sampler = addL0Sampler();

    std::map<uint32_t, ze_sampler_handle_t> handles{};
    handles[0] = firstL0Sampler->toHandle();
    handles[1] = secondL0Sampler->toHandle();
    handles[2] = thirdL0Sampler->toHandle();
    createSamplerWithMultiDeviceHandles(std::move(handles));

    sampler.reset();

    EXPECT_EQ(1u, firstL0Sampler->destroyCalled);
    EXPECT_EQ(1u, secondL0Sampler->destroyCalled);
    EXPECT_EQ(1u, thirdL0Sampler->destroyCalled);
}

TEST_F(SamplerInfoFixture, givenSamplerWhenCreatedAndDestroyedThenContextInternalReferenceIsBalanced) {
    const auto refCountBefore = leoContext->getRefInternalCount();

    createSampler();
    EXPECT_EQ(refCountBefore + 1, leoContext->getRefInternalCount());

    sampler.reset();
    EXPECT_EQ(refCountBefore, leoContext->getRefInternalCount());
}

TEST_F(SamplerInfoFixture, givenSamplerWhenCastFromHandleThenObjectIsRecovered) {
    auto sampler = createSampler();

    cl_sampler clSampler = sampler;
    EXPECT_EQ(sampler, castToObject<Sampler>(clSampler));
    EXPECT_EQ(static_cast<cl_ulong>(Sampler::objectMagic), sampler->getMagic() & Sampler::maskMagic);
}

TEST_F(SamplerInfoFixture, givenSamplerWhenTakingOwnershipTwiceFromTheSameThreadThenItIsRecursive) {
    auto sampler = createSampler();

    auto firstLock = sampler->takeOwnership();
    auto secondLock = sampler->takeOwnership();
    EXPECT_TRUE(firstLock.owns_lock());
    EXPECT_TRUE(secondLock.owns_lock());
}

struct CreateSamplerWithPropertiesFixture : public SamplerInfoFixture {
    template <typename T>
    T querySamplerInfo(cl_sampler sampler, cl_sampler_info paramName) {
        T value{};
        EXPECT_EQ(CL_SUCCESS, clGetSamplerInfo(sampler, paramName, sizeof(value), &value, nullptr));
        return value;
    }
};

TEST_F(CreateSamplerWithPropertiesFixture, givenNoPropertiesWhenCreatingSamplerThenSpecDefaultsAreUsed) {
    const cl_sampler_properties emptyProperties[] = {0};
    for (auto properties : {static_cast<const cl_sampler_properties *>(nullptr), emptyProperties}) {
        cl_int errcode = CL_INVALID_VALUE;
        auto sampler = clCreateSamplerWithProperties(leoContext.get(), properties, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        EXPECT_EQ(static_cast<cl_bool>(CL_TRUE), querySamplerInfo<cl_bool>(sampler, CL_SAMPLER_NORMALIZED_COORDS));
        EXPECT_EQ(static_cast<cl_addressing_mode>(CL_ADDRESS_CLAMP), querySamplerInfo<cl_addressing_mode>(sampler, CL_SAMPLER_ADDRESSING_MODE));
        EXPECT_EQ(static_cast<cl_filter_mode>(CL_FILTER_NEAREST), querySamplerInfo<cl_filter_mode>(sampler, CL_SAMPLER_FILTER_MODE));
        clReleaseSampler(sampler);
    }
}

TEST_F(CreateSamplerWithPropertiesFixture, givenOnlyFilterModeWhenCreatingSamplerThenOtherPropertiesKeepSpecDefaults) {
    const cl_sampler_properties properties[] = {CL_SAMPLER_FILTER_MODE, CL_FILTER_LINEAR, 0};
    cl_int errcode = CL_INVALID_VALUE;
    auto sampler = clCreateSamplerWithProperties(leoContext.get(), properties, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);
    EXPECT_EQ(static_cast<cl_bool>(CL_TRUE), querySamplerInfo<cl_bool>(sampler, CL_SAMPLER_NORMALIZED_COORDS));
    EXPECT_EQ(static_cast<cl_addressing_mode>(CL_ADDRESS_CLAMP), querySamplerInfo<cl_addressing_mode>(sampler, CL_SAMPLER_ADDRESSING_MODE));
    EXPECT_EQ(static_cast<cl_filter_mode>(CL_FILTER_LINEAR), querySamplerInfo<cl_filter_mode>(sampler, CL_SAMPLER_FILTER_MODE));
    clReleaseSampler(sampler);
}

TEST_F(CreateSamplerWithPropertiesFixture, givenEachAddressingModeWhenCreatingSamplerThenQueryReturnsTheRequestedMode) {
    for (cl_addressing_mode addressingMode : {CL_ADDRESS_NONE, CL_ADDRESS_CLAMP_TO_EDGE, CL_ADDRESS_CLAMP, CL_ADDRESS_REPEAT, CL_ADDRESS_MIRRORED_REPEAT}) {
        const cl_sampler_properties properties[] = {CL_SAMPLER_NORMALIZED_COORDS, CL_FALSE, CL_SAMPLER_ADDRESSING_MODE, addressingMode, 0};
        cl_int errcode = CL_INVALID_VALUE;
        auto sampler = clCreateSamplerWithProperties(leoContext.get(), properties, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        EXPECT_EQ(addressingMode, querySamplerInfo<cl_addressing_mode>(sampler, CL_SAMPLER_ADDRESSING_MODE));
        EXPECT_EQ(static_cast<cl_bool>(CL_FALSE), querySamplerInfo<cl_bool>(sampler, CL_SAMPLER_NORMALIZED_COORDS));
        clReleaseSampler(sampler);
    }
}

TEST_F(CreateSamplerWithPropertiesFixture, givenInvalidPropertyOrValueWhenCreatingSamplerThenInvalidValueIsReturnedAndNoL0SamplerIsCreated) {
    const cl_sampler_properties unknownProperty[] = {CL_SAMPLER_REFERENCE_COUNT, 1, 0};
    const cl_sampler_properties invalidAddressingMode[] = {CL_SAMPLER_ADDRESSING_MODE, CL_FILTER_LINEAR, 0};
    const cl_sampler_properties invalidFilterMode[] = {CL_SAMPLER_FILTER_MODE, CL_ADDRESS_REPEAT, 0};
    const cl_sampler_properties invalidMipFilterMode[] = {CL_SAMPLER_MIP_FILTER_MODE_KHR, CL_ADDRESS_REPEAT, 0};
    const cl_sampler_properties nonBooleanNormalizedCoords[] = {CL_SAMPLER_NORMALIZED_COORDS, 2, 0};
    const cl_sampler_properties negativeLodMin[] = {CL_SAMPLER_LOD_MIN_KHR, std::bit_cast<uint32_t>(-1.0f), 0};
    const cl_sampler_properties infiniteLodMax[] = {CL_SAMPLER_LOD_MAX_KHR, std::bit_cast<uint32_t>(std::numeric_limits<float>::infinity()), 0};
    const cl_sampler_properties duplicatedProperty[] = {CL_SAMPLER_FILTER_MODE, CL_FILTER_NEAREST, CL_SAMPLER_NORMALIZED_COORDS, CL_TRUE, CL_SAMPLER_FILTER_MODE, CL_FILTER_LINEAR, 0};
    for (auto properties : {unknownProperty, invalidAddressingMode, invalidFilterMode, invalidMipFilterMode, nonBooleanNormalizedCoords, negativeLodMin, infiniteLodMax, duplicatedProperty}) {
        cl_int errcode = CL_SUCCESS;
        EXPECT_EQ(nullptr, clCreateSamplerWithProperties(leoContext.get(), properties, &errcode));
        EXPECT_EQ(CL_INVALID_VALUE, errcode);
    }
    EXPECT_TRUE(capturingContext->createdSamplers.empty());
}

TEST_F(CreateSamplerWithPropertiesFixture, givenEachAddressingModeWhenCreatingSamplerThenL0SamplerGetsTheMatchingAddressMode) {
    const std::pair<cl_addressing_mode, ze_sampler_address_mode_t> expectations[] = {
        {CL_ADDRESS_NONE, ZE_SAMPLER_ADDRESS_MODE_NONE},
        {CL_ADDRESS_CLAMP_TO_EDGE, ZE_SAMPLER_ADDRESS_MODE_CLAMP},
        {CL_ADDRESS_CLAMP, ZE_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER},
        {CL_ADDRESS_REPEAT, ZE_SAMPLER_ADDRESS_MODE_REPEAT},
        {CL_ADDRESS_MIRRORED_REPEAT, ZE_SAMPLER_ADDRESS_MODE_MIRROR}};

    for (const auto &[clMode, expectedL0Mode] : expectations) {
        const cl_sampler_properties properties[] = {CL_SAMPLER_ADDRESSING_MODE, clMode, 0};
        cl_int errcode = CL_INVALID_VALUE;
        auto sampler = clCreateSamplerWithProperties(leoContext.get(), properties, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        EXPECT_EQ(expectedL0Mode, capturingContext->createdSamplers.back()->getSamplerDesc().addressMode);
        clReleaseSampler(sampler);
    }
}

TEST_F(CreateSamplerWithPropertiesFixture, givenFilterAndMipFilterModesWhenCreatingSamplerThenL0SamplerGetsTheMatchingModes) {
    const std::pair<cl_filter_mode, ze_sampler_filter_mode_t> expectations[] = {
        {CL_FILTER_NEAREST, ZE_SAMPLER_FILTER_MODE_NEAREST},
        {CL_FILTER_LINEAR, ZE_SAMPLER_FILTER_MODE_LINEAR}};

    for (const auto &[clMode, expectedL0Mode] : expectations) {
        const cl_sampler_properties properties[] = {CL_SAMPLER_FILTER_MODE, clMode, CL_SAMPLER_MIP_FILTER_MODE_KHR, clMode, 0};
        cl_int errcode = CL_INVALID_VALUE;
        auto sampler = clCreateSamplerWithProperties(leoContext.get(), properties, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        EXPECT_EQ(expectedL0Mode, capturingContext->createdSamplers.back()->getSamplerDesc().filterMode);
        EXPECT_EQ(clMode == CL_FILTER_LINEAR, capturingContext->capturedLodDescs.back().mipFilterLinear);
        clReleaseSampler(sampler);
    }
}

TEST_F(CreateSamplerWithPropertiesFixture, givenNoPropertiesWhenCreatingSamplerThenL0SamplerGetsSpecDefaults) {
    cl_int errcode = CL_INVALID_VALUE;
    auto sampler = clCreateSamplerWithProperties(leoContext.get(), nullptr, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);

    const auto l0Desc = capturingContext->createdSamplers.back()->getSamplerDesc();
    EXPECT_EQ(ZE_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, l0Desc.addressMode);
    EXPECT_EQ(ZE_SAMPLER_FILTER_MODE_NEAREST, l0Desc.filterMode);
    EXPECT_TRUE(l0Desc.isNormalized);
    const auto &lodDesc = capturingContext->capturedLodDescs.back();
    EXPECT_FALSE(lodDesc.mipFilterLinear);
    EXPECT_EQ(0.0f, lodDesc.lodMin);
    EXPECT_EQ(std::numeric_limits<float>::max(), lodDesc.lodMax);
    clReleaseSampler(sampler);
}

TEST_F(CreateSamplerWithPropertiesFixture, givenLodPropertiesWhenCreatingSamplerThenTheirFloatValuesAreForwardedToL0AndReturnedByQuery) {
    const cl_sampler_properties properties[] = {CL_SAMPLER_MIP_FILTER_MODE_KHR, CL_FILTER_LINEAR,
                                                CL_SAMPLER_LOD_MIN_KHR, std::bit_cast<uint32_t>(1.5f),
                                                CL_SAMPLER_LOD_MAX_KHR, std::bit_cast<uint32_t>(4.0f),
                                                0};
    cl_int errcode = CL_INVALID_VALUE;
    auto sampler = clCreateSamplerWithProperties(leoContext.get(), properties, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);

    const auto &lodDesc = capturingContext->capturedLodDescs.back();
    EXPECT_EQ(1.5f, lodDesc.lodMin);
    EXPECT_EQ(4.0f, lodDesc.lodMax);
    EXPECT_EQ(static_cast<cl_filter_mode>(CL_FILTER_LINEAR), querySamplerInfo<cl_filter_mode>(sampler, CL_SAMPLER_MIP_FILTER_MODE));
    EXPECT_EQ(1.5f, querySamplerInfo<cl_float>(sampler, CL_SAMPLER_LOD_MIN));
    EXPECT_EQ(4.0f, querySamplerInfo<cl_float>(sampler, CL_SAMPLER_LOD_MAX));
    clReleaseSampler(sampler);
}

TEST_F(CreateSamplerWithPropertiesFixture, givenNoMipmapPropertiesWhenCreatingSamplerThenMipmapQueriesReturnSpecDefaults) {
    cl_int errcode = CL_INVALID_VALUE;
    auto sampler = clCreateSamplerWithProperties(leoContext.get(), nullptr, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);
    EXPECT_EQ(static_cast<cl_filter_mode>(CL_FILTER_NEAREST), querySamplerInfo<cl_filter_mode>(sampler, CL_SAMPLER_MIP_FILTER_MODE));
    EXPECT_EQ(0.0f, querySamplerInfo<cl_float>(sampler, CL_SAMPLER_LOD_MIN));
    EXPECT_EQ(std::numeric_limits<float>::max(), querySamplerInfo<cl_float>(sampler, CL_SAMPLER_LOD_MAX));
    clReleaseSampler(sampler);
}

TEST_F(CreateSamplerWithPropertiesFixture, givenL0SamplerCreationFailureWhenCreatingSamplerThenMappedErrorIsReturned) {
    capturingContext->createSamplerResult = ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
    const auto refCountBefore = leoContext->getRefInternalCount();

    cl_int errcode = CL_SUCCESS;
    EXPECT_EQ(nullptr, clCreateSamplerWithProperties(leoContext.get(), nullptr, &errcode));
    EXPECT_EQ(CL_OUT_OF_HOST_MEMORY, errcode);
    EXPECT_EQ(refCountBefore, leoContext->getRefInternalCount());
}

TEST_F(CreateSamplerWithPropertiesFixture, givenExplicitArgumentsWhenCreatingSamplerWithoutPropertiesApiThenTheyOverrideTheDefaults) {
    cl_int errcode = CL_INVALID_VALUE;
    auto sampler = clCreateSampler(leoContext.get(), CL_FALSE, CL_ADDRESS_NONE, CL_FILTER_LINEAR, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);
    EXPECT_EQ(static_cast<cl_bool>(CL_FALSE), querySamplerInfo<cl_bool>(sampler, CL_SAMPLER_NORMALIZED_COORDS));
    EXPECT_EQ(static_cast<cl_addressing_mode>(CL_ADDRESS_NONE), querySamplerInfo<cl_addressing_mode>(sampler, CL_SAMPLER_ADDRESSING_MODE));
    EXPECT_EQ(static_cast<cl_filter_mode>(CL_FILTER_LINEAR), querySamplerInfo<cl_filter_mode>(sampler, CL_SAMPLER_FILTER_MODE));

    size_t propertiesSize = 123u;
    EXPECT_EQ(CL_SUCCESS, clGetSamplerInfo(sampler, CL_SAMPLER_PROPERTIES, 0, nullptr, &propertiesSize));
    EXPECT_EQ(0u, propertiesSize);
    clReleaseSampler(sampler);
}

TEST_F(CreateSamplerWithPropertiesFixture, givenInvalidArgumentWhenCreatingSamplerWithoutPropertiesApiThenInvalidValueIsReturned) {
    cl_int errcode = CL_SUCCESS;
    EXPECT_EQ(nullptr, clCreateSampler(leoContext.get(), CL_FALSE, CL_FILTER_LINEAR, CL_FILTER_LINEAR, &errcode));
    EXPECT_EQ(CL_INVALID_VALUE, errcode);
    EXPECT_TRUE(capturingContext->createdSamplers.empty());
}

} // namespace ult
} // namespace LEO
} // namespace NEO
