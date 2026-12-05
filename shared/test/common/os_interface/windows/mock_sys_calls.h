/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/os_interface/windows/sys_calls.h"

#include <atomic>

using mockCreateEventClbT = HANDLE (*)(LPSECURITY_ATTRIBUTES lpEventAttributes, BOOL bManualReset, BOOL bInitialState, LPCSTR lpName, void *data);
inline mockCreateEventClbT mockCreateEventClb = nullptr;
inline void *mockCreateEventClbData = nullptr;

using mockCloseHandleClbT = BOOL (*)(HANDLE hObject, void *data);
inline mockCloseHandleClbT mockCloseHandleClb = nullptr;
inline void *mockCloseHandleClbData = nullptr;

constexpr uintptr_t dummyHandle = static_cast<uintptr_t>(0x7);
inline HMODULE handleValue = reinterpret_cast<HMODULE>(dummyHandle);

template <typename CallbackT>
struct MockGlobalSysCallRestorer {
    MockGlobalSysCallRestorer(CallbackT &globalClb, void *&globalClbData)
        : globalClb(globalClb), globalClbData(globalClbData) {
        callbackPrev = globalClb;
        callbackData = globalClbData;
    }
    ~MockGlobalSysCallRestorer() {
        if (restoreOnDtor) {
            globalClb = callbackPrev;
            globalClbData = callbackData;
        }
    }
    MockGlobalSysCallRestorer(const MockGlobalSysCallRestorer &rhs) = delete;
    MockGlobalSysCallRestorer &operator=(const MockGlobalSysCallRestorer &rhs) = delete;
    MockGlobalSysCallRestorer(MockGlobalSysCallRestorer &&rhs) noexcept
        : globalClb(rhs.globalClb), globalClbData(rhs.globalClbData) {
        callbackPrev = rhs.callbackPrev;
        callbackData = rhs.callbackData;
        rhs.restoreOnDtor = false;
    }
    MockGlobalSysCallRestorer &operator=(MockGlobalSysCallRestorer &&rhs) = delete;

    CallbackT callbackPrev, &globalClb;
    void *callbackData, *&globalClbData;
    bool restoreOnDtor = true;
};

template <typename CallbackT>
MockGlobalSysCallRestorer<CallbackT> changeSysCallMock(CallbackT &globalClb, void *&globalClbData,
                                                       CallbackT mockCallback, void *mockCallbackData) {
    MockGlobalSysCallRestorer<CallbackT> ret{globalClb, globalClbData};
    globalClb = mockCallback;
    globalClbData = mockCallbackData;
    return ret;
}

namespace NEO {

namespace SysCalls {

extern size_t closeHandleCalled;
extern BOOL getPhysicallyInstalledSystemMemoryRetVal;
extern ULONGLONG physicallyInstalledSystemMemoryInKilobytes;
extern std::string getProcessNameResult;

extern HANDLE (*sysCallsCreateFile)(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
extern BOOL (*sysCallsDeviceIoControl)(HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize, LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned, LPOVERLAPPED lpOverlapped);
extern CONFIGRET (*sysCallsCmGetDeviceInterfaceListSize)(PULONG pulLen, LPGUID interfaceClassGuid, DEVINSTID_W pDeviceID, ULONG ulFlags);
extern CONFIGRET (*sysCallsCmGetDeviceInterfaceList)(LPGUID interfaceClassGuid, DEVINSTID_W pDeviceID, PZZWSTR buffer, ULONG bufferLen, ULONG ulFlags);
extern CONFIGRET (*sysCallsCmGetDeviceIdSize)(PULONG pulLen, DEVINST dnDevInst, ULONG ulFlags);
extern CONFIGRET (*sysCallsCmGetDeviceId)(DEVINST dnDevInst, PWSTR buffer, ULONG bufferLen, ULONG ulFlags);
extern CONFIGRET (*sysCallsCmGetChild)(PDEVINST pdnDevInst, DEVINST dnDevInst, ULONG ulFlags);
extern CONFIGRET (*sysCallsCmGetSibling)(PDEVINST pdnDevInst, DEVINST dnDevInst, ULONG ulFlags);
extern BOOL (*sysCallsSetupDiGetDeviceRegistryProperty)(HDEVINFO deviceInfoSet, PSP_DEVINFO_DATA deviceInfoData, DWORD property, PDWORD propertyRegDataType, PBYTE propertyBuffer, DWORD propertyBufferSize, PDWORD requiredSize);
extern BOOL (*sysCallsSetupDiOpenDeviceInfo)(HDEVINFO deviceInfoSet, PCWSTR deviceInstanceId, HWND hwndParent, DWORD openFlags, PSP_DEVINFO_DATA deviceInfoData);
extern BOOL (*sysCallsSetupDiEnumDeviceInfo)(HDEVINFO deviceInfoSet, DWORD memberIndex, PSP_DEVINFO_DATA deviceInfoData);
extern BOOL (*sysCallsSetupDiDestroyDeviceInfoList)(HDEVINFO deviceInfoSet);
extern HDEVINFO (*sysCallsSetupDiGetClassDevs)(GUID *classGuid, PCWSTR enumerator, HWND hwndParent, DWORD flags);
extern LPVOID (*sysCallsHeapAlloc)(HANDLE hHeap, DWORD dwFlags, SIZE_T dwBytes);
extern BOOL (*sysCallsHeapFree)(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem);
extern BOOL (*sysCallsDuplicateHandle)(HANDLE hSourceProcessHandle, HANDLE hSourceHandle, HANDLE hTargetProcessHandle, LPHANDLE lpTargetHandle, DWORD dwDesiredAccess, BOOL bInheritHandle, DWORD dwOptions);
extern HANDLE (*sysCallsOpenProcess)(DWORD dwDesiredAccess, BOOL bInheritHandle, DWORD dwProcessId);
extern DWORD (*sysCallsWaitForSingleObject)(HANDLE hHandle, DWORD dwMilliseconds);

extern BOOL (*sysCallsGetModuleHandleExW)(DWORD dwFlags, LPCWSTR lpModuleName, HMODULE *phModule);
extern DWORD (*sysCallsGetModuleFileNameW)(HMODULE hModule, LPWSTR lpFilename, DWORD nSize);
extern BOOL (*sysCallsGetModuleHandleExA)(DWORD dwFlags, LPCSTR lpModuleName, HMODULE *phModule);
extern DWORD (*sysCallsGetModuleFileNameA)(HMODULE hModule, LPSTR lpFilename, DWORD nSize);
extern DWORD (*sysCallsGetFileVersionInfoSizeW)(LPCWSTR lptstrFilename, LPDWORD lpdwHandle);
extern BOOL (*sysCallsGetFileVersionInfoW)(LPCWSTR lptstrFilename, DWORD dwHandle, DWORD dwLen, LPVOID lpData);
extern BOOL (*sysCallsVerQueryValueW)(LPCVOID pBlock, LPCWSTR lpSubBlock, LPVOID *lplpBuffer, PUINT puLen);
extern DWORD (*sysCallsGetLastError)();
extern BOOL (*sysCallsGetLogicalProcessorInformationEx)(LOGICAL_PROCESSOR_RELATIONSHIP relationshipType, PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX buffer, PDWORD returnedLength);
extern BOOL (*sysCallsRegisterWaitForSingleObject)(PHANDLE phNewWaitObject, HANDLE hObject, WAITORTIMERCALLBACK callback, PVOID context, ULONG dwMilliseconds, ULONG dwFlags);
extern BOOL (*sysCallsUnregisterWait)(HANDLE waitHandle);
extern DWORD waitForMultipleObjectsLastTimeout;
extern DWORD waitForMultipleObjectsReturnValue;
extern size_t waitForMultipleObjectsCalled;
extern std::atomic<size_t> resetEventCalled;
extern BOOL resetEventResult;
extern std::atomic<size_t> setEventCalled;
extern HANDLE setEventLastHandle;
extern size_t setWaitableTimerCalled;
extern int64_t setWaitableTimerLastDueTime;
extern BOOL setWaitableTimerResult;

extern size_t ntOpenDirectoryObjectCalled;
extern BOOL (*sysCallsProcessIdToSessionId)(DWORD dwProcessId, DWORD *pSessionId);
extern void (*sysCallsRtlInitUnicodeString)(PUNICODE_STRING destinationString, PCWSTR sourceString);
extern NTSTATUS (*sysCallsNtOpenDirectoryObject)(PHANDLE directoryHandle, ACCESS_MASK desiredAccess, POBJECT_ATTRIBUTES objectAttributes);
extern size_t ntQueryObjectCalled;
extern NTSTATUS ntQueryObjectResult;
extern const wchar_t *ntQueryObjectTypeName;
extern HANDLE ntQueryObjectLastHandle;
extern OBJECT_INFORMATION_CLASS ntQueryObjectLastInformationClass;
extern ULONG ntQueryObjectLastInformationLength;
extern HANDLE openFileMappingResult;
extern DWORD openFileMappingLastDesiredAccess;
extern LPCWSTR openFileMappingLastName;
extern size_t mapViewOfFileCalled;
extern LPVOID mapViewOfFileResults[];
extern DWORD mapViewOfFileLastDesiredAccess;
extern SIZE_T mapViewOfFileLastNumberOfBytesToMap;
extern size_t unmapViewOfFileCalled;
extern LPCVOID unmapViewOfFileLastAddress;
extern MEMORY_BASIC_INFORMATION virtualQueryMemoryBasicInformation;
extern SIZE_T virtualQueryResult;
struct CreateFileMapping2Call {
    ULONG pageProtection;
    ULONG allocationAttributes;
    ULONG64 maximumSize;
};
extern size_t createFileMapping2Called;
extern HANDLE createFileMapping2Result;
extern CreateFileMapping2Call createFileMapping2LastCall;
struct MapViewOfFile3Call {
    HANDLE fileMapping;
    PVOID baseAddress;
    ULONG64 offset;
    SIZE_T viewSize;
    ULONG allocationType;
};
extern size_t mapViewOfFile3Called;
extern bool mapViewOfFile3Fails;
extern PVOID mapViewOfFile3DefaultView;
extern MapViewOfFile3Call mapViewOfFile3LastCall;
struct UnmapViewOfFile2Call {
    PVOID baseAddress;
    ULONG unmapFlags;
};
extern size_t unmapViewOfFile2Called;
extern UnmapViewOfFile2Call unmapViewOfFile2LastCall;
struct VirtualAlloc2Call {
    PVOID baseAddress;
    SIZE_T size;
    ULONG allocationType;
    ULONG pageProtection;
};
extern size_t virtualAlloc2Called;
extern VirtualAlloc2Call virtualAlloc2LastCall;
struct VirtualFreeCall {
    LPVOID address;
    SIZE_T size;
    DWORD freeType;
};
constexpr size_t virtualFreeCallsCapacity = 2u;
extern size_t virtualFreeCalled;
extern VirtualFreeCall virtualFreeCalls[virtualFreeCallsCapacity];
extern SIZE_T (*sysCallsVirtualQuery)(LPCVOID lpAddress, PMEMORY_BASIC_INFORMATION lpBuffer, SIZE_T dwLength);
} // namespace SysCalls
} // namespace NEO
