/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "zello_common.h"

#include <cstring>
#include <vector>

typedef ze_result_t (*pFnzexDriverImportExternalPointer)(ze_driver_handle_t, void *, size_t);
typedef ze_result_t (*pFnzexDriverReleaseImportedPointer)(ze_driver_handle_t, void *);
typedef ze_result_t (*pFnzexDriverGetHostPointerBaseAddress)(ze_driver_handle_t, void *, void **);

void executeGpuKernelAndValidate(ze_driver_handle_t &driverHandle, ze_context_handle_t &context, ze_device_handle_t &device, bool &outputValidationSuccessful) {
    ze_command_queue_handle_t cmdQueue;
    ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    ze_command_list_handle_t cmdList;

    cmdQueueDesc.ordinal = LevelZeroBlackBoxTests::getCommandQueueOrdinal(device, false);
    cmdQueueDesc.index = 0;
    cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    SUCCESS_OR_TERMINATE(zeCommandQueueCreate(context, device, &cmdQueueDesc, &cmdQueue));
    SUCCESS_OR_TERMINATE(LevelZeroBlackBoxTests::createCommandList(context, device, cmdList, false, 0));

    // Create memory
    constexpr size_t allocSize = 65536;
    uint8_t *srcBuffer = new uint8_t[allocSize];
    uint8_t *dstBuffer = new uint8_t[allocSize];

    // Initialize memory
    constexpr uint8_t val = 55;
    memset(srcBuffer, val, allocSize);
    memset(dstBuffer, 0, allocSize);

    // Get pointers to host pointer interfaces
    pFnzexDriverImportExternalPointer zexDriverImportExternalPointer = nullptr;
    SUCCESS_OR_TERMINATE(zeDriverGetExtensionFunctionAddress(driverHandle, "zexDriverImportExternalPointer", reinterpret_cast<void **>(&zexDriverImportExternalPointer)));

    pFnzexDriverReleaseImportedPointer zexDriverReleaseImportedPointer = nullptr;
    SUCCESS_OR_TERMINATE(zeDriverGetExtensionFunctionAddress(driverHandle, "zexDriverReleaseImportedPointer", reinterpret_cast<void **>(&zexDriverReleaseImportedPointer)));

    pFnzexDriverGetHostPointerBaseAddress zexDriverGetHostPointerBaseAddress = nullptr;
    SUCCESS_OR_TERMINATE(zeDriverGetExtensionFunctionAddress(driverHandle, "zexDriverGetHostPointerBaseAddress", reinterpret_cast<void **>(&zexDriverGetHostPointerBaseAddress)));

    // Import memory
    SUCCESS_OR_TERMINATE(zexDriverImportExternalPointer(driverHandle, srcBuffer, allocSize));
    SUCCESS_OR_TERMINATE(zexDriverImportExternalPointer(driverHandle, dstBuffer, allocSize));

    // Perform a GPU copy
    SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(cmdList, dstBuffer, srcBuffer, allocSize, nullptr, 0, nullptr));

    // Close list and submit for execution
    SUCCESS_OR_TERMINATE(zeCommandListClose(cmdList));
    SUCCESS_OR_TERMINATE(zeCommandQueueExecuteCommandLists(cmdQueue, 1, &cmdList, nullptr));
    SUCCESS_OR_TERMINATE(zeCommandQueueSynchronize(cmdQueue, std::numeric_limits<uint64_t>::max()));

    // Validate
    outputValidationSuccessful = LevelZeroBlackBoxTests::validate(srcBuffer, dstBuffer, allocSize);

    // Cleanup
    SUCCESS_OR_TERMINATE(zexDriverReleaseImportedPointer(driverHandle, srcBuffer));
    SUCCESS_OR_TERMINATE(zexDriverReleaseImportedPointer(driverHandle, dstBuffer));
    delete[] dstBuffer;
    delete[] srcBuffer;
    SUCCESS_OR_TERMINATE(zeCommandListDestroy(cmdList));
    SUCCESS_OR_TERMINATE(zeCommandQueueDestroy(cmdQueue));
}

void executeTwoCommandListsSharingHostPointerAndValidate(ze_context_handle_t &context, ze_device_handle_t &device, uint32_t iterations, bool &outputValidationSuccessful) {
    ze_command_queue_handle_t cmdQueue;
    ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    cmdQueueDesc.ordinal = LevelZeroBlackBoxTests::getCommandQueueOrdinal(device, false);
    cmdQueueDesc.index = 0;
    cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    SUCCESS_OR_TERMINATE(zeCommandQueueCreate(context, device, &cmdQueueDesc, &cmdQueue));

    constexpr size_t copySize = 3 * 4096 + 256;
    constexpr size_t hostPtrOffset = 64;
    std::vector<uint8_t> hostStorage(copySize + hostPtrOffset);
    uint8_t *sharedHostPtr = hostStorage.data() + hostPtrOffset;
    std::vector<uint8_t> expectedData(copySize);
    std::vector<uint8_t> readBackData(copySize);

    ze_device_mem_alloc_desc_t deviceDesc = {ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
    void *firstDeviceBuffer = nullptr;
    void *secondDeviceBuffer = nullptr;
    SUCCESS_OR_TERMINATE(zeMemAllocDevice(context, &deviceDesc, copySize, 4096, device, &firstDeviceBuffer));
    SUCCESS_OR_TERMINATE(zeMemAllocDevice(context, &deviceDesc, copySize, 4096, device, &secondDeviceBuffer));

    ze_event_pool_handle_t eventPool;
    ze_event_handle_t copyToHostDoneEvent;
    LevelZeroBlackBoxTests::createEventPoolAndEvents(context, device, eventPool, ZE_EVENT_POOL_FLAG_HOST_VISIBLE, false, nullptr, 1, &copyToHostDoneEvent, ZE_EVENT_SCOPE_FLAG_DEVICE, ZE_EVENT_SCOPE_FLAG_DEVICE);

    outputValidationSuccessful = true;
    for (uint32_t iteration = 0; iteration < iterations && outputValidationSuccessful; iteration++) {
        const uint8_t pattern = static_cast<uint8_t>(0x10 + iteration);
        memset(sharedHostPtr, 0, copySize);
        memset(expectedData.data(), pattern, copySize);
        memset(readBackData.data(), 0, copySize);
        SUCCESS_OR_TERMINATE(zeEventHostReset(copyToHostDoneEvent));

        ze_command_list_handle_t deviceToHostCmdList;
        ze_command_list_handle_t hostToDeviceCmdList;
        SUCCESS_OR_TERMINATE(LevelZeroBlackBoxTests::createCommandList(context, device, deviceToHostCmdList, false, 0));
        SUCCESS_OR_TERMINATE(LevelZeroBlackBoxTests::createCommandList(context, device, hostToDeviceCmdList, false, 0));

        SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryFill(deviceToHostCmdList, firstDeviceBuffer, &pattern, sizeof(pattern), copySize, nullptr, 0, nullptr));
        SUCCESS_OR_TERMINATE(zeCommandListAppendBarrier(deviceToHostCmdList, nullptr, 0, nullptr));
        SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(deviceToHostCmdList, sharedHostPtr, firstDeviceBuffer, copySize, copyToHostDoneEvent, 0, nullptr));
        SUCCESS_OR_TERMINATE(zeCommandListClose(deviceToHostCmdList));

        SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(hostToDeviceCmdList, secondDeviceBuffer, sharedHostPtr, copySize, nullptr, 1, &copyToHostDoneEvent));
        SUCCESS_OR_TERMINATE(zeCommandListClose(hostToDeviceCmdList));

        ze_command_list_handle_t cmdLists[] = {deviceToHostCmdList, hostToDeviceCmdList};
        SUCCESS_OR_TERMINATE(zeCommandQueueExecuteCommandLists(cmdQueue, 2, cmdLists, nullptr));
        SUCCESS_OR_TERMINATE(zeCommandQueueSynchronize(cmdQueue, std::numeric_limits<uint64_t>::max()));

        ze_command_list_handle_t readBackCmdList;
        SUCCESS_OR_TERMINATE(LevelZeroBlackBoxTests::createCommandList(context, device, readBackCmdList, false, 0));
        SUCCESS_OR_TERMINATE(zeCommandListAppendMemoryCopy(readBackCmdList, readBackData.data(), secondDeviceBuffer, copySize, nullptr, 0, nullptr));
        SUCCESS_OR_TERMINATE(zeCommandListClose(readBackCmdList));
        SUCCESS_OR_TERMINATE(zeCommandQueueExecuteCommandLists(cmdQueue, 1, &readBackCmdList, nullptr));
        SUCCESS_OR_TERMINATE(zeCommandQueueSynchronize(cmdQueue, std::numeric_limits<uint64_t>::max()));

        const bool hostPtrValid = LevelZeroBlackBoxTests::validate(expectedData.data(), sharedHostPtr, copySize);
        const bool secondDeviceBufferValid = LevelZeroBlackBoxTests::validate(expectedData.data(), readBackData.data(), copySize);
        if (!hostPtrValid || !secondDeviceBufferValid) {
            std::cerr << "Two command lists sharing host pointer: iteration " << iteration << " host pointer " << (hostPtrValid ? "valid" : "invalid")
                      << ", second device buffer " << (secondDeviceBufferValid ? "valid" : "invalid") << std::endl;
            outputValidationSuccessful = false;
        }

        SUCCESS_OR_TERMINATE(zeCommandListDestroy(readBackCmdList));
        SUCCESS_OR_TERMINATE(zeCommandListDestroy(hostToDeviceCmdList));
        SUCCESS_OR_TERMINATE(zeCommandListDestroy(deviceToHostCmdList));
    }

    SUCCESS_OR_TERMINATE(zeEventDestroy(copyToHostDoneEvent));
    SUCCESS_OR_TERMINATE(zeEventPoolDestroy(eventPool));
    SUCCESS_OR_TERMINATE(zeMemFree(context, secondDeviceBuffer));
    SUCCESS_OR_TERMINATE(zeMemFree(context, firstDeviceBuffer));
    SUCCESS_OR_TERMINATE(zeCommandQueueDestroy(cmdQueue));
}

int main(int argc, char *argv[]) {
    const std::string blackBoxName = "Zello Host Pointer";
    LevelZeroBlackBoxTests::verbose = LevelZeroBlackBoxTests::isVerbose(argc, argv);
    bool aubMode = LevelZeroBlackBoxTests::isAubMode(argc, argv);

    ze_context_handle_t context = {};
    ze_driver_handle_t driverHandle = {};
    auto devices = LevelZeroBlackBoxTests::zelloInitContextAndGetDevices(context, driverHandle);
    auto device = devices[0];

    std::vector<ze_driver_extension_properties_t> extensionVector;
    ze_driver_extension_properties_t hostImportExtension{};
    std::string extensionString = "ZEX_driver_import_host_pointer";
    std::snprintf(hostImportExtension.name, sizeof(hostImportExtension.name), "%s", extensionString.c_str());
    hostImportExtension.version = ZE_MAKE_VERSION(1, 0);
    extensionVector.push_back(hostImportExtension);
    bool extensionPresent = LevelZeroBlackBoxTests::checkExtensionIsPresent(driverHandle, extensionVector);
    if (!extensionPresent) {
        std::cerr << "Driver host import extension not present" << std::endl;
        return 1;
    }

    bool outputValidationSuccessful;

    ze_device_properties_t deviceProperties = {ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    SUCCESS_OR_TERMINATE(zeDeviceGetProperties(device, &deviceProperties));
    LevelZeroBlackBoxTests::printDeviceProperties(deviceProperties);

    executeGpuKernelAndValidate(driverHandle, context, device, outputValidationSuccessful);

    if (outputValidationSuccessful) {
        const uint32_t sharedHostPointerIterations = LevelZeroBlackBoxTests::getParamValue(argc, argv, "", "--shared-host-ptr-iterations", 4u);
        executeTwoCommandListsSharingHostPointerAndValidate(context, device, sharedHostPointerIterations, outputValidationSuccessful);
    }

    LevelZeroBlackBoxTests::printResult(aubMode, outputValidationSuccessful, blackBoxName);
    outputValidationSuccessful = aubMode ? true : outputValidationSuccessful;
    return (outputValidationSuccessful ? 0 : 1);
}
