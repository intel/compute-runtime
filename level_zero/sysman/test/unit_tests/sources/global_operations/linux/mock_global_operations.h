/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/test/common/libult/linux/drm_mock.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_ostime.h"
#include "shared/test/common/test_macros/mock_method_macros.h"

#include "level_zero/sysman/source/api/diagnostics/sysman_diagnostics.h"
#include "level_zero/sysman/source/api/firmware/sysman_firmware.h"
#include "level_zero/sysman/source/api/global_operations/linux/sysman_os_global_operations_imp.h"
#include "level_zero/sysman/source/api/global_operations/sysman_global_operations_imp.h"
#include "level_zero/sysman/source/api/ras/sysman_ras.h"
#include "level_zero/sysman/source/shared/firmware_util/sysman_firmware_util.h"
#include "level_zero/sysman/source/shared/linux/kmd_interface/sysman_kmd_interface.h"
#include "level_zero/sysman/source/shared/linux/sysman_fs_access_interface.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_hw_device_id.h"

#include <map>
#include <sstream>

namespace L0 {
namespace Sysman {
namespace ult {

const std::string vendorIntel("Intel(R) Corporation");
const std::string unknown("unknown");
const std::string intelPciId("0x8086");
const std::string deviceDir("device");
const std::string vendorFile("device/vendor");
const std::string deviceFile("device/device");
const std::string subsystemVendorFile("device/subsystem_vendor");
const std::string driverFile("device/driver");
const std::string agamaVersionFile("/sys/module/i915/agama_version");
const std::string srcVersionFile("/sys/module/i915/srcversion");
const std::string xeSrcVersionFile("/sys/module/xe/srcversion");
const std::string clientsDir("clients");
constexpr uint64_t pid1 = 1711u;
constexpr uint64_t pid2 = 1722u;
constexpr uint64_t pid3 = 1723u;
constexpr uint64_t pid4 = 1733u;
constexpr uint64_t pid6 = 1744u;
constexpr uint64_t pid7 = 1755u;
const std::string bPid4 = "<1733>";
constexpr uint64_t engineTimeSpent = 123456u;
const std::string clientId1("4");
const std::string clientId2("5");
const std::string clientId3("6");
const std::string clientId4("7");
const std::string clientId5("8");
const std::string clientId6("10");
const std::string clientId7("11");
const std::string clientId8("12");
const std::string clientId9("13");
const std::string engine0("0");
const std::string engine1("1");
const std::string engine2("2");
const std::string engine3("3");
const std::string engine6("6");
const std::string driverVersion("5.0.0-37-generic SMP mod_unload");
const std::string srcVersion("5.0.0-37");
const std::string ueventWedgedFile("/var/lib/libze_intel_gpu/wedged_file");
const std::string mockDeviceDir("devices/pci0000:89/0000:89:02.0/0000:8a:00.0/0000:8b:01.0/0000:8c:00.0");
const std::string mockFunctionResetPath(mockDeviceDir + "/reset");
const std::string mockDeviceName("/MOCK_DEVICE_NAME");
const std::string mockSlotPath("/sys/bus/pci/slots/1");
const std::string mockSlotPathAddress("/sys/bus/pci/slots/1/address");
const std::string mockRootAddress("devices");
const std::string mockCardBusPath("/sys/devices");
const std::string mockVramBadPagesFile("device/vram_bad_pages");

enum MockEnumListProcessCall {
    DEVICE_IN_USE = 0,
    DEVICE_UNUSED = 1,
    RETURN_ERROR = 2
};

struct MockGlobalOperationsEngineHandleContext : public L0::Sysman::EngineHandleContext {
    MockGlobalOperationsEngineHandleContext(L0::Sysman::OsSysman *pOsSysman) : EngineHandleContext(pOsSysman) {}
    ADDMETHOD_NOBASE_VOIDRETURN(init, (uint32_t subDeviceCount));
};

struct MockGlobalOperationsRasHandleContext : public L0::Sysman::RasHandleContext {
    MockGlobalOperationsRasHandleContext(L0::Sysman::OsSysman *pOsSysman) : RasHandleContext(pOsSysman) {}
    ADDMETHOD_NOBASE_VOIDRETURN(init, (uint32_t subDeviceCount));
};

struct MockGlobalOperationsDiagnosticsHandleContext : public L0::Sysman::DiagnosticsHandleContext {
    MockGlobalOperationsDiagnosticsHandleContext(L0::Sysman::OsSysman *pOsSysman) : DiagnosticsHandleContext(pOsSysman) {}
    ADDMETHOD_NOBASE_VOIDRETURN(init, ());
};

struct MockGlobalOperationsFirmwareHandleContext : public L0::Sysman::FirmwareHandleContext {
    MockGlobalOperationsFirmwareHandleContext(L0::Sysman::OsSysman *pOsSysman) : FirmwareHandleContext(pOsSysman) {}
    ADDMETHOD_NOBASE_VOIDRETURN(init, ());
};

struct MockGlobalOperationsSysfsAccess : public L0::Sysman::SysFsAccessInterface {

    ze_result_t mockScanDirEntriesError = ZE_RESULT_SUCCESS;
    ze_result_t mockReadError = ZE_RESULT_SUCCESS;
    ze_result_t mockBindDeviceError = ZE_RESULT_SUCCESS;
    ze_result_t mockUnbindDeviceError = ZE_RESULT_SUCCESS;

    uint32_t mockCount = 0;
    bool isRootSet = true;
    bool mockGetScannedDir4EntriesStatus = false;
    bool mockGetScannedDirPidEntriesStatus = false;
    bool mockGetScannedDirPidEntriesForClientsStatus = false;
    bool mockReadStatus = false;
    bool mockGetValUnsignedLongStatus = false;
    bool mockDeviceUnbound = false;
    bool mockFileWithEmptyLines = false;
    bool mockFileWithRepeatedEntries = false;
    bool mockFileWithNoColonEntry = false;
    bool mockFileWithOneColonEntry = false;
    bool mockFileWithNoFieldsEntry = false;
    bool mockFileWithNoSizeField = false;
    bool mockFileWithInvalidAddress = false;
    bool mockFileWithInvalidSize = false;
    bool mockFileWithNoStatus = false;
    bool mockFileWithInvalidStatus = false;
    bool mockFileWithInvalidMaxPageEntry = false;
    bool mockFileWithMaxPagesNoValue = false;
    std::string mockGpuHealthVal = "ok";
    std::string mockGpuHealthWrittenVal;
    std::string mockSocUidVal = "76f7020e2140765b";
    ze_result_t mockSocUidReadResult = ZE_RESULT_SUCCESS;
    std::map<std::string, std::string> mockFileValues;
    std::map<std::string, std::vector<std::string>> mockDirEntries;

    ze_result_t getRealPath(const std::string &file, std::string &val) override {
        if (file.compare(deviceDir) == 0) {
            val = mockDeviceDir;
        } else {
            return ZE_RESULT_ERROR_NOT_AVAILABLE;
        }
        return mockDeviceUnbound ? ZE_RESULT_ERROR_NOT_AVAILABLE : ZE_RESULT_SUCCESS;
    }

    enum class Index {
        mockSubsystemVendor,
        mockDevice,
        mockVendor,
        mockCount
    };

    ze_result_t readResult = ZE_RESULT_SUCCESS;
    std::string mockReadVal[static_cast<int>(Index::mockCount)] = {"0x8086", "0x3ea5", "0x8086"};
    ze_result_t read(const std::string file, std::string &val) override {
        if (mockReadError != ZE_RESULT_SUCCESS) {
            return mockReadError;
        }

        if (file.compare(subsystemVendorFile) == 0) {
            val = mockReadVal[static_cast<int>(Index::mockSubsystemVendor)];
        } else if (file.compare(deviceFile) == 0) {
            val = mockReadVal[static_cast<int>(Index::mockDevice)];
        } else if (file.compare(vendorFile) == 0) {
            val = mockReadVal[static_cast<int>(Index::mockVendor)];
        } else if (file.compare("clients/8/pid") == 0) {
            val = bPid4;
        } else if (file.compare("device/gpu_health") == 0) {
            val = mockGpuHealthVal;
        } else if (file.compare("device/device_uid") == 0) {
            val = mockSocUidVal;
            return mockSocUidReadResult;
        } else if (auto it = mockFileValues.find(file); it != mockFileValues.end()) {
            val = it->second;
        } else {
            return ZE_RESULT_ERROR_NOT_AVAILABLE;
        }
        return readResult;
    }

    ze_result_t read(const std::string file, uint64_t &val) override {
        if (mockReadStatus == true) {
            if (mockCount == 0) {
                mockCount++;
                return getValUnsignedLongCreatedBytesSuccess(file, val);
            }

            else {
                return ZE_RESULT_ERROR_UNKNOWN;
            }
        }

        if (mockReadError != ZE_RESULT_SUCCESS) {
            return mockReadError;
        }

        if (mockGetValUnsignedLongStatus == true) {
            return getValUnsignedLongCreatedBytesSuccess(file, val);
        }

        if ((file.compare("clients/4/pid") == 0) || (file.compare("clients/5/pid") == 0)) {
            val = pid1;
        } else if (file.compare("clients/6/pid") == 0) {
            val = pid2;
        } else if (file.compare("clients/7/pid") == 0) {
            val = pid3;
        } else if (file.compare("clients/10/pid") == 0) {
            val = pid6;
        } else if (file.compare("clients/11/pid") == 0) {
            val = pid7;
        } else if (file.compare("clients/12/pid") == 0) {
            val = pid7;
        } else if (file.compare("clients/13/pid") == 0) {
            val = pid7;
        } else if ((file.compare("clients/4/busy/0") == 0) || (file.compare("clients/4/busy/3") == 0) ||
                   (file.compare("clients/5/busy/1") == 0) || (file.compare("clients/6/busy/0") == 0) ||
                   (file.compare("clients/8/busy/1") == 0) || (file.compare("clients/8/busy/0") == 0) ||
                   (file.compare("clients/13/busy/6") == 0)) {
            val = engineTimeSpent;
        } else if ((file.compare("clients/4/busy/1") == 0) || (file.compare("clients/4/busy/2") == 0) ||
                   (file.compare("clients/5/busy/0") == 0) || (file.compare("clients/5/busy/2") == 0) ||
                   (file.compare("clients/7/busy/0") == 0) || (file.compare("clients/7/busy/2") == 0) ||
                   (file.compare("clients/5/busy/3") == 0) || (file.compare("clients/6/busy/1") == 0) ||
                   (file.compare("clients/6/busy/2") == 0) || (file.compare("clients/6/busy/3") == 0) ||
                   (file.compare("clients/8/busy/2") == 0) || (file.compare("clients/8/busy/3") == 0)) {
            val = 0;
        } else if ((file.compare("clients/4/total_device_memory_buffer_objects/created_bytes") == 0) ||
                   (file.compare("clients/5/total_device_memory_buffer_objects/created_bytes") == 0) ||
                   (file.compare("clients/6/total_device_memory_buffer_objects/created_bytes") == 0) ||
                   (file.compare("clients/8/total_device_memory_buffer_objects/created_bytes") == 0) ||
                   (file.compare("clients/10/total_device_memory_buffer_objects/created_bytes") == 0)) {
            val = 1024;
        } else if ((file.compare("clients/4/total_device_memory_buffer_objects/imported_bytes") == 0) ||
                   (file.compare("clients/5/total_device_memory_buffer_objects/imported_bytes") == 0) ||
                   (file.compare("clients/6/total_device_memory_buffer_objects/imported_bytes") == 0) ||
                   (file.compare("clients/8/total_device_memory_buffer_objects/imported_bytes") == 0) ||
                   (file.compare("clients/10/total_device_memory_buffer_objects/imported_bytes") == 0)) {
            val = 512;
        } else if (file.compare("clients/7/total_device_memory_buffer_objects/created_bytes") == 0) {
            return ZE_RESULT_ERROR_UNKNOWN;
        } else if (file.compare("clients/7/total_device_memory_buffer_objects/imported_bytes") == 0) {
            return ZE_RESULT_ERROR_NOT_AVAILABLE;
        } else if (file.compare("clients/13/total_device_memory_buffer_objects/imported_bytes") == 0) {
            return ZE_RESULT_ERROR_UNKNOWN;
        } else {
            return ZE_RESULT_ERROR_NOT_AVAILABLE;
        }
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t getValUnsignedLongCreatedBytesSuccess(const std::string file, uint64_t &val) {
        if ((file.compare("clients/4/pid") == 0) || (file.compare("clients/5/pid") == 0)) {
            val = pid1;
        } else if (file.compare("clients/6/pid") == 0) {
            val = pid2;
        } else if ((file.compare("clients/4/busy/0") == 0) || (file.compare("clients/4/busy/3") == 0) ||
                   (file.compare("clients/5/busy/1") == 0) || (file.compare("clients/6/busy/0") == 0) ||
                   (file.compare("clients/8/busy/1") == 0) || (file.compare("clients/8/busy/0") == 0)) {
            val = engineTimeSpent;
        } else if ((file.compare("clients/4/busy/1") == 0) || (file.compare("clients/4/busy/2") == 0) ||
                   (file.compare("clients/5/busy/0") == 0) || (file.compare("clients/5/busy/2") == 0) ||
                   (file.compare("clients/7/busy/0") == 0) || (file.compare("clients/7/busy/2") == 0) ||
                   (file.compare("clients/5/busy/3") == 0) || (file.compare("clients/6/busy/1") == 0) ||
                   (file.compare("clients/6/busy/2") == 0) || (file.compare("clients/6/busy/3") == 0) ||
                   (file.compare("clients/8/busy/2") == 0) || (file.compare("clients/8/busy/3") == 0)) {
            val = 0;
        } else if ((file.compare("clients/4/total_device_memory_buffer_objects/created_bytes") == 0) ||
                   (file.compare("clients/5/total_device_memory_buffer_objects/created_bytes") == 0) ||
                   (file.compare("clients/6/total_device_memory_buffer_objects/created_bytes") == 0) ||
                   (file.compare("clients/8/total_device_memory_buffer_objects/created_bytes") == 0) ||
                   (file.compare("clients/7/total_device_memory_buffer_objects/created_bytes") == 0)) {
            val = 1024;
        } else if ((file.compare("clients/4/total_device_memory_buffer_objects/imported_bytes") == 0) ||
                   (file.compare("clients/5/total_device_memory_buffer_objects/imported_bytes") == 0) ||
                   (file.compare("clients/6/total_device_memory_buffer_objects/imported_bytes") == 0) ||
                   (file.compare("clients/8/total_device_memory_buffer_objects/imported_bytes") == 0)) {
            val = 512;
        } else if (file.compare("clients/7/total_device_memory_buffer_objects/imported_bytes") == 0) {
            return ZE_RESULT_ERROR_NOT_AVAILABLE;
        } else {
            return ZE_RESULT_ERROR_NOT_AVAILABLE;
        }
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t getScannedDir4Entries(const std::string path, std::vector<std::string> &list) {
        if (path.compare(clientsDir) == 0) {
            list.push_back(clientId1);
            list.push_back(clientId2);
            list.push_back(clientId3);
            list.push_back(clientId4);
            list.push_back(clientId5);
            list.push_back(clientId6);
        } else if ((path.compare("clients/4/busy") == 0) || (path.compare("clients/5/busy") == 0) ||
                   (path.compare("clients/6/busy") == 0) || (path.compare("clients/7/busy") == 0) ||
                   (path.compare("clients/8/busy") == 0)) {
            list.push_back(engine0);
            list.push_back(engine1);
            list.push_back(engine2);
            list.push_back(engine3);
        } else {
            return ZE_RESULT_ERROR_NOT_AVAILABLE;
        }
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t scanDirEntries(const std::string path, std::vector<std::string> &list) override {
        if (mockScanDirEntriesError != ZE_RESULT_SUCCESS) {
            return mockScanDirEntriesError;
        }

        if (mockGetScannedDir4EntriesStatus == true) {
            return getScannedDir4Entries(path, list);
        }

        if (mockGetScannedDirPidEntriesStatus == true) {
            return getScannedDirPidEntries(path, list);
        }

        if (mockGetScannedDirPidEntriesForClientsStatus == true) {
            return getScannedDirPidEntiresForClients(path, list);
        }

        if (auto it = mockDirEntries.find(path); it != mockDirEntries.end()) {
            list = it->second;
            return ZE_RESULT_SUCCESS;
        }

        if (path.compare(clientsDir) == 0) {
            list.push_back(clientId1);
            list.push_back(clientId2);
            list.push_back(clientId3);
            list.push_back(clientId5);
            list.push_back(clientId6);
            list.push_back(clientId7);
        } else if ((path.compare("clients/4/busy") == 0) || (path.compare("clients/5/busy") == 0) ||
                   (path.compare("clients/6/busy") == 0) || (path.compare("clients/8/busy") == 0)) {
            list.push_back(engine0);
            list.push_back(engine1);
            list.push_back(engine2);
            list.push_back(engine3);
        } else {
            return ZE_RESULT_ERROR_NOT_AVAILABLE;
        }
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t getScannedDirPidEntries(const std::string path, std::vector<std::string> &list) {
        if (path.compare(clientsDir) == 0) {
            list.push_back(clientId8);
        } else if (path.compare("clients/12/busy") == 0) {
            return ZE_RESULT_ERROR_UNKNOWN;
        }
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t getScannedDirPidEntiresForClients(const std::string path, std::vector<std::string> &list) {
        if (path.compare(clientsDir) == 0) {
            list.push_back(clientId9);
        } else if (path.compare("clients/13/busy") == 0) {
            list.push_back(engine6);
        }
        return ZE_RESULT_SUCCESS;
    }

    bool isMyDeviceFile(const std::string dev) override {
        if (dev.compare(mockDeviceName) == 0) {
            return true;
        }
        return false;
    }

    bool isRootUser() override {
        if (isRootSet == true) {
            return true;
        } else {
            return false;
        }
    }

    ze_result_t unbindDevice(const std::string &gpuUnbindEntry, const std::string &device) override {
        if (mockUnbindDeviceError != ZE_RESULT_SUCCESS) {
            return mockUnbindDeviceError;
        }

        mockDeviceUnbound = true;

        return ZE_RESULT_SUCCESS;
    }

    ze_result_t bindDevice(const std::string &gpuBindEntry, const std::string &device) override {
        if (mockBindDeviceError != ZE_RESULT_SUCCESS) {
            return mockBindDeviceError;
        }

        mockDeviceUnbound = false;

        return ZE_RESULT_SUCCESS;
    }

    ze_result_t read(const std::string file, std::vector<std::string> &val) override {
        val.clear();
        if (mockReadError != ZE_RESULT_SUCCESS) {
            return mockReadError;
        }

        if (file.compare(mockVramBadPagesFile) == 0) {
            if (mockFileWithEmptyLines == true) {
                val.push_back("");
            } else if (mockFileWithRepeatedEntries == true) {
                val.push_back("max_pages : 10000");
                val.push_back("0x00001234 : 0x00001000 : R");
                val.push_back("0x00001234 : 0x00001000 : R");
            } else if (mockFileWithNoColonEntry == true) {
                val.push_back("0x00001234 0x00001000 R");
            } else if (mockFileWithOneColonEntry == true) {
                val.push_back("0x00001234 : 0x00001000");
            } else if (mockFileWithNoFieldsEntry == true) {
                val.push_back(" : : R");
            } else if (mockFileWithNoSizeField == true) {
                val.push_back("0x00001234 :: R");
            } else if (mockFileWithInvalidAddress == true) {
                val.push_back("INVALID : 0x00001000 : R");
            } else if (mockFileWithInvalidSize == true) {
                val.push_back("0x00001234 : INVALID : R");
            } else if (mockFileWithNoStatus == true) {
                val.push_back("0x00001234 : 0x00001000 : ");
            } else if (mockFileWithInvalidStatus == true) {
                val.push_back("0x00001234 : 0x00001000 : X");
            } else if (mockFileWithInvalidMaxPageEntry == true) {
                val.push_back("max_pages 10000");
            } else if (mockFileWithMaxPagesNoValue == true) {
                val.push_back("max_pages :");
            } else {
                val.push_back("max_pages : 10000");
                val.push_back("0x00001234 : 0x00001000 : R");
                val.push_back("0x00005678 : 0x00001000 : P");
                val.push_back("0x00007890 : 0x00001000 : F");
            }
        }
        return ZE_RESULT_SUCCESS;
    }

    MockGlobalOperationsSysfsAccess() = default;

    ze_result_t mockWriteError = ZE_RESULT_SUCCESS;
    ze_result_t writeResult = ZE_RESULT_SUCCESS;
    ze_result_t write(const std::string &file, std::string_view val) override {
        if (mockWriteError != ZE_RESULT_SUCCESS) {
            return mockWriteError;
        }
        if (file.compare("device/gpu_health") == 0) {
            mockGpuHealthWrittenVal = std::string(val);
        }
        return writeResult;
    }

    ADDMETHOD_NOBASE(fileExists, bool, true, (const std::string file));
};

struct MockGlobalOperationsProcfsAccess : public L0::Sysman::ProcFsAccessInterface {

    const ::pid_t extraPid = 4;
    const int extraFd = 5;
    const int extraFd1 = 6;
    const ::pid_t extraChildPid = 7;
    const int extraChildFd = 8;
    const int extraChildFd1 = 9;
    std::vector<::pid_t> pidList = {1, 2, 3};
    std::vector<int> fdList = {0, 1, 2};
    ::pid_t ourDevicePid = 0;
    int ourDeviceFd = 0;
    int ourDeviceFd1 = 0;
    ::pid_t ourDeviceChildPid = 0;
    int ourDeviceChildFd = 0;
    int ourDeviceChildFd1 = 0;

    std::vector<MockEnumListProcessCall> mockListProcessCall{};
    std::vector<bool> isRepeated{};
    ze_result_t listProcessesResult = ZE_RESULT_SUCCESS;
    uint32_t listProcessCalled = 0u;
    ze_result_t listProcesses(std::vector<::pid_t> &list) override {
        listProcessCalled++;
        list = pidList;

        if (!mockListProcessCall.empty()) {
            MockEnumListProcessCall mockListProcessCallValue = mockListProcessCall.front();
            if (mockListProcessCallValue == MockEnumListProcessCall::DEVICE_IN_USE) {
                if (ourDevicePid) {
                    list.push_back(ourDevicePid);
                }
                if (ourDeviceChildPid) {
                    list.push_back(ourDeviceChildPid);
                }
            }

            else if (mockListProcessCallValue == MockEnumListProcessCall::DEVICE_UNUSED) {
            }

            else if (mockListProcessCallValue == MockEnumListProcessCall::RETURN_ERROR) {
                listProcessesResult = ZE_RESULT_ERROR_NOT_AVAILABLE;
            }

            if (!isRepeated.empty()) {
                if (isRepeated.front() == false) {
                    mockListProcessCall.erase(mockListProcessCall.begin());
                    isRepeated.erase(isRepeated.begin());
                }
            }
        }
        return listProcessesResult;
    }

    ::pid_t myProcessId() override {
        return ::getpid();
    }

    ze_result_t mockGetFileDescriptorsError = ZE_RESULT_SUCCESS;
    ze_result_t getFileDescriptorsResult = ZE_RESULT_SUCCESS;
    ze_result_t getFileDescriptors(const ::pid_t pid, std::vector<int> &list) override {
        list.clear();

        if (mockGetFileDescriptorsError != ZE_RESULT_SUCCESS) {
            getFileDescriptorsResult = mockGetFileDescriptorsError;
            mockGetFileDescriptorsError = ZE_RESULT_SUCCESS;
            return getFileDescriptorsResult;
        }

        list = fdList;
        if (ourDevicePid == pid) {
            list.push_back(ourDeviceFd);
            if (ourDeviceFd1) {
                list.push_back(ourDeviceFd1);
            }
        }
        if (ourDeviceChildPid && (ourDeviceChildPid == pid)) {
            list.push_back(ourDeviceChildFd);
            if (ourDeviceChildFd1) {
                list.push_back(ourDeviceChildFd1);
            }
        }
        return getFileDescriptorsResult;
    }

    ze_result_t mockGetFileNameError = ZE_RESULT_SUCCESS;
    ze_result_t getFileNameResult = ZE_RESULT_SUCCESS;
    ze_result_t getFileName(const ::pid_t pid, const int fd, std::string &val) override {
        if (mockGetFileNameError != ZE_RESULT_SUCCESS) {
            return mockGetFileNameError;
        }

        if (pid == ourDevicePid && ((fd == ourDeviceFd) || (ourDeviceFd1 && (fd == ourDeviceFd1)))) {
            val = mockDeviceName;
        } else if (ourDeviceChildPid && (pid == ourDeviceChildPid) && ((fd == ourDeviceChildFd) || (ourDeviceChildFd1 && (fd == ourDeviceChildFd1)))) {
            val = mockDeviceName;
        } else {
            // return fake filenames for other file descriptors
            val = std::string("/FILENAME") + std::to_string(fd);
        }
        return getFileNameResult;
    }

    bool isAlive(const ::pid_t pid) override {
        if (pid == ourDevicePid) {
            return true;
        }
        return false;
    }

    bool mockNoKill = false;
    void kill(const ::pid_t pid) override {
        if (mockNoKill == true) {
            return;
        }
        ourDevicePid = 0;
    }

    MockGlobalOperationsProcfsAccess() = default;
};

struct MockGlobalOperationsFsAccess : public L0::Sysman::FsAccessInterface {
    ze_result_t mockReadError = ZE_RESULT_SUCCESS;
    ze_result_t readResult = ZE_RESULT_SUCCESS;
    std::string mockReadVal = "";
    std::string mockFlrValue = "";
    std::string mockColdResetValue = "unknown";
    std::string mockWarmResetValue = "unknown";
    std::string mockFdoModeValue = "disabled";
    std::string mockSurvivabilityModeValue = "";
    std::string mockAlertReason = "none";
    ze_result_t mockAlertReasonReadResult = ZE_RESULT_SUCCESS;
    bool mockDevicePciPathAccessible = true;
    bool mockDriverLoaded = true;
    bool mockExposeClientIdInFdInfo = true;
    uint64_t mockClientIdForFirstFd = 1;
    uint64_t mockClientIdForSecondFd = 2;
    uint64_t mockClientIdForChildFirstFd = 3;
    uint64_t mockClientIdForChildSecondFd = 4;
    std::map<::pid_t, uint64_t> mockProcessStartTime = {};
    std::map<::pid_t, std::vector<std::string>> mockStatFileContents = {};
    std::string mockProcessName = "(gpu app)";

    std::string buildStatFileLine(const ::pid_t pid, const std::string &processName, const std::string &startTime) {
        constexpr uint32_t fieldsBetweenProcessStateAndStartTime = 18u;
        std::ostringstream statFileLine;
        statFileLine << pid << " " << processName << " S";
        for (uint32_t fieldIndex = 0; fieldIndex < fieldsBetweenProcessStateAndStartTime; fieldIndex++) {
            statFileLine << " 0";
        }
        statFileLine << " " << startTime << " 0 0";
        return statFileLine.str();
    }

    bool directoryExists(const std::string path) override {
        return mockDevicePciPathAccessible;
    }

    // The driver symlink is resolved by absolute path through FsAccess, so the
    // per-device sysfs interface must not be involved here.
    ze_result_t readSymLink(const std::string path, std::string &buf) override {
        if (path.find("/driver") != std::string::npos) {
            if (!mockDriverLoaded) {
                return ZE_RESULT_ERROR_NOT_AVAILABLE;
            }
            buf = "../../../../../../bus/pci/drivers/xe";
            return ZE_RESULT_SUCCESS;
        }
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    }

    ze_result_t read(const std::string file, std::string &val) override {
        if (mockReadError != ZE_RESULT_SUCCESS) {
            return mockReadError;
        }

        if (file.find("/survivability_info/fdo_mode") != std::string::npos) {
            val = mockFdoModeValue;
            return readResult;
        }

        if (file.find("/survivability_mode") != std::string::npos) {
            val = mockSurvivabilityModeValue;
            return readResult;
        }

        if (file.compare(mockSlotPathAddress) == 0) {
            val = mockRootAddress;
            return ZE_RESULT_SUCCESS;
        }

        if (mockReadVal == srcVersion) {
            if ((file.compare(srcVersionFile) == 0) || (file.compare(xeSrcVersionFile) == 0)) {
                val = mockReadVal;
                readResult = ZE_RESULT_SUCCESS;
                return readResult;
            }
        } else if (mockReadVal == driverVersion) {
            if (file.compare(agamaVersionFile) == 0) {
                val = mockReadVal;
                readResult = ZE_RESULT_SUCCESS;
                return readResult;
            }
        } else {
            readResult = ZE_RESULT_ERROR_NOT_AVAILABLE;
        }
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    }

    ze_result_t read(std::string file, std::vector<std::string> &val) override {
        if (mockReadError != ZE_RESULT_SUCCESS) {
            return mockReadError;
        }

        if (file.find("/amc_alert_reason") != std::string::npos) {
            if (mockAlertReasonReadResult != ZE_RESULT_SUCCESS) {
                return mockAlertReasonReadResult;
            }
            if (!mockAlertReason.empty()) {
                val.push_back(mockAlertReason);
            }
            return ZE_RESULT_SUCCESS;
        }

        const std::string procFsDir("/proc/");
        const std::string statFileSuffix("/stat");
        if (file.starts_with(procFsDir) && file.ends_with(statFileSuffix) &&
            (file.size() > (procFsDir.size() + statFileSuffix.size()))) {
            ::pid_t pid = 0;
            std::istringstream pidStream(file.substr(procFsDir.size(), file.size() - procFsDir.size() - statFileSuffix.size()));
            pidStream >> pid;
            auto statFileContents = mockStatFileContents.find(pid);
            if (statFileContents != mockStatFileContents.end()) {
                val = statFileContents->second;
                return ZE_RESULT_SUCCESS;
            }

            auto startTime = mockProcessStartTime.find(pid);
            if (startTime == mockProcessStartTime.end()) {
                return ZE_RESULT_ERROR_NOT_AVAILABLE;
            }

            val.push_back(buildStatFileLine(pid, mockProcessName, std::to_string(startTime->second)));
            return ZE_RESULT_SUCCESS;
        }

        if (file == "/proc/4/fdinfo/5") {
            val.push_back("pos: 0");
            val.push_back("flags: 02100002");
            if (mockExposeClientIdInFdInfo) {
                val.push_back("drm-client-id: " + std::to_string(mockClientIdForFirstFd));
            }
            val.push_back("drm-total-vram0: 120 MiB");
            val.push_back("drm-total-vram1: 50 KiB");
            val.push_back("drm-total-system: 125 MiB");
            val.push_back("drm-shared-vram0: 120 MiB");
            val.push_back("drm-shared-vram1: 80 MiB");
            val.push_back("drm-shared-system: 16 MiB");
            val.push_back("drm-active-system: 110 MiB");
            val.push_back("drm-resident-system: 125 MiB");
            val.push_back("drm-total-stolen-system: 0");
            val.push_back("drm-shared-stolen-system: 0");
            val.push_back("drm-cycles-bcs: 200");
            val.push_back("drm-total-cycles-bcs: 220000000");
            val.push_back("drm-engine-capacity-bcs: 16");
            val.push_back("drm-cycles-ccs: 100");
            val.push_back("drm-total-cycles-ccs: 220000000");
            val.push_back("drm-engine-capacity-ccs: 2");
        }
        if (file == "/proc/4/fdinfo/6") {
            val.push_back("pos: 0");
            val.push_back("flags: 02100002");
            if (mockExposeClientIdInFdInfo) {
                val.push_back("drm-client-id: " + std::to_string(mockClientIdForSecondFd));
            }
            val.push_back("drm-total-vram0: 534 ");
            val.push_back("drm-total-vram1: 50 MiB");
            val.push_back("drm-total-system: 125 MiB");
            val.push_back("drm-shared-vram0: 120 KiB");
            val.push_back("drm-shared-vram1: 689");
            val.push_back("drm-shared-system: 16 MiB");
            val.push_back("drm-active-system: 110 MiB");
            val.push_back("drm-resident-system: 125 MiB");
            val.push_back("drm-total-stolen-system: 0");
            val.push_back("drm-shared-stolen-system: 0");
            val.push_back("drm-cycles-bcs: 200");
            val.push_back("drm-total-cycles-bcs: 220000000");
            val.push_back("drm-engine-capacity-bcs: 16");
            val.push_back("drm-cycles-ccs: 0");
            val.push_back("drm-total-cycles-ccs: 0");
            val.push_back("drm-engine-capacity-ccs: 2");
        }
        // An fd inherited through fork() reads back the same contents as the fd it was inherited from
        if (file == "/proc/7/fdinfo/8") {
            val.push_back("pos: 0");
            val.push_back("flags: 02100002");
            if (mockExposeClientIdInFdInfo) {
                val.push_back("drm-client-id: " + std::to_string(mockClientIdForChildFirstFd));
            }
            val.push_back("drm-total-vram0: 120 MiB");
            val.push_back("drm-total-vram1: 50 KiB");
            val.push_back("drm-shared-vram0: 120 MiB");
            val.push_back("drm-shared-vram1: 80 MiB");
            val.push_back("drm-cycles-bcs: 200");
            val.push_back("drm-total-cycles-bcs: 220000000");
            val.push_back("drm-engine-capacity-bcs: 16");
            val.push_back("drm-cycles-ccs: 100");
            val.push_back("drm-total-cycles-ccs: 220000000");
            val.push_back("drm-engine-capacity-ccs: 2");
        }
        if (file == "/proc/7/fdinfo/9") {
            val.push_back("pos: 0");
            val.push_back("flags: 02100002");
            if (mockExposeClientIdInFdInfo) {
                val.push_back("drm-client-id: " + std::to_string(mockClientIdForChildSecondFd));
            }
            val.push_back("drm-total-vram0: 10 MiB");
            val.push_back("drm-shared-vram0: 5 MiB");
            val.push_back("drm-cycles-ccs: 100");
            val.push_back("drm-total-cycles-ccs: 220000000");
            val.push_back("drm-engine-capacity-ccs: 2");
        }
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t mockWriteError = ZE_RESULT_SUCCESS;
    ze_result_t writeResult = ZE_RESULT_SUCCESS;
    ze_result_t write(const std::string &file, std::string_view val) override {
        if (mockWriteError != ZE_RESULT_SUCCESS) {
            return mockWriteError;
        }

        if (file.compare(mockFunctionResetPath) == 0) {
            mockFlrValue = val;
        } else if (file.compare(mockSlotPath + "/power") == 0) {
            if (val.compare("0") == 0) {
                mockColdResetValue = val;
            } else if ((val.compare("1") == 0) && mockColdResetValue.compare("0") == 0) {
                mockColdResetValue = val;
            }
        } else if (file.compare(mockCardBusPath + "/remove") == 0) {
            mockWarmResetValue = val;
        }
        return writeResult;
    }

    ze_result_t listDirectory(const std::string directory, std::vector<std::string> &listOfslots) override {
        listOfslots.push_back("1");
        return ZE_RESULT_SUCCESS;
    }

    ADDMETHOD_NOBASE(canWrite, ze_result_t, ZE_RESULT_SUCCESS, (const std::string file));
    MockGlobalOperationsFsAccess() = default;
};

struct MockGlobalOpsFwInterface : public L0::Sysman::FirmwareUtil {
    ze_result_t mockIfrError = ZE_RESULT_SUCCESS;
    ze_result_t mockIfrResult = ZE_RESULT_SUCCESS;
    bool mockIfrStatus = true;
    ze_result_t fwIfrApplied(bool &ifrStatus) override {
        if (mockIfrError != ZE_RESULT_SUCCESS) {
            return mockIfrError;
        }

        ifrStatus = mockIfrStatus;
        return mockIfrResult;
    }
    MockGlobalOpsFwInterface() = default;

    ADDMETHOD_NOBASE(fwDeviceInit, ze_result_t, ZE_RESULT_SUCCESS, (void));
    ADDMETHOD_NOBASE(getFwVersion, ze_result_t, ZE_RESULT_SUCCESS, (std::string fwType, std::string &firmwareVersion));
    ADDMETHOD_NOBASE(getFlashFirmwareProgress, ze_result_t, ZE_RESULT_SUCCESS, (uint32_t *pCompletionPercent));
    ADDMETHOD_NOBASE(flashFirmware, ze_result_t, ZE_RESULT_SUCCESS, (std::string fwType, void *pImage, uint32_t size));
    ADDMETHOD_NOBASE(fwSupportedDiagTests, ze_result_t, ZE_RESULT_SUCCESS, (std::vector<std::string> & supportedDiagTests));
    ADDMETHOD_NOBASE(fwRunDiagTests, ze_result_t, ZE_RESULT_SUCCESS, (std::string & osDiagType, zes_diag_result_t *pResult));
    ADDMETHOD_NOBASE(fwGetMemoryErrorCount, ze_result_t, ZE_RESULT_SUCCESS, (zes_ras_error_type_t category, uint32_t subDeviceCount, uint32_t subDeviceId, uint64_t &count));
    ADDMETHOD_NOBASE(fwGetEccAvailable, ze_result_t, ZE_RESULT_SUCCESS, (ze_bool_t * pAvailable));
    ADDMETHOD_NOBASE(fwGetEccConfigurable, ze_result_t, ZE_RESULT_SUCCESS, (ze_bool_t * pConfigurable));
    ADDMETHOD_NOBASE(fwGetEccConfig, ze_result_t, ZE_RESULT_SUCCESS, (uint8_t *currentState, uint8_t *pendingState, uint8_t *defaultState));
    ADDMETHOD_NOBASE(fwSetEccConfig, ze_result_t, ZE_RESULT_SUCCESS, (uint8_t newState, uint8_t *currentState, uint8_t *pendingState));
    ADDMETHOD_NOBASE(fwSetGfspConfig, ze_result_t, ZE_RESULT_SUCCESS, (uint32_t gfspHeciCmdCode, std::vector<uint8_t> inBuf, std::vector<uint8_t> &outBuf));
    ADDMETHOD_NOBASE(fwGetGfspConfig, ze_result_t, ZE_RESULT_SUCCESS, (uint32_t gfspHeciCmdCode, std::vector<uint8_t> &outBuf));
    ADDMETHOD_NOBASE_VOIDRETURN(getDeviceSupportedFwTypes, (std::vector<std::string> & fwTypes));
    ADDMETHOD_NOBASE_VOIDRETURN(fwGetMemoryHealthIndicator, (zes_mem_health_t * health));
    ADDMETHOD_NOBASE_VOIDRETURN(getLateBindingSupportedFwTypes, (std::vector<std::string> & fwTypes));

    ze_result_t mockSerialNumberError = ZE_RESULT_SUCCESS;
    std::array<uint8_t, IGSC_MAX_OEM_SN_LENGTH> mockSerialNumberData = {};
    uint16_t mockSerialNumberLen = 0;

    ze_result_t fwGetSerialNumber(std::array<uint8_t, IGSC_MAX_OEM_SN_LENGTH> &serialNumber, uint16_t &serialNumberLen) override {
        if (mockSerialNumberError != ZE_RESULT_SUCCESS) {
            return mockSerialNumberError;
        }
        serialNumber = mockSerialNumberData;
        serialNumberLen = mockSerialNumberLen;
        return ZE_RESULT_SUCCESS;
    }
};

struct MockGlobalOpsLinuxSysmanImp : public L0::Sysman::LinuxSysmanImp {
    using LinuxSysmanImp::pFsAccess;
    using LinuxSysmanImp::pProcfsAccess;
    using LinuxSysmanImp::pSysfsAccess;
    using LinuxSysmanImp::pSysmanKmdInterface;
    MockGlobalOpsLinuxSysmanImp(L0::Sysman::SysmanDeviceImp *pParentSysmanDeviceImp) : LinuxSysmanImp(pParentSysmanDeviceImp) {}
    std::vector<int> fdList = {0, 1, 2};
    ::pid_t ourDevicePid = 0;
    int ourDeviceFd = 0;
    ze_result_t mockError = ZE_RESULT_SUCCESS;
    ze_result_t mockInitDeviceError = ZE_RESULT_SUCCESS;
    void getPidFdsForOpenDevice(const ::pid_t pid, std::vector<int> &deviceFds) override {
        if (ourDevicePid) {
            deviceFds.push_back(ourDeviceFd);
        }
    }
    ze_result_t osWarmReset() override {
        if (mockError != ZE_RESULT_SUCCESS) {
            return mockError;
        }
        return ZE_RESULT_SUCCESS;
    }
    ze_result_t osColdReset() override {
        if (mockError != ZE_RESULT_SUCCESS) {
            return mockError;
        }
        return ZE_RESULT_SUCCESS;
    }
    void setMockError(ze_result_t result) {
        mockError = result;
    }
    void setMockInitDeviceError(ze_result_t result) {
        mockInitDeviceError = result;
    }
    ze_result_t reInitSysmanDeviceResources() override {
        if (mockInitDeviceError != ZE_RESULT_SUCCESS) {
            return mockInitDeviceError;
        }
        return ZE_RESULT_SUCCESS;
    }
};

constexpr int mockFdGlobalOperations = 33;

// Mirrors SysmanHwDeviceIdDrm: sysman keeps the device node closed while idle, so
// the descriptor is valid only for the lifetime of a scoped single instance.
// Callers that read the descriptor without acquiring one observe -1.
class MockGlobalOpsSysmanHwDeviceIdDrm : public L0::Sysman::SysmanHwDeviceIdDrm {
  public:
    using L0::Sysman::SysmanHwDeviceIdDrm::SysmanHwDeviceIdDrm;

    int openFileDescriptor() override {
        fileDescriptor = mockFdGlobalOperations;
        return fileDescriptor;
    }

    int closeFileDescriptor() override {
        fileDescriptor = -1;
        return 0;
    }
};

class DrmGlobalOpsMock : public Drm {
  public:
    DrmGlobalOpsMock(RootDeviceEnvironment &rootDeviceEnvironment) : Drm(std::make_unique<MockGlobalOpsSysmanHwDeviceIdDrm>(-1, ""), rootDeviceEnvironment) {}
    using Drm::setupIoctlHelper;
    int ioctlRetVal = 0;
    int ioctlErrno = 0;
    int ioctl(DrmIoctl request, void *arg) override {
        return ioctlRetVal;
    }
    int getErrno() override { return ioctlErrno; }
};

class PublicLinuxGlobalOperationsImp : public L0::Sysman::LinuxGlobalOperationsImp {
  public:
    using LinuxGlobalOperationsImp::pLinuxSysmanImp;
    using LinuxGlobalOperationsImp::pProcfsAccess;
    using LinuxGlobalOperationsImp::pSysfsAccess;
    using LinuxGlobalOperationsImp::resetTimeout;
};

} // namespace ult
} // namespace Sysman
} // namespace L0
