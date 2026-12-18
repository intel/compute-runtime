/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/built_ins/built_ins.h"
#include "shared/source/built_ins/registry/built_ins_registry.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/test/common/fixtures/device_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_builtinslib.h"
#include "shared/test/common/mocks/mock_compiler_product_helper.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_io_functions.h"
#include "shared/test/common/mocks/ult_device_factory.h"
#include "shared/test/common/test_macros/hw_test_family_macros.h"

#include "gtest/gtest.h"

#include <cstring>
#include <string>
#include <utility>

namespace {
NEO::BuiltIn::Resource &asResourceRef(NEO::BuiltIn::Resource &resource) {
    return resource;
}
} // namespace

TEST(BuiltInResourceTests, givenPersistentStorageWhenCreatingResourceThenOriginalPointerIsUsed) {
    char source[] = {'a', 'b', 'c', 'd'};

    BuiltIn::Resource resource(source, sizeof(source), true);

    EXPECT_EQ(sizeof(source), resource.size);
    EXPECT_TRUE(resource.persistentMemory);
    EXPECT_EQ(source, resource.data);

    source[0] = 'z';
    EXPECT_EQ('z', resource.data[0]);
}

TEST(BuiltInResourceTests, givenNonPersistentStorageWhenCreatingResourceThenInputIsCopied) {
    char source[] = {'a', 'b', 'c', 'd'};

    BuiltIn::Resource resource(source, sizeof(source), false);

    EXPECT_EQ(sizeof(source), resource.size);
    EXPECT_FALSE(resource.persistentMemory);
    EXPECT_NE(source, resource.data);
    EXPECT_EQ(0, std::memcmp(source, resource.data, sizeof(source)));

    source[0] = 'z';
    EXPECT_EQ('a', resource.data[0]);
}

TEST(BuiltInResourceTests, givenNullPointerWhenCreatingResourceThenDataRemainsNull) {
    BuiltIn::Resource resource(nullptr, 4, true);

    EXPECT_EQ(nullptr, resource.data);
    EXPECT_EQ(4u, resource.size);
    EXPECT_FALSE(resource.empty());
}

TEST(BuiltInResourceTests, givenZeroSizeWhenCreatingResourceThenResourceIsEmpty) {
    char source[] = {'a'};
    BuiltIn::Resource resource(source, 0, false);

    EXPECT_EQ(nullptr, resource.data);
    EXPECT_EQ(0u, resource.size);
    EXPECT_TRUE(resource.empty());
}

TEST(BuiltInResourceTests, whenComparingPersistentResourcesThenPointerEqualityIsUsed) {
    char source[] = {'a', 'b'};
    BuiltIn::Resource lhs(source, sizeof(source), true);
    BuiltIn::Resource rhs(source, sizeof(source), true);

    EXPECT_TRUE(lhs == rhs);

    char other[] = {'a', 'b'};
    BuiltIn::Resource rhsDifferentPointer(other, sizeof(other), true);
    EXPECT_FALSE(lhs == rhsDifferentPointer);
}

TEST(BuiltInResourceTests, whenComparingZeroSizedResourcesThenTheyAreEqual) {
    BuiltIn::Resource lhs;
    BuiltIn::Resource rhs;

    EXPECT_TRUE(lhs == rhs);
}

TEST(BuiltInResourceTests, givenDifferentSizedResourcesWhenComparingThenTheyAreNotEqual) {
    char lhsData[] = {'a', 'b'};
    char rhsData[] = {'a'};
    BuiltIn::Resource lhs(lhsData, sizeof(lhsData), false);
    BuiltIn::Resource rhs(rhsData, sizeof(rhsData), false);

    EXPECT_FALSE(lhs == rhs);
}

TEST(BuiltInResourceTests, whenCopyAssigningResourceThenDataIsCopiedAndSelfAssignIsHandled) {
    char source[] = {'a', 'b', 'c'};
    BuiltIn::Resource sourceResource(source, sizeof(source), false);
    BuiltIn::Resource destination;

    destination = sourceResource;
    EXPECT_EQ(sourceResource.size, destination.size);
    EXPECT_NE(sourceResource.data, destination.data);
    EXPECT_EQ(0, std::memcmp(sourceResource.data, destination.data, sourceResource.size));

    const char *dataBeforeSelfAssign = destination.data;
    destination = asResourceRef(destination);
    EXPECT_EQ(dataBeforeSelfAssign, destination.data);
    EXPECT_EQ(sizeof(source), destination.size);
}

TEST(BuiltInResourceTests, whenMoveAssigningResourceThenOwnershipIsTransferredAndSelfMoveIsHandled) {
    char source[] = {'x', 'y'};
    BuiltIn::Resource moveSource(source, sizeof(source), false);
    const char *sourceDataPtr = moveSource.data;

    BuiltIn::Resource destination;
    destination = std::move(moveSource);

    EXPECT_EQ(sourceDataPtr, destination.data);
    EXPECT_EQ(sizeof(source), destination.size);
    EXPECT_EQ(nullptr, moveSource.data);
    EXPECT_EQ(0u, moveSource.size);

    const char *destinationDataBeforeSelfMove = destination.data;
    destination = std::move(asResourceRef(destination));
    EXPECT_EQ(destinationDataBeforeSelfMove, destination.data);
    EXPECT_EQ(sizeof(source), destination.size);
}

TEST(EmbeddedResourceRegistryTests, whenResourceIsRegisteredThenItIsFoundByName) {
    static constexpr char resourceData[] = "mock_resource_data";
    static RegisterEmbeddedResource registeredResource("mock_registered.builtin_kernel.bin", resourceData, sizeof(resourceData));

    const auto *foundResource = RegisterEmbeddedResource::find("mock_registered.builtin_kernel.bin");
    ASSERT_NE(nullptr, foundResource);
    EXPECT_EQ(resourceData, foundResource->resource);
    EXPECT_EQ(sizeof(resourceData), foundResource->resourceLength);
}

TEST(EmbeddedResourceRegistryTests, whenResourceWasNeverRegisteredThenItIsNotFound) {
    EXPECT_EQ(nullptr, RegisterEmbeddedResource::find("mock_never_registered.builtin_kernel.bin"));
}

TEST(EmbeddedResourceRegistryTests, givenDuplicatedNameWhenResourceIsFoundThenFirstRegisteredOneIsReturned) {
    static constexpr char firstResourceData[] = "first";
    static constexpr char secondResourceData[] = "second";
    static RegisterEmbeddedResource firstRegistration("mock_duplicated.builtin_kernel.bin", firstResourceData, sizeof(firstResourceData));
    static RegisterEmbeddedResource secondRegistration("mock_duplicated.builtin_kernel.bin", secondResourceData, sizeof(secondResourceData));

    const auto *foundResource = RegisterEmbeddedResource::find("mock_duplicated.builtin_kernel.bin");
    ASSERT_NE(nullptr, foundResource);
    EXPECT_EQ(firstResourceData, foundResource->resource);
}

TEST(EmbeddedResourceRegistryTests, whenLoadingRegisteredResourceFromEmbeddedStorageThenDataIsNotCopied) {
    static constexpr char resourceData[] = "mock_not_copied_data";
    static RegisterEmbeddedResource registeredResource("mock_not_copied.builtin_kernel.bin", resourceData, sizeof(resourceData));

    BuiltIn::EmbeddedStorage embeddedStorage("");
    auto resource = embeddedStorage.load("mock_not_copied.builtin_kernel.bin");

    EXPECT_EQ(resourceData, resource.data);
    EXPECT_EQ(sizeof(resourceData), resource.size);
    EXPECT_TRUE(resource.persistentMemory);
}

TEST(EmbeddedResourceRegistryTests, givenGeneratedPackWhenLoadingBuiltinsThenSharedChunksAndPartialTailsArePreserved) {
    const char *firstName = "1_0_0_first.builtin_kernel.bin";
    const char *secondName = "2_0_0_second.builtin_kernel.bin";
    const auto *first = RegisterEmbeddedResource::find(firstName);
    const auto *second = RegisterEmbeddedResource::find(secondName);
    ASSERT_NE(nullptr, first);
    ASSERT_NE(nullptr, second);
    ASSERT_NE(nullptr, first->chunkIds);
    ASSERT_NE(nullptr, second->chunkIds);
    ASSERT_EQ(2u, first->chunkCount);
    ASSERT_EQ(3u, second->chunkCount);
    EXPECT_EQ(first->chunkTable, second->chunkTable);
    EXPECT_EQ(first->chunkIds[0], second->chunkIds[0]);
    EXPECT_EQ(second->chunkIds[0], second->chunkIds[1]);

    std::string sharedChunk;
    for (int i = 0; i < 16; ++i) {
        sharedChunk += "0123456789abcdef";
    }
    BuiltIn::EmbeddedStorage storage("");
    auto firstResource = storage.load(firstName);
    auto secondResource = storage.load(secondName);
    EXPECT_EQ(sharedChunk + "abc", std::string(firstResource.data, firstResource.size));
    EXPECT_EQ(sharedChunk + sharedChunk + "de", std::string(secondResource.data, secondResource.size));
}

TEST(EmbeddedResourceRegistryTests, givenElfBuiltinsWithIdenticalSectionsAtDifferentOffsetsWhenPackedThenTheyShareTheSectionChunk) {
    const auto *first = RegisterEmbeddedResource::find("1_0_0_firstElf.builtin_kernel.bin");
    const auto *second = RegisterEmbeddedResource::find("2_0_0_secondElf.builtin_kernel.bin");
    ASSERT_NE(nullptr, first);
    ASSERT_NE(nullptr, second);
    ASSERT_NE(nullptr, first->chunkIds);
    ASSERT_NE(nullptr, second->chunkIds);
    ASSERT_EQ(4u, first->chunkCount);
    ASSERT_EQ(4u, second->chunkCount);
    ASSERT_EQ(first->chunkTable, second->chunkTable);
    EXPECT_NE(first->chunkTable[first->chunkIds[0]].size, second->chunkTable[second->chunkIds[0]].size);
    EXPECT_EQ(first->chunkIds[1], second->chunkIds[1]);
    const auto &section = first->chunkTable[first->chunkIds[1]];
    EXPECT_EQ("section", std::string(first->resource + section.offset, section.size));
}

TEST(EmbeddedResourceRegistryTests, givenInvalidElfHeadersWhenPackedThenOnlyFixedSizeChunkBoundariesAreUsed) {
    const auto *shortHeader = RegisterEmbeddedResource::find("1_0_0_shortHeader.builtin_kernel.bin");
    ASSERT_NE(nullptr, shortHeader);
    ASSERT_NE(nullptr, shortHeader->chunkIds);
    ASSERT_EQ(1u, shortHeader->chunkCount);
    EXPECT_EQ(16u, shortHeader->chunkTable[shortHeader->chunkIds[0]].size);

    for (const auto *name : {"badMagic", "wrongClass", "badEntrySize", "badTableOffset", "badSectionCount"}) {
        const auto *resource = RegisterEmbeddedResource::find(std::string("1_0_0_") + name + ".builtin_kernel.bin");
        ASSERT_NE(nullptr, resource) << name;
        ASSERT_NE(nullptr, resource->chunkIds) << name;
        ASSERT_EQ(2u, resource->chunkCount) << name;
        EXPECT_EQ(256u, resource->chunkTable[resource->chunkIds[0]].size) << name;
        EXPECT_EQ(32u, resource->chunkTable[resource->chunkIds[1]].size) << name;
    }
}

TEST(EmbeddedResourceRegistryTests, givenOutOfBoundsElfSectionsWhenPackedThenOnlyTheInvalidSectionIsIgnored) {
    const auto *valid = RegisterEmbeddedResource::find("1_0_0_firstElf.builtin_kernel.bin");
    ASSERT_NE(nullptr, valid);
    ASSERT_NE(nullptr, valid->chunkIds);
    ASSERT_EQ(4u, valid->chunkCount);
    for (const auto *name : {"badSectionOffset", "badSectionSize"}) {
        const auto *resource = RegisterEmbeddedResource::find(std::string("1_0_0_") + name + ".builtin_kernel.bin");
        ASSERT_NE(nullptr, resource) << name;
        ASSERT_NE(nullptr, resource->chunkIds) << name;
        ASSERT_EQ(valid->chunkCount, resource->chunkCount) << name;
        for (size_t i = 0; i + 1 < valid->chunkCount; ++i) {
            EXPECT_EQ(valid->chunkIds[i], resource->chunkIds[i]) << name;
        }
    }
}

TEST(EmbeddedResourceRegistryTests, whenLoadingChunkedResourceFromEmbeddedStorageThenChunksAreJoinedInOrder) {
    static const char pack[] = "firstsecond";
    static const NEO::EmbeddedChunk chunks[] = {{0, 5}, {5, 6}};
    static const uint16_t chunkIds[] = {1, 0, 1};
    static RegisterEmbeddedResource registeredResource("mock_chunked.builtin_kernel.bin", pack, chunks, chunkIds, std::size(chunkIds));

    BuiltIn::EmbeddedStorage embeddedStorage("");
    auto resource = embeddedStorage.load("mock_chunked.builtin_kernel.bin");

    EXPECT_EQ("secondfirstsecond", std::string(resource.data, resource.size));
    EXPECT_FALSE(resource.persistentMemory);
}

TEST(EmbeddedResourceRegistryTests, whenLoadingChunkedResourceWithWideChunkIdsFromEmbeddedStorageThenChunksAreJoinedInOrder) {
    static const char pack[] = "firstsecond";
    static const NEO::EmbeddedChunk chunks[] = {{0, 5}, {5, 6}};
    static const uint32_t wideChunkIds[] = {0, 1, 0};
    static RegisterEmbeddedResource registeredResource("mock_wide_chunked.builtin_kernel.bin", pack, chunks, wideChunkIds, std::size(wideChunkIds));

    BuiltIn::EmbeddedStorage embeddedStorage("");
    auto resource = embeddedStorage.load("mock_wide_chunked.builtin_kernel.bin");

    EXPECT_EQ("firstsecondfirst", std::string(resource.data, resource.size));
    EXPECT_FALSE(resource.persistentMemory);
}

TEST(EmbeddedResourceRegistryTests, whenLoadingUnknownResourceFromEmbeddedStorageThenEmptyResourceIsReturned) {
    BuiltIn::EmbeddedStorage embeddedStorage("");
    auto resource = embeddedStorage.load("mock_unknown.builtin_kernel.bin");

    EXPECT_TRUE(resource.empty());
    EXPECT_EQ(nullptr, resource.data);
}

using BuiltInSharedTest = Test<DeviceFixture>;

TEST_F(BuiltInSharedTest, whenTryingToGetBuiltinResourceForUnregisteredPlatformThenOnlyIntermediateFormatIsAvailable) {
    auto builtinsLib = std::make_unique<MockBuiltInResourceLoader>();
    auto &hwInfo = *pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo.ipVersion.value += 0xdead;
    const std::array<BuiltIn::BaseKernel, 12> builtinTypes{BuiltIn::BaseKernel::copyBufferToBuffer,
                                                           BuiltIn::BaseKernel::copyBufferRect,
                                                           BuiltIn::BaseKernel::fillBuffer,
                                                           BuiltIn::BaseKernel::copyBufferToImage3d,
                                                           BuiltIn::BaseKernel::copyImage3dToBuffer,
                                                           BuiltIn::BaseKernel::copyImageToImage1d,
                                                           BuiltIn::BaseKernel::copyImageToImage2d,
                                                           BuiltIn::BaseKernel::copyImageToImage3d,
                                                           BuiltIn::BaseKernel::fillImage1d,
                                                           BuiltIn::BaseKernel::fillImage2d,
                                                           BuiltIn::BaseKernel::fillImage3d,
                                                           BuiltIn::BaseKernel::fillImage1dBuffer};

    for (auto &builtinType : builtinTypes) {
        auto binaryBuiltinResource = builtinsLib->getBuiltinResource(builtinType, defaultBuiltInMode, BuiltIn::CodeType::binary, *pDevice);
        EXPECT_EQ(0U, binaryBuiltinResource.size);

        auto intermediateBuiltinResource = builtinsLib->getBuiltinResource(builtinType, defaultBuiltInMode, BuiltIn::CodeType::intermediate, *pDevice);
        EXPECT_NE(0U, intermediateBuiltinResource.size);
    }
}

HWTEST_F(BuiltInSharedTest, WhenGettingResourceNameThenResourceNamesAreCorrect) {
    auto &hwInfo = *pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    std::string deviceIpString = std::to_string(hwInfo.ipVersion.architecture) + "_" + std::to_string(hwInfo.ipVersion.release) + "_" + std::to_string(hwInfo.ipVersion.revision);

    const std::pair<BuiltIn::BaseKernel, const char *> testCases[] = {
        {BuiltIn::BaseKernel::auxTranslation, "aux_translation.builtin_kernel"},
        {BuiltIn::BaseKernel::copyBufferToBuffer, "copy_buffer_to_buffer.builtin_kernel"},
        {BuiltIn::BaseKernel::copyBufferRect, "copy_buffer_rect.builtin_kernel"},
        {BuiltIn::BaseKernel::fillBuffer, "fill_buffer.builtin_kernel"},
        {BuiltIn::BaseKernel::copyBufferToImage3d, "copy_buffer_to_image3d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImage3dToBuffer, "copy_image3d_to_buffer.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImageToImage1d, "copy_image_to_image1d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImageToImage2d, "copy_image_to_image2d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImageToImage3d, "copy_image_to_image3d.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage1d, "fill_image1d.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage2d, "fill_image2d.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage3d, "fill_image3d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyKernelTimestamps, "copy_kernel_timestamps.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage1dBuffer, "fill_image1d_buffer.builtin_kernel"}};

    for (auto &[builtinType, expectedName] : testCases) {
        auto resourceNames = BuiltIn::getResourceNames(builtinType, defaultBuiltInMode, BuiltIn::CodeType::binary, pDevice->getHardwareInfo());

        std::string expectedAddressingModePrefix = defaultBuiltInMode.toString();
        std::string expectedResourceNameGeneric = expectedAddressingModePrefix + expectedName + ".bin";
        std::string expectedResourceNameForRelease = deviceIpString + "_" + expectedResourceNameGeneric;

        EXPECT_EQ(1u, resourceNames.size());
        EXPECT_EQ(resourceNames[0], expectedResourceNameForRelease);
    }
}

TEST_F(BuiltInSharedTest, GivenRequestedTypeIntermediateWhenGettingResourceNamesThenReturnForReleaseAndGenericResourceNames) {

    auto &hwInfo = *pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    std::string deviceIpString = std::to_string(hwInfo.ipVersion.architecture) + "_" + std::to_string(hwInfo.ipVersion.release) + "_" + std::to_string(hwInfo.ipVersion.revision);

    const std::pair<BuiltIn::BaseKernel, const char *> testCases[] = {
        {BuiltIn::BaseKernel::auxTranslation, "aux_translation.builtin_kernel"},
        {BuiltIn::BaseKernel::copyBufferToBuffer, "copy_buffer_to_buffer.builtin_kernel"},
        {BuiltIn::BaseKernel::copyBufferRect, "copy_buffer_rect.builtin_kernel"},
        {BuiltIn::BaseKernel::fillBuffer, "fill_buffer.builtin_kernel"},
        {BuiltIn::BaseKernel::copyBufferToImage3d, "copy_buffer_to_image3d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImage3dToBuffer, "copy_image3d_to_buffer.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImageToImage1d, "copy_image_to_image1d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImageToImage2d, "copy_image_to_image2d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImageToImage3d, "copy_image_to_image3d.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage1d, "fill_image1d.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage2d, "fill_image2d.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage3d, "fill_image3d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyKernelTimestamps, "copy_kernel_timestamps.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage1dBuffer, "fill_image1d_buffer.builtin_kernel"}};

    for (auto &[builtinType, expectedName] : testCases) {

        auto resourceNames = BuiltIn::getResourceNames(builtinType, defaultBuiltInMode, BuiltIn::CodeType::intermediate, pDevice->getHardwareInfo());

        std::string expectedAddressingModePrefix = defaultBuiltInMode.toString();
        std::string expectedResourceNameGeneric = expectedAddressingModePrefix + expectedName + ".spv";
        std::string expectedResourceNameForRelease = deviceIpString + "_" + expectedResourceNameGeneric;

        EXPECT_EQ(2u, resourceNames.size());
        EXPECT_EQ(resourceNames[0], expectedResourceNameForRelease);
        EXPECT_EQ(resourceNames[1], expectedResourceNameGeneric);
    }
}

TEST_F(BuiltInSharedTest, GivenRequestedTypeSourceWhenGettingResourceNamesThenReturnForReleaseAndGenericResourceNames) {
    auto &hwInfo = *pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    std::string deviceIpString = std::to_string(hwInfo.ipVersion.architecture) + "_" + std::to_string(hwInfo.ipVersion.release) + "_" + std::to_string(hwInfo.ipVersion.revision);

    const std::pair<BuiltIn::BaseKernel, const char *> testCases[] = {
        {BuiltIn::BaseKernel::auxTranslation, "aux_translation.builtin_kernel"},
        {BuiltIn::BaseKernel::copyBufferToBuffer, "copy_buffer_to_buffer.builtin_kernel"},
        {BuiltIn::BaseKernel::copyBufferRect, "copy_buffer_rect.builtin_kernel"},
        {BuiltIn::BaseKernel::fillBuffer, "fill_buffer.builtin_kernel"},
        {BuiltIn::BaseKernel::copyBufferToImage3d, "copy_buffer_to_image3d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImage3dToBuffer, "copy_image3d_to_buffer.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImageToImage1d, "copy_image_to_image1d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImageToImage2d, "copy_image_to_image2d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyImageToImage3d, "copy_image_to_image3d.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage1d, "fill_image1d.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage2d, "fill_image2d.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage3d, "fill_image3d.builtin_kernel"},
        {BuiltIn::BaseKernel::copyKernelTimestamps, "copy_kernel_timestamps.builtin_kernel"},
        {BuiltIn::BaseKernel::fillImage1dBuffer, "fill_image1d_buffer.builtin_kernel"}};

    for (auto &[builtinType, expectedName] : testCases) {
        auto resourceNames = BuiltIn::getResourceNames(builtinType, defaultBuiltInMode, BuiltIn::CodeType::source, pDevice->getHardwareInfo());

        std::string expectedResourceNameGeneric = expectedName;
        expectedResourceNameGeneric += ".cl";
        std::string expectedResourceNameForRelease = deviceIpString + "_" + expectedResourceNameGeneric;

        EXPECT_EQ(2u, resourceNames.size());
        EXPECT_EQ(resourceNames[0], expectedResourceNameForRelease);
        EXPECT_EQ(resourceNames[1], expectedResourceNameGeneric);
    }
}

HWTEST_F(BuiltInSharedTest, GivenValidBuiltinTypeAndAnyTypeWhenGettingBuiltinCodeThenNonEmptyBuiltinIsReturned) {
    auto builtinsLib = std::make_unique<MockBuiltInResourceLoader>();

    auto builtinCode = builtinsLib->getBuiltinCode(BuiltIn::BaseKernel::copyBufferToBuffer, defaultBuiltInMode, BuiltIn::CodeType::any, *pDevice);
    EXPECT_EQ(BuiltIn::CodeType::binary, builtinCode.type);
    EXPECT_NE(0U, builtinCode.resource.size);
}

TEST_F(BuiltInSharedTest, GivenRequestedTypeWhenGettingResourceNamesThenReturnReleaseForAllWideOps) {
    auto &hwInfo = *pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    std::string deviceIpString = std::to_string(hwInfo.ipVersion.architecture) + "_" +
                                 std::to_string(hwInfo.ipVersion.release) + "_" +
                                 std::to_string(hwInfo.ipVersion.revision);

    struct WideCase {
        BuiltIn::BaseKernel kernel;
        BuiltIn::AddressingMode mode;
        const char *filename;
    };

    const WideCase wideCases[] = {
        {BuiltIn::BaseKernel::copyBufferToBuffer, BuiltIn::bindfulImageStatelessBufferWide, "bindful_image_stateless_buffer_wide_copy_buffer_to_buffer.builtin_kernel.bin"},
        {BuiltIn::BaseKernel::copyBufferToBuffer, BuiltIn::bindlessImageStatelessBufferWide, "bindless_image_stateless_buffer_wide_copy_buffer_to_buffer.builtin_kernel.bin"},
        {BuiltIn::BaseKernel::copyBufferRect, BuiltIn::bindfulImageStatelessBufferWide, "bindful_image_stateless_buffer_wide_copy_buffer_rect.builtin_kernel.bin"},
        {BuiltIn::BaseKernel::copyBufferRect, BuiltIn::bindlessImageStatelessBufferWide, "bindless_image_stateless_buffer_wide_copy_buffer_rect.builtin_kernel.bin"},
        {BuiltIn::BaseKernel::fillBuffer, BuiltIn::bindfulImageStatelessBufferWide, "bindful_image_stateless_buffer_wide_fill_buffer.builtin_kernel.bin"},
        {BuiltIn::BaseKernel::fillBuffer, BuiltIn::bindlessImageStatelessBufferWide, "bindless_image_stateless_buffer_wide_fill_buffer.builtin_kernel.bin"},
        {BuiltIn::BaseKernel::copyBufferToImage3d, BuiltIn::bindfulImageStatelessBufferWide, "bindful_image_stateless_buffer_wide_copy_buffer_to_image3d.builtin_kernel.bin"},
        {BuiltIn::BaseKernel::copyBufferToImage3d, BuiltIn::bindlessImageStatelessBufferWide, "bindless_image_stateless_buffer_wide_copy_buffer_to_image3d.builtin_kernel.bin"},
        {BuiltIn::BaseKernel::copyImage3dToBuffer, BuiltIn::bindfulImageStatelessBufferWide, "bindful_image_stateless_buffer_wide_copy_image3d_to_buffer.builtin_kernel.bin"},
        {BuiltIn::BaseKernel::copyImage3dToBuffer, BuiltIn::bindlessImageStatelessBufferWide, "bindless_image_stateless_buffer_wide_copy_image3d_to_buffer.builtin_kernel.bin"},
    };

    for (const auto &[baseKernel, addressingMode, filename] : wideCases) {
        auto resourceNames = BuiltIn::getResourceNames(baseKernel, addressingMode, BuiltIn::CodeType::binary, pDevice->getHardwareInfo());

        std::string expectedGeneric = filename;
        std::string expectedForRelease = deviceIpString + "_" + expectedGeneric;

        EXPECT_EQ(1u, resourceNames.size());
        EXPECT_EQ(expectedForRelease, resourceNames[0]);
    }
}

TEST_F(BuiltInSharedTest, GivenRequestedTypeIntermediateWhenGettingWideStatelessBuiltinsThenReturnForReleaseAndGenericResourceNames) {
    auto &hwInfo = *pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    std::string deviceIpString = std::to_string(hwInfo.ipVersion.architecture) + "_" + std::to_string(hwInfo.ipVersion.release) + "_" + std::to_string(hwInfo.ipVersion.revision);

    auto resourceNames = BuiltIn::getResourceNames(BuiltIn::BaseKernel::copyBufferToBuffer, BuiltIn::bindfulImageStatelessBufferWide, BuiltIn::CodeType::intermediate, pDevice->getHardwareInfo());

    std::string expectedResourceNameGeneric = "bindful_image_stateless_buffer_wide_copy_buffer_to_buffer.builtin_kernel.spv";
    std::string expectedResourceNameForRelease = deviceIpString + "_" + expectedResourceNameGeneric;

    EXPECT_EQ(2u, resourceNames.size());
    EXPECT_EQ(resourceNames[0], expectedResourceNameForRelease);
    EXPECT_EQ(resourceNames[1], expectedResourceNameGeneric);
}

class FileStorageTests : public ::testing::Test {
  protected:
    class MockFileStorage : public BuiltIn::FileStorage {
      public:
        MockFileStorage() : BuiltIn::FileStorage("root") {}
        BuiltIn::Resource loadImpl(const std::string &fullResourceName) override {
            return BuiltIn::FileStorage::loadImpl(fullResourceName);
        }
    } storage;
};

TEST_F(FileStorageTests, GivenFiledNameWhenLoadingImplKernelFromFileStorageThenValidPtrIsReturnedForExisitngKernels) {
    VariableBackup<long int> ftellReturnBackup(&NEO::IoFunctions::mockFtellReturn, 4L);
    VariableBackup<size_t> freadReturnBackup(&NEO::IoFunctions::mockFreadReturn, 4u);
    BuiltIn::Resource br = storage.loadImpl("copybuffer.cl");
    EXPECT_NE(0u, br.size);

    VariableBackup<FILE *> fopenReturnedBackup(&NEO::IoFunctions::mockFopenReturned, nullptr);
    BuiltIn::Resource bnr = storage.loadImpl("unknown.cl");
    EXPECT_EQ(0u, bnr.size);
}

TEST_F(FileStorageTests, GivenFseekToEndFailsWhenLoadingImplFromFileStorageThenEmptyResourceIsReturnedAndFileIsClosed) {
    VariableBackup<uint32_t> fcloseCalledBackup(&NEO::IoFunctions::mockFcloseCalled, 0u);
    VariableBackup<int> fseekReturnBackup(&NEO::IoFunctions::mockFseekReturn, -1);
    BuiltIn::Resource res = storage.loadImpl("file.cl");
    EXPECT_EQ(0u, res.size);
    EXPECT_EQ(1u, NEO::IoFunctions::mockFcloseCalled);
}

TEST_F(FileStorageTests, GivenFtellFailsWhenLoadingImplFromFileStorageThenEmptyResourceIsReturnedAndFileIsClosed) {
    VariableBackup<uint32_t> fcloseCalledBackup(&NEO::IoFunctions::mockFcloseCalled, 0u);
    VariableBackup<int> fseekReturnBackup(&NEO::IoFunctions::mockFseekReturn, 0);
    VariableBackup<long int> ftellReturnBackup(&NEO::IoFunctions::mockFtellReturn, -1L);
    BuiltIn::Resource res = storage.loadImpl("file.cl");
    EXPECT_EQ(0u, res.size);
    EXPECT_EQ(1u, NEO::IoFunctions::mockFcloseCalled);
}

TEST_F(FileStorageTests, GivenFseekToStartFailsWhenLoadingImplFromFileStorageThenEmptyResourceIsReturnedAndFileIsClosed) {
    VariableBackup<uint32_t> fcloseCalledBackup(&NEO::IoFunctions::mockFcloseCalled, 0u);
    VariableBackup<uint32_t> fseekCalledBackup(&NEO::IoFunctions::mockFseekCalled, 0u);
    VariableBackup<uint32_t> failAfterNFseekBackup(&NEO::IoFunctions::failAfterNFseekCount, 1u);
    VariableBackup<int> fseekReturnBackup(&NEO::IoFunctions::mockFseekReturn, 0);
    VariableBackup<long int> ftellReturnBackup(&NEO::IoFunctions::mockFtellReturn, 4L);
    BuiltIn::Resource res = storage.loadImpl("file.cl");
    EXPECT_EQ(0u, res.size);
    EXPECT_EQ(1u, NEO::IoFunctions::mockFcloseCalled);
}

TEST_F(FileStorageTests, GivenFreadReturnsFewerBytesThanExpectedWhenLoadingImplFromFileStorageThenEmptyResourceIsReturned) {
    VariableBackup<uint32_t> fcloseCalledBackup(&NEO::IoFunctions::mockFcloseCalled, 0u);
    VariableBackup<int> fseekReturnBackup(&NEO::IoFunctions::mockFseekReturn, 0);
    VariableBackup<long int> ftellReturnBackup(&NEO::IoFunctions::mockFtellReturn, 4L);
    VariableBackup<size_t> freadReturnBackup(&NEO::IoFunctions::mockFreadReturn, 2u);
    BuiltIn::Resource res = storage.loadImpl("file.cl");
    EXPECT_EQ(0u, res.size);
    EXPECT_EQ(1u, NEO::IoFunctions::mockFcloseCalled);
}

TEST_F(BuiltInSharedTest, GivenRequestedTypeSourceWhenGettingWideStatelessBuiltinsThenReturnForReleaseAndGenericResourceNames) {
    auto &hwInfo = *pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    std::string deviceIpString = std::to_string(hwInfo.ipVersion.architecture) + "_" + std::to_string(hwInfo.ipVersion.release) + "_" + std::to_string(hwInfo.ipVersion.revision);

    auto resourceNames = BuiltIn::getResourceNames(BuiltIn::BaseKernel::copyBufferToBuffer, BuiltIn::bindfulImageStatelessBufferWide, BuiltIn::CodeType::source, pDevice->getHardwareInfo());

    std::string expectedResourceNameGeneric = "copy_buffer_to_buffer.builtin_kernel.cl";
    std::string expectedResourceNameForRelease = deviceIpString + "_" + expectedResourceNameGeneric;

    EXPECT_EQ(2u, resourceNames.size());
    EXPECT_EQ(resourceNames[0], expectedResourceNameForRelease);
    EXPECT_EQ(resourceNames[1], expectedResourceNameGeneric);
}
