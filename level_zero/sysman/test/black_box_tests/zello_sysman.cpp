/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include <level_zero/zes_api.h>
#include <level_zero/zes_intel_gpu_sysman.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <sys/stat.h>
#include <thread>
#if defined(_WIN32)
#include <conio.h>
#include <shlobj_core.h>
#include <string>
#else // defined(_WIN32)
#include <dirent.h>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#endif // defined(_WIN32)
#include <cstring>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

bool verbose = true;

bool validateGetenv(const char *name);

typedef struct {
    zes_firmware_handle_t firmwareHandle;
    std::mutex firmwareProgressMutex;
    bool flashComplete;
} FirmwareFlashInfo;

std::string getErrorString(ze_result_t error) {
    static const std::map<ze_result_t, std::string> mgetErrorString{
        {ZE_RESULT_NOT_READY, "ZE_RESULT_NOT_READY"},
        {ZE_RESULT_ERROR_DEVICE_LOST, "ZE_RESULT_ERROR_DEVICE_LOST"},
        {ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, "ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY"},
        {ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, "ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY"},
        {ZE_RESULT_ERROR_MODULE_BUILD_FAILURE, "ZE_RESULT_ERROR_MODULE_BUILD_FAILURE"},
        {ZE_RESULT_ERROR_MODULE_LINK_FAILURE, "ZE_RESULT_ERROR_MODULE_LINK_FAILURE"},
        {ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, "ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS"},
        {ZE_RESULT_ERROR_NOT_AVAILABLE, "ZE_RESULT_ERROR_NOT_AVAILABLE"},
        {ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE, "ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE"},
        {ZE_RESULT_WARNING_DROPPED_DATA, "ZE_RESULT_WARNING_DROPPED_DATA"},
        {ZE_RESULT_ERROR_UNINITIALIZED, "ZE_RESULT_ERROR_UNINITIALIZED"},
        {ZE_RESULT_ERROR_UNSUPPORTED_VERSION, "ZE_RESULT_ERROR_UNSUPPORTED_VERSION"},
        {ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, "ZE_RESULT_ERROR_UNSUPPORTED_FEATURE"},
        {ZE_RESULT_ERROR_INVALID_ARGUMENT, "ZE_RESULT_ERROR_INVALID_ARGUMENT"},
        {ZE_RESULT_ERROR_INVALID_NULL_HANDLE, "ZE_RESULT_ERROR_INVALID_NULL_HANDLE"},
        {ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE, "ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE"},
        {ZE_RESULT_ERROR_INVALID_NULL_POINTER, "ZE_RESULT_ERROR_INVALID_NULL_POINTER"},
        {ZE_RESULT_ERROR_INVALID_SIZE, "ZE_RESULT_ERROR_INVALID_SIZE"},
        {ZE_RESULT_ERROR_UNSUPPORTED_SIZE, "ZE_RESULT_ERROR_UNSUPPORTED_SIZE"},
        {ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT, "ZE_RESULT_ERROR_UNSUPPORTED_ALIGNMENT"},
        {ZE_RESULT_ERROR_INVALID_SYNCHRONIZATION_OBJECT, "ZE_RESULT_ERROR_INVALID_SYNCHRONIZATION_OBJECT"},
        {ZE_RESULT_ERROR_INVALID_ENUMERATION, "ZE_RESULT_ERROR_INVALID_ENUMERATION"},
        {ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION, "ZE_RESULT_ERROR_UNSUPPORTED_ENUMERATION"},
        {ZE_RESULT_ERROR_UNSUPPORTED_IMAGE_FORMAT, "ZE_RESULT_ERROR_UNSUPPORTED_IMAGE_FORMAT"},
        {ZE_RESULT_ERROR_INVALID_NATIVE_BINARY, "ZE_RESULT_ERROR_INVALID_NATIVE_BINARY"},
        {ZE_RESULT_ERROR_INVALID_GLOBAL_NAME, "ZE_RESULT_ERROR_INVALID_GLOBAL_NAME"},
        {ZE_RESULT_ERROR_INVALID_KERNEL_NAME, "ZE_RESULT_ERROR_INVALID_KERNEL_NAME"},
        {ZE_RESULT_ERROR_INVALID_FUNCTION_NAME, "ZE_RESULT_ERROR_INVALID_FUNCTION_NAME"},
        {ZE_RESULT_ERROR_INVALID_GROUP_SIZE_DIMENSION, "ZE_RESULT_ERROR_INVALID_GROUP_SIZE_DIMENSION"},
        {ZE_RESULT_ERROR_INVALID_GLOBAL_WIDTH_DIMENSION, "ZE_RESULT_ERROR_INVALID_GLOBAL_WIDTH_DIMENSION"},
        {ZE_RESULT_ERROR_INVALID_KERNEL_ARGUMENT_INDEX, "ZE_RESULT_ERROR_INVALID_KERNEL_ARGUMENT_INDEX"},
        {ZE_RESULT_ERROR_INVALID_KERNEL_ARGUMENT_SIZE, "ZE_RESULT_ERROR_INVALID_KERNEL_ARGUMENT_SIZE"},
        {ZE_RESULT_ERROR_INVALID_KERNEL_ATTRIBUTE_VALUE, "ZE_RESULT_ERROR_INVALID_KERNEL_ATTRIBUTE_VALUE"},
        {ZE_RESULT_ERROR_INVALID_MODULE_UNLINKED, "ZE_RESULT_ERROR_INVALID_MODULE_UNLINKED"},
        {ZE_RESULT_ERROR_INVALID_COMMAND_LIST_TYPE, "ZE_RESULT_ERROR_INVALID_COMMAND_LIST_TYPE"},
        {ZE_RESULT_ERROR_OVERLAPPING_REGIONS, "ZE_RESULT_ERROR_OVERLAPPING_REGIONS"},
        {ZE_RESULT_ERROR_SURVIVABILITY_MODE_DETECTED, "ZE_RESULT_ERROR_SURVIVABILITY_MODE_DETECTED"},
        {ZE_RESULT_ERROR_UNKNOWN, "ZE_RESULT_ERROR_UNKNOWN"},
        {ZE_RESULT_SUCCESS, "ZE_RESULT_SUCCESS"},
    };
    auto i = mgetErrorString.find(error);
    if (i == mgetErrorString.end()) {
        return "ZE_RESULT_ERROR_UNKNOWN";
    } else {
        return mgetErrorString.at(error);
    }
}
inline bool isParamEnabled(int argc, char *argv[], const char *shortName, const char *longName, int *optind) {
    if (argc < 2) {
        return false;
    }
    int index = 1;
    char **arg = &argv[1];
    char **argE = &argv[argc];

    for (; arg != argE; ++arg) {
        if ((0 == strcmp(*arg, shortName)) || (0 == strcmp(*arg, longName))) {
            *optind = index;
            return true;
        }
        index++;
    }

    return false;
}

#define VALIDATECALL(myZeCall)                \
    do {                                      \
        ze_result_t r = myZeCall;             \
        if (r != ZE_RESULT_SUCCESS) {         \
            std::cout << getErrorString(r)    \
                      << " returned by "      \
                      << #myZeCall << ": "    \
                      << __FUNCTION__ << ": " \
                      << __LINE__ << "\n";    \
        }                                     \
    } while (0);

void usage() {
    std::cout << "\n"
                 "\n zello_sysman [OPTIONS]"
                 "\n"
                 "\n OPTIONS:"
                 "\n  -p,   --pci                                                                                     selectively run pci black box test"
                 "\n        [--downgrade <deviceNo> <0/1>]                                                            optionally set PCI link speed downgrade (0=disable, 1=enable) for particular device"
                 "\n  -f,   --frequency                                                                               selectively run frequency black box test"
                 "\n  -s,   --standby                                                                                 selectively run standby black box test"
                 "\n  -e,   --engine                                                                                  selectively run engine black box test"
                 "\n        --engineactivitycollection                                                                selectively run the engine activity collection EXP API black box test, which starts and stops the activity collection of every engine (requires root)"
                 "\n  -c,   --scheduler                                                                               selectively run scheduler black box test"
                 "\n  -t,   --temperature                                                                             selectively run temperature black box test"
                 "\n  -o,   --power                                                                                   selectively run power black box test"
                 "\n        [--setlimit --sustained/--peak/--instantaneous/--burst/--global-limit <deviceNo limit>]   optionally set required power limit for particular device"
                 "\n  -m,   --memory                                                                                  selectively run memory black box test, which calculates memory bandwidth from the read/write counters over repeated samples"
                 "\n        [--iterations <count>]                                                                    optionally override the number of bandwidth samples, default is 5"
                 "\n        [--interval <milliseconds>]                                                               optionally override the bandwidth sampling interval, default is 1000"
                 "\n  -g,   --global                                                                                  selectively run device/global operations black box test"
                 "\n  -R,   --ras                                                                                     selectively run ras black box test"
                 "\n  -E,   --event                                                                                   set and listen to events black box test"
                 "\n  -DE,  --driverevent                                                                             register and listen to driver scoped device attach/detach events black box test"
                 "\n        [--timeout <milliseconds>]                                                                optionally override the event listen timeout, default is 1000"
                 "\n  -r,   --reset force|noforce                                                                     selectively run device reset test on all devices"
                 "\n        [deviceNo]                                                                                optionally run device reset test only on specified device"
                 "\n  -i,   --firmware <image>                                                                        selectively run device firmware test <image> is the firmware binary needed to flash"
                 "\n  -F,   --fabricport                                                                              selectively run fabricport black box test"
                 "\n  -d,   --diagnostics                                                                             selectively run diagnostics black box test"
                 "\n  -P,   --performance                                                                             selectively run performance black box test"
                 "\n        [--setconfig <deviceNo subdevId engineFlags pFactor>]                                     optionally set the performance factor for the particular handle"
                 "\n  -C,   --ecc                                                                                     selectively run ecc black box test"
                 "\n  -a,   --fan                                                                                     selectively run fan black box test"
                 "\n        [--setmode <default|fixed|table>]                                                         optionally call the corresponding zesFanSet* API"
                 "\n  -z,   --survive                                                                                 test survivability mode"
                 "\n  -h,   --help                                                                                    display help message"
                 "\n  -re,  --rasexp                                                                                  selectively run ras experimental API black box test"
                 "\n        [--set-threshold <value>]                                                                 optionally set threshold value for RAS exp test"
                 "\n  -rq,  --rascperonquery                                                                          selectively run the ras CPER log on counter query EXP API black box test, toggling"
                 "\n                                                                                                  the setting and restoring it (the set needs root)"
                 "\n  -v,   --vftelemetry                                                                             selectively run vf telemetry API black box test"
                 "\n  -H,   --health                                                                                  selectively run device health EXT API black box test"
                 "\n        [--set-health <ok|warning|critical|failed>]                                               optionally set device health status (requires root)"
                 "\n  -x,   --rescan                                                                                  selectively run driver rescan EXP API black box test and re-run telemetry on rescanned handles"
                 "\n  -D,   --driverproperties                                                                        selectively run driver properties EXP API black box test"
                 "\n  -L,   --infolog                                                                                 selectively run info log API black box test, reporting what each info log supports"
                 "\n        [--instanceapi]                                                                           create a collection instance, generate CPER records by reading the uncorrectable RAS counters, then verify peek and read (requires root)"
                 "\n        [--instancepeek]                                                                          create a collection instance, wait for the CPER data available event and peek the records (requires root)"
                 "\n        [--instanceread]                                                                          create a collection instance, wait for the CPER data available event and read the records (requires root)"
                 "\n        [--instance <name>]                                                                       optionally collect into a named tracefs instance instead of the default buffer, for --instancepeek/--instanceread"
                 "\n        [--buffersize <kilobytes>]                                                                optionally request a total collection buffer size for --instancepeek/--instanceread"
                 "\n        [--timeout <milliseconds>]                                                                optionally override the event listen timeout of --instancepeek/--instanceread, default is 1000"
                 "\n        --pcidevices                                                                              selectively run the PCI device properties EXP API black box test, reporting every supported Intel GPU on the PCI bus and whether it responds"
                 "\n"
                 "\n  All L0 Syman APIs that set values require root privileged execution"
                 "\n"
                 "\n";
}

void getDeviceHandles(ze_driver_handle_t &driverHandle, std::vector<ze_device_handle_t> &devices) {
    VALIDATECALL(zeInit(ZE_INIT_FLAG_GPU_ONLY));

    uint32_t driverCount = 0;
    VALIDATECALL(zeDriverGet(&driverCount, nullptr));
    if (driverCount == 0) {
        std::cout << "Error could not retrieve driver" << std::endl;
        std::terminate();
    }
    VALIDATECALL(zeDriverGet(&driverCount, &driverHandle));

    uint32_t deviceCount = 0;
    VALIDATECALL(zeDeviceGet(driverHandle, &deviceCount, nullptr));
    if (deviceCount == 0) {
        std::cout << "Error could not retrieve device" << std::endl;
        std::terminate();
    }
    devices.resize(deviceCount);
    VALIDATECALL(zeDeviceGet(driverHandle, &deviceCount, devices.data()));

    ze_device_properties_t deviceProperties = {ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    for (const auto &device : devices) {
        VALIDATECALL(zeDeviceGetProperties(device, &deviceProperties));
        if (verbose) {
            std::cout << "Device Name = " << deviceProperties.name << std::endl;
            std::cout << "UUID: " << std::endl;
            for (uint32_t i = 0; i < ZE_MAX_UUID_SIZE; i++) {
                std::cout << +deviceProperties.uuid.id[i] << " ";
            }
            std::cout << std::endl;
        }
    }
}

void getSysmanDeviceHandles(zes_driver_handle_t &sysmanDriverHandle, std::vector<zes_device_handle_t> &sysmanDevices) {

    bool noGpus = validateGetenv("ZES_INIT_NO_GPUS");
    if (noGpus) {
        std::cout << "ZES_INIT_NO_GPUS is set, calling zesInit() with ZES_INIT_FLAG_NO_DEVICES" << std::endl;
        VALIDATECALL(zesInit(ZES_INIT_FLAG_NO_DEVICES));
    } else {
        std::cout << "ZES_INIT_NO_GPUS is not set, calling zesInit() with 0" << std::endl;
        VALIDATECALL(zesInit(0));
    }

    uint32_t driverCount = 0;
    VALIDATECALL(zesDriverGet(&driverCount, nullptr));
    if (driverCount == 0) {
        std::cout << "Error could not retrieve driver" << std::endl;
        std::terminate();
    }
    VALIDATECALL(zesDriverGet(&driverCount, &sysmanDriverHandle));

    uint32_t deviceCount = 0;
    VALIDATECALL(zesDeviceGet(sysmanDriverHandle, &deviceCount, nullptr));
    if (deviceCount == 0) {
        if (noGpus) {
            std::cout << "No device was retrieved, only the driver level tests can run" << std::endl;
            return;
        }
        std::cout << "Error could not retrieve device" << std::endl;
        std::terminate();
    }
    sysmanDevices.resize(deviceCount);
    VALIDATECALL(zesDeviceGet(sysmanDriverHandle, &deviceCount, sysmanDevices.data()));
}

bool isRegularPowerLimit(const std::string &limitType) {
    if (limitType == "--sustained" || limitType == "--peak" || limitType == "--instantaneous" || limitType == "--burst") {
        return true;
    }

    return false;
}

bool isGlobalPowerLimit(const std::string &limitType) {
    return (limitType == "--global-limit");
}

std::string getPowerLimitSourceType(zes_power_source_t type) {
    static const std::map<zes_power_source_t, std::string> powerLimitsSourceTypeMap{
        {ZES_POWER_SOURCE_ANY, "ZES_POWER_SOURCE_ANY"},
        {ZES_POWER_SOURCE_MAINS, "ZES_POWER_SOURCE_MAINS"},
        {ZES_POWER_SOURCE_BATTERY, "ZES_POWER_SOURCE_BATTERY"}};
    return powerLimitsSourceTypeMap.at(type);
}

void getPowerLimits(const zes_pwr_handle_t &handle) {
    uint32_t limitCount = 0;
    VALIDATECALL(zesPowerGetLimitsExt(handle, &limitCount, nullptr));
    if (limitCount == 0) {
        std::cout << "powerLimitDesc.count = " << limitCount << std::endl;
    } else {
        std::vector<zes_power_limit_ext_desc_t> allLimits(limitCount);
        VALIDATECALL(zesPowerGetLimitsExt(handle, &limitCount, allLimits.data()));
        if (verbose) {
            for (uint32_t i = 0; i < limitCount; i++) {
                switch (allLimits[i].level) {
                case ZES_POWER_LEVEL_SUSTAINED:
                    std::cout << " --- Sustained Power Limit --- " << std::endl;
                    break;
                case ZES_POWER_LEVEL_PEAK:
                    std::cout << " --- Peak Power Limit --- " << std::endl;
                    break;
                case ZES_POWER_LEVEL_BURST:
                    std::cout << " --- Burst Power Limit --- " << std::endl;
                    break;
                case ZES_POWER_LEVEL_INSTANTANEOUS:
                    std::cout << " --- Instantaneous Power Limit --- " << std::endl;
                    break;
                default:
                    std::cout << " --- Invalid Power Limit --- " << std::endl;
                    return;
                }

                std::cout << "powerLimit.intervalValueLocked = " << +allLimits[i].intervalValueLocked << std::endl;
                std::cout << "powerLimit.enabledStateLocked = " << +allLimits[i].enabledStateLocked << std::endl;
                std::cout << "powerLimit.limitValueLocked = " << +allLimits[i].limitValueLocked << std::endl;
                std::cout << "powerLimit.source = " << getPowerLimitSourceType(allLimits[i].source) << std::endl;
                std::cout << "powerLimit.limitUnit = " << allLimits[i].limitUnit << std::endl;
                std::cout << "powerLimit.limit = " << allLimits[i].limit << std::endl;
                std::cout << "powerLimit.interval = " << allLimits[i].interval << std::endl;
            }
        }
    }
}

void setPowerLimit(const zes_pwr_handle_t &handle, std::vector<std::string> &buf) {
    zes_power_level_t level;
    uint32_t limitCount = 0;
    ze_bool_t isPowerLevelAvailable = false;

    if (buf[1] == "--sustained") {
        level = ZES_POWER_LEVEL_SUSTAINED;
    } else if (buf[1] == "--peak") {
        level = ZES_POWER_LEVEL_PEAK;
    } else if (buf[1] == "--instantaneous") {
        level = ZES_POWER_LEVEL_INSTANTANEOUS;
    } else {
        level = ZES_POWER_LEVEL_BURST;
    }

    VALIDATECALL(zesPowerGetLimitsExt(handle, &limitCount, nullptr));
    if (limitCount != 0) {
        std::vector<zes_power_limit_ext_desc_t> allLimits(limitCount);
        VALIDATECALL(zesPowerGetLimitsExt(handle, &limitCount, allLimits.data()));
        for (uint32_t i = 0; i < limitCount; i++) {
            if (allLimits[i].level == level) {
                allLimits[i].limit = static_cast<int32_t>(std::stoi(buf[3]));
                isPowerLevelAvailable = true;
                break;
            }
        }

        if (isPowerLevelAvailable) {
            VALIDATECALL(zesPowerSetLimitsExt(handle, &limitCount, allLimits.data()));
        } else {
            std::cout << "Unsupported Power Level to set limit" << std::endl;
        }
    } else {
        std::cout << "Unsupported Power Level to set limit" << std::endl;
    }
}

void setPowerLimitExp(const zes_pwr_handle_t &handle, std::vector<std::string> &buf) {
    uint32_t limitValue = static_cast<uint32_t>(std::stoi(buf[3]));

    // Set the Global power limit
    VALIDATECALL(zesPowerSetLimitsExt2(handle, limitValue));
    std::cout << "Power limit set to " << limitValue << " successfully." << std::endl;

    // Read back the Global power limit to verify that the set operation took effect
    uint32_t readBackLimit = 0;
    VALIDATECALL(zesPowerGetLimitsExt2(handle, &readBackLimit));
    if (verbose && (readBackLimit != limitValue)) {
        std::cout << "Warning: Requested global power limit " << limitValue
                  << " does not match applied limit " << readBackLimit << std::endl;
    }
}

#if defined(_WIN32)
int geteuid() {
    if (IsUserAnAdmin()) {
        return 0;
    } else {
        return -1;
    }
}
#endif // defined(_WIN32)
static std::string getPowerDomainType(zes_power_domain_t type) {
    static const std::map<zes_power_domain_t, std::string> powerDomainEnumToStringMap{
        {ZES_POWER_DOMAIN_CARD, "ZES_POWER_DOMAIN_CARD"},
        {ZES_POWER_DOMAIN_PACKAGE, "ZES_POWER_DOMAIN_PACKAGE"},
        {ZES_POWER_DOMAIN_STACK, "ZES_POWER_DOMAIN_STACK"},
        {ZES_POWER_DOMAIN_MEMORY, "ZES_POWER_DOMAIN_MEMORY"},
        {ZES_POWER_DOMAIN_GPU, "ZES_POWER_DOMAIN_GPU"}};
    if (auto it = powerDomainEnumToStringMap.find(type); it != powerDomainEnumToStringMap.end()) {
        return it->second;
    } else {
        return "invalid";
    }
}

void testSysmanPower(ze_device_handle_t &device, std::vector<std::string> &buf, uint32_t &curDeviceIndex) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    std::cout << std::endl
              << " ----  Power tests ---- " << std::endl;
    bool iamroot = (geteuid() == 0);
    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumPowerDomains(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Power domains" << std::endl;
        return;
    }
    std::vector<zes_pwr_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumPowerDomains(device, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_power_properties_t properties = {};
        zes_power_ext_properties_t extProperties = {};
        zes_power_limit_ext_desc_t defaultLimit = {};

        extProperties.defaultLimit = &defaultLimit;
        extProperties.stype = ZES_STRUCTURE_TYPE_POWER_EXT_PROPERTIES;
        properties.pNext = &extProperties;
        VALIDATECALL(zesPowerGetProperties(handle, &properties));
        if (verbose) {
            std::cout << "properties.onSubdevice = " << static_cast<uint32_t>(properties.onSubdevice) << std::endl;
            std::cout << "properties.subdeviceId = " << properties.subdeviceId << std::endl;
            std::cout << "properties.canControl = " << static_cast<uint32_t>(properties.canControl) << std::endl;
            std::cout << "properties.isEnergyThresholdSupported = " << static_cast<uint32_t>(properties.isEnergyThresholdSupported) << std::endl;
            std::cout << "properties.defaultLimit = " << properties.defaultLimit << std::endl;
            std::cout << "properties.maxLimit = " << properties.maxLimit << std::endl;
            std::cout << "properties.minLimit = " << properties.minLimit << std::endl;
            std::cout << "extProperties.domain = " << getPowerDomainType(extProperties.domain) << std::endl;
            std::cout << "defaultLimit.limit = " << defaultLimit.limit << std::endl;
        }
        int count = 5; // Measure average power 5 times
        for (; count > 0; count--) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            zes_power_energy_counter_t energyCounter1;
            VALIDATECALL(zesPowerGetEnergyCounter(handle, &energyCounter1));
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            zes_power_energy_counter_t energyCounter2;
            VALIDATECALL(zesPowerGetEnergyCounter(handle, &energyCounter2));
            auto deltaE = static_cast<float>(energyCounter2.energy - energyCounter1.energy);
            auto deltaT = static_cast<float>(energyCounter2.timestamp - energyCounter1.timestamp);
            float powerWatt = deltaE / deltaT;

            if (verbose) {
                std::string deviceType;
                if (static_cast<uint32_t>(properties.onSubdevice)) {
                    deviceType = "subDevice";
                } else {
                    deviceType = "rootDevice";
                }
                std::cout << "CurrentPower = " << powerWatt << " W for" << deviceType << std::endl;
            }
        }

        if (!properties.onSubdevice) {
            zes_power_sustained_limit_t sustainedGetDefault = {};
            zes_power_peak_limit_t peakGetDefault = {};
            VALIDATECALL(zesPowerGetLimits(handle, &sustainedGetDefault, nullptr, &peakGetDefault));
            if (iamroot) {
                VALIDATECALL(zesPowerSetLimits(handle, &sustainedGetDefault, nullptr, &peakGetDefault));
            }

            if (buf.size() != 0 && isRegularPowerLimit(buf[1])) {
                uint32_t deviceIndex = static_cast<uint32_t>(std::stoi(buf[2]));
                if (deviceIndex == curDeviceIndex) {
                    if (iamroot) {
                        setPowerLimit(handle, buf);
                    } else {
                        std::cout << "Insufficient permissions to set power limit" << std::endl;
                    }
                }
            }
            getPowerLimits(handle);

            // Test Global Power Limit APIs
            {
                uint32_t currentLimit = 0;
                VALIDATECALL(zesPowerGetLimitsExt2(handle, &currentLimit));
                if (verbose) {
                    std::cout << " --- Global Power Limit --- " << std::endl;
                    std::cout << "powerLimit = " << currentLimit << " mW" << std::endl;
                }

                if (buf.size() != 0 && isGlobalPowerLimit(buf[1])) {
                    uint32_t deviceIndex = static_cast<uint32_t>(std::stoi(buf[2]));
                    if (deviceIndex == curDeviceIndex) {
                        if (iamroot) {
                            setPowerLimitExp(handle, buf);
                        } else {
                            std::cout << "Insufficient permissions to test Global Power limit set operation" << std::endl;
                        }
                    }
                }
            }

            // Test Power Usage API
            {
                uint32_t instantPower = 0;
                uint32_t averagePower = 0;
                VALIDATECALL(zesPowerGetUsage(handle, &instantPower, &averagePower));

                // Either output is optional, a null pointer means that value is not requested
                uint32_t instantPowerOnly = 0;
                VALIDATECALL(zesPowerGetUsage(handle, &instantPowerOnly, nullptr));

                uint32_t averagePowerOnly = 0;
                VALIDATECALL(zesPowerGetUsage(handle, nullptr, &averagePowerOnly));

                if (verbose) {
                    std::cout << std::endl
                              << " --- Power Usage for " << getPowerDomainType(extProperties.domain) << " --- " << std::endl;
                    std::cout << " - Requesting both values - " << std::endl;
                    std::cout << "powerUsage.instantPower = " << instantPower << " mW" << std::endl;
                    std::cout << "powerUsage.averagePower = " << averagePower << " mW" << std::endl;
                    std::cout << " - Requesting instantaneous power only, pAveragePower = nullptr - " << std::endl;
                    std::cout << "powerUsage.instantPower = " << instantPowerOnly << " mW" << std::endl;
                    std::cout << " - Requesting average power only, pInstantPower = nullptr - " << std::endl;
                    std::cout << "powerUsage.averagePower = " << averagePowerOnly << " mW" << std::endl;
                    std::cout << std::endl;
                }
            }
        }
    }
    curDeviceIndex++;
}

std::string getEngineFlagType(zes_engine_type_flags_t engineFlag) {
    static const std::map<zes_engine_type_flags_t, std::string> mgetEngineType{
        {ZES_ENGINE_TYPE_FLAG_OTHER, "ZES_ENGINE_TYPE_FLAG_OTHER"},
        {ZES_ENGINE_TYPE_FLAG_COMPUTE, "ZES_ENGINE_TYPE_FLAG_COMPUTE"},
        {ZES_ENGINE_TYPE_FLAG_3D, "ZES_ENGINE_TYPE_FLAG_3D"},
        {ZES_ENGINE_TYPE_FLAG_MEDIA, "ZES_ENGINE_TYPE_FLAG_MEDIA"},
        {ZES_ENGINE_TYPE_FLAG_DMA, "ZES_ENGINE_TYPE_FLAG_DMA"},
        {ZES_ENGINE_TYPE_FLAG_RENDER, "ZES_ENGINE_TYPE_FLAG_RENDER"}};
    auto i = mgetEngineType.find(engineFlag);
    if (i == mgetEngineType.end()) {
        return "No supported engine type flag available";
    } else {
        return mgetEngineType.at(engineFlag);
    }
}

zes_engine_type_flags_t getEngineFlagType(std::string engineFlagString) {
    static const std::map<std::string, zes_engine_type_flags_t> mgetEngineType{
        {"ZES_ENGINE_TYPE_FLAG_OTHER", ZES_ENGINE_TYPE_FLAG_OTHER},
        {"ZES_ENGINE_TYPE_FLAG_COMPUTE", ZES_ENGINE_TYPE_FLAG_COMPUTE},
        {"ZES_ENGINE_TYPE_FLAG_3D", ZES_ENGINE_TYPE_FLAG_3D},
        {"ZES_ENGINE_TYPE_FLAG_MEDIA", ZES_ENGINE_TYPE_FLAG_MEDIA},
        {"ZES_ENGINE_TYPE_FLAG_DMA", ZES_ENGINE_TYPE_FLAG_DMA},
        {"ZES_ENGINE_TYPE_FLAG_RENDER", ZES_ENGINE_TYPE_FLAG_RENDER}};
    auto i = mgetEngineType.find(engineFlagString);
    if (i == mgetEngineType.end()) {
        std::cout << "Engine type flag Unsupported" << std::endl;
        return ZES_ENGINE_TYPE_FLAG_FORCE_UINT32;
    } else {
        return mgetEngineType.at(engineFlagString);
    }
}

void setPerformanceFactor(const zes_perf_handle_t &handle, const zes_perf_properties_t &properties, std::vector<std::string> &buf, bool &pFactorIsSet) {
    uint32_t subdeviceId = static_cast<uint32_t>(std::stoi(buf[2]));
    zes_engine_type_flags_t engineTypeFlag = getEngineFlagType(buf[3]);
    double pFactor = static_cast<uint32_t>(std::stod(buf[4]));
    if (properties.subdeviceId == subdeviceId && properties.engines == engineTypeFlag) {
        if (properties.engines == engineTypeFlag) {
            VALIDATECALL(zesPerformanceFactorSetConfig(handle, pFactor));
            std::cout << "Performance factor is set successfully" << std::endl;
            pFactorIsSet = true;
        }
    }
}

void testSysmanPerformance(ze_device_handle_t &device, std::vector<std::string> &buf, uint32_t &curDeviceIndex, bool &pFactorIsSet) {
    std::cout << std::endl
              << " ----  Performance-factor tests ---- " << std::endl;
    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumPerformanceFactorDomains(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Performance factor domains" << std::endl;
        return;
    }
    std::vector<zes_perf_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumPerformanceFactorDomains(device, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_perf_properties_t properties;
        VALIDATECALL(zesPerformanceFactorGetProperties(handle, &properties));
        if (verbose) {
            std::cout << "properties.onSubdevice = " << static_cast<uint32_t>(properties.onSubdevice) << std::endl;
            std::cout << "properties.subdeviceId = " << properties.subdeviceId << std::endl;
            std::cout << "properties.engines = " << getEngineFlagType(properties.engines) << std::endl;
        }
        if (buf.size() != 0) {
            uint32_t deviceIndex = static_cast<uint32_t>(std::stoi(buf[1]));
            if (deviceIndex == curDeviceIndex) {
                setPerformanceFactor(handle, properties, buf, pFactorIsSet);
            }
        }
        double originalFactor = 0;
        VALIDATECALL(zesPerformanceFactorGetConfig(handle, &originalFactor));
        if (verbose) {
            std::cout << "current Performance Factor = " << std::round(originalFactor) << std::endl;
        }
        std::cout << std::endl;
    }
    curDeviceIndex++;
}

std::string getTemperatureSensorType(zes_temp_sensors_t type) {
    static const std::map<zes_temp_sensors_t, std::string> mgetSensorType{
        {ZES_TEMP_SENSORS_GLOBAL, "ZES_TEMP_SENSORS_GLOBAL"},
        {ZES_TEMP_SENSORS_GPU, "ZES_TEMP_SENSORS_GPU"},
        {ZES_TEMP_SENSORS_MEMORY, "ZES_TEMP_SENSORS_MEMORY"},
        {ZES_TEMP_SENSORS_GLOBAL_MIN, "ZES_TEMP_SENSORS_GLOBAL_MIN"},
        {ZES_TEMP_SENSORS_GPU_MIN, "ZES_TEMP_SENSORS_GPU_MIN"},
        {ZES_TEMP_SENSORS_MEMORY_MIN, "ZES_TEMP_SENSORS_MEMORY_MIN"},
        {ZES_TEMP_SENSORS_GPU_BOARD, "ZES_TEMP_SENSORS_GPU_BOARD"},
        {ZES_TEMP_SENSORS_VOLTAGE_REGULATOR, "ZES_TEMP_SENSORS_VOLTAGE_REGULATOR"},
        {ZES_TEMP_SENSORS_GPU_BOARD_SINGLE, "ZES_TEMP_SENSORS_GPU_BOARD_SINGLE"},
        {ZES_TEMP_SENSORS_VOLTAGE_REGULATOR_SINGLE, "ZES_TEMP_SENSORS_VOLTAGE_REGULATOR_SINGLE"},
        {ZES_TEMP_SENSORS_COMPOSITE, "ZES_TEMP_SENSORS_COMPOSITE"}};
    auto i = mgetSensorType.find(type);
    if (i == mgetSensorType.end()) {
        return "No supported temperature type available";
    } else {
        return mgetSensorType.at(type);
    }
}

void testSysmanTemperature(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  Temperature tests ---- " << std::endl;
    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumTemperatureSensors(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Temperature domains" << std::endl;
        return;
    }
    std::vector<zes_temp_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumTemperatureSensors(device, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_intel_temp_critical_exp_properties_t criticalProperties = {ZES_INTEL_STRUCTURE_TYPE_TEMP_CRITICAL_EXP_PROPERTIES};
        zes_temp_properties_t properties = {ZES_STRUCTURE_TYPE_TEMP_PROPERTIES, &criticalProperties};
        VALIDATECALL(zesTemperatureGetProperties(handle, &properties));

        double temperature = 0;
        VALIDATECALL(zesTemperatureGetState(handle, &temperature));
        if (verbose) {
            std::cout << "For subDevice " << properties.subdeviceId << " temperature current state for "
                      << getTemperatureSensorType(properties.type) << " is: " << temperature << std::endl;
            std::cout << "maxTemperature = " << properties.maxTemperature << std::endl;
            std::cout << "criticalTemperature = " << criticalProperties.criticalTemperature << std::endl;
        }
    }
}

void testSysmanEcc(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  Ecc tests ---- " << std::endl;

    ze_bool_t eccAvailable = false;
    VALIDATECALL(zesDeviceEccAvailable(device, &eccAvailable));
    if (eccAvailable == false) {
        std::cout << "Ecc not available" << std::endl;
        return;
    }

    ze_bool_t eccConfigurable = false;
    VALIDATECALL(zesDeviceEccConfigurable(device, &eccConfigurable));
    if (eccConfigurable == false) {
        std::cout << "Ecc not configurable" << std::endl;
        return;
    }

    zes_device_ecc_properties_t getProps = {};
    zes_device_ecc_default_properties_ext_t extProps = {};
    extProps.stype = ZES_STRUCTURE_TYPE_DEVICE_ECC_DEFAULT_PROPERTIES_EXT;
    getProps.pNext = &extProps;
    VALIDATECALL(zesDeviceGetEccState(device, &getProps));
    if (verbose) {
        std::cout << "getStateProps.pendingState " << getProps.pendingState << std::endl;
        std::cout << "getStateProps.currentState " << getProps.currentState << std::endl;
        std::cout << "getStateProps.defaultState " << extProps.defaultState << std::endl;
        std::cout << "getStateProps.pendingAction " << getProps.pendingAction << std::endl;
    }

    if (verbose) {
        std::cout << "Setting Ecc state to " << ZES_DEVICE_ECC_STATE_ENABLED << std::endl;
    }
    zes_device_ecc_desc_t newState = {ZES_STRUCTURE_TYPE_DEVICE_ECC_DESC, nullptr, ZES_DEVICE_ECC_STATE_ENABLED};
    zes_device_ecc_properties_t setProps = {};
    VALIDATECALL(zesDeviceSetEccState(device, &newState, &setProps));
    if (verbose) {
        std::cout << "setStateProps.pendingState " << setProps.pendingState << std::endl;
        std::cout << "setStateProps.currentState " << setProps.currentState << std::endl;
        std::cout << "setStateProps.pendingAction " << setProps.pendingAction << std::endl;
    }

    if (verbose) {
        std::cout << "Setting Ecc state to " << ZES_DEVICE_ECC_STATE_DISABLED << std::endl;
    }
    newState.state = ZES_DEVICE_ECC_STATE_DISABLED;
    VALIDATECALL(zesDeviceSetEccState(device, &newState, &setProps));
    if (verbose) {
        std::cout << "setStateProps.pendingState " << setProps.pendingState << std::endl;
        std::cout << "setStateProps.currentState " << setProps.currentState << std::endl;
        std::cout << "setStateProps.pendingAction " << setProps.pendingAction << std::endl;
    }

    // Restore to original state
    if (setProps.pendingState != getProps.pendingState) {
        if (verbose) {
            std::cout << "Restoring Ecc configuration to original state " << std::endl;
            newState.state = getProps.pendingState;
        }
        VALIDATECALL(zesDeviceSetEccState(device, &newState, &setProps));
    }
}

// Experimental power off reason API function pointer
typedef ze_result_t(ZE_APICALL *zesIntelDeviceGetPowerOffReasonExp_pfn)(
    zes_device_handle_t hDevice,
    zes_intel_device_power_off_reason_exp_t *pReason);

zesIntelDeviceGetPowerOffReasonExp_pfn zesIntelDeviceGetPowerOffReasonExpPtr = nullptr;

std::string getPowerOffReasonsString(zes_intel_device_power_off_reason_exp_flags_t reasons) {
    static const std::map<zes_intel_device_power_off_reason_exp_flag_t, std::string> powerOffReasonMap{
        {ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_FIRMWARE_DOWNLOAD, "FIRMWARE DOWNLOAD"},
        {ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_THERMAL_TRIP, "THERMAL TRIP"},
        {ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_OOB_ALERT, "OOB ALERT"},
        {ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_OOB_RESET, "OOB RESET"},
        {ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_CATASTROPHIC_ERROR, "CATASTROPHIC ERROR"}};

    std::string reasonsString;
    for (const auto &[flag, name] : powerOffReasonMap) {
        if (reasons & flag) {
            if (!reasonsString.empty()) {
                reasonsString += ", ";
            }
            reasonsString += name;
        }
    }
    if (reasonsString.empty()) {
        return "Unknown power off reason(s): " + std::to_string(reasons);
    }
    return reasonsString;
}

void printDeviceExtStateFlags(ze_device_handle_t &device, zes_device_state_ext_flags_t flags) {
    if (flags & ZES_DEVICE_STATE_EXT_FLAG_NORMAL) {
        std::cout << "Device is operating NORMALLY" << std::endl;
    }
    if (flags & ZES_DEVICE_STATE_EXT_FLAG_WEDGED) {
        std::cout << "Device is WEDGED" << std::endl;
    }
    if (flags & ZES_DEVICE_STATE_EXT_FLAG_SURVIVABILITY) {
        std::cout << "Device is in SURVIVABILITY mode" << std::endl;
    }
    if (flags & ZES_DEVICE_STATE_EXT_FLAG_FLASH_OVERRIDE) {
        std::cout << "Device has FLASH OVERRIDE enabled" << std::endl;
    }
    if (flags & ZES_INTEL_DEVICE_STATE_EXP_FLAG_GPU_LOST) {
        std::cout << "Device is LOST (PCI path inaccessible)" << std::endl;
    }
    if (flags & ZES_INTEL_DEVICE_STATE_EXP_FLAG_DRIVER_NOT_LOADED) {
        std::cout << "Device has NO DRIVER loaded" << std::endl;
    }
    if (flags & ZES_INTEL_DEVICE_STATE_EXP_FLAG_LOW_POWER) {
        std::cout << "Device is in LOW POWER state" << std::endl;
    }
    if (flags & ZES_INTEL_DEVICE_STATE_EXP_FLAG_POWER_OFF_PENDING) {
        std::cout << "Device is about to be POWERED OFF" << std::endl;
        if (zesIntelDeviceGetPowerOffReasonExpPtr == nullptr) {
            std::cout << "zesIntelDeviceGetPowerOffReasonExp() is not available, power off reason cannot be retrieved" << std::endl;
            return;
        }
        zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, 0};
        ze_result_t reasonResult = zesIntelDeviceGetPowerOffReasonExpPtr(device, &powerOffReason);
        if (reasonResult != ZE_RESULT_SUCCESS) {
            std::cout << "zesIntelDeviceGetPowerOffReasonExp() failed with " << getErrorString(reasonResult) << std::endl;
            return;
        }
        std::cout << "Power off reason = " << getPowerOffReasonsString(powerOffReason.reasons) << std::endl;
    }
}

void testSysmanSurvivability(ze_device_handle_t &device) {
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    ze_result_t result = zesDeviceGetProperties(device, &properties);
    if (result == ZE_RESULT_ERROR_SURVIVABILITY_MODE_DETECTED) {
        std::cout << "Device is in survivability mode!!, Only firmware updates and PCI BDF information are available" << std::endl;
    }

    zes_pci_properties_t pciProperties = {};
    VALIDATECALL(zesDevicePciGetProperties(device, &pciProperties));
    if (verbose) {
        std::cout << "--- PCI BDF Info of the device ---" << std::endl;
        std::cout << "address.domain = " << std::hex << pciProperties.address.domain << std::endl;
        std::cout << "address.bus = " << std::hex << pciProperties.address.bus << std::endl;
        std::cout << "address.device = " << std::hex << pciProperties.address.device << std::endl;
        std::cout << "address.function = " << std::hex << pciProperties.address.function << std::endl;
    }
    std::cout << std::endl;

    // Get device state with extension to check wedged, survivability, and flash override status
    zes_device_ext_state_t extDeviceState = {};
    extDeviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
    extDeviceState.pNext = nullptr;

    zes_device_state_t deviceState = {};
    deviceState.pNext = &extDeviceState;

    ze_result_t stateResult = zesDeviceGetState(device, &deviceState);
    if (stateResult == ZE_RESULT_SUCCESS && verbose) {
        std::cout << "--- Device State ---" << std::endl;
        std::cout << "Device reset status: 0x" << std::hex << deviceState.reset << std::dec << std::endl;
        std::cout << "Device repaired status: " << deviceState.repaired << std::endl;

        printDeviceExtStateFlags(device, extDeviceState.flags);
        std::cout << std::endl;
    }

    if ((result == ZE_RESULT_SUCCESS) && verbose) {
        std::cout << "Device is in Normal operations Mode. Device properties retrieved successfully. " << std::endl;
        std::cout << "Device Name = " << properties.core.name << std::endl;
        std::cout << "properties.vendorName = " << properties.vendorName << std::endl;
        std::cout << "properties.core.vendorId = " << properties.core.vendorId << std::endl;
        std::cout << "properties.core.deviceId = " << properties.core.deviceId << std::endl;
        std::cout << "properties.core.uuid = " << std::endl;
        for (uint32_t i = 0; i < ZE_MAX_UUID_SIZE; i++) {
            std::cout << +properties.core.uuid.id[i] << " ";
        }
        std::cout << std::endl;
        return;
    }
    uint32_t count = 0;
    result = zesDeviceEnumFirmwares(device, &count, nullptr);
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << "zesDeviceEnumFirmwares() Failed!!" << std::endl;
        return;
    }
    if (count == 0) {
        std::cout << "Could not retrieve Firmware domains" << std::endl;
        return;
    } else {
        std::cout << "Found " << count << " firmware handles.." << std::endl;
    }

    std::vector<zes_firmware_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumFirmwares(device, &count, handles.data()));

    for (auto handle : handles) {
        zes_firmware_properties_t fwProperties = {};

        VALIDATECALL(zesFirmwareGetProperties(handle, &fwProperties));
        if (verbose) {
            std::cout << "firmware name = " << fwProperties.name << std::endl;
            std::cout << "On Subdevice = " << static_cast<uint32_t>(fwProperties.onSubdevice) << std::endl;
            std::cout << "Subdevice Id = " << fwProperties.subdeviceId << std::endl;
            std::cout << "firmware version = " << fwProperties.version << std::endl;
        }
    }
}

std::string getDeviceActionString(zes_device_action_t action) {
    static const std::map<zes_device_action_t, std::string> deviceActionMap{
        {ZES_DEVICE_ACTION_NONE, "ZES_DEVICE_ACTION_NONE"},
        {ZES_DEVICE_ACTION_WARM_CARD_RESET, "ZES_DEVICE_ACTION_WARM_CARD_RESET"},
        {ZES_DEVICE_ACTION_COLD_CARD_RESET, "ZES_DEVICE_ACTION_COLD_CARD_RESET"},
        {ZES_DEVICE_ACTION_COLD_SYSTEM_REBOOT, "ZES_DEVICE_ACTION_COLD_SYSTEM_REBOOT"}};
    auto i = deviceActionMap.find(action);
    if (i == deviceActionMap.end()) {
        return "Unknown device action";
    } else {
        return deviceActionMap.at(action);
    }
}

void setPciDowngrade(ze_device_handle_t &device, std::vector<std::string> &buf) {
    ze_bool_t shouldDowngrade = static_cast<ze_bool_t>(std::stoi(buf[2]));
    zes_device_action_t pendingAction = ZES_DEVICE_ACTION_NONE;

    if (verbose) {
        std::cout << "Setting PCI link speed downgrade to " << (shouldDowngrade ? "enabled" : "disabled") << std::endl;
    }

    ze_result_t result = zesDevicePciLinkSpeedUpdateExt(device, shouldDowngrade, &pendingAction);

    if (result == ZE_RESULT_SUCCESS && pendingAction == ZES_DEVICE_ACTION_COLD_CARD_RESET) {
        std::cout << "PCI link speed downgrade updated successfully" << std::endl;
        std::cout << "A cold reset is required for the changes to take effect" << std::endl;
    } else {
        std::cout << "Failed to set PCI link speed downgrade: " << getErrorString(result) << std::endl;
        std::cout << "Pending action: " << getDeviceActionString(pendingAction) << std::endl;
    }
}

void testSysmanPci(ze_device_handle_t &device, std::vector<std::string> &buf, uint32_t &curDeviceIndex) {
    std::cout << std::endl
              << " ----  PCI tests ---- " << std::endl;
    zes_pci_properties_t properties = {};
    zes_pci_link_speed_downgrade_ext_properties_t extProps = {};
    extProps.stype = ZES_STRUCTURE_TYPE_PCI_LINK_SPEED_DOWNGRADE_EXT_PROPERTIES;
    zes_pci_config_properties_t configProps = {};
    configProps.stype = ZES_STRUCTURE_TYPE_PCI_CONFIG_PROPERTIES;
    extProps.pNext = &configProps;
    properties.pNext = &extProps;
    VALIDATECALL(zesDevicePciGetProperties(device, &properties));
    if (verbose) {
        std::cout << "properties.address.domain = " << std::hex << properties.address.domain << std::endl;
        std::cout << "properties.address.bus = " << std::hex << properties.address.bus << std::endl;
        std::cout << "properties.address.device = " << std::hex << properties.address.device << std::endl;
        std::cout << "properties.address.function = " << std::hex << properties.address.function << std::endl;
        std::cout << "properties.maxSpeed.gen = " << std::dec << properties.maxSpeed.gen << std::endl;
        std::cout << "properties.maxSpeed.width = " << std::dec << properties.maxSpeed.width << std::endl;
        std::cout << "properties.maxSpeed.maxBandwidth = " << std::dec << properties.maxSpeed.maxBandwidth << std::endl;
        std::cout << "properties.haveBandwidthCounters = " << static_cast<uint32_t>(properties.haveBandwidthCounters) << std::endl;
        std::cout << "properties.havePacketCounters = " << static_cast<uint32_t>(properties.havePacketCounters) << std::endl;
        std::cout << "properties.haveReplayCounters = " << static_cast<uint32_t>(properties.haveReplayCounters) << std::endl;
        std::cout << "properties.pciLinkSpeedUpdateCapable = " << static_cast<bool>(extProps.pciLinkSpeedUpdateCapable) << std::endl;
        std::cout << "properties.maxPciGenSupported = " << static_cast<int32_t>(extProps.maxPciGenSupported) << std::endl;
        std::cout << "configProps.vendorId = " << std::hex << configProps.vendorId << std::endl;
        std::cout << "configProps.deviceId = " << std::hex << configProps.deviceId << std::endl;
        std::cout << "configProps.subsystemVendorId = " << std::hex << configProps.subsystemVendorId << std::endl;
        std::cout << "configProps.subsystemDeviceId = " << std::hex << configProps.subsystemDeviceId << std::endl;
        std::cout << "configProps.revision = " << std::hex << static_cast<uint32_t>(configProps.revision) << std::endl;
        std::cout << "configProps.pcieCapabilityVersion = " << std::dec << configProps.pcieCapabilityVersion << std::endl;
        std::cout << "configProps.supportedLinkSpeeds = " << std::hex << configProps.supportedLinkSpeeds << std::endl;
    }

    uint32_t count = 0;
    VALIDATECALL(zesDevicePciGetBars(device, &count, nullptr));
    if (verbose) {
        std::cout << "Bar count = " << count << std::endl;
    }

    std::vector<zes_pci_bar_properties_t> pciBarProps(count);
    std::vector<zes_pci_bar_properties_1_2_t> pciBarExtProps(count);
    for (uint32_t i = 0; i < count; i++) {
        pciBarExtProps[i].stype = ZES_STRUCTURE_TYPE_PCI_BAR_PROPERTIES_1_2;
        pciBarExtProps[i].pNext = nullptr;
        pciBarProps[i].stype = ZES_STRUCTURE_TYPE_PCI_BAR_PROPERTIES;
        pciBarProps[i].pNext = static_cast<void *>(&pciBarExtProps[i]);
    }

    zes_pci_stats_t pciStats = {};
    VALIDATECALL(zesDevicePciGetStats(device, &pciStats));
    if (verbose) {
        if (properties.haveReplayCounters) {
            std::cout << "pciStats.replayCounter = " << std::dec << pciStats.replayCounter << std::endl;
        }
        if (properties.havePacketCounters) {
            std::cout << "pciStats.packetCounter = " << std::dec << pciStats.packetCounter << std::endl;
        }
        if (properties.haveBandwidthCounters) {
            std::cout << "pciStats.rxCounter = " << std::dec << pciStats.rxCounter << std::endl;
            std::cout << "pciStats.txCounter = " << std::dec << pciStats.txCounter << std::endl;
        }
        std::cout << "pciStats.timestamp = " << std::dec << pciStats.timestamp << std::endl;
        std::cout << "pciStats.speed.gen = " << std::dec << pciStats.speed.gen << std::endl;
        std::cout << "pciStats.speed.width = " << std::dec << pciStats.speed.width << std::endl;
        std::cout << "pciStats.speed.maxBandWidth = " << std::dec << pciStats.speed.maxBandwidth << std::endl;
    }

    VALIDATECALL(zesDevicePciGetBars(device, &count, pciBarProps.data()));
    if (verbose) {
        for (uint32_t i = 0; i < count; i++) {
            std::cout << "pciBarProps.type = " << std::hex << pciBarProps[i].type << std::endl;
            std::cout << "pciBarProps.index = " << std::hex << pciBarProps[i].index << std::endl;
            std::cout << "pciBarProps.base = " << std::hex << pciBarProps[i].base << std::endl;
            std::cout << "pciBarProps.size = " << std::hex << pciBarProps[i].size << std::endl;
            std::cout << "pci_bar_properties_1_2_t.resizableBarSupported = " << static_cast<uint32_t>(pciBarExtProps[i].resizableBarSupported) << std::endl;
            std::cout << "pci_bar_properties_1_2_t.resizableBarEnabled = " << static_cast<uint32_t>(pciBarExtProps[i].resizableBarEnabled) << std::endl;
        }
    }

    zes_pci_state_t pciState = {};
    zes_pci_link_speed_downgrade_ext_state_t extState = {};
    extState.stype = ZES_STRUCTURE_TYPE_PCI_LINK_SPEED_DOWNGRADE_EXT_STATE;
    pciState.pNext = &extState;
    VALIDATECALL(zesDevicePciGetState(device, &pciState));
    if (verbose) {
        std::cout << "pciState.speed.gen = " << std::dec << pciState.speed.gen << std::endl;
        std::cout << "pciState.speed.width = " << std::dec << pciState.speed.width << std::endl;
        std::cout << "pciState.speed.maxBandWidth = " << std::dec << pciState.speed.maxBandwidth << std::endl;
        std::cout << "pciState.pciLinkSpeedDowngradeStatus = " << static_cast<bool>(extState.pciLinkSpeedDowngradeStatus) << std::endl;
    }

    zes_pci_state_t pciConfigState = {};
    zes_intel_pci_config_exp_state_t configState = {};
    configState.stype = ZES_INTEL_STRUCTURE_TYPE_PCI_CONFIG_EXP_STATE;
    pciConfigState.pNext = &configState;
    ze_result_t configStateResult = zesDevicePciGetState(device, &pciConfigState);
    if (verbose) {
        if (configStateResult == ZE_RESULT_SUCCESS) {
            std::cout << "configState.dsCommandParityErrors = " << std::dec << configState.dsCommandParityErrors << std::endl;
            std::cout << "configState.dsDataParityErrors = " << std::dec << configState.dsDataParityErrors << std::endl;
            std::cout << "configState.usCommandParityErrors = " << std::dec << configState.usCommandParityErrors << std::endl;
            std::cout << "configState.usDataParityErrors = " << std::dec << configState.usDataParityErrors << std::endl;
            std::cout << "configState.linkPresentState = " << std::hex << configState.linkPresentState << std::endl;
        } else {
            std::cout << "zesDevicePciGetState with zes_intel_pci_config_exp_state_t failed: " << getErrorString(configStateResult) << std::endl;
        }
    }

    // Handle PCI downgrade setting if requested
    if (buf.size() != 0) {
        uint32_t deviceIndex = static_cast<uint32_t>(std::stoi(buf[1]));
        if (deviceIndex == curDeviceIndex) {
            bool iamroot = (geteuid() == 0);
            if (iamroot) {
                setPciDowngrade(device, buf);
            } else {
                std::cout << "Insufficient permissions to set PCI link speed downgrade" << std::endl;
            }
        }
    }

    curDeviceIndex++;
}

void testSysmanFrequency(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  Frequency tests ---- " << std::endl;
    bool iamroot = (geteuid() == 0);

    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumFrequencyDomains(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve frequency domains" << std::endl;
        return;
    }
    std::vector<zes_freq_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumFrequencyDomains(device, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_freq_properties_t freqProperties = {};
        zes_freq_range_t freqRange = {};
        zes_freq_range_t testFreqRange = {};
        zes_freq_state_t freqState = {};

        VALIDATECALL(zesFrequencyGetProperties(handle, &freqProperties));
        if (verbose) {
            std::cout << "freqProperties.type = " << freqProperties.type << std::endl;
            std::cout << "freqProperties.canControl = " << static_cast<uint32_t>(freqProperties.canControl) << std::endl;
            std::cout << "freqProperties.isThrottleEventSupported = " << static_cast<uint32_t>(freqProperties.isThrottleEventSupported) << std::endl;
            std::cout << "freqProperties.min = " << freqProperties.min << std::endl;
            std::cout << "freqProperties.max = " << freqProperties.max << std::endl;
            if (freqProperties.onSubdevice) {
                std::cout << "freqProperties.subdeviceId = " << freqProperties.subdeviceId << std::endl;
            }
        }

        VALIDATECALL(zesFrequencyGetState(handle, &freqState));
        if (verbose) {
            std::cout << "freqState.currentVoltage = " << freqState.currentVoltage << std::endl;
            std::cout << "freqState.request = " << freqState.request << std::endl;
            std::cout << "freqState.tdp = " << freqState.tdp << std::endl;
            std::cout << "freqState.efficient = " << freqState.efficient << std::endl;
            std::cout << "freqState.actual = " << freqState.actual << std::endl;
            std::cout << "freqState.throttleReasons = " << freqState.throttleReasons << std::endl;
        }

        VALIDATECALL(zesFrequencyGetRange(handle, &freqRange));
        if (verbose) {
            std::cout << "freqRange.min = " << freqRange.min << std::endl;
            std::cout << "freqRange.max = " << freqRange.max << std::endl;
        }
        count = 0;
        VALIDATECALL(zesFrequencyGetAvailableClocks(handle, &count, nullptr));
        std::vector<double> frequency(count);
        VALIDATECALL(zesFrequencyGetAvailableClocks(handle, &count, frequency.data()));
        if (verbose) {
            for (auto freq : frequency) {
                std::cout << " frequency = " << freq << std::endl;
            }
        }
        if (iamroot) {
            // Test setting min and max frequency the same, then restore originals
            testFreqRange.min = freqRange.min;
            testFreqRange.max = freqRange.min;
            if (verbose) {
                std::cout << "Setting Frequency Range . min " << testFreqRange.min << std::endl;
                std::cout << "Setting Frequency Range . max " << testFreqRange.max << std::endl;
            }
            VALIDATECALL(zesFrequencySetRange(handle, &testFreqRange));
            VALIDATECALL(zesFrequencyGetRange(handle, &testFreqRange));
            if (verbose) {
                std::cout << "After Setting Getting Frequency Range . min " << testFreqRange.min << std::endl;
                std::cout << "After Setting Getting Frequency Range . max " << testFreqRange.max << std::endl;
            }
            testFreqRange.min = freqRange.min;
            testFreqRange.max = freqRange.max;
            if (verbose) {
                std::cout << "Setting Frequency Range . min " << testFreqRange.min << std::endl;
                std::cout << "Setting Frequency Range . max " << testFreqRange.max << std::endl;
            }
            VALIDATECALL(zesFrequencySetRange(handle, &testFreqRange));
            VALIDATECALL(zesFrequencyGetRange(handle, &testFreqRange));
            if (verbose) {
                std::cout << "After Setting Getting Frequency Range . min " << testFreqRange.min << std::endl;
                std::cout << "After Setting Getting Frequency Range . max " << testFreqRange.max << std::endl;
            }
        } else {
            std::cout << "Not running as Root. Skipping zetSysmanFrequencySetRange test." << std::endl;
        }
    }
}

std::string getRasErrorCategoryExp(zes_ras_error_category_exp_t category) {
    static const std::map<zes_ras_error_category_exp_t, std::string> rasErrorCategoryMap{
        {ZES_RAS_ERROR_CATEGORY_EXP_RESET, "ZES_RAS_ERROR_CATEGORY_EXP_RESET"},
        {ZES_RAS_ERROR_CATEGORY_EXP_PROGRAMMING_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_PROGRAMMING_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_DRIVER_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_DRIVER_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_NON_COMPUTE_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_NON_COMPUTE_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_CACHE_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_CACHE_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_DISPLAY_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_DISPLAY_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_SCALE_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_SCALE_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_L3FABRIC_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_L3FABRIC_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_FABRIC_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_FABRIC_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_PCIE_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_PCIE_ERRORS"},
        {ZES_RAS_ERROR_CATEGORY_EXP_SOC_INTERNAL_ERRORS, "ZES_RAS_ERROR_CATEGORY_EXP_SOC_INTERNAL_ERRORS"}};
    auto i = rasErrorCategoryMap.find(category);
    if (i == rasErrorCategoryMap.end()) {
        return "Unknown RAS error category";
    } else {
        return rasErrorCategoryMap.at(category);
    }
}

void testSysmanRasExp(ze_device_handle_t &device, bool doSet = false, uint64_t setThreshold = 0) {
    std::cout << std::endl
              << " ----  Ras Exp tests ---- " << std::endl;
    uint32_t count = 0;
    bool iamroot = (geteuid() == 0);
    VALIDATECALL(zesDeviceEnumRasErrorSets(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Ras Error Sets" << std::endl;
        return;
    }
    std::vector<zes_ras_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumRasErrorSets(device, &count, handles.data()));
    uint32_t handleIndex = 0;
    for (const auto &handle : handles) {
        zes_ras_properties_t rasProperties = {};

        VALIDATECALL(zesRasGetProperties(handle, &rasProperties));
        std::string handleType = (rasProperties.type == ZES_RAS_ERROR_TYPE_UNCORRECTABLE) ? "Uncorrectable" : "Correctable";
        std::cout << "\n"
                  << ++handleIndex << ". Running RAS APIs for " << handleType << " errors (rasProperties.type=" << rasProperties.type << ") Type Handle" << std::endl;
        if (rasProperties.onSubdevice) {
            std::cout << "  subdeviceId: " << rasProperties.subdeviceId << std::endl;
        }

        std::cout << "  ----- Testing Standard State API -----" << std::endl;
        uint32_t rasCategoryCount = 0;
        ze_result_t result = ZE_RESULT_SUCCESS;
        VALIDATECALL(result = zesRasGetStateExp(handle, &rasCategoryCount, nullptr));
        if (result == ZE_RESULT_SUCCESS) {
            std::vector<zes_ras_state_exp_t> rasStates(rasCategoryCount);
            VALIDATECALL(result = zesRasGetStateExp(handle, &rasCategoryCount, rasStates.data()));
            if (result == ZE_RESULT_SUCCESS && verbose) {
                std::cout << "  zesRasGetStateExp (" << rasCategoryCount << " categories):" << std::endl;
                for (uint32_t i = 0; i < rasCategoryCount; i++) {
                    std::cout << "    " << getRasErrorCategoryExp(rasStates[i].category) << "  count=" << rasStates[i].errorCounter << std::endl;
                }
            }
        }
        std::cout << std::endl;

        std::cout << "  ----- Testing Categories & State EXP APIs -----" << std::endl;
        uint32_t supportedCategoryCount = 0;
        VALIDATECALL(result = zesRasGetSupportedCategoriesExp(handle, &supportedCategoryCount, nullptr));
        if (result != ZE_RESULT_SUCCESS) {
            continue;
        }
        std::vector<zes_ras_error_category_exp_t> supportedCategories(supportedCategoryCount);
        VALIDATECALL(result = zesRasGetSupportedCategoriesExp(handle, &supportedCategoryCount, supportedCategories.data()));
        if (result == ZE_RESULT_SUCCESS) {
            std::cout << "  zesRasGetSupportedCategoriesExp (" << supportedCategoryCount << " categories):" << std::endl;
            for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                std::cout << "    " << getRasErrorCategoryExp(supportedCategories[i]) << std::endl;
            }
        }
        std::cout << std::endl;

        // zesRasGetStateExp2: selective query with caller-provided category list
        std::vector<zes_ras_state_exp2_t> rasStatesExp2(supportedCategoryCount);
        for (uint32_t i = 0; i < supportedCategoryCount; i++) {
            rasStatesExp2[i].stype = ZES_STRUCTURE_TYPE_RAS_STATE_EXP2;
            rasStatesExp2[i].pNext = nullptr;
            rasStatesExp2[i].errorCounter = 0;
        }
        VALIDATECALL(result = zesRasGetStateExp2(handle, supportedCategoryCount, supportedCategories.data(), rasStatesExp2.data()));
        if (result == ZE_RESULT_SUCCESS && verbose) {
            std::cout << "  zesRasGetStateExp2 (" << supportedCategoryCount << " categories):" << std::endl;
            for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                std::cout << "    " << getRasErrorCategoryExp(supportedCategories[i]) << "  count=" << rasStatesExp2[i].errorCounter << std::endl;
            }
        }
        std::cout << std::endl;

        if (iamroot) {
            std::cout << "  ----- Testing Get Config Exp API -----" << std::endl;
            std::vector<zes_ras_config_exp_t> initialConfig(supportedCategoryCount);

            for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                initialConfig[i].stype = ZES_STRUCTURE_TYPE_RAS_CONFIG_EXP;
                initialConfig[i].pNext = nullptr;
                initialConfig[i].category = supportedCategories[i];
                initialConfig[i].threshold = 0;
            }

            // Step 1: Get current thresholds
            VALIDATECALL(result = zesRasGetConfigExp(handle, supportedCategoryCount, initialConfig.data()));
            if (result == ZE_RESULT_SUCCESS) {
                std::cout << "  zesRasGetConfigExp:" << std::endl;
                for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                    std::cout << "    " << getRasErrorCategoryExp(initialConfig[i].category) << "  threshold=" << initialConfig[i].threshold << std::endl;
                }
            }

            std::cout << std::endl;
            if (doSet) {
                std::cout << "  ----- Testing Set Config Exp API -----" << std::endl;
                uint64_t thresholdValue = setThreshold;
                std::vector<zes_ras_config_exp_t> setConfig(supportedCategoryCount);
                std::vector<zes_ras_config_exp_t> verifyConfig(supportedCategoryCount);

                for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                    setConfig[i].stype = ZES_STRUCTURE_TYPE_RAS_CONFIG_EXP;
                    setConfig[i].pNext = nullptr;
                    setConfig[i].category = supportedCategories[i];
                    setConfig[i].threshold = thresholdValue;

                    verifyConfig[i].stype = ZES_STRUCTURE_TYPE_RAS_CONFIG_EXP;
                    verifyConfig[i].pNext = nullptr;
                    verifyConfig[i].category = supportedCategories[i];
                    verifyConfig[i].threshold = 0;
                }

                // Step 2: Set threshold
                VALIDATECALL(result = zesRasSetConfigExp(handle, supportedCategoryCount, setConfig.data()));
                if (result == ZE_RESULT_SUCCESS) {
                    std::cout << "  zesRasSetConfigExp (threshold=" << thresholdValue << "):" << std::endl;
                    for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                        std::cout << "    " << getRasErrorCategoryExp(setConfig[i].category) << "  threshold=" << setConfig[i].threshold << std::endl;
                    }
                    std::cout << std::endl;

                    // Step 3: Verify the set threshold using get
                    VALIDATECALL(result = zesRasGetConfigExp(handle, supportedCategoryCount, verifyConfig.data()));
                    if (result == ZE_RESULT_SUCCESS) {
                        std::cout << "  zesRasGetConfigExp (verify):" << std::endl;
                        bool allMatch = true;
                        for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                            bool match = (verifyConfig[i].threshold == thresholdValue);
                            std::cout << "    " << getRasErrorCategoryExp(verifyConfig[i].category)
                                      << "  threshold=" << verifyConfig[i].threshold
                                      << (match ? "  [OK]" : "  [MISMATCH]") << std::endl;
                            if (!match) {
                                allMatch = false;
                            }
                        }
                        std::cout << "  " << (allMatch ? "All thresholds verified successfully." : ("ERROR: One or more thresholds did not match expected value of " + std::to_string(thresholdValue) + ".")) << std::endl;
                    }
                }
                std::cout << std::endl;
            }

            std::cout << "  ----- Testing Clear State Exp API -----" << std::endl;
            std::vector<zes_ras_state_exp2_t> rasStatesBeforeClear(supportedCategoryCount);
            for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                rasStatesBeforeClear[i].stype = ZES_STRUCTURE_TYPE_RAS_STATE_EXP2;
                rasStatesBeforeClear[i].pNext = nullptr;
                rasStatesBeforeClear[i].errorCounter = 0;
            }
            VALIDATECALL(result = zesRasGetStateExp2(handle, supportedCategoryCount, supportedCategories.data(), rasStatesBeforeClear.data()));
            if (result == ZE_RESULT_SUCCESS && verbose) {
                std::cout << "  zesRasGetStateExp2 (before clear, " << supportedCategoryCount << " categories):" << std::endl;
                for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                    std::cout << "    " << getRasErrorCategoryExp(supportedCategories[i])
                              << "  count=" << rasStatesBeforeClear[i].errorCounter << std::endl;
                }
                std::cout << std::endl;
            }

            // Clear error states for each supported category
            bool allClearsSucceeded = true;
            for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                VALIDATECALL(result = zesRasClearStateExp(handle, supportedCategories[i]));
                if (result != ZE_RESULT_SUCCESS) {
                    allClearsSucceeded = false;
                }
            }

            if (!allClearsSucceeded) {
                continue;
            }

            std::vector<zes_ras_state_exp2_t> rasStatesAfterClear(supportedCategoryCount);
            for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                rasStatesAfterClear[i].stype = ZES_STRUCTURE_TYPE_RAS_STATE_EXP2;
                rasStatesAfterClear[i].pNext = nullptr;
                rasStatesAfterClear[i].errorCounter = 0;
            }
            VALIDATECALL(result = zesRasGetStateExp2(handle, supportedCategoryCount, supportedCategories.data(), rasStatesAfterClear.data()));
            if (result == ZE_RESULT_SUCCESS && verbose) {
                std::cout << "  zesRasGetStateExp2 (after clear, " << supportedCategoryCount << " categories):" << std::endl;
                for (uint32_t i = 0; i < supportedCategoryCount; i++) {
                    std::cout << "    " << getRasErrorCategoryExp(supportedCategories[i])
                              << "  count=" << rasStatesAfterClear[i].errorCounter << std::endl;
                }
                std::cout << std::endl;
            }
        }
    }
}

typedef ze_result_t(ZE_APICALL *zesIntelDeviceRasGetCperOnQueryExp_pfn)(
    zes_device_handle_t hDevice,
    ze_bool_t *pEnabled);

typedef ze_result_t(ZE_APICALL *zesIntelDeviceRasSetCperOnQueryExp_pfn)(
    zes_device_handle_t hDevice,
    ze_bool_t enable);

zesIntelDeviceRasGetCperOnQueryExp_pfn zesIntelDeviceRasGetCperOnQueryExpPtr = nullptr;
zesIntelDeviceRasSetCperOnQueryExp_pfn zesIntelDeviceRasSetCperOnQueryExpPtr = nullptr;

void getRasCperOnQueryExpFunctionPointers(zes_driver_handle_t driverHandle) {
    VALIDATECALL(zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDeviceRasGetCperOnQueryExp", reinterpret_cast<void **>(&zesIntelDeviceRasGetCperOnQueryExpPtr)));
    VALIDATECALL(zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDeviceRasSetCperOnQueryExp", reinterpret_cast<void **>(&zesIntelDeviceRasSetCperOnQueryExpPtr)));
}

void queryRasCountersOfFirstErrorSet(ze_device_handle_t &device) {
    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumRasErrorSets(device, &count, nullptr));
    if (count == 0) {
        std::cout << "  Could not retrieve Ras error sets to query the counters of" << std::endl;
        return;
    }

    std::vector<zes_ras_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumRasErrorSets(device, &count, handles.data()));

    ze_result_t result = ZE_RESULT_SUCCESS;
    uint32_t supportedCategoryCount = 0;
    VALIDATECALL(result = zesRasGetSupportedCategoriesExp(handles[0], &supportedCategoryCount, nullptr));
    if (result != ZE_RESULT_SUCCESS) {
        return;
    }
    std::vector<zes_ras_error_category_exp_t> supportedCategories(supportedCategoryCount);
    VALIDATECALL(result = zesRasGetSupportedCategoriesExp(handles[0], &supportedCategoryCount, supportedCategories.data()));
    if (result != ZE_RESULT_SUCCESS) {
        return;
    }

    std::vector<zes_ras_state_exp2_t> rasStates(supportedCategoryCount);
    for (uint32_t i = 0; i < supportedCategoryCount; i++) {
        rasStates[i].stype = ZES_STRUCTURE_TYPE_RAS_STATE_EXP2;
        rasStates[i].pNext = nullptr;
        rasStates[i].errorCounter = 0;
    }
    result = zesRasGetStateExp2(handles[0], supportedCategoryCount, supportedCategories.data(), rasStates.data());
    std::cout << "  Counter query while started        : " << getErrorString(result)
              << " (a CPER record is expected in the info log)" << std::endl;
    if (result == ZE_RESULT_SUCCESS && verbose) {
        std::cout << "  zesRasGetStateExp2 (" << supportedCategoryCount << " categories):" << std::endl;
        for (uint32_t i = 0; i < supportedCategoryCount; i++) {
            std::cout << "    " << getRasErrorCategoryExp(supportedCategories[i])
                      << "  count=" << rasStates[i].errorCounter << std::endl;
        }
    }
}

void testSysmanRasCperOnQuery(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  Ras CPER log on counter query tests ---- " << std::endl;

    if ((zesIntelDeviceRasGetCperOnQueryExpPtr == nullptr) || (zesIntelDeviceRasSetCperOnQueryExpPtr == nullptr)) {
        std::cout << "Ras CPER on query EXP function pointers not available" << std::endl;
        return;
    }

    ze_bool_t originalEnabled = false;
    ze_result_t result = zesIntelDeviceRasGetCperOnQueryExpPtr(device, &originalEnabled);
    std::cout << "  zesIntelDeviceRasGetCperOnQueryExp : " << getErrorString(result) << std::endl;
    if (result != ZE_RESULT_SUCCESS) {
        return;
    }
    std::cout << "  CPER log on counter query          : " << (originalEnabled ? "started" : "stopped") << std::endl;

    bool iamroot = (geteuid() == 0);
    if (!iamroot) {
        std::cout << "Not running as Root. Skipping the Ras CPER on query set test." << std::endl;
        return;
    }

    const ze_bool_t toggledEnabled = originalEnabled ? false : true;
    result = zesIntelDeviceRasSetCperOnQueryExpPtr(device, toggledEnabled);
    std::cout << "  zesIntelDeviceRasSetCperOnQueryExp : " << getErrorString(result)
              << " (" << (toggledEnabled ? "start" : "stop") << ")" << std::endl;
    if (result != ZE_RESULT_SUCCESS) {
        return;
    }

    ze_bool_t readBackEnabled = false;
    result = zesIntelDeviceRasGetCperOnQueryExpPtr(device, &readBackEnabled);
    const bool isSettingConfirmed = (result == ZE_RESULT_SUCCESS);
    if (isSettingConfirmed) {
        std::cout << "  Setting after the set              : " << (readBackEnabled ? "started" : "stopped")
                  << ((readBackEnabled == toggledEnabled) ? " (as requested)" : " (NOT as requested)") << std::endl;
    } else {
        std::cout << "  zesIntelDeviceRasGetCperOnQueryExp : " << getErrorString(result)
                  << ", skipping the counter query" << std::endl;
    }

    if (isSettingConfirmed && readBackEnabled) {
        queryRasCountersOfFirstErrorSet(device);
    }

    std::cout << "  Restoring the original setting      : "
              << getErrorString(zesIntelDeviceRasSetCperOnQueryExpPtr(device, originalEnabled)) << std::endl;
}

void testSysmanRas(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  Ras tests ---- " << std::endl;
    uint32_t count = 0;
    bool iamroot = (geteuid() == 0);
    VALIDATECALL(zesDeviceEnumRasErrorSets(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Ras Error Sets" << std::endl;
        return;
    }
    std::vector<zes_ras_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumRasErrorSets(device, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_ras_properties_t rasProperties = {};
        zes_ras_state_t rasState = {};

        VALIDATECALL(zesRasGetProperties(handle, &rasProperties));
        if (verbose) {
            std::cout << "rasProperties.type = " << rasProperties.type << std::endl;
            if (rasProperties.onSubdevice) {
                std::cout << "rasProperties.subdeviceId = " << rasProperties.subdeviceId << std::endl;
            }
        }
        ze_bool_t clear = 0;
        VALIDATECALL(zesRasGetState(handle, clear, &rasState));
        if (verbose) {
            if (rasProperties.type == ZES_RAS_ERROR_TYPE_UNCORRECTABLE) {
                std::cout << "Number of fatal accelerator engine resets attempted by the driver = " << rasState.category[ZES_RAS_ERROR_CAT_RESET] << std::endl;
                std::cout << "Number of fatal errors that have occurred in caches = " << rasState.category[ZES_RAS_ERROR_CAT_CACHE_ERRORS] << std::endl;
                std::cout << "Number of fatal programming errors that have occurred  = " << rasState.category[ZES_RAS_ERROR_CAT_PROGRAMMING_ERRORS] << std::endl;
                std::cout << "Number of fatal driver errors that have occurred  = " << rasState.category[ZES_RAS_ERROR_CAT_DRIVER_ERRORS] << std::endl;
                std::cout << "Number of fatal compute errors that have occurred  = " << rasState.category[ZES_RAS_ERROR_CAT_COMPUTE_ERRORS] << std::endl;
                std::cout << "Number of fatal non compute errors that have occurred  = " << rasState.category[ZES_RAS_ERROR_CAT_NON_COMPUTE_ERRORS] << std::endl;
                std::cout << "Number of fatal display errors that have occurred  = " << rasState.category[ZES_RAS_ERROR_CAT_DISPLAY_ERRORS] << std::endl;
            } else {
                std::cout << "Number of correctable accelerator engine resets attempted by the driver = " << rasState.category[ZES_RAS_ERROR_CAT_RESET] << std::endl;
                std::cout << "Number of correctable errors that have occurred in caches = " << rasState.category[ZES_RAS_ERROR_CAT_CACHE_ERRORS] << std::endl;
                std::cout << "Number of correctable programming errors that have occurred  = " << rasState.category[ZES_RAS_ERROR_CAT_PROGRAMMING_ERRORS] << std::endl;
                std::cout << "Number of correctable driver errors that have occurred  = " << rasState.category[ZES_RAS_ERROR_CAT_DRIVER_ERRORS] << std::endl;
                std::cout << "Number of correctable compute errors that have occurred  = " << rasState.category[ZES_RAS_ERROR_CAT_COMPUTE_ERRORS] << std::endl;
                std::cout << "Number of correctable non compute errors that have occurred  = " << rasState.category[ZES_RAS_ERROR_CAT_NON_COMPUTE_ERRORS] << std::endl;
                std::cout << "Number of correctable display errors that have occurred  = " << rasState.category[ZES_RAS_ERROR_CAT_DISPLAY_ERRORS] << std::endl;
            }
        }
        if (iamroot) {
            zes_ras_config_t getConfig = {};
            zes_ras_config_t setConfig = {};
            setConfig.totalThreshold = 14;
            memset(setConfig.detailedThresholds.category, 0, sizeof(setConfig.detailedThresholds.category));
            VALIDATECALL(zesRasSetConfig(handle, &setConfig));
            if (verbose) {
                std::cout << "Setting Total threshold = " << setConfig.totalThreshold << std::endl;
                std::cout << "Setting Threshold for Engine Resets = " << setConfig.detailedThresholds.category[0] << std::endl;
                std::cout << "Setting Threshold for Programming Errors = " << setConfig.detailedThresholds.category[1] << std::endl;
                std::cout << "Setting Threshold for Driver Errors = " << setConfig.detailedThresholds.category[2] << std::endl;
                std::cout << "Setting Threshold for Compute Errors = " << setConfig.detailedThresholds.category[3] << std::endl;
                std::cout << "Setting Threshold for Non Compute Errors = " << setConfig.detailedThresholds.category[4] << std::endl;
                std::cout << "Setting Threshold for Cache Errors = " << setConfig.detailedThresholds.category[5] << std::endl;
                std::cout << "Setting Threshold for Display Errors = " << setConfig.detailedThresholds.category[6] << std::endl;
            }
            VALIDATECALL(zesRasGetConfig(handle, &getConfig));
            if (verbose) {
                std::cout << "Getting Total threshold = " << getConfig.totalThreshold << std::endl;
                std::cout << "Getting Threshold for Engine Resets = " << getConfig.detailedThresholds.category[0] << std::endl;
                std::cout << "Getting Threshold for Programming Errors = " << getConfig.detailedThresholds.category[1] << std::endl;
                std::cout << "Getting Threshold for Driver Errors = " << getConfig.detailedThresholds.category[2] << std::endl;
                std::cout << "Getting Threshold for Compute Errors = " << getConfig.detailedThresholds.category[3] << std::endl;
                std::cout << "Getting Threshold for Non Compute Errors = " << getConfig.detailedThresholds.category[4] << std::endl;
                std::cout << "Getting Threshold for Cache Errors = " << getConfig.detailedThresholds.category[5] << std::endl;
                std::cout << "Getting Threshold for Display Errors = " << getConfig.detailedThresholds.category[6] << std::endl;
            }
        }
    }
}
std::string getStandbyType(zes_standby_type_t standbyType) {
    if (standbyType == ZES_STANDBY_TYPE_GLOBAL) {
        return "ZES_STANDBY_TYPE_GLOBAL";
    } else {
        return "NOT SUPPORTED Standby Type ";
    }
}
std::string getStandbyMode(zes_standby_promo_mode_t standbyMode) {
    if (standbyMode == ZES_STANDBY_PROMO_MODE_DEFAULT) {
        return "ZES_STANDBY_PROMO_MODE_DEFAULT";
    } else if (standbyMode == ZES_STANDBY_PROMO_MODE_NEVER) {
        return "ZES_STANDBY_PROMO_MODE_NEVER";
    } else {
        return "NOT SUPPORTED Standby Type ";
    }
}
void testSysmanStandby(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  Standby tests ---- " << std::endl;
    bool iamroot = (geteuid() == 0);

    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumStandbyDomains(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Standby domains" << std::endl;
        return;
    }
    std::vector<zes_standby_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumStandbyDomains(device, &count, handles.data()));
    for (const auto &handle : handles) {
        zes_standby_properties_t standbyProperties = {};
        zes_standby_promo_mode_t standbyMode = ZES_STANDBY_PROMO_MODE_FORCE_UINT32;

        VALIDATECALL(zesStandbyGetProperties(handle, &standbyProperties));
        if (verbose) {
            std::cout << "standbyProperties.type = " << getStandbyType(standbyProperties.type) << std::endl;
            if (standbyProperties.onSubdevice) {
                std::cout << "standbyProperties.subdeviceId = " << standbyProperties.subdeviceId << std::endl;
            }
        }

        VALIDATECALL(zesStandbyGetMode(handle, &standbyMode));
        if (verbose) {
            std::cout << "standbyMode.type = " << getStandbyMode(standbyMode) << std::endl;
        }

        if (iamroot) {
            std::cout << "Setting Standby Mode Default" << std::endl;
            VALIDATECALL(zesStandbySetMode(handle, ZES_STANDBY_PROMO_MODE_DEFAULT));
            VALIDATECALL(zesStandbyGetMode(handle, &standbyMode));
            if (verbose) {
                std::cout << "standbyMode.type = " << getStandbyMode(standbyMode) << std::endl;
            }

            std::cout << "Setting Standby Mode Never" << std::endl;
            VALIDATECALL(zesStandbySetMode(handle, ZES_STANDBY_PROMO_MODE_NEVER));
            VALIDATECALL(zesStandbyGetMode(handle, &standbyMode));
            if (verbose) {
                std::cout << "standbyMode.type = " << getStandbyMode(standbyMode) << std::endl;
            }

            // Restore the original mode after the test.
            std::cout << "Restore Standby Mode" << std::endl;
            VALIDATECALL(zesStandbyGetMode(handle, &standbyMode));
        } else {
            std::cout << "Not running as Root. Skipping zetSysmanStandbySetMode test." << std::endl;
        }
    }
}
std::string getEngineType(zes_engine_group_t engineGroup) {
    static const std::map<zes_engine_group_t, std::string> mgetEngineType{
        {ZES_ENGINE_GROUP_ALL, "ZES_ENGINE_GROUP_ALL"},
        {ZES_ENGINE_GROUP_COMPUTE_ALL, "ZES_ENGINE_GROUP_COMPUTE_ALL"},
        {ZES_ENGINE_GROUP_MEDIA_ALL, "ZES_ENGINE_GROUP_MEDIA_ALL"},
        {ZES_ENGINE_GROUP_COPY_ALL, "ZES_ENGINE_GROUP_COPY_ALL"},
        {ZES_ENGINE_GROUP_COMPUTE_SINGLE, "ZES_ENGINE_GROUP_COMPUTE_SINGLE"},
        {ZES_ENGINE_GROUP_RENDER_SINGLE, "ZES_ENGINE_GROUP_RENDER_SINGLE"},
        {ZES_ENGINE_GROUP_MEDIA_DECODE_SINGLE, "ZES_ENGINE_GROUP_MEDIA_DECODE_SINGLE"},
        {ZES_ENGINE_GROUP_MEDIA_ENCODE_SINGLE, "ZES_ENGINE_GROUP_MEDIA_ENCODE_SINGLE"},
        {ZES_ENGINE_GROUP_COPY_SINGLE, "ZES_ENGINE_GROUP_COPY_SINGLE"},
        {ZES_ENGINE_GROUP_MEDIA_ENHANCEMENT_SINGLE, "ZES_ENGINE_GROUP_MEDIA_ENHANCEMENT_SINGLE"},
        {ZES_ENGINE_GROUP_3D_SINGLE, "ZES_ENGINE_GROUP_3D_SINGLE"},
        {ZES_ENGINE_GROUP_3D_RENDER_COMPUTE_ALL, "ZES_ENGINE_GROUP_3D_RENDER_COMPUTE_ALL"},
        {ZES_ENGINE_GROUP_RENDER_ALL, "ZES_ENGINE_GROUP_RENDER_ALL"},
        {ZES_ENGINE_GROUP_3D_ALL, "ZES_ENGINE_GROUP_3D_ALL"},
        {ZES_ENGINE_GROUP_MEDIA_CODEC_SINGLE, "ZES_ENGINE_GROUP_MEDIA_CODEC_SINGLE"}};
    auto i = mgetEngineType.find(engineGroup);
    if (i == mgetEngineType.end()) {
        return "No supported engine group type available";
    } else {
        return mgetEngineType.at(engineGroup);
    }
}

void testSysmanEngine(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  Engine tests ---- " << std::endl;

    zes_device_properties_t deviceProperties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    VALIDATECALL(zesDeviceGetProperties(device, &deviceProperties));
    if (verbose) {
        std::cout << "Device UUID: " << std::endl;
        for (uint32_t i = 0; i < ZE_MAX_UUID_SIZE; i++) {
            std::cout << static_cast<uint32_t>(deviceProperties.core.uuid.id[i]) << " ";
        }
        std::cout << std::endl;
    }

    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumEngineGroups(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Engine domains" << std::endl;
        return;
    }
    std::vector<zes_engine_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumEngineGroups(device, &count, handles.data()));
    for (uint32_t i = 0; i < 10; i++) {
        std::cout << "[" << i << "]" << std::endl;
        for (const auto &handle : handles) {
            zes_engine_properties_t engineProperties = {};
            zes_engine_stats_t engineStats = {};

            VALIDATECALL(zesEngineGetProperties(handle, &engineProperties));

            if (verbose) {
                std::cout << "Engine Type = " << getEngineType(engineProperties.type);
                if (engineProperties.onSubdevice) {
                    std::cout << " || Subdevice Id = " << engineProperties.subdeviceId;
                }
            }

            VALIDATECALL(zesEngineGetActivity(handle, &engineStats));
            if (verbose) {
                std::cout << " || Active Time = " << engineStats.activeTime;
                std::cout << " || Timestamp = " << engineStats.timestamp;
            }
            std::cout << std::endl;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        std::cout << "~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~" << std::endl;
    }
}

typedef ze_result_t(ZE_APICALL *zesIntelEngineActivityCollectionExp_pfn)(
    zes_engine_handle_t hEngine);

zesIntelEngineActivityCollectionExp_pfn zesIntelEngineStartActivityCollectionExpPtr = nullptr;
zesIntelEngineActivityCollectionExp_pfn zesIntelEngineStopActivityCollectionExpPtr = nullptr;

void getEngineActivityCollectionExpFunctionPointers(zes_driver_handle_t driverHandle) {
    VALIDATECALL(zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelEngineStartActivityCollectionExp", reinterpret_cast<void **>(&zesIntelEngineStartActivityCollectionExpPtr)));
    VALIDATECALL(zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelEngineStopActivityCollectionExp", reinterpret_cast<void **>(&zesIntelEngineStopActivityCollectionExpPtr)));
}

std::set<int> getOpenFileDescriptors() {
#if defined(_WIN32)
    return {};
#else  // defined(_WIN32)
    std::set<int> fileDescriptors;
    DIR *fdDirectory = opendir("/proc/self/fd");
    if (fdDirectory == nullptr) {
        return fileDescriptors;
    }
    const int scanFd = dirfd(fdDirectory);
    while (const dirent *entry = readdir(fdDirectory)) {
        char *entryEnd = nullptr;
        const long entryFd = strtol(entry->d_name, &entryEnd, 10);
        const bool isFdEntry = (entryEnd != entry->d_name) && (*entryEnd == '\0');
        if (isFdEntry && (static_cast<int>(entryFd) != scanFd)) {
            fileDescriptors.insert(static_cast<int>(entryFd));
        }
    }
    closedir(fdDirectory);
    return fileDescriptors;
#endif // defined(_WIN32)
}

void printFileDescriptorDifference(const std::string &label, const std::set<int> &presentIn, const std::set<int> &absentFrom) {
    std::cout << label;
    bool anyReported = false;
    for (const auto fileDescriptor : presentIn) {
        if (absentFrom.count(fileDescriptor) == 0) {
            std::cout << fileDescriptor << " ";
            anyReported = true;
        }
    }
    if (!anyReported) {
        std::cout << "none";
    }
    std::cout << std::endl;
}

std::string getFileDescriptorTarget(int fileDescriptor) {
#if defined(_WIN32)
    return "unknown";
#else  // defined(_WIN32)
    const std::string linkPath = "/proc/self/fd/" + std::to_string(fileDescriptor);
    char target[512] = {};
    const ssize_t targetLength = readlink(linkPath.c_str(), target, sizeof(target) - 1);
    if (targetLength < 0) {
        return "unknown";
    }
    return std::string(target, static_cast<size_t>(targetLength));
#endif // defined(_WIN32)
}

void printFileDescriptorsLeftOpen(const std::string &label, const std::set<int> &beforeStart, const std::set<int> &afterStart, const std::set<int> &afterStop) {
    std::cout << label;
    bool anyReported = false;
    for (const auto fileDescriptor : afterStart) {
        if ((beforeStart.count(fileDescriptor) == 0) && (afterStop.count(fileDescriptor) != 0)) {
            std::cout << fileDescriptor << " -> " << getFileDescriptorTarget(fileDescriptor) << " ";
            anyReported = true;
        }
    }
    if (!anyReported) {
        std::cout << "none";
    }
    std::cout << std::endl;
}

void testSysmanEngineActivityCollection(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  Engine activity collection tests ---- " << std::endl;

    if ((zesIntelEngineStartActivityCollectionExpPtr == nullptr) || (zesIntelEngineStopActivityCollectionExpPtr == nullptr)) {
        std::cout << "Engine activity collection EXP function pointers not available" << std::endl;
        return;
    }

    bool iamroot = (geteuid() == 0);
    if (!iamroot) {
        std::cout << "Not running as Root. Skipping Engine activity collection test." << std::endl;
        return;
    }

    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumEngineGroups(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Engine domains" << std::endl;
        return;
    }
    std::vector<zes_engine_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumEngineGroups(device, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_engine_properties_t engineProperties = {};
        VALIDATECALL(zesEngineGetProperties(handle, &engineProperties));

        std::cout << std::endl
                  << "Engine Type = " << getEngineType(engineProperties.type);
        if (engineProperties.onSubdevice) {
            std::cout << " || Subdevice Id = " << engineProperties.subdeviceId;
        }
        std::cout << std::endl;

        const std::set<int> fdsBeforeStart = getOpenFileDescriptors();
        const ze_result_t startResult = zesIntelEngineStartActivityCollectionExpPtr(handle);
        std::cout << "  zesIntelEngineStartActivityCollectionExp : " << getErrorString(startResult) << std::endl;
        if (startResult != ZE_RESULT_SUCCESS) {
            continue;
        }
        const std::set<int> fdsAfterStart = getOpenFileDescriptors();
        printFileDescriptorDifference("  Descriptors opened by the start          : ", fdsAfterStart, fdsBeforeStart);

        zes_engine_stats_t stats = {};
        VALIDATECALL(zesEngineGetActivity(handle, &stats));
        std::cout << "  Activity while collecting                : Active Time = " << stats.activeTime
                  << " us || Timestamp = " << stats.timestamp << " us" << std::endl;

        std::cout << "  zesIntelEngineStopActivityCollectionExp  : " << getErrorString(zesIntelEngineStopActivityCollectionExpPtr(handle)) << std::endl;
        const std::set<int> fdsAfterStop = getOpenFileDescriptors();
        printFileDescriptorDifference("  Descriptors closed by the stop           : ", fdsAfterStart, fdsAfterStop);
        printFileDescriptorsLeftOpen("  Descriptors left open by the stop        : ", fdsBeforeStart, fdsAfterStart, fdsAfterStop);
    }
}

std::string getSchedulerModeName(zes_sched_mode_t mode) {
    static const std::map<zes_sched_mode_t, std::string> mgetSchedulerModeName{
        {ZES_SCHED_MODE_TIMEOUT, "ZES_SCHED_MODE_TIMEOUT"},
        {ZES_SCHED_MODE_TIMESLICE, "ZES_SCHED_MODE_TIMESLICE"},
        {ZES_SCHED_MODE_EXCLUSIVE, "ZES_SCHED_MODE_EXCLUSIVE"},
        {ZES_SCHED_MODE_COMPUTE_UNIT_DEBUG, "ZES_SCHED_MODE_COMPUTE_UNIT_DEBUG"}};
    auto i = mgetSchedulerModeName.find(mode);
    if (i == mgetSchedulerModeName.end()) {
        return "NOT SUPPORTED MODE SET";
    } else {
        return mgetSchedulerModeName.at(mode);
    }
}

void testSysmanScheduler(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  Scheduler tests ---- " << std::endl;
    bool iamroot = (geteuid() == 0);

    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumSchedulers(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve scheduler domains" << std::endl;
        return;
    }
    std::vector<zes_sched_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumSchedulers(device, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_sched_properties_t pProperties = {};
        VALIDATECALL(zesSchedulerGetProperties(handle, &pProperties));
        if (verbose) {
            std::cout << "On subdevice = " << static_cast<uint32_t>(pProperties.onSubdevice) << std::endl;
            std::cout << "SubdeviceId = " << static_cast<uint32_t>(pProperties.subdeviceId) << std::endl;
            std::cout << "Can control = " << static_cast<uint32_t>(pProperties.canControl) << std::endl;
            std::cout << "Engines = " << static_cast<uint32_t>(pProperties.engines) << std::endl;
            std::cout << "Supported Mode = " << static_cast<uint32_t>(pProperties.supportedModes) << std::endl;
        }
        zes_sched_mode_t currentMode = {};
        VALIDATECALL(zesSchedulerGetCurrentMode(handle, &currentMode));
        if (verbose) {
            std::cout << "Current Mode = " << getSchedulerModeName(currentMode) << std::endl;
        }
        zes_sched_timeout_properties_t timeoutProperties = {};
        zes_sched_timeslice_properties_t timesliceProperties = {};

        VALIDATECALL(zesSchedulerGetTimeoutModeProperties(handle, false, &timeoutProperties));
        if (verbose) {
            std::cout << "Timeout Mode Watchdog Timeout = " << timeoutProperties.watchdogTimeout << std::endl;
        }

        VALIDATECALL(zesSchedulerGetTimesliceModeProperties(handle, false, &timesliceProperties));
        if (verbose) {
            std::cout << "Timeslice Mode Interval = " << timesliceProperties.interval << std::endl;
            std::cout << "Timeslice Mode Yield Timeout = " << timesliceProperties.yieldTimeout << std::endl;
        }

        ze_bool_t needReload = 0;

        if (iamroot) {
            std::cout << "Setting Scheduler Timeout Mode" << std::endl;
            VALIDATECALL(zesSchedulerSetTimeoutMode(handle, &timeoutProperties, &needReload));
            std::cout << "Setting Scheduler TimeSlice Mode" << std::endl;
            VALIDATECALL(zesSchedulerSetTimesliceMode(handle, &timesliceProperties, &needReload));
            std::cout << "Setting Scheduler Exclusive Mode" << std::endl;
            VALIDATECALL(zesSchedulerSetExclusiveMode(handle, &needReload));
            std::cout << "Restoring Scheduler Mode" << std::endl;
            // Restore the original mode after the test.
            if (currentMode == ZES_SCHED_MODE_TIMEOUT) {
                VALIDATECALL(zesSchedulerSetTimeoutMode(handle, &timeoutProperties, &needReload));
            } else if (currentMode == ZES_SCHED_MODE_TIMESLICE) {
                VALIDATECALL(zesSchedulerSetTimesliceMode(handle, &timesliceProperties, &needReload));
            } else if (currentMode == ZES_SCHED_MODE_EXCLUSIVE) {
                VALIDATECALL(zesSchedulerSetExclusiveMode(handle, &needReload));
            }
        } else {
            std::cout << "Not running as Root. Skipping zetSysmanSchedulerSetTimeoutMode test." << std::endl;
            std::cout << "Not running as Root. Skipping zetSysmanSchedulerSetTimesliceMode test." << std::endl;
            std::cout << "Not running as Root. Skipping zetSysmanSchedulerSetExclusiveMode test." << std::endl;
        }
    }
}
std::string getMemoryType(zes_mem_type_t memType) {
    static const std::map<zes_mem_type_t, std::string> mgetMemoryType{
        {ZES_MEM_TYPE_HBM, "ZES_MEM_TYPE_HBM"},
        {ZES_MEM_TYPE_DDR, "ZES_MEM_TYPE_DDR"},
        {ZES_MEM_TYPE_DDR3, "ZES_MEM_TYPE_DDR3"},
        {ZES_MEM_TYPE_DDR4, "ZES_MEM_TYPE_DDR4"},
        {ZES_MEM_TYPE_DDR5, "ZES_MEM_TYPE_DDR5"},
        {ZES_MEM_TYPE_LPDDR, "ZES_MEM_TYPE_LPDDR"},
        {ZES_MEM_TYPE_LPDDR3, "ZES_MEM_TYPE_LPDDR3"},
        {ZES_MEM_TYPE_LPDDR4, "ZES_MEM_TYPE_LPDDR4"},
        {ZES_MEM_TYPE_LPDDR5, "ZES_MEM_TYPE_LPDDR5"},
        {ZES_MEM_TYPE_GDDR6, "ZES_MEM_TYPE_GDDR6"},
        {ZES_MEM_TYPE_SRAM, "ZES_MEM_TYPE_SRAM"},
        {ZES_MEM_TYPE_L1, "ZES_MEM_TYPE_L1"},
        {ZES_MEM_TYPE_L3, "ZES_MEM_TYPE_L3"},
        {ZES_MEM_TYPE_GRF, "ZES_MEM_TYPE_GRF"},
        {ZES_MEM_TYPE_SLM, "ZES_MEM_TYPE_SLM"},
        {ZES_MEM_TYPE_LPDDR5X, "ZES_MEM_TYPE_LPDDR5X"}};
    auto i = mgetMemoryType.find(memType);
    if (i == mgetMemoryType.end()) {
        return "NOT SUPPORTED MEMORY TYPE SET";
    } else {
        return mgetMemoryType.at(memType);
    }
}

std::string getMemoryHealth(zes_mem_health_t memHealth) {
    static const std::map<zes_mem_health_t, std::string> mgetMemoryHealth{
        {ZES_MEM_HEALTH_UNKNOWN, "ZES_MEM_HEALTH_UNKNOWN"},
        {ZES_MEM_HEALTH_OK, "ZES_MEM_HEALTH_OK"},
        {ZES_MEM_HEALTH_DEGRADED, "ZES_MEM_HEALTH_DEGRADED"},
        {ZES_MEM_HEALTH_CRITICAL, "ZES_MEM_HEALTH_CRITICAL"},
        {ZES_MEM_HEALTH_REPLACE, "ZES_MEM_HEALTH_REPLACE"}};
    auto i = mgetMemoryHealth.find(memHealth);
    if (i == mgetMemoryHealth.end()) {
        return "NOT SUPPORTED MEMORY HEALTH SET";
    } else {
        return mgetMemoryHealth.at(memHealth);
    }
}

std::string getMemoryLocation(zes_mem_loc_t memLocation) {
    if (memLocation == ZES_MEM_LOC_DEVICE) {
        return "ZES_MEM_LOC_DEVICE";
    } else if (memLocation == ZES_MEM_LOC_SYSTEM) {
        return "ZES_MEM_LOC_SYSTEM";
    } else {
        return "NOT SUPPORTED MEMORY LOCATION SET";
    }
}

constexpr int bandwidthPrecision = 2;
constexpr int percentPrecision = 4;

std::string formatBandwidthValue(double value, int precision = bandwidthPrecision) {
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(precision) << value;
    return stream.str();
}

// Bandwidth is calculated here from two snapshots, as described by the zes_mem_bandwidth_t spec:
// bw = 10^6 * ((s2.readCounter - s1.readCounter) + (s2.writeCounter - s1.writeCounter))
//      / (s2.maxBandwidth * (s2.timestamp - s1.timestamp))
void printMemoryBandwidthSamplesFromCounters(const zes_mem_handle_t &handle, uint32_t iterations, uint32_t intervalMs) {
    constexpr double microSecondsPerSecond = 1000000.0;
    constexpr double bytesPerMegaByte = 1000.0 * 1000.0;

    zes_mem_bandwidth_t previousSample = {};
    ze_result_t result = zesMemoryGetBandwidth(handle, &previousSample);
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << getErrorString(result) << " returned by zesMemoryGetBandwidth, skipping bandwidth calculation for this memory module" << std::endl;
        return;
    }

    const uint64_t maxBandwidth = previousSample.maxBandwidth;
    const bool maxBandwidthKnown = (maxBandwidth != 0);

    std::cout << " --- Memory bandwidth (zesMemoryGetBandwidth counters) over " << iterations << " samples, " << intervalMs << " ms apart --- " << std::endl;
    std::cout << "note: no workload is submitted by this test, run one alongside it for the numbers below to be meaningful" << std::endl;
    if (maxBandwidthKnown) {
        std::cout << "maxBandwidth = " << formatBandwidthValue(maxBandwidth / bytesPerMegaByte) << " MB/sec" << std::endl;
    } else {
        std::cout << "maxBandwidth = not available" << std::endl;
    }

    uint32_t validSamples = 0;
    uint32_t decreasingCounterSamples = 0;
    double sumTotalBytesPerSec = 0.0;

    for (uint32_t sample = 0; sample < iterations; sample++) {
        const uint32_t sampleNumber = sample + 1;
        std::this_thread::sleep_for(std::chrono::milliseconds(intervalMs));

        zes_mem_bandwidth_t currentSample = {};
        result = zesMemoryGetBandwidth(handle, &currentSample);
        if (result != ZE_RESULT_SUCCESS) {
            std::cout << getErrorString(result) << " returned by zesMemoryGetBandwidth, abandoning bandwidth calculation for this memory module" << std::endl;
            return;
        }

        uint64_t deltaTime = currentSample.timestamp - previousSample.timestamp;
        if (deltaTime == 0) {
            std::cout << "sample " << sampleNumber << "/" << iterations << " skipped: timestamp delta is zero" << std::endl;
            previousSample = currentSample;
            continue;
        }

        // These counters normally only ever go up, so a smaller reading than the previous one means the
        // hardware counter has been reset or has wrapped around. The subtractions below are unsigned, so
        // such a sample would produce a huge bogus delta instead of a negative one, and is skipped.
        // Note that the counters the API reports are the sum of many per channel hardware counters, so
        // one of those wrapping usually leaves the sum still increasing and cannot be caught here
        if (currentSample.readCounter < previousSample.readCounter ||
            currentSample.writeCounter < previousSample.writeCounter) {
            decreasingCounterSamples++;
            std::cout << "sample " << sampleNumber << "/" << iterations << " skipped: counters rolled over or were reset" << std::endl;
            previousSample = currentSample;
            continue;
        }

        uint64_t readDelta = currentSample.readCounter - previousSample.readCounter;
        uint64_t writeDelta = currentSample.writeCounter - previousSample.writeCounter;

        double readBytesPerSec = static_cast<double>(readDelta) * microSecondsPerSecond / deltaTime;
        double writeBytesPerSec = static_cast<double>(writeDelta) * microSecondsPerSecond / deltaTime;
        double totalBytesPerSec = readBytesPerSec + writeBytesPerSec;

        double percentOfMax = 0.0;
        if (maxBandwidthKnown) {
            percentOfMax = 100.0 * totalBytesPerSec / maxBandwidth;
        }

        std::cout << "sample " << sampleNumber << "/" << iterations
                  << "   read = " << formatBandwidthValue(readBytesPerSec / bytesPerMegaByte) << " MB/sec"
                  << "   write = " << formatBandwidthValue(writeBytesPerSec / bytesPerMegaByte) << " MB/sec"
                  << "   total = " << formatBandwidthValue(totalBytesPerSec / bytesPerMegaByte) << " MB/sec";
        if (maxBandwidthKnown) {
            std::cout << "   (" << formatBandwidthValue(percentOfMax, percentPrecision) << " % of max)";
        }
        std::cout << std::endl;

        if (verbose) {
            std::cout << "         readCounter = " << currentSample.readCounter
                      << ", writeCounter = " << currentSample.writeCounter
                      << ", timestamp = " << currentSample.timestamp
                      << ", deltaTime = " << deltaTime << " us" << std::endl;
        }

        if (maxBandwidthKnown && (percentOfMax > 100.0)) {
            std::cout << "         WARNING: computed bandwidth exceeds reported maxBandwidth" << std::endl;
        }

        sumTotalBytesPerSec += totalBytesPerSec;
        validSamples++;

        previousSample = currentSample;
    }

    std::cout << "summary: " << validSamples << " samples, " << decreasingCounterSamples << " samples skipped after a counter rollover or reset" << std::endl;
    if (validSamples != 0) {
        const double averageBytesPerSec = sumTotalBytesPerSec / validSamples;
        std::cout << "         average total bandwidth = " << formatBandwidthValue(averageBytesPerSec / bytesPerMegaByte) << " MB/sec";
        if (maxBandwidthKnown) {
            std::cout << " (" << formatBandwidthValue(100.0 * averageBytesPerSec / maxBandwidth, percentPrecision) << " % of max)";
        }
        std::cout << std::endl;
    }
}

typedef ze_result_t(ZE_APICALL *zesIntelMemoryBandwidthSampleGetExp_pfn)(
    zes_mem_handle_t hMemory, size_t sampleSize, void *pSample);
typedef ze_result_t(ZE_APICALL *zesIntelMemoryBandwidthSampleCalculateExp_pfn)(
    zes_mem_handle_t hMemory, size_t sampleSize, const void *pSampleStart, const void *pSampleEnd, zes_intel_mem_bandwidth_exp_t *pBandwidth);

zesIntelMemoryBandwidthSampleGetExp_pfn zesIntelMemoryBandwidthSampleGetExpPtr = nullptr;
zesIntelMemoryBandwidthSampleCalculateExp_pfn zesIntelMemoryBandwidthSampleCalculateExpPtr = nullptr;

void getMemoryBandwidthSampleExpFunctionPointers(zes_driver_handle_t driverHandle) {
    if (zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelMemoryBandwidthSampleGetExp", reinterpret_cast<void **>(&zesIntelMemoryBandwidthSampleGetExpPtr)) != ZE_RESULT_SUCCESS ||
        zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelMemoryBandwidthSampleCalculateExp", reinterpret_cast<void **>(&zesIntelMemoryBandwidthSampleCalculateExpPtr)) != ZE_RESULT_SUCCESS) {
        zesIntelMemoryBandwidthSampleGetExpPtr = nullptr;
        zesIntelMemoryBandwidthSampleCalculateExpPtr = nullptr;
    }
}

void printMemoryBandwidthSamplesFromSampleExp(const zes_mem_handle_t &handle, uint32_t iterations, uint32_t intervalMs) {
    constexpr double bytesPerMegaByte = 1000.0 * 1000.0;

    if (zesIntelMemoryBandwidthSampleGetExpPtr == nullptr || zesIntelMemoryBandwidthSampleCalculateExpPtr == nullptr) {
        std::cout << "zesIntelMemoryBandwidthSample*Exp is not available, skipping bandwidth calculation for this memory module" << std::endl;
        return;
    }

    zes_mem_properties_t memoryProperties = {};
    zes_intel_mem_bandwidth_sample_properties_exp_t sampleProperties = {ZES_INTEL_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_PROPERTIES_EXP};
    memoryProperties.pNext = &sampleProperties;
    ze_result_t result = zesMemoryGetProperties(handle, &memoryProperties);
    if (result != ZE_RESULT_SUCCESS || sampleProperties.sampleSize == 0) {
        std::cout << "memory bandwidth samples are not supported by this memory module, skipping bandwidth calculation" << std::endl;
        return;
    }

    zes_mem_bandwidth_t maxBandwidthReading = {};
    const bool maxBandwidthKnown = (zesMemoryGetBandwidth(handle, &maxBandwidthReading) == ZE_RESULT_SUCCESS) && (maxBandwidthReading.maxBandwidth != 0);
    const uint64_t maxBandwidth = maxBandwidthReading.maxBandwidth;

    std::cout << " --- Memory bandwidth (zesIntelMemoryBandwidthSample*Exp) over " << iterations << " samples, " << intervalMs << " ms apart --- " << std::endl;
    std::cout << "note: no workload is submitted by this test, run one alongside it for the numbers below to be meaningful" << std::endl;
    if (maxBandwidthKnown) {
        std::cout << "maxBandwidth = " << formatBandwidthValue(maxBandwidth / bytesPerMegaByte) << " MB/sec" << std::endl;
    } else {
        std::cout << "maxBandwidth = not available" << std::endl;
    }
    constexpr double milliSecondsPerSecond = 1000.0;
    if (intervalMs / milliSecondsPerSecond > sampleProperties.maxSampleInterval) {
        std::cout << "WARNING: the interval is longer than maxSampleInterval = " << sampleProperties.maxSampleInterval << " s, zesIntelMemoryBandwidthSampleCalculateExp will reject the samples" << std::endl;
    }

    std::vector<uint8_t> previousSample(sampleProperties.sampleSize);
    std::vector<uint8_t> currentSample(sampleProperties.sampleSize);
    result = zesIntelMemoryBandwidthSampleGetExpPtr(handle, previousSample.size(), previousSample.data());
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << getErrorString(result) << " returned by zesIntelMemoryBandwidthSampleGetExp, skipping bandwidth calculation for this memory module" << std::endl;
        return;
    }

    uint32_t validSamples = 0;
    double sumTotalBytesPerSec = 0.0;

    for (uint32_t sample = 0; sample < iterations; sample++) {
        const uint32_t sampleNumber = sample + 1;
        std::this_thread::sleep_for(std::chrono::milliseconds(intervalMs));

        result = zesIntelMemoryBandwidthSampleGetExpPtr(handle, currentSample.size(), currentSample.data());
        if (result != ZE_RESULT_SUCCESS) {
            std::cout << getErrorString(result) << " returned by zesIntelMemoryBandwidthSampleGetExp, abandoning bandwidth calculation for this memory module" << std::endl;
            return;
        }

        zes_intel_mem_bandwidth_exp_t bandwidth = {ZES_INTEL_STRUCTURE_TYPE_MEM_BANDWIDTH_EXP};
        result = zesIntelMemoryBandwidthSampleCalculateExpPtr(handle, currentSample.size(), previousSample.data(), currentSample.data(), &bandwidth);
        previousSample.swap(currentSample);
        if (result != ZE_RESULT_SUCCESS) {
            std::cout << "sample " << sampleNumber << "/" << iterations << " skipped: " << getErrorString(result) << " returned by zesIntelMemoryBandwidthSampleCalculateExp" << std::endl;
            continue;
        }

        const double readBytesPerSec = static_cast<double>(bandwidth.readBandwidth);
        const double writeBytesPerSec = static_cast<double>(bandwidth.writeBandwidth);
        const double totalBytesPerSec = readBytesPerSec + writeBytesPerSec;

        double percentOfMax = 0.0;
        if (maxBandwidthKnown) {
            percentOfMax = 100.0 * totalBytesPerSec / maxBandwidth;
        }

        std::cout << "sample " << sampleNumber << "/" << iterations
                  << "   read = " << formatBandwidthValue(readBytesPerSec / bytesPerMegaByte) << " MB/sec"
                  << "   write = " << formatBandwidthValue(writeBytesPerSec / bytesPerMegaByte) << " MB/sec"
                  << "   total = " << formatBandwidthValue(totalBytesPerSec / bytesPerMegaByte) << " MB/sec";
        if (maxBandwidthKnown) {
            std::cout << "   (" << formatBandwidthValue(percentOfMax, percentPrecision) << " % of max)";
        }
        std::cout << std::endl;

        if (verbose) {
            std::cout << "         readBandwidth = " << bandwidth.readBandwidth
                      << " bytes/sec, writeBandwidth = " << bandwidth.writeBandwidth
                      << " bytes/sec, deltaTime = " << bandwidth.intervalUs << " us" << std::endl;
        }

        if (maxBandwidthKnown && (percentOfMax > 100.0)) {
            std::cout << "         WARNING: computed bandwidth exceeds reported maxBandwidth" << std::endl;
        }

        sumTotalBytesPerSec += totalBytesPerSec;
        validSamples++;
    }

    std::cout << "summary: " << validSamples << " samples" << std::endl;
    if (validSamples != 0) {
        const double averageBytesPerSec = sumTotalBytesPerSec / validSamples;
        std::cout << "         average total bandwidth = " << formatBandwidthValue(averageBytesPerSec / bytesPerMegaByte) << " MB/sec";
        if (maxBandwidthKnown) {
            std::cout << " (" << formatBandwidthValue(100.0 * averageBytesPerSec / maxBandwidth, percentPrecision) << " % of max)";
        }
        std::cout << std::endl;
    }
}

void testSysmanMemory(ze_device_handle_t &device, uint32_t bandwidthIterations, uint32_t bandwidthIntervalMs) {
    std::cout << std::endl
              << " ----  Memory tests ---- " << std::endl;
    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumMemoryModules(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Memory domains" << std::endl;
        return;
    }
    std::vector<zes_mem_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumMemoryModules(device, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_mem_properties_t memoryProperties = {};
        zes_mem_state_t memoryState = {};
        zes_memory_vendor_info_ext_properties_t memoryVendorId = {ZES_STRUCTURE_TYPE_MEMORY_VENDOR_INFO_EXT_PROPERTIES};
        memoryProperties.pNext = &memoryVendorId;

        VALIDATECALL(zesMemoryGetProperties(handle, &memoryProperties));
        if (verbose) {
            std::cout << "Memory Type = " << getMemoryType(memoryProperties.type) << std::endl;
            std::cout << "On Subdevice = " << static_cast<uint32_t>(memoryProperties.onSubdevice) << std::endl;
            std::cout << "Subdevice Id = " << memoryProperties.subdeviceId << std::endl;
            std::cout << "Memory Location = " << getMemoryLocation(memoryProperties.location) << std::endl;
            std::cout << "Memory Size = " << memoryProperties.physicalSize << std::endl;
            std::cout << "Number of channels = " << memoryProperties.numChannels << std::endl;
            std::cout << "Memory busWidth = " << memoryProperties.busWidth << std::endl;
            // A vendor ID of 0 indicates that the memory vendor ID could not be determined
            if (memoryVendorId.vendorId != 0) {
                std::cout << "Memory Vendor Id = 0x" << std::hex << memoryVendorId.vendorId << std::dec << std::endl;
            } else {
                std::cout << "Memory Vendor Id = not available" << std::endl;
            }
            // A vendor name length of 0 indicates that the memory vendor name could not be determined
            if (memoryVendorId.length != 0) {
                std::cout << "Memory Vendor Name = " << memoryVendorId.vendorName << std::endl;
                std::cout << "Memory Vendor Name Length = " << memoryVendorId.length << std::endl;
            } else {
                std::cout << "Memory Vendor Name = not available" << std::endl;
            }
        }

        VALIDATECALL(zesMemoryGetState(handle, &memoryState));
        if (verbose) {
            std::cout << "Memory Health = " << getMemoryHealth(memoryState.health) << std::endl;
            std::cout << "The total allocatable memory in bytes = " << memoryState.size << std::endl;
            std::cout << "The free memory in bytes = " << memoryState.free << std::endl;
        }

        zes_mem_state_t cpuVisibleMemoryState = {};
        zes_intel_mem_cpu_visible_exp_state_t cpuVisibleState = {};
        cpuVisibleState.stype = ZES_INTEL_STRUCTURE_TYPE_MEMORY_CPU_VISIBLE_EXP_STATE;
        cpuVisibleMemoryState.pNext = &cpuVisibleState;
        ze_result_t cpuVisibleResult = zesMemoryGetState(handle, &cpuVisibleMemoryState);
        if (verbose) {
            if (cpuVisibleResult == ZE_RESULT_SUCCESS) {
                std::cout << "The CPU visible memory size in bytes = " << cpuVisibleState.cpuVisibleSize << std::endl;
                std::cout << "The CPU visible used memory in bytes = " << cpuVisibleState.cpuVisibleUsed << std::endl;
            } else {
                std::cout << "zesMemoryGetState with zes_intel_mem_cpu_visible_exp_state_t failed: " << getErrorString(cpuVisibleResult) << std::endl;
            }
        }

        printMemoryBandwidthSamplesFromCounters(handle, bandwidthIterations, bandwidthIntervalMs);
        printMemoryBandwidthSamplesFromSampleExp(handle, bandwidthIterations, bandwidthIntervalMs);
    }
}

static void trackFirmwareFlashProgress(FirmwareFlashInfo *flashData) {
    bool loopContinue = true;
    uint32_t progressPercent = 0;
    do {
        progressPercent = 0;
        ze_result_t result = zesFirmwareGetFlashProgress(flashData->firmwareHandle, &progressPercent);
        if (result != ZE_RESULT_SUCCESS) {
            break;
        }
        printf("\rFirmware Flash Progress: %d %%", progressPercent);
        fflush(stdout);

        std::this_thread::sleep_for(std::chrono::seconds(1));

        flashData->firmwareProgressMutex.lock();
        loopContinue = !flashData->flashComplete;
        flashData->firmwareProgressMutex.unlock();

    } while (loopContinue);
    progressPercent = 0;
    ze_result_t result = zesFirmwareGetFlashProgress(flashData->firmwareHandle, &progressPercent);
    if (result != ZE_RESULT_SUCCESS) {
        return;
    }
    printf("\rFirmware Flash Progress: %d %%\n", progressPercent);
    fflush(stdout);
}

void testSysmanFirmware(ze_device_handle_t &device, std::string imagePath) {
    std::cout << std::endl
              << " ----  firmware tests ---- " << std::endl;
    uint32_t count = 0;
    std::ifstream imageFile;
    uint64_t imgSize = 0;
    FirmwareFlashInfo flashData{};
    if (imagePath.size() != 0) {
        struct stat statBuf;
        auto status = stat(imagePath.c_str(), &statBuf);
        if (!status) {
            imageFile.open(imagePath.c_str(), std::ios::binary);
            imgSize = statBuf.st_size;
        }
    }
    VALIDATECALL(zesDeviceEnumFirmwares(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Firmware domains" << std::endl;
        return;
    }
    std::vector<zes_firmware_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumFirmwares(device, &count, handles.data()));

    for (auto handle : handles) {
        zes_firmware_properties_t fwProperties = {};

        VALIDATECALL(zesFirmwareGetProperties(handle, &fwProperties));
        if (verbose) {
            std::cout << "firmware name = " << fwProperties.name << std::endl;
            std::cout << "On Subdevice = " << static_cast<uint32_t>(fwProperties.onSubdevice) << std::endl;
            std::cout << "Subdevice Id = " << fwProperties.subdeviceId << std::endl;
            std::cout << "firmware version = " << fwProperties.version << std::endl;
        }
        if (imagePath.size() != 0 && imgSize > 0) {
            std::vector<char> img(imgSize);
            imageFile.seekg(0, std::ios::beg);
            imageFile.read(img.data(), imgSize);

            flashData.flashComplete = false;
            flashData.firmwareHandle = handle;
            std::thread thread(trackFirmwareFlashProgress, &flashData);

            VALIDATECALL(zesFirmwareFlash(handle, img.data(), static_cast<uint32_t>(imgSize)));

            flashData.firmwareProgressMutex.lock();
            flashData.flashComplete = true;
            flashData.firmwareProgressMutex.unlock();
            thread.join();

            VALIDATECALL(zesFirmwareGetProperties(handle, &fwProperties));
            if (verbose) {
                std::cout << "firmware name = " << fwProperties.name << std::endl;
                std::cout << "On Subdevice = " << static_cast<uint32_t>(fwProperties.onSubdevice) << std::endl;
                std::cout << "Subdevice Id = " << fwProperties.subdeviceId << std::endl;
                std::cout << "firmware version = " << fwProperties.version << std::endl;
            }
        }
    }
}

void testSysmanReset(ze_device_handle_t &device, bool force) {
    std::cout << std::endl
              << " ----  Reset test (force = " << (force ? "true" : "false") << ") ---- " << std::endl;
    VALIDATECALL(zesDeviceReset(device, force));
}

void testSysmanListenEventsEx(ze_driver_handle_t driver, std::vector<ze_device_handle_t> &devices, zes_event_type_flags_t events) {
    uint32_t numDeviceEvents = 0;
    zes_event_type_flags_t *pEvents = new zes_event_type_flags_t[devices.size()];
    uint64_t timeout = 10000u;
    uint32_t numDevices = static_cast<uint32_t>(devices.size());
    VALIDATECALL(zesDriverEventListenEx(driver, timeout, numDevices, devices.data(), &numDeviceEvents, pEvents));
    if (verbose) {
        if (numDeviceEvents) {
            for (auto index = 0u; index < devices.size(); index++) {
                if (pEvents[index] & ZES_EVENT_TYPE_FLAG_DEVICE_RESET_REQUIRED) {
                    std::cout << "Device " << index << " got reset required event" << std::endl;

                    zes_intel_device_state_pending_action_exp_t extState = {};
                    extState.stype = ZES_INTEL_STRUCTURE_TYPE_DEVICE_STATE_PENDING_ACTION_EXP;
                    zes_device_state_t deviceState = {};
                    deviceState.pNext = &extState;

                    VALIDATECALL(zesDeviceGetState(devices[index], &deviceState));
                    if (verbose) {
                        std::cout << "reset status: " << deviceState.reset << std::endl;
                        std::cout << "repair: " << deviceState.repaired << std::endl;
                        if (deviceState.reset & ZES_RESET_REASON_FLAG_WEDGED) {
                            std::cout << "Device is wedged!" << std::endl;
                            std::cout << "reset flags: 0x" << std::hex << deviceState.reset << std::dec << std::endl;
                            if (extState.pendingAction == ZES_PENDING_ACTION_PENDING_COLD_RESET) {
                                std::cout << "Pending action: Cold reset required" << std::endl;
                            } else if (extState.pendingAction == ZES_PENDING_ACTION_PENDING_WARM_RESET) {
                                std::cout << "Pending action: Warm reset required" << std::endl;
                            } else if (extState.pendingAction == ZES_PENDING_ACTION_PENDING_NONE) {
                                std::cout << "Pending action: None" << std::endl;
                            } else {
                                std::cout << "Pending action: " << extState.pendingAction << std::endl;
                            }
                        }
                        if (deviceState.reset & ZES_RESET_REASON_FLAG_REPAIR) {
                            std::cout << "Device requires repair" << std::endl;
                            std::cout << "reset flags: 0x" << std::hex << deviceState.reset << std::dec << std::endl;
                            std::cout << "repair state: " << deviceState.repaired << std::endl;
                        }
                    }
                }
                if (pEvents[index] & ZES_EVENT_TYPE_FLAG_DEVICE_DETACH) {
                    std::cout << "Device " << index << " got DEVICE_DETACH event" << std::endl;
                }
                if (pEvents[index] & ZES_EVENT_TYPE_FLAG_DEVICE_ATTACH) {
                    std::cout << "Device " << index << " got DEVICE_ATTACH event" << std::endl;
                }
                if (pEvents[index] & ZES_EVENT_TYPE_FLAG_RAS_UNCORRECTABLE_ERRORS) {
                    std::cout << "Device " << index << " got RAS UNCORRECTABLE event" << std::endl;
                }
                if (pEvents[index] & ZES_EVENT_TYPE_FLAG_RAS_CORRECTABLE_ERRORS) {
                    std::cout << "Device " << index << " got RAS CORRECTABLE event" << std::endl;
                }
                if (pEvents[index] & ZES_EVENT_TYPE_FLAG_FABRIC_PORT_HEALTH) {
                    std::cout << "Device " << index << " got Fabric Health event" << std::endl;
                }
                if (pEvents[index] & ZES_EVENT_TYPE_FLAG_MEM_HEALTH) {
                    std::cout << "Device " << index << " got memory Health event" << std::endl;
                }
                if (pEvents[index] & ZES_EVENT_TYPE_FLAG_SURVIVABILITY_MODE_DETECTED) {
                    std::cout << "Device " << index << " got SURVIVABILITY_MODE_DETECTED event" << std::endl;
                }
                if (pEvents[index] & ZES_INTEL_EVENT_TYPE_EXP_FLAG_DEVICE_POWER_OFF_PENDING) {
                    std::cout << "Device " << index << " got DEVICE_POWER_OFF_PENDING event" << std::endl;
                    if (zesIntelDeviceGetPowerOffReasonExpPtr == nullptr) {
                        std::cout << "zesIntelDeviceGetPowerOffReasonExp() is not available, power off reason cannot be retrieved" << std::endl;
                        continue;
                    }
                    zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, 0};
                    ze_result_t reasonResult = zesIntelDeviceGetPowerOffReasonExpPtr(devices[index], &powerOffReason);
                    if (reasonResult != ZE_RESULT_SUCCESS) {
                        std::cout << "zesIntelDeviceGetPowerOffReasonExp() failed with " << getErrorString(reasonResult) << std::endl;
                        continue;
                    }
                    std::cout << "Power off reason = " << getPowerOffReasonsString(powerOffReason.reasons) << std::endl;
                }
            }
        }
    }
}

std::string getFabricPortStatus(zes_fabric_port_status_t status) {
    static const std::map<zes_fabric_port_status_t, std::string> fabricPortStatus{
        {ZES_FABRIC_PORT_STATUS_UNKNOWN, "ZES_FABRIC_PORT_STATUS_UNKNOWN"},
        {ZES_FABRIC_PORT_STATUS_HEALTHY, "ZES_FABRIC_PORT_STATUS_HEALTHY"},
        {ZES_FABRIC_PORT_STATUS_DEGRADED, "ZES_FABRIC_PORT_STATUS_DEGRADED"},
        {ZES_FABRIC_PORT_STATUS_FAILED, "ZES_FABRIC_PORT_STATUS_FAILED"},
        {ZES_FABRIC_PORT_STATUS_DISABLED, "ZES_FABRIC_PORT_STATUS_DISABLED"}};
    auto i = fabricPortStatus.find(status);
    if (i == fabricPortStatus.end()) {
        return "UNEXPECTED STATUS";
    } else {
        return fabricPortStatus.at(status);
    }
}

std::string getFabricPortQualityIssues(zes_fabric_port_qual_issue_flags_t qualityIssues) {
    std::string returnValue;
    returnValue.clear();
    if (qualityIssues & ZES_FABRIC_PORT_QUAL_ISSUE_FLAG_LINK_ERRORS) {
        returnValue.append("ZES_FABRIC_PORT_QUAL_ISSUE_FLAG_LINK_ERRORS ");
    }
    if (qualityIssues & ZES_FABRIC_PORT_QUAL_ISSUE_FLAG_SPEED) {
        returnValue.append("ZES_FABRIC_PORT_QUAL_ISSUE_FLAG_SPEED");
    }
    return returnValue;
}

std::string getFabricPortFailureReasons(zes_fabric_port_failure_flags_t failureReasons) {
    std::string returnValue;
    returnValue.clear();
    if (failureReasons & ZES_FABRIC_PORT_FAILURE_FLAG_FAILED) {
        returnValue.append("ZES_FABRIC_PORT_FAILURE_FLAG_FAILED ");
    }
    if (failureReasons & ZES_FABRIC_PORT_FAILURE_FLAG_TRAINING_TIMEOUT) {
        returnValue.append("ZES_FABRIC_PORT_FAILURE_FLAG_TRAINING_TIMEOUT ");
    }
    if (failureReasons & ZES_FABRIC_PORT_FAILURE_FLAG_FLAPPING) {
        returnValue.append("ZES_FABRIC_PORT_FAILURE_FLAG_FLAPPING ");
    }
    return returnValue;
}

void testSysmanFabricPort(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  FabricPort tests ---- " << std::endl;
    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumFabricPorts(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve FabricPorts" << std::endl;
        return;
    }
    std::vector<zes_fabric_port_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumFabricPorts(device, &count, handles.data()));

    for (auto handle : handles) {
        zes_fabric_port_properties_t fabricPortProperties = {};
        zes_fabric_link_type_t fabricPortLinkType = {};
        zes_fabric_port_config_t fabricPortConfig = {};
        zes_fabric_port_state_t fabricPortState = {};
        zes_fabric_port_throughput_t fabricPortThroughput = {};

        VALIDATECALL(zesFabricPortGetProperties(handle, &fabricPortProperties));
        if (verbose) {
            std::cout << "Model = \"" << fabricPortProperties.model << "\"" << std::endl;
            std::cout << "On Subdevice = " << static_cast<uint32_t>(fabricPortProperties.onSubdevice) << std::endl;
            std::cout << "Subdevice Id = " << fabricPortProperties.subdeviceId << std::endl;
            std::cout << "Port ID = [" << fabricPortProperties.portId.fabricId
                      << ":" << fabricPortProperties.portId.attachId
                      << ":" << static_cast<uint32_t>(fabricPortProperties.portId.portNumber) << "]" << std::endl;
            std::cout << "Max Rx Speed = " << fabricPortProperties.maxRxSpeed.bitRate
                      << " pbs, " << fabricPortProperties.maxRxSpeed.width << " lanes" << std::endl;
            std::cout << "Max Tx Speed = " << fabricPortProperties.maxTxSpeed.bitRate
                      << " pbs, " << fabricPortProperties.maxTxSpeed.width << " lanes" << std::endl;
        }

        VALIDATECALL(zesFabricPortGetLinkType(handle, &fabricPortLinkType));
        if (verbose) {
            std::cout << "Link Type = \"" << fabricPortLinkType.desc << "\"" << std::endl;
        }

        VALIDATECALL(zesFabricPortGetConfig(handle, &fabricPortConfig));
        if (verbose) {
            std::cout << "Enabled = " << static_cast<uint32_t>(fabricPortConfig.enabled) << std::endl;
            std::cout << "Beaconing = " << static_cast<uint32_t>(fabricPortConfig.beaconing) << std::endl;
        }

        VALIDATECALL(zesFabricPortGetState(handle, &fabricPortState));
        if (verbose) {
            std::cout << "Status = " << getFabricPortStatus(fabricPortState.status) << std::endl;
            std::cout << "Quality Issues = " << getFabricPortQualityIssues(fabricPortState.qualityIssues)
                      << std::hex << fabricPortState.qualityIssues << std::endl;
            std::cout << "Failure Reasons = " << getFabricPortFailureReasons(fabricPortState.failureReasons)
                      << std::hex << fabricPortState.failureReasons << std::endl;
            std::cout << "Remote Port ID = [" << fabricPortState.remotePortId.fabricId
                      << ":" << fabricPortState.remotePortId.attachId
                      << ":" << static_cast<uint32_t>(fabricPortState.remotePortId.portNumber) << "]" << std::endl;
            std::cout << "Rx Speed = " << fabricPortState.rxSpeed.bitRate
                      << " pbs, " << fabricPortState.rxSpeed.width << " lanes" << std::endl;
            std::cout << "Tx Speed = " << fabricPortState.txSpeed.bitRate
                      << " pbs, " << fabricPortState.txSpeed.width << " lanes" << std::endl;
        }

        VALIDATECALL(zesFabricPortGetThroughput(handle, &fabricPortThroughput));
        if (verbose) {
            std::cout << "Timestamp = " << fabricPortThroughput.timestamp << std::endl;
            std::cout << "RX Counter = " << fabricPortThroughput.rxCounter << std::endl;
            std::cout << "TX Counter = " << fabricPortThroughput.txCounter << std::endl;
        }
    }
}

// Experimental Global Operations APIs function pointers
typedef ze_result_t(ZE_APICALL *zesIntelDeviceMemoryGetPageOfflineStateExp_pfn)(
    zes_device_handle_t hDevice,
    zes_intel_mem_page_status_exp_t pageStatus,
    uint32_t *pCount,
    zes_intel_mem_page_info_exp_t *pPageOfflineInfo);

zesIntelDeviceMemoryGetPageOfflineStateExp_pfn zesIntelDeviceMemoryGetPageOfflineStateExpPtr = nullptr;

typedef ze_result_t(ZE_APICALL *zesIntelDeviceMemoryGetPageOfflineStateExp2_pfn)(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_intel_mem_page_info_exp2_t *pPageOfflineInfo);

zesIntelDeviceMemoryGetPageOfflineStateExp2_pfn zesIntelDeviceMemoryGetPageOfflineStateExp2Ptr = nullptr;

std::string getMemPageStatusString(zes_intel_mem_page_status_exp_t status) {
    static const std::map<zes_intel_mem_page_status_exp_t, std::string> memPageStatusMap{
        {ZES_INTEL_MEM_PAGE_STATUS_EXP_UNKNOWN, "ZES_INTEL_MEM_PAGE_STATUS_EXP_UNKNOWN"},
        {ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, "ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE"},
        {ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE, "ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE"},
        {ZES_INTEL_MEM_PAGE_STATUS_EXP_ERROR_OFFLINE, "ZES_INTEL_MEM_PAGE_STATUS_EXP_ERROR_OFFLINE"}};
    auto it = memPageStatusMap.find(status);
    if (it == memPageStatusMap.end()) {
        return "Unknown memory page status " + std::to_string(status);
    }
    return it->second;
}

std::string getMemPageOfflineCauseString(zes_intel_mem_page_offline_cause_exp_t cause) {
    static const std::map<zes_intel_mem_page_offline_cause_exp_t, std::string> memPageOfflineCauseMap{
        {ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_UNKNOWN, "ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_UNKNOWN"},
        {ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_SINGLE_BIT_ECC_ERROR, "ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_SINGLE_BIT_ECC_ERROR"},
        {ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_DOUBLE_BIT_ECC_ERROR, "ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_DOUBLE_BIT_ECC_ERROR"}};
    auto it = memPageOfflineCauseMap.find(cause);
    if (it == memPageOfflineCauseMap.end()) {
        return "Unknown memory page offline cause " + std::to_string(cause);
    }
    return it->second;
}

void printMemPageInfo(const zes_intel_mem_page_info_exp2_t &page) {
    std::cout << "Page Device Address = 0x" << std::hex << page.pageAddress << std::dec << std::endl;
    std::cout << "Page Size = " << page.pageSize << std::endl;
    std::cout << "Page Status = " << getMemPageStatusString(page.pageStatus) << std::endl;
    std::cout << "Page Offline Cause = " << getMemPageOfflineCauseString(page.pageOfflineCause) << std::endl;
}

void getGlobalOperationsExpFunctionPointers(zes_driver_handle_t driverHandle) {
    VALIDATECALL(zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDeviceMemoryGetPageOfflineStateExp", reinterpret_cast<void **>(&zesIntelDeviceMemoryGetPageOfflineStateExpPtr)));
    VALIDATECALL(zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDeviceMemoryGetPageOfflineStateExp2", reinterpret_cast<void **>(&zesIntelDeviceMemoryGetPageOfflineStateExp2Ptr)));
    VALIDATECALL(zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDeviceGetPowerOffReasonExp", reinterpret_cast<void **>(&zesIntelDeviceGetPowerOffReasonExpPtr)));
}

void testSysmanGlobalOperations(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  Global Operations tests ---- " << std::endl;
    zes_device_properties_t properties = {};
    zes_oem_serial_id_ext_properties_t oemSerialId = {ZES_STRUCTURE_TYPE_OEM_SERIAL_ID_EXT_PROPERTIES};
    zes_intel_driver_name_exp_properties_t drvName = {ZES_INTEL_DRIVER_NAME_EXP_PROPERTIES};
    zes_device_index_ext_properties_t deviceIndex = {ZES_STRUCTURE_TYPE_DEVICE_INDEX_EXT_PROPERTIES};
    zes_device_gpu_topology_ext_properties_t gpuTopology = {ZES_STRUCTURE_TYPE_DEVICE_GPU_TOPOLOGY_EXT_PROPERTIES};
    zes_device_soc_uid_ext_properties_t socUidProperties = {ZES_STRUCTURE_TYPE_DEVICE_SOC_UID_EXT_PROPERTIES};
    gpuTopology.pNext = &socUidProperties;
    deviceIndex.pNext = &gpuTopology;
    drvName.pNext = &deviceIndex;
    oemSerialId.pNext = &drvName;
    properties.pNext = &oemSerialId;
    VALIDATECALL(zesDeviceGetProperties(device, &properties));
    if (verbose) {
        std::cout << "deviceIndex.deviceIndex = " << deviceIndex.deviceIndex << std::endl;
        std::cout << "gpuTopology.numSlices = " << gpuTopology.numSlices << std::endl;
        std::cout << "gpuTopology.numXeCores = " << gpuTopology.numXeCores << std::endl;
        std::cout << "gpuTopology.numVectorEngines = " << gpuTopology.numVectorEngines << std::endl;
        std::cout << "gpuTopology.numMatrixEngines = " << gpuTopology.numMatrixEngines << std::endl;
        std::cout << "gpuTopology.numThreads = " << gpuTopology.numThreads << std::endl;
        std::cout << "gpuTopology.generationName = " << gpuTopology.generationName << std::endl;
        std::cout << "properties.numSubdevices = " << properties.numSubdevices << std::endl;
        std::cout << "properties.serialNumber = " << properties.serialNumber << std::endl;
        std::cout << "oemSerialId.oemSerialId = " << oemSerialId.oemSerialId << std::endl;
        std::cout << "properties.boardNumber = " << properties.boardNumber << std::endl;
        std::cout << "properties.brandName = " << properties.brandName << std::endl;
        std::cout << "properties.modelName = " << properties.modelName << std::endl;
        std::cout << "properties.vendorName = " << properties.vendorName << std::endl;
        std::cout << "properties.driverVersion = " << properties.driverVersion << std::endl;
        std::cout << "properties.core.type = " << properties.core.type << std::endl;
        std::cout << "properties.core.vendorId = " << properties.core.vendorId << std::endl;
        std::cout << "properties.core.deviceId = " << properties.core.deviceId << std::endl;
        std::cout << "properties.core.flags = " << properties.core.flags << std::endl;
        std::cout << "properties.core.coreClockRate = " << properties.core.coreClockRate << std::endl;
        std::cout << "properties.core.maxHardwareContexts = " << properties.core.maxHardwareContexts << std::endl;
        std::cout << "properties.core.maxCommandQueuePriority = " << properties.core.maxCommandQueuePriority << std::endl;
        std::cout << "properties.core.numThreadsPerEU = " << properties.core.numThreadsPerEU << std::endl;
        std::cout << "properties.core.numEUsPerSubslice = " << properties.core.numEUsPerSubslice << std::endl;
        std::cout << "properties.core.numSubslicesPerSlice = " << properties.core.numSubslicesPerSlice << std::endl;
        std::cout << "properties.core.numSlices = " << properties.core.numSlices << std::endl;
        std::cout << "properties.core.timerResolution = " << properties.core.timerResolution << std::endl;
        std::cout << "properties.core.timestampValidBits = " << properties.core.timestampValidBits << std::endl;
        std::cout << "properties.core.kernelTimestampValidBits = " << properties.core.kernelTimestampValidBits << std::endl;
        std::cout << "properties.core.uuid = " << std::endl;
        for (uint32_t i = 0; i < ZE_MAX_UUID_SIZE; i++) {
            std::cout << +properties.core.uuid.id[i] << " ";
        }
        std::cout << std::endl;
        std::cout << "properties.core.name = " << properties.core.name << std::endl;
        std::cout << "driver name = " << drvName.driverName << std::endl;
        std::cout << "socUidProperties.socUid = " << std::endl;
        for (uint32_t i = 0; i < ZES_MAX_UUID_SIZE; i++) {
            std::cout << +socUidProperties.socUid.id[i] << " ";
        }
        std::cout << std::endl;
    }

    uint32_t count = 0;
    VALIDATECALL(zesDeviceProcessesGetState(device, &count, nullptr));
    std::vector<zes_process_state_t> processes(count);
    VALIDATECALL(zesDeviceProcessesGetState(device, &count, processes.data()));
    if (verbose) {
        for (const auto &process : processes) {
            std::cout << "processes.processId = " << process.processId << std::endl;
            std::cout << "processes.memSize = " << process.memSize << std::endl;
            std::cout << "processes.sharedSize = " << process.sharedSize << std::endl;
            std::cout << "processes.engines = " << process.engines << std::endl;
        }
    }

    zes_device_ext_state_t extDeviceState = {};
    extDeviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
    extDeviceState.pNext = nullptr;

    zes_device_state_t deviceState = {};
    deviceState.pNext = &extDeviceState;

    ze_result_t stateResult = zesDeviceGetState(device, &deviceState);
    if (verbose) {
        std::cout << "--- Device State ---" << std::endl;
        if (stateResult != ZE_RESULT_SUCCESS) {
            std::cout << "zesDeviceGetState() failed with 0x" << std::hex << stateResult << std::dec << std::endl;
        } else {
            std::cout << "Device reset status: 0x" << std::hex << deviceState.reset << std::dec << std::endl;
            std::cout << "Device repaired status: " << deviceState.repaired << std::endl;

            printDeviceExtStateFlags(device, extDeviceState.flags);
        }
        std::cout << std::endl;
    }

    if (zesIntelDeviceMemoryGetPageOfflineStateExpPtr) {
        uint32_t offlinePageCount = 0;
        VALIDATECALL(zesIntelDeviceMemoryGetPageOfflineStateExpPtr(device, ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, &offlinePageCount, nullptr));
        std::vector<zes_intel_mem_page_info_exp_t> offlinePageInfo(offlinePageCount, {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP, nullptr});
        VALIDATECALL(zesIntelDeviceMemoryGetPageOfflineStateExpPtr(device, ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, &offlinePageCount, offlinePageInfo.data()));
        if (verbose) {
            std::cout << "Number of offline pages = " << offlinePageCount << std::endl;
            for (const auto &page : offlinePageInfo) {
                std::cout << "Offline Page State:" << std::endl;
                std::cout << "Page Address = 0x" << std::hex << page.pageAddress << std::dec << std::endl;
                std::cout << "Page Size = " << page.pageSize << std::endl;
            }
        }

        uint32_t pendingOfflinePageCount = 0;
        VALIDATECALL(zesIntelDeviceMemoryGetPageOfflineStateExpPtr(device, ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE, &pendingOfflinePageCount, nullptr));
        std::vector<zes_intel_mem_page_info_exp_t> pendingOfflinePageInfo(pendingOfflinePageCount, {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP, nullptr});
        VALIDATECALL(zesIntelDeviceMemoryGetPageOfflineStateExpPtr(device, ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE, &pendingOfflinePageCount, pendingOfflinePageInfo.data()));
        if (verbose) {
            std::cout << "Number of pending offline pages = " << pendingOfflinePageCount << std::endl;
            for (const auto &page : pendingOfflinePageInfo) {
                std::cout << "Pending Offline Page State:" << std::endl;
                std::cout << "Page Address = 0x" << std::hex << page.pageAddress << std::dec << std::endl;
                std::cout << "Page Size = " << page.pageSize << std::endl;
            }
        }
    }

    if (zesIntelDeviceMemoryGetPageOfflineStateExp2Ptr) {
        uint32_t pageCount = 0;
        VALIDATECALL(zesIntelDeviceMemoryGetPageOfflineStateExp2Ptr(device, &pageCount, nullptr));
        std::vector<zes_intel_mem_page_info_exp2_t> pageInfo(pageCount, {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP2, nullptr});
        VALIDATECALL(zesIntelDeviceMemoryGetPageOfflineStateExp2Ptr(device, &pageCount, pageInfo.data()));
        pageInfo.resize(pageCount);
        if (verbose) {
            std::cout << "Number of pages in any status = " << pageCount << std::endl;
            for (const auto &page : pageInfo) {
                printMemPageInfo(page);
            }
        }
    }

    zes_intel_mem_page_offline_properties_exp_t pageOfflineProperties = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_OFFLINE_PROPERTIES_EXP};
    zes_intel_mem_page_offline_properties_exp2_t pageOfflinePropertiesExp2 = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_OFFLINE_PROPERTIES_EXP2};
    pageOfflineProperties.pNext = &pageOfflinePropertiesExp2;
    properties.pNext = &pageOfflineProperties;
    VALIDATECALL(zesDeviceGetProperties(device, &properties));
    if (verbose) {
        std::cout << "Page Offline Properties:" << std::endl;
        std::cout << "Maximum Number of Pages allowed to be offline = " << pageOfflineProperties.maxOfflinePages << std::endl;
        std::cout << "Maximum Number of Pages allowed to be offline (Exp2) = " << pageOfflinePropertiesExp2.maxOfflinePages << std::endl;
    }
}

void testSysmanDiagnostics(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  diagnostics tests ---- " << std::endl;
    uint32_t count = 0;
    uint32_t subTestCount = 0;
    zes_diag_test_t tests = {};
    zes_diag_result_t results;
    uint32_t start = 0, end = 0;
    VALIDATECALL(zesDeviceEnumDiagnosticTestSuites(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve diagnostics domains" << std::endl;
        return;
    }
    std::vector<zes_diag_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumDiagnosticTestSuites(device, &count, handles.data()));

    for (auto handle : handles) {
        zes_diag_properties_t diagProperties = {};

        VALIDATECALL(zesDiagnosticsGetProperties(handle, &diagProperties));
        if (verbose) {
            std::cout << "diagnostics name = " << diagProperties.name << std::endl;
            std::cout << "On Subdevice = " << diagProperties.onSubdevice << std::endl;
            std::cout << "Subdevice Id = " << diagProperties.subdeviceId << std::endl;
            std::cout << "diagnostics have sub tests = " << diagProperties.haveTests << std::endl;
        }
        if (diagProperties.haveTests != 0) {
            VALIDATECALL(zesDiagnosticsGetTests(handle, &subTestCount, &tests));
            if (verbose) {
                std::cout << "diagnostics subTestCount = " << subTestCount << "for " << diagProperties.name << std::endl;
                for (uint32_t i = 0; i < subTestCount; i++) {
                    std::cout << "subTest#" << tests.index << " = " << tests.name << std::endl;
                }
            }
            end = subTestCount - 1;
        }
        VALIDATECALL(zesDiagnosticsRunTests(handle, start, end, &results));
        if (verbose) {
            switch (results) {
            case ZES_DIAG_RESULT_NO_ERRORS:
                std::cout << "No errors have occurred" << std::endl;
                break;
            case ZES_DIAG_RESULT_REBOOT_FOR_REPAIR:
                std::cout << "diagnostics successful and repair applied, reboot needed" << std::endl;
                break;
            case ZES_DIAG_RESULT_FAIL_CANT_REPAIR:
                std::cout << "diagnostics run, unable to fix" << std::endl;
                break;
            case ZES_DIAG_RESULT_ABORT:
                std::cout << "diagnostics run failed, unknown error" << std::endl;
                break;
            case ZES_DIAG_RESULT_FORCE_UINT32:
            default:
                std::cout << "undefined error" << std::endl;
            }
        }
    }
}

// Decode a single zes_fan_speed_mode_t enum value (used for fanConfig.mode).
std::string getFanModes(uint32_t fanMode) {
    static const std::map<uint32_t, std::string> mgetFanMode{
        {ZES_FAN_SPEED_MODE_DEFAULT, "ZES_FAN_SPEED_MODE_DEFAULT"},
        {ZES_FAN_SPEED_MODE_FIXED, "ZES_FAN_SPEED_MODE_FIXED"},
        {ZES_FAN_SPEED_MODE_TABLE, "ZES_FAN_SPEED_MODE_TABLE"}};
    auto i = mgetFanMode.find(fanMode);
    if (i == mgetFanMode.end()) {
        return "NOT SUPPORTED FAN MODE SET";
    } else {
        return i->second;
    }
}

// Decode the supportedModes bitfield (1 << zes_fan_speed_mode_t per bit).
std::string getSupportedFanModes(uint32_t supportedModes) {
    static const std::pair<zes_fan_speed_mode_t, const char *> knownModes[] = {
        {ZES_FAN_SPEED_MODE_DEFAULT, "ZES_FAN_SPEED_MODE_DEFAULT"},
        {ZES_FAN_SPEED_MODE_FIXED, "ZES_FAN_SPEED_MODE_FIXED"},
        {ZES_FAN_SPEED_MODE_TABLE, "ZES_FAN_SPEED_MODE_TABLE"}};
    std::string result;
    for (auto &[mode, name] : knownModes) {
        if (supportedModes & (1u << static_cast<uint32_t>(mode))) {
            if (!result.empty()) {
                result += " | ";
            }
            result += name;
        }
    }
    return result.empty() ? "none" : result;
}

// Decode a single zes_fan_speed_units_t enum value (used for speed fields).
std::string getFanUnits(uint32_t fanUnit) {
    static const std::map<uint32_t, std::string> mgetFanUnit{
        {ZES_FAN_SPEED_UNITS_RPM, "ZES_FAN_SPEED_UNITS_RPM"},
        {ZES_FAN_SPEED_UNITS_PERCENT, "ZES_FAN_SPEED_UNITS_PERCENT"}};
    auto i = mgetFanUnit.find(fanUnit);
    if (i == mgetFanUnit.end()) {
        return "NOT SUPPORTED FAN UNIT SET";
    } else {
        return i->second;
    }
}

// Decode the supportedUnits bitfield (1 << zes_fan_speed_units_t per bit).
std::string getSupportedFanUnits(uint32_t supportedUnits) {
    static const std::pair<zes_fan_speed_units_t, const char *> knownUnits[] = {
        {ZES_FAN_SPEED_UNITS_RPM, "ZES_FAN_SPEED_UNITS_RPM"},
        {ZES_FAN_SPEED_UNITS_PERCENT, "ZES_FAN_SPEED_UNITS_PERCENT"}};
    std::string result;
    for (auto &[unit, name] : knownUnits) {
        if (supportedUnits & (1u << static_cast<uint32_t>(unit))) {
            if (!result.empty()) {
                result += " | ";
            }
            result += name;
        }
    }
    return result.empty() ? "none" : result;
}

void printFanConfig(const std::string &label, const zes_fan_config_t &cfg) {
    std::cout << std::endl
              << label << ":" << std::endl;
    std::cout << "  Mode            : " << getFanModes(cfg.mode) << std::endl;
    std::cout << "  Fixed Speed     : " << cfg.speedFixed.speed
              << " " << getFanUnits(cfg.speedFixed.units)
              << (cfg.speedFixed.speed == -1 ? " (not set)" : "") << std::endl;
    if (cfg.speedTable.numPoints == -1) {
        std::cout << "  Speed Table     : not supported" << std::endl;
    } else if (cfg.speedTable.numPoints == 0) {
        std::cout << "  Speed Table     : no table configured" << std::endl;
    } else {
        std::cout << "  Speed Table     : " << cfg.speedTable.numPoints << " point(s)" << std::endl;
        for (int32_t i = 0; i < cfg.speedTable.numPoints; i++) {
            std::cout << "    [" << i << "] Temp: " << cfg.speedTable.table[i].temperature
                      << " C, Speed: " << cfg.speedTable.table[i].speed.speed
                      << " " << getFanUnits(cfg.speedTable.table[i].speed.units) << std::endl;
        }
    }
}

void printFanState(const std::string &label, int32_t speed, zes_fan_speed_units_t units) {
    std::cout << std::endl
              << label << ":" << std::endl;
    std::cout << "  Speed           : " << speed
              << " " << getFanUnits(units) << std::endl;
}

void testSysmanFan(ze_device_handle_t &device, const std::string &fanSetMode) {
    std::cout << std::endl
              << " ----  Fan tests ---- " << std::endl;
    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumFans(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Fans" << std::endl;
        return;
    }
    std::vector<zes_fan_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumFans(device, &count, handles.data()));

    for (auto handle : handles) {
        zes_fan_properties_t fanProperties = {};
        zes_fan_config_t fanConfig = {};
        zes_fan_speed_units_t fanUnit = ZES_FAN_SPEED_UNITS_RPM;
        int32_t fanSpeed = 0;

        // ---- zesFanGetProperties ----
        VALIDATECALL(zesFanGetProperties(handle, &fanProperties));
        if (verbose) {
            std::cout << std::endl
                      << "zesFanGetProperties:" << std::endl;
            std::cout << "  On Subdevice    : " << (fanProperties.onSubdevice ? "true" : "false") << std::endl;
            std::cout << "  Subdevice Id    : " << fanProperties.subdeviceId << std::endl;
            std::cout << "  Can Control     : " << (fanProperties.canControl ? "true" : "false") << std::endl;
            std::cout << "  Supported Modes : " << getSupportedFanModes(fanProperties.supportedModes) << std::endl;
            std::cout << "  Supported Units : " << getSupportedFanUnits(fanProperties.supportedUnits) << std::endl;
            std::cout << "  Max RPM         : " << fanProperties.maxRPM << std::endl;
            std::cout << "  Max Points      : " << fanProperties.maxPoints << std::endl;
        }

        // ---- zesFanGetConfig ----
        VALIDATECALL(zesFanGetConfig(handle, &fanConfig));
        if (verbose) {
            printFanConfig("zesFanGetConfig", fanConfig);
        }

        // ---- zesFanGetState ----
        VALIDATECALL(zesFanGetState(handle, fanUnit, &fanSpeed));
        if (verbose) {
            printFanState("zesFanGetState", fanSpeed, fanUnit);
        }

        // ---- zesFanSetDefaultMode ----
        if (fanSetMode == "default") {
            ze_result_t defaultResult = zesFanSetDefaultMode(handle);
            if (verbose) {
                std::cout << std::endl
                          << "zesFanSetDefaultMode:" << std::endl;
                std::cout << "  Result          : " << getErrorString(defaultResult) << std::endl;
                if (defaultResult == ZE_RESULT_SUCCESS) {
                    zes_fan_config_t configAfterDefault = {};
                    VALIDATECALL(zesFanGetConfig(handle, &configAfterDefault));
                    printFanConfig("zesFanGetConfig (after zesFanSetDefaultMode)", configAfterDefault);
                    int32_t speedAfterDefault = 0;
                    VALIDATECALL(zesFanGetState(handle, ZES_FAN_SPEED_UNITS_RPM, &speedAfterDefault));
                    printFanState("zesFanGetState (after zesFanSetDefaultMode)", speedAfterDefault, ZES_FAN_SPEED_UNITS_RPM);
                }
            }
        }

        // ---- zesFanSetFixedSpeedMode ----
        // Fixed speed mode may not be supported on all platforms; the call is
        // expected to return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE in that case.
        if (fanSetMode == "fixed") {
            if (verbose) {
                std::cout << std::endl
                          << "zesFanSetFixedSpeedMode:" << std::endl;
            }
            zes_fan_speed_t fixedSpeed = {};
            fixedSpeed.speed = 50; // 50 % duty cycle
            fixedSpeed.units = ZES_FAN_SPEED_UNITS_PERCENT;
            ze_result_t fixedResult = zesFanSetFixedSpeedMode(handle, &fixedSpeed);
            if (verbose) {
                if (fixedResult == ZE_RESULT_SUCCESS) {
                    std::cout << "  Speed set       : " << fixedSpeed.speed
                              << " " << getFanUnits(fixedSpeed.units) << std::endl;
                    zes_fan_config_t configAfterFixed = {};
                    VALIDATECALL(zesFanGetConfig(handle, &configAfterFixed));
                    printFanConfig("zesFanGetConfig (after zesFanSetFixedSpeedMode)", configAfterFixed);
                    int32_t speedAfterFixed = 0;
                    VALIDATECALL(zesFanGetState(handle, ZES_FAN_SPEED_UNITS_RPM, &speedAfterFixed));
                    printFanState("zesFanGetState (after zesFanSetFixedSpeedMode)", speedAfterFixed, ZES_FAN_SPEED_UNITS_RPM);
                } else {
                    std::cout << "  Result          : " << getErrorString(fixedResult) << std::endl;
                }
            }
        }

        // ---- zesFanSetSpeedTableMode ----
        // Table entries mirror the hardware default curve observed via zesFanGetConfig,
        // so the fan speed is not changed meaningfully during the test.
        // Default mode is restored immediately afterwards.
        if (fanSetMode == "table") {
            if (verbose) {
                std::cout << std::endl
                          << "zesFanSetSpeedTableMode:" << std::endl;
            }
            zes_fan_speed_table_t speedTable = {};
            speedTable.numPoints = 10;
            speedTable.table[0] = {35, {10, ZES_FAN_SPEED_UNITS_PERCENT}};
            speedTable.table[1] = {53, {12, ZES_FAN_SPEED_UNITS_PERCENT}};
            speedTable.table[2] = {60, {18, ZES_FAN_SPEED_UNITS_PERCENT}};
            speedTable.table[3] = {65, {23, ZES_FAN_SPEED_UNITS_PERCENT}};
            speedTable.table[4] = {70, {30, ZES_FAN_SPEED_UNITS_PERCENT}};
            speedTable.table[5] = {81, {52, ZES_FAN_SPEED_UNITS_PERCENT}};
            speedTable.table[6] = {83, {61, ZES_FAN_SPEED_UNITS_PERCENT}};
            speedTable.table[7] = {85, {72, ZES_FAN_SPEED_UNITS_PERCENT}};
            speedTable.table[8] = {86, {83, ZES_FAN_SPEED_UNITS_PERCENT}};
            speedTable.table[9] = {87, {94, ZES_FAN_SPEED_UNITS_PERCENT}};
            ze_result_t tableResult = zesFanSetSpeedTableMode(handle, &speedTable);
            if (verbose) {
                if (tableResult == ZE_RESULT_SUCCESS) {
                    std::cout << "  Points set      : " << speedTable.numPoints << std::endl;
                    zes_fan_config_t configAfterTable = {};
                    VALIDATECALL(zesFanGetConfig(handle, &configAfterTable));
                    printFanConfig("zesFanGetConfig (after zesFanSetSpeedTableMode)", configAfterTable);
                    int32_t speedAfterTable = 0;
                    VALIDATECALL(zesFanGetState(handle, ZES_FAN_SPEED_UNITS_RPM, &speedAfterTable));
                    printFanState("zesFanGetState (after zesFanSetSpeedTableMode)", speedAfterTable, ZES_FAN_SPEED_UNITS_RPM);
                } else {
                    std::cout << "  Result          : " << getErrorString(tableResult) << std::endl;
                }
            }
            VALIDATECALL(zesFanSetDefaultMode(handle)); // restore
        }
    }
}

static std::string getMemoryModuleLocation(zes_mem_loc_t type) {
    static const std::map<zes_mem_loc_t, std::string> memoryModuleLocationEnumToStringMap{
        {ZES_MEM_LOC_SYSTEM, "ZES_MEM_LOC_SYSTEM"},
        {ZES_MEM_LOC_DEVICE, "ZES_MEM_LOC_DEVICE"}};
    if (auto it = memoryModuleLocationEnumToStringMap.find(type); it != memoryModuleLocationEnumToStringMap.end()) {
        return it->second;
    } else {
        return "NOT SUPPORTED MEMORY MODULE LOCATION";
    }
}

void testSysmanVfTelemetry(ze_device_handle_t &device) {
    std::cout << std::endl
              << " ----  VF Telemetry tests ---- " << std::endl;
    uint32_t count = 0;
    VALIDATECALL(zesDeviceEnumEnabledVFExp(device, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Active VF handles" << std::endl;
        return;
    }
    std::cout << "Enabled VF Handle count = " << count << std::endl;
    std::vector<zes_vf_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDeviceEnumEnabledVFExp(device, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_vf_exp2_capabilities_t props = {};
        VALIDATECALL(zesVFManagementGetVFCapabilitiesExp2(handle, &props));
        if (verbose) {
            std::cout << std::endl
                      << "----- PCI BDF ------ " << std::endl;
            std::cout << "Domain: Bus: Device: Function = " << props.address.domain << " : " << props.address.bus << " : " << props.address.device << " : " << props.address.function << std::endl;
            std::cout << "Memory Size in Bytes = " << props.vfDeviceMemSize << std::endl;
            std::cout << "VF Id = " << props.vfID << std::endl;
        }

        // Get Mem utilization
        std::cout << std::endl
                  << "----- Memory Activity Stats ----- " << std::endl;
        count = 0;
        VALIDATECALL(zesVFManagementGetVFMemoryUtilizationExp2(handle, &count, nullptr));
        std::vector<zes_vf_util_mem_exp2_t> memUtils(count);
        VALIDATECALL(zesVFManagementGetVFMemoryUtilizationExp2(handle, &count, memUtils.data()));
        for (uint32_t it = 0; it < count; it++) {
            if (verbose) {
                std::cout << "Location of the Memory = " << getMemoryModuleLocation(memUtils[it].vfMemLocation) << std::endl;
                std::cout << "Memory Utilized in Bytes = " << memUtils[it].vfMemUtilized << std::endl;
            }
        }

        std::cout << std::endl
                  << "----- Engine Activity Stats ----- " << std::endl;
        count = 0;
        VALIDATECALL(zesVFManagementGetVFEngineUtilizationExp2(handle, &count, nullptr));
        std::vector<zes_vf_util_engine_exp2_t> engineUtils(count);
        VALIDATECALL(zesVFManagementGetVFEngineUtilizationExp2(handle, &count, engineUtils.data()));
        for (uint32_t it = 0; it < count; it++) {
            if (verbose) {
                std::cout << "Engine Type = " << getEngineType(engineUtils[it].vfEngineType) << std::endl;
                std::cout << "Active Counter Value = " << engineUtils[it].activeCounterValue << std::endl;
                std::cout << "Sampling Counter Value = " << engineUtils[it].samplingCounterValue << std::endl;
            }
        }
    }
}

std::string getDeviceHealthStatusString(zes_device_health_status_ext_t status) {
    static const std::map<zes_device_health_status_ext_t, std::string> healthStatusMap{
        {ZES_DEVICE_HEALTH_STATUS_EXT_OK, "ZES_DEVICE_HEALTH_STATUS_EXT_OK"},
        {ZES_DEVICE_HEALTH_STATUS_EXT_WARNING, "ZES_DEVICE_HEALTH_STATUS_EXT_WARNING"},
        {ZES_DEVICE_HEALTH_STATUS_EXT_CRITICAL, "ZES_DEVICE_HEALTH_STATUS_EXT_CRITICAL"},
        {ZES_DEVICE_HEALTH_STATUS_EXT_FAILED, "ZES_DEVICE_HEALTH_STATUS_EXT_FAILED"}};
    auto i = healthStatusMap.find(status);
    if (i == healthStatusMap.end()) {
        return "Unknown health status";
    }
    return i->second;
}

void testSysmanDeviceHealth(ze_device_handle_t &device, zes_device_health_status_ext_t setStatus, bool doSet) {
    std::cout << std::endl
              << " ----  Device Health tests ---- " << std::endl;
    bool iamroot = (geteuid() == 0);

    zes_device_health_status_ext_t health = ZES_DEVICE_HEALTH_STATUS_EXT_OK;
    VALIDATECALL(zesDeviceGetHealthStatusExt(device, &health));
    std::cout << "Current device health status: " << getDeviceHealthStatusString(health) << std::endl;

    if (doSet) {
        if (!iamroot) {
            std::cout << "Not running as Root. Skipping zesDeviceSetHealthStatusExt test." << std::endl;
            return;
        }
        std::cout << "Setting device health status to: " << getDeviceHealthStatusString(setStatus) << std::endl;
        VALIDATECALL(zesDeviceSetHealthStatusExt(device, setStatus));

        zes_device_health_status_ext_t verifyHealth = ZES_DEVICE_HEALTH_STATUS_EXT_OK;
        VALIDATECALL(zesDeviceGetHealthStatusExt(device, &verifyHealth));
        std::cout << "Device health status after set: " << getDeviceHealthStatusString(verifyHealth) << std::endl;
    }
}

typedef ze_result_t(ZE_APICALL *zesIntelDriverRescanDevicesExp2_pfn)(
    zes_driver_handle_t hDriver,
    zes_intel_device_rescan_mode_exp_t mode,
    uint32_t *pCount,
    zes_device_handle_t *phDevices);

zesIntelDriverRescanDevicesExp2_pfn zesIntelDriverRescanDevicesExp2Ptr = nullptr;

void getDriverRescanExpFunctionPointers(zes_driver_handle_t driverHandle) {
    VALIDATECALL(zesDriverGetExtensionFunctionAddress(driverHandle, "zesIntelDriverRescanDevicesExp2", reinterpret_cast<void **>(&zesIntelDriverRescanDevicesExp2Ptr)));
}

void testSysmanDriverRescan(zes_driver_handle_t driver, std::vector<ze_device_handle_t> &devices) {
    std::cout << std::endl
              << " ----  Driver Rescan tests ---- " << std::endl;

    if (!zesIntelDriverRescanDevicesExp2Ptr) {
        std::cout << "Driver Rescan EXP function pointer not available" << std::endl;
        return;
    }

    uint32_t rescanCount = 0;
    VALIDATECALL(zesIntelDriverRescanDevicesExp2Ptr(driver, ZES_INTEL_DEVICE_RESCAN_MODE_EXP_EXISTING_DEVICES, &rescanCount, nullptr));
    std::cout << "Number of devices reported by rescan = " << rescanCount << std::endl;

    std::vector<zes_device_handle_t> rescannedDevices(rescanCount);
    VALIDATECALL(zesIntelDriverRescanDevicesExp2Ptr(driver, ZES_INTEL_DEVICE_RESCAN_MODE_EXP_EXISTING_DEVICES, &rescanCount, rescannedDevices.data()));

    // Exercise all telemetry modules on the original device handles to confirm they remain valid
    // and functional after the rescan.
    getGlobalOperationsExpFunctionPointers(driver);
    std::vector<std::string> emptyBuf;
    uint32_t pciDeviceIndex = 0;
    uint32_t powerDeviceIndex = 0;
    uint32_t performanceDeviceIndex = 0;
    bool pFactorIsSet = true;
    // A single short bandwidth sample is enough here, the intent is only to confirm the memory
    // telemetry still responds on the original handles, not to measure bandwidth
    constexpr uint32_t rescanBandwidthIterations = 1;
    constexpr uint32_t rescanBandwidthIntervalMs = 100;
    getMemoryBandwidthSampleExpFunctionPointers(driver);
    std::for_each(devices.begin(), devices.end(), [&](auto device) {
        testSysmanPci(device, emptyBuf, pciDeviceIndex);
        testSysmanFrequency(device);
        testSysmanStandby(device);
        testSysmanEngine(device);
        testSysmanScheduler(device);
        testSysmanTemperature(device);
        testSysmanPower(device, emptyBuf, powerDeviceIndex);
        testSysmanMemory(device, rescanBandwidthIterations, rescanBandwidthIntervalMs);
        testSysmanRas(device);
        testSysmanRasExp(device);
        testSysmanFan(device, "");
        testSysmanPerformance(device, emptyBuf, performanceDeviceIndex, pFactorIsSet);
        testSysmanFabricPort(device);
        testSysmanGlobalOperations(device);
        testSysmanVfTelemetry(device);
    });
}

// zesInfoLogInstanceReadWithMetadataExt and zesInfoLogInstancePeekWithMetadataExt take the
// same arguments, so one type covers both and the tests below share their collection code
typedef ze_result_t(ZE_APICALL *zesInfoLogInstanceCollectExt_pfn)(
    zes_info_log_instance_handle_t hInfoLogInstance,
    uint64_t timeout,
    uint32_t *pSize,
    uint8_t *pBuffer,
    uint32_t *pRecordCount,
    zes_info_log_metadata_ext_t *pDescriptors,
    zes_info_log_read_status_ext_t *pReadStatus);

std::string getInfoLogTypeString(zes_info_log_type_ext_t type) {
    static const std::map<zes_info_log_type_ext_t, std::string> infoLogTypeMap{
        {ZES_INFO_LOG_TYPE_EXT_DEVICE, "ZES_INFO_LOG_TYPE_EXT_DEVICE"}};
    auto i = infoLogTypeMap.find(type);
    if (i == infoLogTypeMap.end()) {
        return "Unknown info log type";
    }
    return i->second;
}

std::string getInfoLogFormatString(zes_info_log_format_ext_t format) {
    static const std::map<zes_info_log_format_ext_t, std::string> infoLogFormatMap{
        {ZES_INFO_LOG_FORMAT_EXT_CPER, "ZES_INFO_LOG_FORMAT_EXT_CPER"}};
    auto i = infoLogFormatMap.find(format);
    if (i == infoLogFormatMap.end()) {
        return "Unknown info log format";
    }
    return i->second;
}

std::string getInfoLogRecordTypeString(zes_info_log_record_type_ext_t recordType) {
    static const std::map<zes_info_log_record_type_ext_t, std::string> infoLogRecordTypeMap{
        {ZES_INFO_LOG_RECORD_TYPE_EXT_UNKNOWN, "ZES_INFO_LOG_RECORD_TYPE_EXT_UNKNOWN"},
        {ZES_INFO_LOG_RECORD_TYPE_EXT_INFORMATIONAL, "ZES_INFO_LOG_RECORD_TYPE_EXT_INFORMATIONAL"},
        {ZES_INFO_LOG_RECORD_TYPE_EXT_ERROR_CORRECTED, "ZES_INFO_LOG_RECORD_TYPE_EXT_ERROR_CORRECTED"},
        {ZES_INFO_LOG_RECORD_TYPE_EXT_ERROR_RECOVERABLE, "ZES_INFO_LOG_RECORD_TYPE_EXT_ERROR_RECOVERABLE"},
        {ZES_INFO_LOG_RECORD_TYPE_EXT_ERROR_FATAL, "ZES_INFO_LOG_RECORD_TYPE_EXT_ERROR_FATAL"}};
    auto i = infoLogRecordTypeMap.find(recordType);
    if (i == infoLogRecordTypeMap.end()) {
        return "Unknown info log record type";
    }
    return i->second;
}

// Cross-platform non-blocking character input
// Returns the character code if a key is pressed, or -1 if no input
#if defined(_WIN32)
int getCh() {
    if (_kbhit()) {
        return _getch();
    }
    return -1;
}
#else
int getCh() {
    struct termios oldt, newt;
    int ch;
    int oldf;

    if (tcgetattr(STDIN_FILENO, &oldt) != 0) {
        return -1; // Not a terminal, so there are no key presses to poll for
    }

    newt = oldt;
    newt.c_lflag &= ~(ICANON | ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &newt);
    oldf = fcntl(STDIN_FILENO, F_GETFL, 0);
    fcntl(STDIN_FILENO, F_SETFL, oldf | O_NONBLOCK);

    ch = getchar();

    tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
    fcntl(STDIN_FILENO, F_SETFL, oldf);

    return ch;
}
#endif

std::string uuidToString(const zes_uuid_t &uuid) {
    char buf[64];
    snprintf(buf, sizeof(buf),
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             uuid.id[0], uuid.id[1], uuid.id[2], uuid.id[3],
             uuid.id[4], uuid.id[5], uuid.id[6], uuid.id[7],
             uuid.id[8], uuid.id[9], uuid.id[10], uuid.id[11],
             uuid.id[12], uuid.id[13], uuid.id[14], uuid.id[15]);
    return std::string(buf);
}

void testSysmanDriverProperties(zes_driver_handle_t driver) {
    std::cout << std::endl
              << " ----  Driver Properties tests ---- " << std::endl;

    zes_driver_properties_t properties = {ZES_STRUCTURE_TYPE_DRIVER_PROPERTIES};
    memset(properties.uuid.id, 0xFF, sizeof(properties.uuid.id));
    VALIDATECALL(zesDriverGetProperties(driver, &properties));

    if (verbose) {
        std::cout << "properties.driverVersion = " << properties.driverVersion << std::endl;
        std::cout << "properties.uuid = " << uuidToString(properties.uuid) << std::endl;
    }

    if (properties.driverVersion == 0) {
        std::cout << "Warning: driverVersion is zero, the driver version could not be retrieved" << std::endl;
    }

    zes_api_version_t apiVersion = {};
    VALIDATECALL(zesDriverGetApiVersion(driver, &apiVersion));
    if (verbose) {
        std::cout << "driverApiVersion = " << ZES_MAJOR_VERSION(apiVersion) << "." << ZES_MINOR_VERSION(apiVersion) << std::endl;
    }
}

std::string pciLinkStatusToString(zes_pci_link_status_t status) {
    if (status == ZES_PCI_LINK_STATUS_GOOD) {
        return "alive";
    }
    if (status == ZES_PCI_LINK_STATUS_LINK_ERROR) {
        return "link error, the device does not respond on the bus";
    }
    return "unknown, the liveness of the device could not be determined";
}

void testSysmanDriverPciDeviceProperties(zes_driver_handle_t driver) {
    std::cout << std::endl
              << " ----  PCI device properties tests ---- " << std::endl;

    uint32_t count = 0;
    VALIDATECALL(zesDriverGetPciDeviceProperties(driver, &count, nullptr));
    std::cout << "Supported Intel GPU devices present on the PCI bus = " << count << std::endl;
    if (count == 0) {
        return;
    }

    std::vector<zes_driver_pci_device_properties_t> properties(count);
    for (auto &property : properties) {
        property.stype = ZES_STRUCTURE_TYPE_DRIVER_PCI_DEVICE_PROPERTIES;
        property.pNext = nullptr;
    }
    VALIDATECALL(zesDriverGetPciDeviceProperties(driver, &count, properties.data()));

    uint32_t devicesWithLinkErrorCount = 0;
    for (uint32_t i = 0; i < count; i++) {
        const auto &property = properties[i];
        if (property.status == ZES_PCI_LINK_STATUS_LINK_ERROR) {
            devicesWithLinkErrorCount++;
        }
        if (verbose) {
            std::cout << "[" << i << "]" << std::endl;
            std::cout << "properties.address.domain = " << std::hex << property.address.domain << std::endl;
            std::cout << "properties.address.bus = " << std::hex << property.address.bus << std::endl;
            std::cout << "properties.address.device = " << std::hex << property.address.device << std::endl;
            std::cout << "properties.address.function = " << std::hex << property.address.function << std::endl;
            std::cout << "properties.maxSpeed.gen = " << std::dec << property.maxSpeed.gen << std::endl;
            std::cout << "properties.maxSpeed.width = " << std::dec << property.maxSpeed.width << std::endl;
            std::cout << "properties.maxSpeed.maxBandwidth = " << std::dec << property.maxSpeed.maxBandwidth << std::endl;
            std::cout << "properties.configProperties.vendorId = " << std::hex << property.configProperties.vendorId << std::endl;
            std::cout << "properties.configProperties.deviceId = " << std::hex << property.configProperties.deviceId << std::endl;
            std::cout << "properties.configProperties.subsystemVendorId = " << std::hex << property.configProperties.subsystemVendorId << std::endl;
            std::cout << "properties.configProperties.subsystemDeviceId = " << std::hex << property.configProperties.subsystemDeviceId << std::endl;
            std::cout << "properties.configProperties.revision = " << std::hex << static_cast<uint32_t>(property.configProperties.revision) << std::endl;
            std::cout << "properties.status = " << std::dec << pciLinkStatusToString(property.status) << std::endl;
        }
    }
    std::cout << "Intel GPU devices which do not respond on the bus = " << devicesWithLinkErrorCount << std::endl;
}

void printHexData(const uint8_t *data, uint32_t size, uint32_t maxBytes) {
    uint32_t bytesToPrint = std::min(size, maxBytes);
    for (uint32_t i = 0; i < bytesToPrint; i++) {
        std::cout << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(data[i]);
        if (i < bytesToPrint - 1) {
            std::cout << " ";
        }
    }
    if (size > maxBytes) {
        std::cout << " ... (" << std::dec << (size - maxBytes) << " more bytes)";
    }
    std::cout << std::dec;
}

void printDecodedFieldValue(const zes_info_log_decodable_field_info_ext_t &field, const uint8_t *pValue, size_t bytes) {
    const size_t availableBytes = std::min(bytes, field.requiredBytes);

    auto printTooShort = [availableBytes]() {
        std::cout << "(value of " << std::dec << availableBytes << " byte(s) is too short for the data type)";
    };

    switch (field.type) {
    case ZES_INFO_LOG_FIELD_TYPE_EXT_UINT32: {
        uint32_t value = 0;
        if (availableBytes < sizeof(value)) {
            printTooShort();
            break;
        }
        memcpy(&value, pValue, sizeof(value));
        std::cout << value;
        break;
    }
    case ZES_INFO_LOG_FIELD_TYPE_EXT_INT64: {
        int64_t value = 0;
        if (availableBytes < sizeof(value)) {
            printTooShort();
            break;
        }
        memcpy(&value, pValue, sizeof(value));
        std::cout << value;
        break;
    }
    case ZES_INFO_LOG_FIELD_TYPE_EXT_DOUBLE: {
        double value = 0.0;
        if (availableBytes < sizeof(value)) {
            printTooShort();
            break;
        }
        memcpy(&value, pValue, sizeof(value));
        std::cout << value;
        break;
    }
    case ZES_INFO_LOG_FIELD_TYPE_EXT_STRING: {
        const auto *pChars = reinterpret_cast<const char *>(pValue);
        std::cout << std::string(pChars, std::find(pChars, pChars + availableBytes, '\0'));
        break;
    }
    case ZES_INFO_LOG_FIELD_TYPE_EXT_RAW_BYTES:
        if (availableBytes == ZES_MAX_UUID_SIZE) {
            zes_uuid_t value = {};
            memcpy(value.id, pValue, sizeof(value.id));
            std::cout << uuidToString(value);
        } else {
            printHexData(pValue, static_cast<uint32_t>(availableBytes), 32);
        }
        break;
    default:
        std::cout << "(unknown data type " << field.type << ")";
        break;
    }
}

struct InfoLogDecoder {
    zes_info_log_handle_t hInfoLog = nullptr;
    zes_info_log_decoder_context_handle_t hDecoderContext = nullptr;
    std::vector<zes_info_log_decodable_field_info_ext_t> fields;
};

InfoLogDecoder sigIdDecoder;

void createInfoLogDecoder(zes_info_log_handle_t hInfoLog) {
    sigIdDecoder = {};

    zes_info_log_decoder_context_handle_t hDecoderContext = nullptr;
    ze_result_t result = zesInfoLogDecoderContextCreateExt(hInfoLog, &hDecoderContext);
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << "zesInfoLogDecoderContextCreateExt() Failed: " << getErrorString(result) << std::endl;
        return;
    }

    uint32_t count = 0;
    result = zesInfoLogDecoderContextGetFieldInfoExt(hDecoderContext, &count, nullptr);
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << "zesInfoLogDecoderContextGetFieldInfoExt() query Failed: " << getErrorString(result) << std::endl;
        zesInfoLogDecoderContextDeleteExt(hInfoLog, hDecoderContext);
        return;
    }

    std::vector<zes_info_log_decodable_field_info_ext_t> fields(count, {ZES_STRUCTURE_TYPE_INFO_LOG_DECODABLE_FIELD_INFO_EXT});
    result = zesInfoLogDecoderContextGetFieldInfoExt(hDecoderContext, &count, fields.data());
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << "zesInfoLogDecoderContextGetFieldInfoExt() Failed: " << getErrorString(result) << std::endl;
        zesInfoLogDecoderContextDeleteExt(hInfoLog, hDecoderContext);
        return;
    }
    fields.resize(count);

    std::cout << "Decodable fields of a record: " << count << std::endl;
    for (const auto &field : fields) {
        std::cout << "  " << std::left << std::setw(14) << std::setfill(' ') << field.name << std::right
                  << "id " << field.fieldId << ", " << field.requiredBytes << " byte(s), since version "
                  << field.versionString << std::endl;
        std::cout << "    " << field.desc << std::endl;
    }

    sigIdDecoder.hInfoLog = hInfoLog;
    sigIdDecoder.hDecoderContext = hDecoderContext;
    sigIdDecoder.fields = std::move(fields);
}

void deleteInfoLogDecoder() {
    if (sigIdDecoder.hDecoderContext == nullptr) {
        return;
    }

    ze_result_t result = zesInfoLogDecoderContextDeleteExt(sigIdDecoder.hInfoLog, sigIdDecoder.hDecoderContext);
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << "zesInfoLogDecoderContextDeleteExt() Failed: " << getErrorString(result) << std::endl;
    }
    sigIdDecoder = {};
}

bool decodeInfoLogRecordsStart(const uint8_t *pBuffer, uint32_t size, uint32_t recordCount,
                               const zes_info_log_metadata_ext_t *pDescriptors) {
    if (sigIdDecoder.hDecoderContext == nullptr || sigIdDecoder.fields.empty()) {
        return false;
    }

    ze_result_t result = zesInfoLogDecoderContextDecodeStartExt(sigIdDecoder.hDecoderContext, size, pBuffer, recordCount, pDescriptors);
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << "zesInfoLogDecoderContextDecodeStartExt() Failed: " << getErrorString(result) << std::endl;
        return false;
    }
    return true;
}

void decodeInfoLogRecordsEnd() {
    ze_result_t result = zesInfoLogDecoderContextDecodeStopExt(sigIdDecoder.hDecoderContext);
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << "zesInfoLogDecoderContextDecodeStopExt() Failed: " << getErrorString(result) << std::endl;
    }
}

void printInfoLogSigId(uint32_t record) {
    for (const auto &field : sigIdDecoder.fields) {
        std::vector<uint8_t> value(field.requiredBytes, 0);
        size_t bytesCopied = 0;
        ze_result_t result = zesInfoLogDecoderContextReadFieldExt(sigIdDecoder.hDecoderContext, field.fieldId, record,
                                                                  value.data(), value.size(), &bytesCopied);
        if (result == ZE_RESULT_ERROR_NOT_AVAILABLE) {
            continue;
        }
        if (result != ZE_RESULT_SUCCESS) {
            std::cout << "zesInfoLogDecoderContextReadFieldExt() Failed for '" << field.name << "': "
                      << getErrorString(result) << std::endl;
            continue;
        }
        std::cout << "  " << std::left << std::setw(14) << std::setfill(' ') << field.name << std::right;
        printDecodedFieldValue(field, value.data(), bytesCopied);
        std::cout << std::endl;
    }
}

void printInfoLogRecord(uint32_t recordNumber, const zes_info_log_metadata_ext_t &descriptor, const uint8_t *pBuffer) {
    std::cout << "\nEvent #" << recordNumber << ":" << std::endl;
    std::cout << "  Timestamp:    " << descriptor.timestamp << " nano seconds" << std::endl;
    std::cout << "  BDF:          " << std::hex << std::setfill('0')
              << std::setw(4) << descriptor.address.domain << ":"
              << std::setw(2) << static_cast<int>(descriptor.address.bus) << ":"
              << std::setw(2) << static_cast<int>(descriptor.address.device) << "."
              << static_cast<int>(descriptor.address.function) << std::dec << std::endl;
    std::cout << "  Platform ID:  " << uuidToString(descriptor.uuid) << std::endl;
    std::cout << "  Record Type:  " << getInfoLogRecordTypeString(descriptor.recordType) << std::endl;
    std::cout << "  Data Size:    " << descriptor.lengthOfData << " bytes" << std::endl;
    std::cout << "  Data Offset:  " << descriptor.offset << std::endl;
    std::cout << "  CPER Data:    ";
    printHexData(pBuffer + descriptor.offset, descriptor.lengthOfData, 64);
    std::cout << std::endl;
}

// The plain '-L' mode: enumerate the info logs and report what each one supports. Nothing here needs
// root, and it is the smoke test which says whether the collection instance modes can run at all
void testSysmanInfoLogProperties(zes_driver_handle_t driver) {
    std::cout << std::endl
              << " ----  Info Log properties tests ---- " << std::endl;

    uint32_t count = 0;
    VALIDATECALL(zesDriverEnumInfoLogsExt(driver, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Info Log handles" << std::endl;
        return;
    }
    std::cout << "Found " << count << " info log handles.." << std::endl;

    std::vector<zes_info_log_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDriverEnumInfoLogsExt(driver, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_info_log_ext_properties_t properties = {ZES_STRUCTURE_TYPE_INFO_LOG_EXT_PROPERTIES};
        VALIDATECALL(zesInfoLogGetPropertiesExt(handle, &properties));
        std::cout << "properties.infoLogType = " << getInfoLogTypeString(properties.infoLogType) << std::endl;
        std::cout << "properties.infoLogFormat = " << getInfoLogFormatString(properties.infoLogFormat) << std::endl;
        std::cout << "properties.isNamedInstanceSupported = "
                  << (properties.isNamedInstanceSupported ? "true" : "false") << std::endl;
        std::cout << "properties.isPeekDataSupported = " << (properties.isPeekDataSupported ? "true" : "false") << std::endl;
    }

    std::cout << "\nRecords are collected with --instanceapi, --instancepeek or --instanceread" << std::endl;
}

zes_info_log_handle_t getCperInfoLogHandle(zes_driver_handle_t driver) {
    uint32_t count = 0;
    VALIDATECALL(zesDriverEnumInfoLogsExt(driver, &count, nullptr));
    if (count == 0) {
        std::cout << "Could not retrieve Info Log handles" << std::endl;
        return nullptr;
    }

    std::vector<zes_info_log_handle_t> handles(count, nullptr);
    VALIDATECALL(zesDriverEnumInfoLogsExt(driver, &count, handles.data()));

    for (const auto &handle : handles) {
        zes_info_log_ext_properties_t properties = {ZES_STRUCTURE_TYPE_INFO_LOG_EXT_PROPERTIES};
        VALIDATECALL(zesInfoLogGetPropertiesExt(handle, &properties));
        if (properties.infoLogFormat == ZES_INFO_LOG_FORMAT_EXT_CPER) {
            return handle;
        }
    }

    std::cout << "No info log handle reports the CPER format" << std::endl;
    return nullptr;
}

struct InfoLogRecords {
    std::vector<uint8_t> buffer;
    std::vector<zes_info_log_metadata_ext_t> descriptors;
    uint32_t size = 0;
    uint32_t recordCount = 0;
    zes_info_log_read_status_ext_t readStatus = {ZES_STRUCTURE_TYPE_INFO_LOG_READ_STATUS_EXT};
};

void printInfoLogReadStatus(const zes_info_log_read_status_ext_t &readStatus) {
    std::cout << "  readStatus.hasDataToRead = " << (readStatus.hasDataToRead ? "true" : "false")
              << ", readStatus.droppedRecordCount = ";
    if (readStatus.droppedRecordCount >= 0) {
        std::cout << readStatus.droppedRecordCount << std::endl;
    } else {
        std::cout << "unknown" << std::endl;
    }
    std::cout << "  readStatus.consumedDataSize = " << readStatus.consumedDataSize << std::endl;
}

struct InfoLogChecks {
    void operator()(bool condition, const std::string &description) {
        if (condition) {
            std::cout << "  [PASS] " << description << std::endl;
            passed++;
        } else {
            std::cout << "  [FAIL] " << description << std::endl;
            failed++;
        }
    }

    void printSummary() const {
        std::cout << passed << " check(s) passed, " << failed << " check(s) failed" << std::endl;
    }

    uint32_t passed = 0;
    uint32_t failed = 0;
};

const uint64_t collectWhatIsQueued = std::numeric_limits<uint64_t>::max();

// A call with '*pSize' and '*pRecordCount' zero on input is a query: it reports the totals the
// instance holds without consuming anything, for both the read and the peek entry point
ze_result_t queryInfoLogRecords(zesInfoLogInstanceCollectExt_pfn pfnCollect,
                                zes_info_log_instance_handle_t hInstance,
                                uint32_t &size, uint32_t &recordCount) {
    zes_info_log_read_status_ext_t readStatus = {ZES_STRUCTURE_TYPE_INFO_LOG_READ_STATUS_EXT};
    size = 0;
    recordCount = 0;
    ze_result_t result = pfnCollect(hInstance, collectWhatIsQueued, &size, nullptr, &recordCount, nullptr, &readStatus);
    if (result == ZE_RESULT_WARNING_DROPPED_DATA) {
        std::cout << "  query: records were dropped, readStatus.droppedRecordCount = " << readStatus.droppedRecordCount << std::endl;
        result = ZE_RESULT_SUCCESS;
    }
    return result;
}

// Queries what the instance holds, then allocates exactly that much and collects it in a second call
ze_result_t collectInfoLogRecords(zesInfoLogInstanceCollectExt_pfn pfnCollect,
                                  zes_info_log_instance_handle_t hInstance,
                                  const std::string &callName, InfoLogRecords &records) {
    records.size = 0;
    records.recordCount = 0;

    ze_result_t result = queryInfoLogRecords(pfnCollect, hInstance, records.size, records.recordCount);
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << callName << "() query Failed: " << getErrorString(result) << std::endl;
        return result;
    }
    std::cout << callName << "() query: " << records.recordCount << " record(s), " << records.size
              << " byte(s) pending" << std::endl;
    if (records.recordCount == 0 || records.size == 0) {
        return ZE_RESULT_SUCCESS;
    }

    records.buffer.assign(records.size, 0);
    records.descriptors.assign(records.recordCount, zes_info_log_metadata_ext_t{});
    for (auto &descriptor : records.descriptors) {
        descriptor.stype = ZES_STRUCTURE_TYPE_INFO_LOG_METADATA_EXT;
    }
    records.readStatus = {ZES_STRUCTURE_TYPE_INFO_LOG_READ_STATUS_EXT};

    result = pfnCollect(hInstance, collectWhatIsQueued, &records.size, records.buffer.data(),
                        &records.recordCount, records.descriptors.data(), &records.readStatus);
    if (result == ZE_RESULT_WARNING_DROPPED_DATA) {
        std::cout << callName << "(): records were dropped before collection" << std::endl;
    } else if (result != ZE_RESULT_SUCCESS) {
        std::cout << callName << "() Failed: " << getErrorString(result) << std::endl;
        return result;
    }
    std::cout << callName << "(): " << records.recordCount << " record(s), " << records.size
              << " byte(s) returned" << std::endl;
    printInfoLogReadStatus(records.readStatus);
    if (records.readStatus.hasDataToRead) {
        std::cout << "  Records remain on the instance, " << callName << "() has to be called again" << std::endl;
    }

    return ZE_RESULT_SUCCESS;
}

void printInfoLogRecords(const InfoLogRecords &records, uint32_t firstRecordNumber) {
    bool decoding = decodeInfoLogRecordsStart(records.buffer.data(), records.size, records.recordCount, records.descriptors.data());
    std::cout << std::string(80, '-') << std::endl;
    for (uint32_t i = 0; i < records.recordCount; i++) {
        printInfoLogRecord(firstRecordNumber + i, records.descriptors[i], records.buffer.data());
        if (decoding) {
            printInfoLogSigId(i);
        }
    }
    std::cout << std::string(80, '-') << std::endl;
    if (decoding) {
        decodeInfoLogRecordsEnd();
    }
}

uint32_t drainInfoLogRecords(zesInfoLogInstanceCollectExt_pfn pfnCollect,
                             zes_info_log_instance_handle_t hInstance,
                             const std::string &callName,
                             uint32_t firstRecordNumber, ze_result_t &result) {
    const uint32_t maxCollectCalls = 16;
    uint32_t recordsCollected = 0;
    result = ZE_RESULT_SUCCESS;

    for (uint32_t call = 0; call < maxCollectCalls; call++) {
        InfoLogRecords records;
        result = collectInfoLogRecords(pfnCollect, hInstance, callName, records);
        if (result != ZE_RESULT_SUCCESS || records.recordCount == 0) {
            break;
        }

        printInfoLogRecords(records, firstRecordNumber + recordsCollected);
        recordsCollected += records.recordCount;

        if (!records.readStatus.hasDataToRead) {
            break;
        }
    }

    return recordsCollected;
}

// The uncorrectable error counters read here come from the same device error reporting path which
// emits the CPER trace records, so reading them is what makes records appear in the info log
uint32_t generateCperRecordsWithRas(std::vector<ze_device_handle_t> &devices) {
    uint32_t handlesRead = 0;
    for (const auto &device : devices) {
        uint32_t rasHandleCount = 0;
        VALIDATECALL(zesDeviceEnumRasErrorSets(device, &rasHandleCount, nullptr));
        if (rasHandleCount == 0) {
            continue;
        }
        std::vector<zes_ras_handle_t> rasHandles(rasHandleCount, nullptr);
        VALIDATECALL(zesDeviceEnumRasErrorSets(device, &rasHandleCount, rasHandles.data()));

        for (const auto &rasHandle : rasHandles) {
            zes_ras_properties_t rasProperties = {};
            VALIDATECALL(zesRasGetProperties(rasHandle, &rasProperties));
            if (rasProperties.type != ZES_RAS_ERROR_TYPE_UNCORRECTABLE) {
                continue;
            }

            uint32_t categoryCount = 0;
            ze_result_t result = zesRasGetStateExp(rasHandle, &categoryCount, nullptr);
            if (result != ZE_RESULT_SUCCESS || categoryCount == 0) {
                std::cout << "  zesRasGetStateExp() count query Failed: " << getErrorString(result) << std::endl;
                continue;
            }

            std::vector<zes_ras_state_exp_t> rasStates(categoryCount);
            result = zesRasGetStateExp(rasHandle, &categoryCount, rasStates.data());
            if (result != ZE_RESULT_SUCCESS) {
                std::cout << "  zesRasGetStateExp() Failed: " << getErrorString(result) << std::endl;
                continue;
            }

            uint64_t errorCounterTotal = 0;
            for (uint32_t i = 0; i < categoryCount; i++) {
                errorCounterTotal += rasStates[i].errorCounter;
            }
            std::cout << "  Uncorrectable RAS state read on subdevice " << rasProperties.subdeviceId << ": "
                      << categoryCount << " categories, total error count " << errorCounterTotal << std::endl;
            handlesRead++;
        }
    }
    return handlesRead;
}

void testSysmanInfoLogInstanceReadPeek(zes_driver_handle_t driver, std::vector<ze_device_handle_t> &devices) {
    std::cout << std::endl
              << " ----  Info Log instance read and peek tests ---- " << std::endl;

    if (geteuid() != 0) {
        std::cout << "Not running as Root. Skipping the info log instance read and peek test." << std::endl;
        return;
    }

    zes_info_log_handle_t hInfoLog = getCperInfoLogHandle(driver);
    if (hInfoLog == nullptr) {
        return;
    }

    zes_info_log_ext_properties_t properties = {ZES_STRUCTURE_TYPE_INFO_LOG_EXT_PROPERTIES};
    VALIDATECALL(zesInfoLogGetPropertiesExt(hInfoLog, &properties));
    std::cout << "properties.isNamedInstanceSupported = " << (properties.isNamedInstanceSupported ? "true" : "false") << std::endl;
    std::cout << "properties.isPeekDataSupported = " << (properties.isPeekDataSupported ? "true" : "false") << std::endl;

    if (!properties.isNamedInstanceSupported) {
        std::cout << "Named collection instances are not supported. Skipping the test." << std::endl;
        return;
    }
    if (!properties.isPeekDataSupported) {
        std::cout << "Peek is not supported. Skipping the test." << std::endl;
        return;
    }

    const std::string instanceName = "zello_sysman_infolog";
    zes_info_log_instance_ext_desc_t desc = {ZES_STRUCTURE_TYPE_INFO_LOG_INSTANCE_EXT_DESC};
    zes_info_log_instance_handle_t hInstance = nullptr;
    ze_result_t result = zesInfoLogCreateInstanceExt(hInfoLog, instanceName.c_str(), &desc, &hInstance);
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << "zesInfoLogCreateInstanceExt() Failed: " << getErrorString(result) << std::endl;
        return;
    }
    std::cout << "Created collection instance '" << instanceName << "'" << std::endl;
    createInfoLogDecoder(hInfoLog);

    InfoLogChecks check;

    // Only records generated after the instance was created are collected into it, so the counters are
    // read here rather than before the create call
    std::cout << "\nGenerating CPER records by reading the uncorrectable RAS counters" << std::endl;
    if (generateCperRecordsWithRas(devices) == 0) {
        std::cout << "No uncorrectable RAS handle could be read, this test will not generate any record" << std::endl;
    }

    // The trace record is written by the kernel after the counter read has returned, so the instance is
    // polled with the non-consuming query until it reports data
    const uint32_t recordWaitMs = 5000;
    const uint32_t pollIntervalMs = 200;
    uint32_t pendingSize = 0;
    uint32_t pendingCount = 0;
    for (uint32_t waited = 0; waited < recordWaitMs; waited += pollIntervalMs) {
        result = queryInfoLogRecords(zesInfoLogInstancePeekWithMetadataExt, hInstance, pendingSize, pendingCount);
        if (result != ZE_RESULT_SUCCESS) {
            std::cout << "zesInfoLogInstancePeekWithMetadataExt() query Failed: " << getErrorString(result) << std::endl;
            break;
        }
        if (pendingCount != 0) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(pollIntervalMs));
    }

    if (pendingCount == 0) {
        std::cout << "No CPER record was collected within " << recordWaitMs
                  << " ms. Skipping the read and peek verification." << std::endl;
        deleteInfoLogDecoder();
        VALIDATECALL(zesInfoLogInstanceDeleteExt(hInstance));
        return;
    }
    std::cout << pendingCount << " record(s), " << pendingSize << " byte(s) are pending on the instance" << std::endl;

    std::cout << "\nFirst peek:" << std::endl;
    InfoLogRecords firstPeek;
    result = collectInfoLogRecords(zesInfoLogInstancePeekWithMetadataExt, hInstance,
                                   "zesInfoLogInstancePeekWithMetadataExt", firstPeek);
    check(result == ZE_RESULT_SUCCESS && firstPeek.recordCount != 0, "peek returned the pending records");
    if (firstPeek.recordCount != 0) {
        printInfoLogRecords(firstPeek, 1);
    }

    std::cout << "\nSecond peek, on the same records:" << std::endl;
    InfoLogRecords secondPeek;
    result = collectInfoLogRecords(zesInfoLogInstancePeekWithMetadataExt, hInstance,
                                   "zesInfoLogInstancePeekWithMetadataExt", secondPeek);
    check(result == ZE_RESULT_SUCCESS && secondPeek.recordCount == firstPeek.recordCount && secondPeek.size == firstPeek.size,
          "a second peek reports the same records, peek does not consume");

    std::cout << "\nRead, on the records the peek left in place:" << std::endl;
    InfoLogRecords read;
    result = collectInfoLogRecords(zesInfoLogInstanceReadWithMetadataExt, hInstance,
                                   "zesInfoLogInstanceReadWithMetadataExt", read);
    check(result == ZE_RESULT_SUCCESS && read.recordCount >= firstPeek.recordCount,
          "read returned at least the records the peek reported");
    if (read.recordCount != 0) {
        printInfoLogRecords(read, 1);
    }

    bool firstRecordMatches = (firstPeek.recordCount != 0) && (read.recordCount != 0) &&
                              (read.descriptors[0].lengthOfData == firstPeek.descriptors[0].lengthOfData) &&
                              (memcmp(read.buffer.data() + read.descriptors[0].offset,
                                      firstPeek.buffer.data() + firstPeek.descriptors[0].offset,
                                      firstPeek.descriptors[0].lengthOfData) == 0);
    check(firstRecordMatches, "the first record the read returned is byte identical to the peeked one");

    if (read.readStatus.hasDataToRead) {
        ze_result_t drainResult = ZE_RESULT_SUCCESS;
        uint32_t drained = drainInfoLogRecords(zesInfoLogInstanceReadWithMetadataExt, hInstance,
                                               "zesInfoLogInstanceReadWithMetadataExt",
                                               read.recordCount + 1u, drainResult);
        std::cout << drained << " further record(s) were read to drain the instance" << std::endl;
        check(drainResult == ZE_RESULT_SUCCESS, "the reads which drained the remaining records succeeded");
    }

    result = queryInfoLogRecords(zesInfoLogInstanceReadWithMetadataExt, hInstance, pendingSize, pendingCount);
    check(result == ZE_RESULT_SUCCESS && pendingCount == 0, "the instance is drained after the read, nothing is pending");

    std::cout << std::endl;
    check.printSummary();

    deleteInfoLogDecoder();
    VALIDATECALL(zesInfoLogInstanceDeleteExt(hInstance));
    std::cout << "Deleted collection instance '" << instanceName << "'" << std::endl;
}

void testSysmanInfoLogInstanceOnEvent(zes_driver_handle_t driver, std::vector<ze_device_handle_t> &devices,
                                      const std::string &instanceName, uint32_t *pBufferSize,
                                      uint64_t timeout, bool usePeek) {
    const std::string operation = usePeek ? "peek" : "read";
    std::cout << std::endl
              << " ----  Info Log instance " << operation << " on CPER event tests ---- " << std::endl;

    if (geteuid() != 0) {
        std::cout << "Not running as Root. Skipping the info log instance " << operation << " test." << std::endl;
        return;
    }

    zes_info_log_handle_t hInfoLog = getCperInfoLogHandle(driver);
    if (hInfoLog == nullptr) {
        return;
    }

    zes_info_log_ext_properties_t properties = {ZES_STRUCTURE_TYPE_INFO_LOG_EXT_PROPERTIES};
    VALIDATECALL(zesInfoLogGetPropertiesExt(hInfoLog, &properties));
    if (usePeek && !properties.isPeekDataSupported) {
        std::cout << "Peek is not supported. Skipping the test." << std::endl;
        return;
    }
    if (!instanceName.empty() && !properties.isNamedInstanceSupported) {
        std::cout << "Named collection instances are not supported. Skipping the test." << std::endl;
        return;
    }

    zes_info_log_instance_ext_desc_t desc = {ZES_STRUCTURE_TYPE_INFO_LOG_INSTANCE_EXT_DESC};
    desc.pBufferSizeInKb = pBufferSize;
    std::cout << "Collection instance: " << (instanceName.empty() ? "the default buffer" : instanceName) << std::endl;
    if (pBufferSize != nullptr) {
        std::cout << "  requested buffer size: " << *pBufferSize << " KB" << std::endl;
    }

    zes_info_log_instance_handle_t hInstance = nullptr;
    ze_result_t result = zesInfoLogCreateInstanceExt(hInfoLog, instanceName.empty() ? nullptr : instanceName.c_str(),
                                                     &desc, &hInstance);
    if (result != ZE_RESULT_SUCCESS) {
        std::cout << "zesInfoLogCreateInstanceExt() Failed: " << getErrorString(result) << std::endl;
        return;
    }
    createInfoLogDecoder(hInfoLog);

    // The descriptor members are updated in place with the values which were actually applied
    if (pBufferSize != nullptr) {
        std::cout << "  applied buffer size: " << *pBufferSize << " KB" << std::endl;
    }

    VALIDATECALL(zesDriverEventRegisterExt(driver, ZES_EVENT_TYPE_FLAG_INFO_LOG_CPER_DATA_AVAILABLE_EXT));

    const uint32_t deviceCount = static_cast<uint32_t>(devices.size());
    std::vector<zes_event_type_flags_t> events(deviceCount, 0);
    auto pfnCollect = usePeek ? zesInfoLogInstancePeekWithMetadataExt : zesInfoLogInstanceReadWithMetadataExt;
    const std::string collectName = usePeek ? "zesInfoLogInstancePeekWithMetadataExt" : "zesInfoLogInstanceReadWithMetadataExt";

    std::cout << "\nListening for CPER data on " << deviceCount << " device handles with a " << timeout
              << " millisecond timeout. Records can be generated from another shell with"
              << " 'zello_sysman -L --instanceapi' or 'zello_sysman -re'." << std::endl;
    std::cout << "\n** Press any key to exit **\n"
              << std::endl;

    // Clear any pending keypresses
    while (getCh() != -1) {
    }

    InfoLogChecks check;
    uint32_t totalRecordsRead = 0;
    uint32_t lastPeekedRecords = 0;

    bool listening = true;
    while (listening) {
        if (getCh() != -1) {
            std::cout << "\nKey pressed. Exiting..." << std::endl;
            break;
        }

        uint32_t numDeviceEvents = 0;
        zes_event_type_flags_t driverEvents = 0;
        VALIDATECALL(zesDriverEventListenExt(driver, timeout, deviceCount, devices.data(), &numDeviceEvents,
                                             events.data(), &driverEvents));
        if (!(driverEvents & ZES_EVENT_TYPE_FLAG_INFO_LOG_CPER_DATA_AVAILABLE_EXT)) {
            std::cout << "\rWaiting for the CPER data available event... " << std::flush;
            continue;
        }

        std::cout << "\nCPER data available event received" << std::endl;
        InfoLogRecords records;
        result = collectInfoLogRecords(pfnCollect, hInstance, collectName, records);
        if (result != ZE_RESULT_SUCCESS) {
            break;
        }

        check(records.recordCount != 0, "the event was followed by records on the instance");
        if (records.recordCount == 0) {
            continue;
        }

        printInfoLogRecords(records, usePeek ? 1u : totalRecordsRead + 1u);

        if (usePeek) {
            lastPeekedRecords = records.recordCount;

            // The peek left the records in place, so the same totals must still be reported and the
            // event stays asserted. The sleep keeps that from spinning on data nothing consumes.
            uint32_t pendingSize = 0;
            uint32_t pendingCount = 0;
            result = queryInfoLogRecords(pfnCollect, hInstance, pendingSize, pendingCount);
            check(result == ZE_RESULT_SUCCESS && pendingCount == records.recordCount && pendingSize == records.size,
                  "the peeked records are still pending on the instance");
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        } else {
            totalRecordsRead += records.recordCount;

            if (records.readStatus.hasDataToRead) {
                ze_result_t drainResult = ZE_RESULT_SUCCESS;
                uint32_t drained = drainInfoLogRecords(pfnCollect, hInstance, collectName,
                                                       totalRecordsRead + 1u, drainResult);
                totalRecordsRead += drained;
                check(drainResult == ZE_RESULT_SUCCESS, "the reads which drained the remaining records succeeded");
            }

            uint32_t pendingSize = 0;
            uint32_t pendingCount = 0;
            result = queryInfoLogRecords(pfnCollect, hInstance, pendingSize, pendingCount);
            check(result == ZE_RESULT_SUCCESS && pendingCount == 0, "the read consumed the records, nothing is pending");
        }
    }

    if (usePeek) {
        std::cout << "\nRecords pending at the last peek: " << lastPeekedRecords << std::endl;
    } else {
        std::cout << "\nTotal records read: " << totalRecordsRead << std::endl;
    }
    check.printSummary();

    deleteInfoLogDecoder();
    VALIDATECALL(zesDriverEventRegisterExt(driver, 0));
    VALIDATECALL(zesInfoLogInstanceDeleteExt(hInstance));
}

void testSysmanDriverAttachDetachEvents(zes_driver_handle_t driver, std::vector<ze_device_handle_t> &devices, uint64_t timeout) {
    std::cout << std::endl
              << " ----  Driver scoped device attach/detach event tests ---- " << std::endl;

    ze_result_t result = zesDriverEventRegisterExt(driver, ZES_EVENT_TYPE_FLAG_DEVICE_ATTACH | ZES_EVENT_TYPE_FLAG_DEVICE_DETACH);
    if (result == ZE_RESULT_ERROR_UNSUPPORTED_FEATURE) {
        std::cout << "Driver scoped device attach/detach events are not supported. Skipping the test." << std::endl;
        return;
    }
    VALIDATECALL(result);

    const uint32_t deviceCount = static_cast<uint32_t>(devices.size());
    std::vector<zes_event_type_flags_t> events(deviceCount, 0);

    std::cout << "\nListening for driver scoped device attach/detach events with a " << timeout
              << " millisecond timeout." << std::endl;
    std::cout << "\n** Press any key to exit **\n"
              << std::endl;

    // Clear any pending keypresses
    while (getCh() != -1) {
    }

    while (true) {
        if (getCh() != -1) {
            std::cout << "\nKey pressed. Exiting..." << std::endl;
            break;
        }

        uint32_t numDeviceEvents = 0;
        zes_event_type_flags_t driverEvents = 0;
        result = zesDriverEventListenExt(driver, timeout, deviceCount, devices.data(), &numDeviceEvents,
                                         events.data(), &driverEvents);
        if (result != ZE_RESULT_SUCCESS) {
            std::cout << "\nzesDriverEventListenExt() Failed: " << getErrorString(result) << ". Exiting..." << std::endl;
            break;
        }
        if (driverEvents & ZES_EVENT_TYPE_FLAG_DEVICE_DETACH) {
            std::cout << "\nDriver got DEVICE_DETACH event" << std::endl;
        }
        if (driverEvents & ZES_EVENT_TYPE_FLAG_DEVICE_ATTACH) {
            std::cout << "\nDriver got DEVICE_ATTACH event" << std::endl;
        }
        if (!(driverEvents & (ZES_EVENT_TYPE_FLAG_DEVICE_ATTACH | ZES_EVENT_TYPE_FLAG_DEVICE_DETACH))) {
            std::cout << "\rWaiting for device attach/detach events... " << std::flush;
        }
    }

    VALIDATECALL(zesDriverEventRegisterExt(driver, 0));
}

bool checkpFactorArguments(std::vector<ze_device_handle_t> &devices, std::vector<std::string> &buf) {
    uint32_t deviceIndex = static_cast<uint32_t>(std::stoi(buf[1]));
    if (deviceIndex >= devices.size()) {
        return false;
    }
    uint32_t subDeviceCount = 0;
    zes_device_properties_t properties = {};
    VALIDATECALL(zesDeviceGetProperties(devices[deviceIndex], &properties));
    subDeviceCount = properties.numSubdevices;
    uint32_t subDeviceIndex = static_cast<uint32_t>(std::stoi(buf[2]));
    if (subDeviceCount > 0 && subDeviceIndex >= subDeviceCount) {
        return false;
    }
    zes_engine_type_flags_t engineTypeFlag = getEngineFlagType(buf[3]);
    if (engineTypeFlag == ZES_ENGINE_TYPE_FLAG_FORCE_UINT32) {
        return false;
    }
    return true;
}

bool validatePowerLimitArguments(const size_t devCount, std::vector<std::string> &buf) {
    if ((buf.size() != 4) || (buf[0] != "--setlimit")) {
        return false;
    }

    if (!isRegularPowerLimit(buf[1]) && !isGlobalPowerLimit(buf[1])) {
        return false;
    }

    uint32_t devIndex = static_cast<uint32_t>(std::stoi(buf[2]));
    if (devIndex >= devCount) {
        return false;
    }

    return true;
}

bool validatePciDowngradeArguments(const size_t devCount, std::vector<std::string> &buf) {
    if (buf.size() != 3 || buf[0] != "--downgrade") {
        return false;
    }

    uint32_t devIndex = static_cast<uint32_t>(std::stoi(buf[1]));
    if (devIndex >= devCount) {
        return false;
    }

    // Validate that the third argument is either 0 or 1
    if (buf[2] != "0" && buf[2] != "1") {
        return false;
    }

    return true;
}

// Converts the value of a numeric option, which std::stoul would abort the tool over when it is not a
// number or does not fit, so that a bad value is reported like any other bad argument. Only digits are
// accepted, which also rejects a negative value that would otherwise be converted as a huge one.
bool parseUnsignedArgument(const std::string &option, const std::string &value, uint64_t maxValue, uint64_t &parsedValue) {
    if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos) {
        std::cout << "Invalid " << option << " value '" << value << "': must be a number" << std::endl;
        return false;
    }

    try {
        parsedValue = std::stoull(value);
    } catch (const std::out_of_range &) {
        std::cout << "Invalid " << option << " value '" << value << "': must not exceed " << maxValue << std::endl;
        return false;
    }

    if (parsedValue > maxValue) {
        std::cout << "Invalid " << option << " value '" << value << "': must not exceed " << maxValue << std::endl;
        return false;
    }

    return true;
}

bool validateGetenv(const char *name) {
    const char *env = getenv(name);
    if ((nullptr == env) || (0 == strcmp("0", env))) {
        return false;
    }
    return (0 == strcmp("1", env));
}
int enableSysman() {
    int ret = 0;
#if defined(_WIN32)
    ret = _putenv_s("ZES_ENABLE_SYSMAN", "1");
#else  // defined(_WIN32)
    ret = setenv("ZES_ENABLE_SYSMAN", "1", 1);
#endif // defined(_WIN32)
    return ret;
}

int main(int argc, char *argv[]) {

    std::vector<ze_device_handle_t> devices;
    ze_driver_handle_t driver = nullptr;

    if (validateGetenv("ZELLO_SYSMAN_USE_ZESINIT")) {
        if (validateGetenv("ZES_ENABLE_SYSMAN")) {
            std::cout << "ZES_ENABLE_SYSMAN environment variable Set" << std::endl;
        }

        else {
            std::cout << "ZES_ENABLE_SYSMAN environment variable Not Set" << std::endl;
        }
        getSysmanDeviceHandles(driver, devices);
        std::cout << "Sysman Initialization done via zesInit" << std::endl;
    }

    else {
        if (validateGetenv("ZES_ENABLE_SYSMAN")) {
            std::cout << "ZES_ENABLE_SYSMAN environment variable Set" << std::endl;
        }

        else {
            std::cout << "ZES_ENABLE_SYSMAN environment variable Not Set" << std::endl;
            std::cout << "Setting the environment variable ZES_ENABLE_SYSMAN " << std::endl;
            if (enableSysman()) {
                return 0;
            }
            std::cout << "ZES_ENABLE_SYSMAN environment variable Set" << std::endl;
        }
        getDeviceHandles(driver, devices);
        std::cout << "Sysman Initialization done via zeInit" << std::endl;
    }

    bool force = false;
    bool pFactorIsSet = true;
    std::vector<std::string> buf;
    uint32_t deviceIndex = 0;
    int optind = 0;
    char *optarg = nullptr;

    if (isParamEnabled(argc, argv, "-h", "--help", &optind)) {
        usage();
        exit(0);
    }
    if (isParamEnabled(argc, argv, "-p", "--pci", &optind)) {
        deviceIndex = 0;
        optind = optind + 1;
        while (optind < argc) {
            buf.push_back(argv[optind]);
            optind++;
        }

        if (buf.size() != 0) {
            if (validatePciDowngradeArguments(devices.size(), buf) == false) {
                std::cout << "Invalid Arguments passed to set PCI link speed downgrade" << std::endl;
                usage();
                exit(0);
            }
        }
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanPci(device, buf, deviceIndex);
        });
        buf.clear();
    }
    if (isParamEnabled(argc, argv, "-z", "--survive", &optind)) {
        getGlobalOperationsExpFunctionPointers(driver);
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanSurvivability(device);
        });
    }
    if (isParamEnabled(argc, argv, "-P", "--performance", &optind)) {
        deviceIndex = 0;
        optind = optind + 1;
        while (optind < argc) {
            buf.push_back(argv[optind]);
            optind++;
        }
        if (buf.size() != 0 && (buf.size() != 5 || buf[0] != "--setconfig")) {
            usage();
            exit(0);
        }
        if (buf.size() != 0) {
            if (checkpFactorArguments(devices, buf) == false) {
                std::cout << "Invalid arguments passed for setting performance factor" << std::endl;
                usage();
                exit(0);
            }
            pFactorIsSet = false;
        }
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanPerformance(device, buf, deviceIndex, pFactorIsSet);
        });
        if (pFactorIsSet == false) {
            std::cout << "Unable to set the Performance factor" << std::endl;
        }
        buf.clear();
    }
    if (isParamEnabled(argc, argv, "-f", "--frequency", &optind)) {
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanFrequency(device);
        });
    }
    if (isParamEnabled(argc, argv, "-s", "--standby", &optind)) {
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanStandby(device);
        });
    }
    if (isParamEnabled(argc, argv, "-e", "--engine", &optind)) {
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanEngine(device);
        });
    }
    if (isParamEnabled(argc, argv, "--engineactivitycollection", "--engineactivitycollection", &optind)) {
        getEngineActivityCollectionExpFunctionPointers(driver);
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanEngineActivityCollection(device);
        });
    }
    if (isParamEnabled(argc, argv, "-c", "--scheduler", &optind)) {
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanScheduler(device);
        });
    }
    if (isParamEnabled(argc, argv, "-t", "--temperature", &optind)) {
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanTemperature(device);
        });
    }
    if (isParamEnabled(argc, argv, "-C", "--ecc", &optind)) {
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanEcc(device);
        });
    }
    if (isParamEnabled(argc, argv, "-o", "--power", &optind)) {
        deviceIndex = 0;
        optind = optind + 1;
        while (optind < argc) {
            buf.push_back(argv[optind]);
            optind++;
        }

        if (buf.size() != 0) {
            if (validatePowerLimitArguments(devices.size(), buf) == false) {
                std::cout << "Invalid Arguments passed to set power limit" << std::endl;
                usage();
                exit(0);
            }
        }
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanPower(device, buf, deviceIndex);
        });
    }
    if (isParamEnabled(argc, argv, "-g", "--global", &optind)) {
        getGlobalOperationsExpFunctionPointers(driver);
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanGlobalOperations(device);
        });
    }
    if (isParamEnabled(argc, argv, "-m", "--memory", &optind)) {
        constexpr uint32_t defaultMemoryBandwidthIterations = 5;
        constexpr uint32_t defaultMemoryBandwidthIntervalMs = 500;
        uint32_t bandwidthIterations = defaultMemoryBandwidthIterations;
        uint32_t bandwidthIntervalMs = defaultMemoryBandwidthIntervalMs;

        optind = optind + 1;
        while (optind < argc) {
            std::string memoryOption = argv[optind];
            if (memoryOption != "--iterations" && memoryOption != "--interval") {
                break;
            }
            if (optind + 1 >= argc) {
                std::cout << "Missing value for " << memoryOption << " option" << std::endl;
                usage();
                exit(0);
            }
            const std::string optionArgument = argv[optind + 1];
            uint64_t optionValue = 0;
            // The maximum is the range of the value being filled in below, not a policy limit: without it
            // "4294967296" would truncate to 0 on the cast below and slip past the check that follows
            if (!parseUnsignedArgument(memoryOption, optionArgument, std::numeric_limits<uint32_t>::max(), optionValue)) {
                usage();
                exit(0);
            }
            if (optionValue == 0) {
                std::cout << "Invalid " << memoryOption << " value '" << optionArgument << "': must be greater than 0" << std::endl;
                usage();
                exit(0);
            }
            if (memoryOption == "--iterations") {
                bandwidthIterations = static_cast<uint32_t>(optionValue);
            } else {
                bandwidthIntervalMs = static_cast<uint32_t>(optionValue);
            }
            optind = optind + 2;
        }

        getMemoryBandwidthSampleExpFunctionPointers(driver);
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanMemory(device, bandwidthIterations, bandwidthIntervalMs);
        });
    }
    if (isParamEnabled(argc, argv, "-R", "--ras", &optind)) {
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanRas(device);
        });
    }
    if (isParamEnabled(argc, argv, "-re", "--rasexp", &optind)) {
        bool rasDoSet = false;
        uint64_t rasSetThreshold = 0;
        optind = optind + 1;
        while (optind < argc) {
            buf.push_back(argv[optind]);
            optind++;
        }
        if (buf.size() != 0) {
            if (buf.size() != 2 || buf[0] != "--set-threshold") {
                std::cout << "Invalid Arguments passed to set RAS threshold" << std::endl;
                usage();
                exit(0);
            }
            try {
                rasSetThreshold = std::stoull(buf[1]);
                rasDoSet = true;
            } catch (...) {
                std::cout << "Invalid threshold value: " << buf[1] << std::endl;
                usage();
                exit(0);
            }
        }
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanRasExp(device, rasDoSet, rasSetThreshold);
        });
        buf.clear();
    }
    if (isParamEnabled(argc, argv, "-rq", "--rascperonquery", &optind)) {
        getRasCperOnQueryExpFunctionPointers(driver);
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanRasCperOnQuery(device);
        });
    }
    if (isParamEnabled(argc, argv, "-i", "--firmware", &optind)) {
        optind = optind + 1;
        if (optind < argc) {
            optarg = argv[optind];
        }
        std::string filePathFirmware;
        if (optarg != nullptr) {
            filePathFirmware = optarg;
        }
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanFirmware(device, filePathFirmware);
        });
    }
    if (isParamEnabled(argc, argv, "-r", "--reset", &optind)) {
        optind = optind + 1;
        if (optind < argc) {
            optarg = argv[optind];
        }
        if (!strcmp(optarg, "force")) {
            force = true;
        } else if (!strcmp(optarg, "noforce")) {
            force = false;
        } else {
            usage();
            exit(0);
        }
        optind++;
        if (optind < argc) {
            deviceIndex = static_cast<uint32_t>(std::stoi(argv[optind]));
            if (deviceIndex >= devices.size()) {
                std::cout << "Invalid deviceId specified for device reset" << std::endl;
                usage();
                exit(0);
            }
            testSysmanReset(devices[deviceIndex], force);
        } else {
            std::for_each(devices.begin(), devices.end(), [&](auto device) {
                testSysmanReset(device, force);
            });
        }
    }
    if (isParamEnabled(argc, argv, "-E", "--event", &optind)) {
        getGlobalOperationsExpFunctionPointers(driver);
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            VALIDATECALL(zesDeviceEventRegister(device,
                                                ZES_EVENT_TYPE_FLAG_DEVICE_RESET_REQUIRED | ZES_EVENT_TYPE_FLAG_DEVICE_DETACH |
                                                    ZES_EVENT_TYPE_FLAG_DEVICE_ATTACH | ZES_EVENT_TYPE_FLAG_RAS_CORRECTABLE_ERRORS |
                                                    ZES_EVENT_TYPE_FLAG_RAS_UNCORRECTABLE_ERRORS | ZES_EVENT_TYPE_FLAG_FABRIC_PORT_HEALTH | ZES_EVENT_TYPE_FLAG_MEM_HEALTH | ZES_EVENT_TYPE_FLAG_SURVIVABILITY_MODE_DETECTED |
                                                    ZES_INTEL_EVENT_TYPE_EXP_FLAG_DEVICE_POWER_OFF_PENDING));
        });
        testSysmanListenEventsEx(driver, devices,
                                 ZES_EVENT_TYPE_FLAG_DEVICE_RESET_REQUIRED | ZES_EVENT_TYPE_FLAG_DEVICE_DETACH |
                                     ZES_EVENT_TYPE_FLAG_DEVICE_ATTACH | ZES_EVENT_TYPE_FLAG_RAS_CORRECTABLE_ERRORS |
                                     ZES_EVENT_TYPE_FLAG_RAS_UNCORRECTABLE_ERRORS | ZES_EVENT_TYPE_FLAG_FABRIC_PORT_HEALTH | ZES_EVENT_TYPE_FLAG_SURVIVABILITY_MODE_DETECTED |
                                     ZES_INTEL_EVENT_TYPE_EXP_FLAG_DEVICE_POWER_OFF_PENDING);
    }
    if (isParamEnabled(argc, argv, "-F", "--fabricport", &optind)) {
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanFabricPort(device);
        });
    }
    if (isParamEnabled(argc, argv, "-d", "--diagnostics", &optind)) {
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanDiagnostics(device);
        });
    }
    if (isParamEnabled(argc, argv, "-a", "--fan", &optind)) {
        std::string fanSetMode;
        optind = optind + 1;
        while (optind < argc) {
            buf.push_back(argv[optind]);
            optind++;
        }
        if (buf.size() != 0) {
            if (buf.size() != 2 || buf[0] != "--setmode") {
                std::cout << "Invalid arguments passed for fan setmode" << std::endl;
                usage();
                exit(0);
            }
            const std::string &modeStr = buf[1];
            if (modeStr != "default" && modeStr != "fixed" && modeStr != "table") {
                std::cout << "Invalid --setmode value '" << modeStr << "': must be default, fixed, or table" << std::endl;
                usage();
                exit(0);
            }
            fanSetMode = modeStr;
        }
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanFan(device, fanSetMode);
        });
        buf.clear();
    }

    if (isParamEnabled(argc, argv, "-v", "--vftelemetry", &optind)) {
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanVfTelemetry(device);
        });
    }

    if (isParamEnabled(argc, argv, "-H", "--health", &optind)) {
        bool healthDoSet = false;
        zes_device_health_status_ext_t healthSetStatus = ZES_DEVICE_HEALTH_STATUS_EXT_OK;
        optind = optind + 1;
        while (optind < argc) {
            buf.push_back(argv[optind]);
            optind++;
        }
        if (buf.size() != 0) {
            if (buf.size() != 2 || buf[0] != "--set-health") {
                std::cout << "Invalid Arguments passed to set device health status" << std::endl;
                usage();
                exit(0);
            }
            const std::string &statusStr = buf[1];
            if (statusStr == "ok") {
                healthSetStatus = ZES_DEVICE_HEALTH_STATUS_EXT_OK;
            } else if (statusStr == "warning") {
                healthSetStatus = ZES_DEVICE_HEALTH_STATUS_EXT_WARNING;
            } else if (statusStr == "critical") {
                healthSetStatus = ZES_DEVICE_HEALTH_STATUS_EXT_CRITICAL;
            } else if (statusStr == "failed") {
                healthSetStatus = ZES_DEVICE_HEALTH_STATUS_EXT_FAILED;
            } else {
                std::cout << "Invalid health status value: " << statusStr << std::endl;
                usage();
                exit(0);
            }
            healthDoSet = true;
        }
        std::for_each(devices.begin(), devices.end(), [&](auto device) {
            testSysmanDeviceHealth(device, healthSetStatus, healthDoSet);
        });
        buf.clear();
    }

    if (isParamEnabled(argc, argv, "-x", "--rescan", &optind)) {
        getDriverRescanExpFunctionPointers(driver);
        testSysmanDriverRescan(driver, devices);
    }

    if (isParamEnabled(argc, argv, "-DE", "--driverevent", &optind)) {
        uint64_t driverEventTimeout = 1000u;

        optind = optind + 1;
        while (optind < argc) {
            buf.push_back(argv[optind]);
            optind++;
        }

        for (size_t i = 0; i < buf.size(); i++) {
            if (buf[i] == "--timeout") {
                if (i + 1 >= buf.size()) {
                    std::cout << "Missing value for --timeout option" << std::endl;
                    usage();
                    exit(0);
                }
                if (!parseUnsignedArgument("--timeout", buf[i + 1], std::numeric_limits<uint64_t>::max(), driverEventTimeout)) {
                    usage();
                    exit(0);
                }
                i++; // skip the value
            } else {
                std::cout << "Unknown option '" << buf[i] << "' for --driverevent" << std::endl;
                usage();
                exit(0);
            }
        }

        testSysmanDriverAttachDetachEvents(driver, devices, driverEventTimeout);
        buf.clear();
    }
    if (isParamEnabled(argc, argv, "-D", "--driverproperties", &optind)) {
        testSysmanDriverProperties(driver);
    }

    if (isParamEnabled(argc, argv, "--pcidevices", "--pcidevices", &optind)) {
        testSysmanDriverPciDeviceProperties(driver);
    }

    if (isParamEnabled(argc, argv, "-L", "--infolog", &optind)) {
        bool infoLogDoInstanceApi = false;
        bool infoLogDoInstancePeek = false;
        bool infoLogDoInstanceRead = false;
        uint64_t infoLogEventTimeout = 1000u;
        uint32_t infoLogBufferSize = 0;
        bool infoLogHasBufferSize = false;
        std::string infoLogInstanceName;

        optind = optind + 1;
        while (optind < argc) {
            buf.push_back(argv[optind]);
            optind++;
        }

        // Parse arguments
        for (size_t i = 0; i < buf.size(); i++) {
            if (buf[i] == "--instanceapi") {
                infoLogDoInstanceApi = true;
            } else if (buf[i] == "--instancepeek") {
                infoLogDoInstancePeek = true;
            } else if (buf[i] == "--instanceread") {
                infoLogDoInstanceRead = true;
            } else if (buf[i] == "--buffersize") {
                if (i + 1 >= buf.size()) {
                    std::cout << "Missing value for --buffersize option" << std::endl;
                    usage();
                    exit(0);
                }
                uint64_t parsedBufferSize = 0;
                if (!parseUnsignedArgument("--buffersize", buf[i + 1], std::numeric_limits<uint32_t>::max(), parsedBufferSize)) {
                    usage();
                    exit(0);
                }
                if (parsedBufferSize == 0) {
                    std::cout << "Invalid --buffersize value '" << buf[i + 1] << "': must be greater than 0" << std::endl;
                    usage();
                    exit(0);
                }
                infoLogBufferSize = static_cast<uint32_t>(parsedBufferSize);
                infoLogHasBufferSize = true;
                i++; // skip the value
            } else if (buf[i] == "--timeout") {
                if (i + 1 >= buf.size()) {
                    std::cout << "Missing value for --timeout option" << std::endl;
                    usage();
                    exit(0);
                }
                if (!parseUnsignedArgument("--timeout", buf[i + 1], std::numeric_limits<uint64_t>::max(), infoLogEventTimeout)) {
                    usage();
                    exit(0);
                }
                i++; // skip the value
            } else if (buf[i] == "--instance") {
                if (i + 1 >= buf.size()) {
                    std::cout << "Missing instance name for --instance option" << std::endl;
                    usage();
                    exit(0);
                }
                infoLogInstanceName = buf[i + 1];
                i++; // skip the instance name
            } else {
                std::cout << "Unknown --infolog argument: " << buf[i] << std::endl;
                usage();
                exit(0);
            }
        }

        if (infoLogDoInstanceApi) {
            testSysmanInfoLogInstanceReadPeek(driver, devices);
        } else if (infoLogDoInstancePeek || infoLogDoInstanceRead) {
            testSysmanInfoLogInstanceOnEvent(driver, devices, infoLogInstanceName,
                                             infoLogHasBufferSize ? &infoLogBufferSize : nullptr,
                                             infoLogEventTimeout, infoLogDoInstancePeek);
        } else {
            testSysmanInfoLogProperties(driver);
        }

        buf.clear();
    }

    return 0;
}
