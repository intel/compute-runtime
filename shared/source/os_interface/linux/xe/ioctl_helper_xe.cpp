/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/linux/xe/ioctl_helper_xe.h"

#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/client_context/gmm_client_context.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/basic_math.h"
#include "shared/source/helpers/common_types.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/options.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/helpers/string.h"
#include "shared/source/helpers/topology.h"
#include "shared/source/memory_manager/definitions/storage_info.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/os_interface/linux/drm_allocation.h"
#include "shared/source/os_interface/linux/drm_buffer_object.h"
#include "shared/source/os_interface/linux/drm_memory_manager.h"
#include "shared/source/os_interface/linux/drm_neo.h"
#include "shared/source/os_interface/linux/engine_info.h"
#include "shared/source/os_interface/linux/memory_info.h"
#include "shared/source/os_interface/linux/os_context_linux.h"
#include "shared/source/os_interface/linux/sys_calls.h"
#include "shared/source/os_interface/linux/xe/eudebug/eudebug_interface.h"
#include "shared/source/os_interface/linux/xe/xe_log_helper.h"
#include "shared/source/os_interface/linux/xe/xedrm.h"
#include "shared/source/os_interface/os_time.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/directory.h"
#include "shared/source/utilities/logger.h"

#include <algorithm>
#include <cerrno>
#include <iostream>
#include <limits>
#include <sstream>
#include <sys/mman.h>

#define STRINGIFY_ME(X) return #X
#define RETURN_ME(X) return X

namespace NEO {

const char *IoctlHelperXe::xeGetClassName(int className) const {
    switch (className) {
    case DRM_XE_ENGINE_CLASS_RENDER:
        return "rcs";
    case DRM_XE_ENGINE_CLASS_COPY:
        return "bcs";
    case DRM_XE_ENGINE_CLASS_VIDEO_DECODE:
        return "vcs";
    case DRM_XE_ENGINE_CLASS_VIDEO_ENHANCE:
        return "vecs";
    case DRM_XE_ENGINE_CLASS_COMPUTE:
        return "ccs";
    }
    return "Unknown class name";
}

const char *IoctlHelperXe::xeGetBindOperationName(int bindOperation) {
    switch (bindOperation) {
    case DRM_XE_VM_BIND_OP_MAP:
        return "MAP";
    case DRM_XE_VM_BIND_OP_UNMAP:
        return "UNMAP";
    case DRM_XE_VM_BIND_OP_MAP_USERPTR:
        return "MAP_USERPTR";
    case DRM_XE_VM_BIND_OP_UNMAP_ALL:
        return "UNMAP ALL";
    case DRM_XE_VM_BIND_OP_PREFETCH:
        return "PREFETCH";
    }
    return "Unknown operation";
}

const char *IoctlHelperXe::xeGetAdviseOperationName(int adviseOperation) {
    switch (adviseOperation) {
    case DRM_XE_MEM_RANGE_ATTR_PREFERRED_LOC:
        return "PREFERRED_LOC";
    case DRM_XE_MEM_RANGE_ATTR_ATOMIC:
        return "ATOMIC";
    case DRM_XE_MEM_RANGE_ATTR_PAT:
        return "PAT";
    }
    return "Unknown operation";
}

std::string IoctlHelperXe::xeGetBindFlagNames(int bindFlags) {
    if (bindFlags == 0) {
        return "";
    }

    std::string flags;
    if (bindFlags & DRM_XE_VM_BIND_FLAG_READONLY) {
        bindFlags &= ~DRM_XE_VM_BIND_FLAG_READONLY;
        flags += "READONLY ";
    }
    if (bindFlags & DRM_XE_VM_BIND_FLAG_IMMEDIATE) {
        bindFlags &= ~DRM_XE_VM_BIND_FLAG_IMMEDIATE;
        flags += "IMMEDIATE ";
    }
    if (bindFlags & DRM_XE_VM_BIND_FLAG_NULL) {
        bindFlags &= ~DRM_XE_VM_BIND_FLAG_NULL;
        flags += "NULL ";
    }
    if (bindFlags & DRM_XE_VM_BIND_FLAG_DUMPABLE) {
        bindFlags &= ~DRM_XE_VM_BIND_FLAG_DUMPABLE;
        flags += "DUMPABLE ";
    }
    if (bindFlags & DRM_XE_VM_BIND_FLAG_CPU_ADDR_MIRROR) {
        bindFlags &= ~DRM_XE_VM_BIND_FLAG_CPU_ADDR_MIRROR;
        flags += "CPU_ADDR_MIRROR ";
    }
    if (bindFlags & DRM_XE_VM_BIND_FLAG_MADVISE_AUTORESET) {
        bindFlags &= ~DRM_XE_VM_BIND_FLAG_MADVISE_AUTORESET;
        flags += "MADVISE_AUTORESET ";
    }
    if (bindFlags & DRM_XE_VM_BIND_FLAG_DECOMPRESS) {
        bindFlags &= ~DRM_XE_VM_BIND_FLAG_DECOMPRESS;
        flags += "DECOMPRESS ";
    }

    if (bindFlags != 0) {
        flags += "Unknown flag ";
    }

    // Remove the trailing space
    if (!flags.empty() && flags.back() == ' ') {
        flags.pop_back();
    }

    return flags;
}

const char *IoctlHelperXe::xeGetengineClassName(uint32_t engineClass) {
    switch (engineClass) {
    case DRM_XE_ENGINE_CLASS_RENDER:
        return "DRM_XE_ENGINE_CLASS_RENDER";
    case DRM_XE_ENGINE_CLASS_COPY:
        return "DRM_XE_ENGINE_CLASS_COPY";
    case DRM_XE_ENGINE_CLASS_VIDEO_DECODE:
        return "DRM_XE_ENGINE_CLASS_VIDEO_DECODE";
    case DRM_XE_ENGINE_CLASS_VIDEO_ENHANCE:
        return "DRM_XE_ENGINE_CLASS_VIDEO_ENHANCE";
    case DRM_XE_ENGINE_CLASS_COMPUTE:
        return "DRM_XE_ENGINE_CLASS_COMPUTE";
    default:
        return "Unknown engine class";
    }
}

IoctlHelperXe::IoctlHelperXe(Drm &drmArg) : IoctlHelper(drmArg) {
    XELOG("IoctlHelperXe::IoctlHelperXe\n", "");
}

bool IoctlHelperXe::queryDeviceIdAndRevision(Drm &drm) {
    auto fileDescriptor = drm.getFileDescriptor();

    drm_xe_device_query queryConfig = {};
    queryConfig.query = DRM_XE_DEVICE_QUERY_CONFIG;

    int ret = SysCalls::ioctl(fileDescriptor, DRM_IOCTL_XE_DEVICE_QUERY, &queryConfig);
    if (ret || queryConfig.size == 0) {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s", "FATAL: Cannot query size for device config!\n");
        return false;
    }

    auto data = std::vector<uint64_t>(Math::divideAndRoundUp(sizeof(drm_xe_query_config) + sizeof(uint64_t) * queryConfig.size, sizeof(uint64_t)), 0);
    struct drm_xe_query_config *config = reinterpret_cast<struct drm_xe_query_config *>(data.data());
    queryConfig.data = castToUint64(config);

    ret = SysCalls::ioctl(fileDescriptor, DRM_IOCTL_XE_DEVICE_QUERY, &queryConfig);

    if (ret) {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s", "FATAL: Cannot query device ID and revision!\n");
        return false;
    }

    auto hwInfo = drm.getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->platform.usDeviceID = config->info[DRM_XE_QUERY_CONFIG_REV_AND_DEVICE_ID] & 0xffff;
    hwInfo->platform.usRevId = static_cast<int>((config->info[DRM_XE_QUERY_CONFIG_REV_AND_DEVICE_ID] >> 16) & 0xff);

    if ((debugManager.flags.EnableRecoverablePageFaults.get() != 0) && (debugManager.flags.EnableSharedSystemUsmSupport.get() != 0) && (config->info[DRM_XE_QUERY_CONFIG_FLAGS] & DRM_XE_QUERY_CONFIG_FLAG_HAS_CPU_ADDR_MIRROR)) {
        drm.setSharedSystemAllocEnable(true);
    } else {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s", "Shared System USM NOT allowed: KMD does not support\n");
    }
    return true;
}

uint32_t IoctlHelperXe::getGtIdFromTileId(uint32_t tileId, uint16_t engineClass) const {

    if (engineClass == DRM_XE_ENGINE_CLASS_VIDEO_DECODE || engineClass == DRM_XE_ENGINE_CLASS_VIDEO_ENHANCE) {
        return static_cast<uint32_t>(tileIdToMediaGtId[tileId]);
    }
    return static_cast<uint32_t>(tileIdToGtId[tileId]);
}

bool IoctlHelperXe::initialize() {
    XELOG("IoctlHelperXe::initialize\n", "");

    euDebugInterface = EuDebugInterface::create(drm.getSysFsPciPath());

    drm_xe_device_query queryConfig = {};
    queryConfig.query = DRM_XE_DEVICE_QUERY_CONFIG;

    auto retVal = IoctlHelper::ioctl(DrmIoctl::query, &queryConfig);
    if (retVal != 0 || queryConfig.size == 0) {
        return false;
    }
    auto data = std::vector<uint64_t>(Math::divideAndRoundUp(sizeof(drm_xe_query_config) + sizeof(uint64_t) * queryConfig.size, sizeof(uint64_t)), 0);
    struct drm_xe_query_config *config = reinterpret_cast<struct drm_xe_query_config *>(data.data());
    queryConfig.data = castToUint64(config);
    IoctlHelper::ioctl(DrmIoctl::query, &queryConfig);
    XELOG("DRM_XE_QUERY_CONFIG_REV_AND_DEVICE_ID\t%#llx\n",
          config->info[DRM_XE_QUERY_CONFIG_REV_AND_DEVICE_ID]);
    XELOG("  REV_ID\t\t\t\t%#llx\n",
          (config->info[DRM_XE_QUERY_CONFIG_REV_AND_DEVICE_ID] >> 16) & 0xff);
    XELOG("  DEVICE_ID\t\t\t\t%#llx\n",
          config->info[DRM_XE_QUERY_CONFIG_REV_AND_DEVICE_ID] & 0xffff);
    XELOG("DRM_XE_QUERY_CONFIG_FLAGS\t\t\t%#llx\n",
          config->info[DRM_XE_QUERY_CONFIG_FLAGS]);
    XELOG("  DRM_XE_QUERY_CONFIG_FLAG_HAS_VRAM\t%s\n",
          config->info[DRM_XE_QUERY_CONFIG_FLAGS] &
                  DRM_XE_QUERY_CONFIG_FLAG_HAS_VRAM
              ? "ON"
              : "OFF");
    XELOG("DRM_XE_QUERY_CONFIG_MIN_ALIGNMENT\t\t%#llx\n",
          config->info[DRM_XE_QUERY_CONFIG_MIN_ALIGNMENT]);
    XELOG("DRM_XE_QUERY_CONFIG_VA_BITS\t\t%#llx\n",
          config->info[DRM_XE_QUERY_CONFIG_VA_BITS]);

    XELOG("DRM_XE_QUERY_CONFIG_MAX_EXEC_QUEUE_PRIORITY\t\t%#llx\n",
          config->info[DRM_XE_QUERY_CONFIG_MAX_EXEC_QUEUE_PRIORITY]);
    XELOG("  DRM_XE_QUERY_CONFIG_FLAG_HAS_LOW_LATENCY\t%s\n",
          config->info[DRM_XE_QUERY_CONFIG_FLAGS] &
                  DRM_XE_QUERY_CONFIG_FLAG_HAS_LOW_LATENCY
              ? "ON"
              : "OFF");

    maxExecQueuePriority = config->info[DRM_XE_QUERY_CONFIG_MAX_EXEC_QUEUE_PRIORITY] & 0xffff;
    isLowLatencyHintAvailable = config->info[DRM_XE_QUERY_CONFIG_FLAGS] & DRM_XE_QUERY_CONFIG_FLAG_HAS_LOW_LATENCY;
    noCompressionHintAvailable = config->info[DRM_XE_QUERY_CONFIG_FLAGS] & DRM_XE_QUERY_CONFIG_FLAG_HAS_NO_COMPRESSION_HINT;
    if (debugManager.flags.ForceLowLatencyHint.get() != -1) {
        isLowLatencyHintAvailable = !!debugManager.flags.ForceLowLatencyHint.get();
    }
    XELOG("  NO_COMPRESSION GEM create hint capability\t%s\n", noCompressionHintAvailable ? "ON" : "OFF");

    memset(&queryConfig, 0, sizeof(queryConfig));
    queryConfig.query = DRM_XE_DEVICE_QUERY_HWCONFIG;
    IoctlHelper::ioctl(DrmIoctl::query, &queryConfig);
    auto newSize = queryConfig.size / sizeof(uint32_t);
    hwconfig.resize(newSize);
    queryConfig.data = castToUint64(hwconfig.data());
    IoctlHelper::ioctl(DrmIoctl::query, &queryConfig);

    auto hwInfo = this->drm.getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->capabilityTable.gpuAddressSpace = (1ull << config->info[DRM_XE_QUERY_CONFIG_VA_BITS]) - 1;

    queryGtListData = queryData<uint64_t>(DRM_XE_DEVICE_QUERY_GT_LIST);

    if (queryGtListData.empty()) {
        return false;
    }
    xeGtListData = reinterpret_cast<drm_xe_query_gt_list *>(queryGtListData.data());

    auto assignValue = [](auto &container, uint16_t id, uint16_t value) {
        if (container.size() < id + 1u) {
            container.resize(id + 1, invalidIndex);
        }
        container[id] = value;
    };

    for (auto i = 0u; i < xeGtListData->num_gt; i++) {
        const auto &gt = xeGtListData->gt_list[i];
        if (gt.type == DRM_XE_QUERY_GT_TYPE_MAIN) {
            gtIdToTileId[gt.gt_id] = gt.tile_id;
            assignValue(tileIdToGtId, gt.tile_id, gt.gt_id);
        } else if (isMediaGt(gt.type)) {
            mediaGtIdToTileId[gt.gt_id] = gt.tile_id;
            assignValue(tileIdToMediaGtId, gt.tile_id, gt.gt_id);
        }
    }

    return true;
}

bool IoctlHelperXe::isMediaGt(uint16_t gtType) const {
    return (gtType == DRM_XE_QUERY_GT_TYPE_MEDIA);
}

IoctlHelperXe::~IoctlHelperXe() {
    XELOG("IoctlHelperXe::~IoctlHelperXe\n", "");
}

bool IoctlHelperXe::isSetPairAvailable() {
    return false;
}

bool IoctlHelperXe::isChunkingAvailable() {
    return false;
}

bool IoctlHelperXe::isVmBindAvailable() {
    return true;
}

bool IoctlHelperXe::isVmBindDecompressAvailable(uint32_t vmId) {
    std::call_once(checkVmBindDecompressOnce, [this, vmId]() {
        constexpr uint32_t probeMemoryBanks = 1u;
        auto gemRet = createGem(MemoryConstants::pageSize, probeMemoryBanks, std::nullopt);

        if (gemRet != 0) {
            auto &rootDeviceEnvironment = drm.getRootDeviceEnvironment();
            auto gmmHelper = rootDeviceEnvironment.getGmmHelper();

            StorageInfo probeStorageInfo{};
            probeStorageInfo.memoryBanks = probeMemoryBanks;
            probeStorageInfo.systemMemoryPlacement = !rootDeviceEnvironment.getHelper<GfxCoreHelper>().getEnableLocalMemory(*rootDeviceEnvironment.getHardwareInfo());
            constexpr size_t probeAlignment = 0u;
            Gmm probeGmm(gmmHelper, nullptr, MemoryConstants::pageSize, probeAlignment, GmmResourceUsageType::oclBuffer, probeStorageInfo, GmmRequirements{});

            uint64_t probeAddr = MemoryConstants::pageSize;

            VmBindParams probeVmBind{};
            probeVmBind.vmId = static_cast<uint32_t>(vmId);
            probeVmBind.handle = gemRet;
            probeVmBind.flags = DRM_XE_VM_BIND_FLAG_IMMEDIATE | DRM_XE_VM_BIND_FLAG_DECOMPRESS;
            probeVmBind.length = MemoryConstants::pageSize;
            probeVmBind.start = gmmHelper->canonize(probeAddr);
            probeVmBind.offset = 0u;
            probeVmBind.sharedSystemUsmEnabled = false;
            probeVmBind.sharedSystemUsmBind = false;
            probeVmBind.extensions = 0u;
            probeVmBind.patIndex = static_cast<uint16_t>(drm.getDecompressPatIndex(probeGmm));

            auto pagingFenceAddr = getPagingFenceAddress(0, nullptr);
            VmBindExtUserFenceT probeUserFence{};
            fillVmBindExtUserFence(probeUserFence, castToUint64(pagingFenceAddr), drm.getNextFenceVal(0), probeVmBind.extensions);
            setVmBindUserFence(probeVmBind, probeUserFence);

            auto probeRet = vmBind(probeVmBind);

            if (probeRet == 0) {
                VmBindParams probeUnbind{};
                probeUnbind.vmId = vmId;
                probeUnbind.start = gmmHelper->canonize(probeAddr);
                probeUnbind.length = MemoryConstants::pageSize;
                probeUnbind.sharedSystemUsmEnabled = false;
                probeUnbind.extensions = 0u;
                probeUnbind.patIndex = probeVmBind.patIndex;

                VmBindExtUserFenceT unbindUserFence{};
                fillVmBindExtUserFence(unbindUserFence, castToUint64(getPagingFenceAddress(0, nullptr)), drm.getNextFenceVal(0), probeUnbind.extensions);
                setVmBindUserFence(probeUnbind, unbindUserFence);
                vmUnbind(probeUnbind);

                vmBindDecompressAvailable = true;
            }

            GemClose gemClose{};
            gemClose.handle = gemRet;
            ioctl(DrmIoctl::gemClose, &gemClose);
        }
    });
    return vmBindDecompressAvailable;
}

bool IoctlHelperXe::setDomainCpu(uint32_t handle, bool writeEnable) {
    return false;
}

template <typename DataType>
std::vector<DataType> IoctlHelperXe::queryData(uint32_t queryId) {
    struct drm_xe_device_query deviceQuery = {};
    deviceQuery.query = queryId;

    IoctlHelper::ioctl(DrmIoctl::query, &deviceQuery);

    std::vector<DataType> retVal(Math::divideAndRoundUp(deviceQuery.size, sizeof(DataType)));

    deviceQuery.data = castToUint64(retVal.data());
    IoctlHelper::ioctl(DrmIoctl::query, &deviceQuery);

    return retVal;
}
template std::vector<uint8_t> IoctlHelperXe::queryData(uint32_t queryId);
template std::vector<uint64_t> IoctlHelperXe::queryData(uint32_t queryId);

std::unique_ptr<EngineInfo> IoctlHelperXe::createEngineInfo(bool isSysmanEnabled) {
    auto enginesData = queryData<uint64_t>(DRM_XE_DEVICE_QUERY_ENGINES);

    if (enginesData.empty()) {
        return {};
    }

    auto queryEngines = reinterpret_cast<struct drm_xe_query_engines *>(enginesData.data());

    const auto numberHwEngines = queryEngines->num_engines;

    XELOG("numberHwEngines=%d\n", numberHwEngines);

    StackVec<std::vector<EngineCapabilities>, 2> enginesPerTile{};
    std::bitset<8> multiTileMask{};

    auto hwInfo = drm.getRootDeviceEnvironment().getMutableHardwareInfo();
    auto defaultEngineClass = getDefaultEngineClass(hwInfo->capabilityTable.defaultEngineType);

    for (auto i = 0u; i < numberHwEngines; i++) {
        const auto &engine = queryEngines->engines[i].instance;

        uint16_t tile = 0;
        const bool videoEngine = (engine.engine_class == getDrmParamValue(DrmParam::engineClassVideo) || engine.engine_class == getDrmParamValue(DrmParam::engineClassVideoEnhance));

        if (gtIdToTileId.contains(engine.gt_id)) {
            tile = static_cast<uint16_t>(gtIdToTileId.at(engine.gt_id));
        } else if (mediaGtIdToTileId.contains(engine.gt_id) && videoEngine) {
            tile = static_cast<uint16_t>(mediaGtIdToTileId.at(engine.gt_id));
        } else {
            continue;
        }

        multiTileMask.set(tile);
        EngineClassInstance engineClassInstance{};
        engineClassInstance.engineClass = engine.engine_class;
        engineClassInstance.engineInstance = engine.engine_instance;
        XELOG("\tclass: %s, instance: %d, gt_id: %d, tile: %d\n", xeGetClassName(engineClassInstance.engineClass), engineClassInstance.engineInstance, engine.gt_id, tile);

        const bool isBaseEngineClass = engineClassInstance.engineClass == getDrmParamValue(DrmParam::engineClassCompute) ||
                                       engineClassInstance.engineClass == getDrmParamValue(DrmParam::engineClassRender) ||
                                       engineClassInstance.engineClass == getDrmParamValue(DrmParam::engineClassCopy);

        const bool isSysmanEngineClass = isSysmanEnabled && videoEngine;

        if (isBaseEngineClass || isSysmanEngineClass) {
            if (enginesPerTile.size() <= tile) {
                enginesPerTile.resize(tile + 1);
            }
            enginesPerTile[tile].push_back({engineClassInstance, {}});
            if (!defaultEngine && engineClassInstance.engineClass == defaultEngineClass) {
                defaultEngine = std::make_unique<drm_xe_engine_class_instance>();
                *defaultEngine = engine;
            }
        }
    }
    UNRECOVERABLE_IF(!defaultEngine);
    if (hwInfo->featureTable.flags.ftrMultiTileArch) {
        auto &multiTileArchInfo = hwInfo->gtSystemInfo.MultiTileArchInfo;
        multiTileArchInfo.IsValid = true;
        multiTileArchInfo.TileCount = multiTileMask.count();
        multiTileArchInfo.TileMask = static_cast<uint8_t>(multiTileMask.to_ulong());
    }

    return std::make_unique<EngineInfo>(&drm, enginesPerTile);
}

inline MemoryRegion createMemoryRegionFromXeMemRegion(const drm_xe_mem_region &xeMemRegion, std::bitset<4> tilesMask) {
    return {
        .region{
            .memoryClass = xeMemRegion.mem_class,
            .memoryInstance = xeMemRegion.instance},
        .probedSize = xeMemRegion.total_size,
        .unallocatedSize = xeMemRegion.total_size - xeMemRegion.used,
        .cpuVisibleSize = xeMemRegion.cpu_visible_size,
        .cpuVisibleUsed = xeMemRegion.cpu_visible_used,
        .tilesMask = tilesMask,
    };
}

std::bitset<IoctlHelperXe::maxSupportedTilesNumber> IoctlHelperXe::getLocalMemRegionTilesMask(uint32_t regionInstance, uint32_t regionArrayIdx, bool populateUsage, size_t &usageCursor) {
    std::bitset<maxSupportedTilesNumber> tilesMask{};
    if (populateUsage) {
        UNRECOVERABLE_IF(regionInstance >= 64u);
        for (auto g = 0u; g < xeGtListData->num_gt; g++) {
            const auto &gtEntry = xeGtListData->gt_list[g];
            if (gtEntry.type == DRM_XE_QUERY_GT_TYPE_MAIN &&
                (gtEntry.near_mem_regions & (1ull << regionInstance))) {
                UNRECOVERABLE_IF(gtEntry.tile_id >= maxSupportedTilesNumber);
                tilesMask.set(gtEntry.tile_id);
            }
        }
        if (tilesMask.any()) {
            localMemRegionsUsage.push_back({regionArrayIdx, tilesMask});
        }
    } else if (usageCursor < localMemRegionsUsage.size() &&
               localMemRegionsUsage[usageCursor].regionArrayIdx == regionArrayIdx) {
        tilesMask = localMemRegionsUsage[usageCursor].tilesMask;
        ++usageCursor;
    }
    return tilesMask;
}

std::unique_ptr<MemoryInfo> IoctlHelperXe::createMemoryInfo() {
    auto memUsageData = queryData<uint64_t>(DRM_XE_DEVICE_QUERY_MEM_REGIONS);

    if (memUsageData.empty()) {
        return {};
    }

    MemoryInfo::RegionContainer regionsContainer{};
    const bool populateUsage = localMemRegionsUsage.empty();
    size_t usageCursor = 0;

    auto xeMemRegionsData = reinterpret_cast<drm_xe_query_mem_regions *>(memUsageData.data());
    for (auto i = 0u; i < xeMemRegionsData->num_mem_regions; i++) {
        auto &xeMemRegion{xeMemRegionsData->mem_regions[i]};

        if (xeMemRegion.mem_class == DRM_XE_MEM_REGION_CLASS_SYSMEM) {
            // Make sure sysmem is always put at the first position
            regionsContainer.insert(regionsContainer.begin(), createMemoryRegionFromXeMemRegion(xeMemRegion, 0u));
            continue;
        }

        const auto tilesMask = getLocalMemRegionTilesMask(xeMemRegion.instance, i, populateUsage, usageCursor);
        if (tilesMask.any()) {
            regionsContainer.push_back(createMemoryRegionFromXeMemRegion(xeMemRegion, tilesMask));
        }
    }

    if (regionsContainer.empty()) {
        return {};
    }

    return std::make_unique<MemoryInfo>(regionsContainer, drm);
}

size_t IoctlHelperXe::getLocalMemoryRegionsSize(const MemoryInfo *memoryInfo, uint32_t subDevicesCount, uint32_t tileMask) const {
    size_t size = 0;
    for (const auto &memoryRegion : memoryInfo->getLocalMemoryRegions()) {
        if ((memoryRegion.tilesMask & std::bitset<4>{tileMask}).any()) {
            size += memoryRegion.probedSize;
        }
    }
    return size;
}

bool IoctlHelperXe::hasEnoughDeviceMemory(size_t size, uint32_t memoryBanks) {
    if (localMemRegionsUsage.empty()) {
        return true;
    }

    auto memUsageData = queryData<uint64_t>(DRM_XE_DEVICE_QUERY_MEM_REGIONS);
    if (memUsageData.empty()) {
        return true;
    }

    auto *regionsData = reinterpret_cast<drm_xe_query_mem_regions *>(memUsageData.data());
    const std::bitset<maxSupportedTilesNumber> banks{memoryBanks};
    for (const auto &usage : localMemRegionsUsage) {
        if ((usage.tilesMask & banks).none() ||
            usage.regionArrayIdx >= regionsData->num_mem_regions) {
            continue;
        }
        const auto &region = regionsData->mem_regions[usage.regionArrayIdx];
        const auto available = (region.used <= region.total_size) ? (region.total_size - region.used) : 0u;
        if (available < size) {
            return false;
        }
    }

    return true;
}

uint32_t IoctlHelperXe::queryHwIpVersion(PRODUCT_FAMILY productFamily) {
    auto gtListData = queryData<uint64_t>(DRM_XE_DEVICE_QUERY_GT_LIST);
    if (gtListData.empty()) {
        return 0;
    }

    auto xeGtListData = reinterpret_cast<drm_xe_query_gt_list *>(gtListData.data());
    for (auto i = 0u; i < xeGtListData->num_gt; i++) {
        auto &gtEntry = xeGtListData->gt_list[i];

        if (gtEntry.type == DRM_XE_QUERY_GT_TYPE_MEDIA || gtEntry.ip_ver_major == 0u) {
            continue;
        }

        HardwareIpVersion ipVersion{};
        ipVersion.architecture = gtEntry.ip_ver_major;
        ipVersion.release = gtEntry.ip_ver_minor;
        ipVersion.revision = gtEntry.ip_ver_rev;
        return ipVersion.value;
    }
    return 0;
}

bool IoctlHelperXe::setGpuCpuTimes(TimeStampData *pGpuCpuTime, OSTime *osTime) {
    if (pGpuCpuTime == nullptr || osTime == nullptr) {
        return false;
    }

    drm_xe_device_query deviceQuery = {};
    deviceQuery.query = DRM_XE_DEVICE_QUERY_ENGINE_CYCLES;

    auto ret = IoctlHelper::ioctl(DrmIoctl::query, &deviceQuery);

    if (ret != 0) {
        XELOG(" -> IoctlHelperXe::%s s=0x%lx r=%d\n", NEO_FUNCTION_NAME, deviceQuery.size, ret);
        return false;
    }

    std::vector<uint8_t> retVal(deviceQuery.size);
    deviceQuery.data = castToUint64(retVal.data());

    drm_xe_query_engine_cycles *queryEngineCycles = reinterpret_cast<drm_xe_query_engine_cycles *>(retVal.data());
    queryEngineCycles->clockid = CLOCK_MONOTONIC_RAW;
    queryEngineCycles->eci = *this->defaultEngine;

    ret = IoctlHelper::ioctl(DrmIoctl::query, &deviceQuery);

    auto nValidBits = queryEngineCycles->width;
    auto gpuTimestampValidBits = maxNBitValue(nValidBits);
    auto gpuCycles = queryEngineCycles->engine_cycles & gpuTimestampValidBits;

    XELOG(" -> IoctlHelperXe::%s [%d,%d] clockId=0x%x s=0x%lx nValidBits=0x%x gpuCycles=0x%x cpuTimeInNS=0x%x r=%d\n", NEO_FUNCTION_NAME,
          queryEngineCycles->eci.engine_class, queryEngineCycles->eci.engine_instance,
          queryEngineCycles->clockid, deviceQuery.size, nValidBits, gpuCycles, queryEngineCycles->cpu_timestamp, ret);

    pGpuCpuTime->gpuTimeStamp = gpuCycles;
    pGpuCpuTime->cpuTimeinNS = queryEngineCycles->cpu_timestamp;

    return ret == 0;
}

bool IoctlHelperXe::getTopologyDataAndMap(HardwareInfo &hwInfo, DrmQueryTopologyData &topologyData, TopologyMap &topologyMap) {
    const auto queryGtTopology = queryData<uint8_t>(DRM_XE_DEVICE_QUERY_GT_TOPOLOGY);

    const auto numTiles = tileIdToGtId.size();
    std::vector<TopologyBitmap> topologyBitmap(numTiles);

    auto topologySize = queryGtTopology.size();
    auto dataPtr = queryGtTopology.data();

    while (topologySize >= sizeof(drm_xe_query_topology_mask)) {
        const drm_xe_query_topology_mask *topo = reinterpret_cast<const drm_xe_query_topology_mask *>(dataPtr);
        UNRECOVERABLE_IF(topo == nullptr);

        const auto gtId = topo->gt_id;
        const auto tileId = gtIdToTileId.contains(gtId) ? gtIdToTileId.at(gtId) : invalidIndex;

        if (tileId != invalidIndex) {
            const auto bytes = std::span<const uint8_t>(topo->mask, topo->num_bytes);

            switch (topo->type) {
            case DRM_XE_TOPO_DSS_GEOMETRY:
                topologyBitmap[tileId].dssGeometry = bytes;
                break;
            case DRM_XE_TOPO_DSS_COMPUTE:
                topologyBitmap[tileId].dssCompute = bytes;
                break;
            case DRM_XE_TOPO_L3_BANK:
                topologyBitmap[tileId].l3Banks = bytes;
                break;
            case DRM_XE_TOPO_EU_PER_DSS:
            case DRM_XE_TOPO_SIMD16_EU_PER_DSS:
                topologyBitmap[tileId].eu = bytes;
                break;
            default:
                XELOG("Unhandle GT Topo type: %d\n", topo->type);
            }
        }

        const auto itemSize = sizeof(drm_xe_query_topology_mask) + topo->num_bytes;
        topologySize -= itemSize;
        dataPtr = ptrOffset(dataPtr, itemSize);
    }

    const TopologyLimits topologyLimits{
        .maxRegions = static_cast<int>(hwInfo.featureTable.regionCount),
        .maxSlices = static_cast<int>(hwInfo.gtSystemInfo.MaxSlicesSupported),
        .maxSubSlicesPerSlice = static_cast<int>(hwInfo.gtSystemInfo.MaxSubSlicesSupported / hwInfo.gtSystemInfo.MaxSlicesSupported),
        .maxEusPerSubSlice = static_cast<int>(hwInfo.gtSystemInfo.MaxEuPerSubSlice),
    };

    const auto topologyInfo = getTopologyInfoMultiTile(hwInfo, topologyBitmap, topologyLimits, topologyMap, drm.getRootDeviceEnvironment().getProductHelper().scanFullTopologyBitmap());

    topologyData.regionCount = topologyInfo.regionCount;
    topologyData.sliceCount = topologyInfo.sliceCount;
    topologyData.subSliceCount = topologyInfo.subSliceCount;
    topologyData.numL3Banks = topologyInfo.l3BankCount;
    topologyData.euCount = topologyInfo.euCount;
    topologyData.maxSlices = topologyLimits.maxSlices;
    topologyData.maxSubSlicesPerSlice = topologyLimits.maxSubSlicesPerSlice;
    topologyData.maxEusPerSubSlice = topologyLimits.maxEusPerSubSlice;

    return topologyInfo.subSliceCount != 0;
}

void IoctlHelperXe::updateBindInfo(uint64_t userPtr) {
    std::unique_lock<std::mutex> lock(xeLock);
    BindInfo b = {userPtr, 0};
    bindInfo.push_back(b);
}

uint16_t IoctlHelperXe::getDefaultEngineClass(const aub_stream::EngineType &defaultEngineType) {
    if (defaultEngineType == aub_stream::EngineType::ENGINE_CCS) {
        return DRM_XE_ENGINE_CLASS_COMPUTE;
    } else if (defaultEngineType == aub_stream::EngineType::ENGINE_RCS) {
        return DRM_XE_ENGINE_CLASS_RENDER;
    } else {
        /* So far defaultEngineType is either ENGINE_RCS or ENGINE_CCS */
        UNRECOVERABLE_IF(true);
        return 0;
    }
}

/**
 * @brief returns caching policy for new allocation.
 * For system memory caching policy is write-back, otherwise it's write-combined.
 *
 * @param[in] allocationInSystemMemory flag that indicates if allocation will be allocated in system memory
 *
 * @return returns caching policy defined as DRM_XE_GEM_CPU_CACHING_WC or DRM_XE_GEM_CPU_CACHING_WB
 */
uint16_t IoctlHelperXe::getCpuCachingMode(std::optional<bool> isCoherent, bool allocationInSystemMemory) const {
    uint16_t cpuCachingMode = DRM_XE_GEM_CPU_CACHING_WC;
    if (allocationInSystemMemory) {
        if ((isCoherent.value_or(true) == true)) {
            cpuCachingMode = DRM_XE_GEM_CPU_CACHING_WB;
        }
    }

    if (debugManager.flags.OverrideCpuCaching.get() != -1) {
        cpuCachingMode = debugManager.flags.OverrideCpuCaching.get();
    }

    return cpuCachingMode;
}

int IoctlHelperXe::createGemExt(const MemRegionsVec &memClassInstances, size_t allocSize, uint32_t &handle, uint64_t patIndex, std::optional<uint32_t> vmId, int32_t pairHandle, bool isChunked, uint32_t numOfChunks, std::optional<uint32_t> memPolicyMode, std::optional<std::vector<unsigned long>> memPolicyNodemask, std::optional<bool> isCoherent, GemCreateExtHint hint, std::optional<bool> deferBacking) {
    struct drm_xe_gem_create create = {};
    uint32_t regionsSize = static_cast<uint32_t>(memClassInstances.size());

    if (!regionsSize) {
        XELOG("memClassInstances empty !\n", "");
        return -1;
    }

    create.size = allocSize;
    MemoryClassInstance mem = memClassInstances[regionsSize - 1];
    std::bitset<32> memoryInstances{};
    bool isSysMemOnly = true;
    for (const auto &memoryClassInstance : memClassInstances) {
        memoryInstances.set(memoryClassInstance.memoryInstance);
        if (memoryClassInstance.memoryClass != drm_xe_memory_class::DRM_XE_MEM_REGION_CLASS_SYSMEM) {
            isSysMemOnly = false;
        }
    }
    create.placement = static_cast<uint32_t>(memoryInstances.to_ulong());
    create.cpu_caching = this->getCpuCachingMode(isCoherent, isSysMemOnly);

    if (deferBacking.has_value() ? *deferBacking : this->isDeferBackingEnabledForAllocation(allocSize, AllocationType::unknown)) {
        create.flags |= DRM_XE_GEM_CREATE_FLAG_DEFER_BACKING;
    }
    // On small-BAR devices a VRAM BO that the CPU maps (SIP kernel, host-pointer buffer copies) must live in the
    // CPU-visible window, otherwise the first CPU access raises SIGBUS. The flag is a no-op on full-BAR devices.
    // Limited to small BOs so large allocations do not exhaust the visible window.
    constexpr size_t maxVisibleVramBoSize = 16 * MemoryConstants::megaByte;
    if (!isSysMemOnly && create.size <= maxVisibleVramBoSize) {
        create.flags |= DRM_XE_GEM_CREATE_FLAG_NEEDS_VISIBLE_VRAM;
    }
    if (hint == GemCreateExtHint::noCompression) {
        create.flags |= DRM_XE_GEM_CREATE_FLAG_NO_COMPRESSION;
    }

    PRINT_STRING(debugManager.flags.PrintBOCreateDestroyResult.get(), stdout, "Performing DRM_IOCTL_XE_GEM_CREATE with {vmid=0x%x size=0x%lx flags=0x%x placement=0x%x caching=%hu }",
                 create.vm_id, create.size, create.flags, create.placement, create.cpu_caching);

    auto ret = IoctlHelper::ioctl(DrmIoctl::gemCreate, &create);
    handle = create.handle;

    PRINT_STRING(debugManager.flags.PrintBOCreateDestroyResult.get(), stdout, "DRM_IOCTL_XE_GEM_CREATE has returned: %d BO-%u with size: %lu\n", ret, handle, create.size);
    XELOG(" -> IoctlHelperXe::%s [%d,%d] vmid=0x%x s=0x%lx f=0x%x p=0x%x h=0x%x c=%hu r=%d\n", NEO_FUNCTION_NAME,
          mem.memoryClass, mem.memoryInstance,
          create.vm_id, create.size, create.flags, create.placement, handle, create.cpu_caching, ret);
    return ret;
}

uint32_t IoctlHelperXe::createGem(uint64_t size, uint32_t memoryBanks, std::optional<bool> isCoherent) {
    struct drm_xe_gem_create create = {};
    create.size = size;
    auto pHwInfo = drm.getRootDeviceEnvironment().getHardwareInfo();
    auto memoryInfo = drm.getMemoryInfo();
    std::bitset<32> memoryInstances{};
    auto banks = std::bitset<4>(memoryBanks);
    size_t currentBank = 0;
    size_t i = 0;
    bool isSysMemOnly = true;
    while (i < banks.count()) {
        if (banks.test(currentBank)) {
            auto regionClassAndInstance = memoryInfo->getMemoryRegionClassAndInstance(1u << currentBank, *pHwInfo);
            memoryInstances.set(regionClassAndInstance.memoryInstance);
            if (regionClassAndInstance.memoryClass != drm_xe_memory_class::DRM_XE_MEM_REGION_CLASS_SYSMEM) {
                isSysMemOnly = false;
            }
            i++;
        }
        currentBank++;
    }
    if (memoryBanks == 0) {
        auto regionClassAndInstance = memoryInfo->getMemoryRegionClassAndInstance(memoryBanks, *pHwInfo);
        memoryInstances.set(regionClassAndInstance.memoryInstance);
    }
    create.placement = static_cast<uint32_t>(memoryInstances.to_ulong());
    create.cpu_caching = this->getCpuCachingMode(isCoherent, isSysMemOnly);

    if (this->isDeferBackingEnabledForAllocation(size, AllocationType::unknown)) {
        create.flags |= DRM_XE_GEM_CREATE_FLAG_DEFER_BACKING;
    }
    // Small-BAR devices: CPU-mapped VRAM BOs must be in the visible window (see createGemExt above).
    if (!isSysMemOnly && create.size <= 16 * MemoryConstants::megaByte) {
        create.flags |= DRM_XE_GEM_CREATE_FLAG_NEEDS_VISIBLE_VRAM;
    }

    PRINT_STRING(debugManager.flags.PrintBOCreateDestroyResult.get(), stdout, "Performing DRM_IOCTL_XE_GEM_CREATE with {vmid=0x%x size=0x%lx flags=0x%x placement=0x%x caching=%hu }",
                 create.vm_id, create.size, create.flags, create.placement, create.cpu_caching);

    [[maybe_unused]] auto ret = ioctl(DrmIoctl::gemCreate, &create);

    PRINT_STRING(debugManager.flags.PrintBOCreateDestroyResult.get(), stdout, "DRM_IOCTL_XE_GEM_CREATE has returned: %d BO-%u with size: %lu\n", ret, create.handle, create.size);

    XELOG(" -> IoctlHelperXe::%s vmid=0x%x s=0x%lx f=0x%x p=0x%x h=0x%x c=%hu r=%d\n", NEO_FUNCTION_NAME,
          create.vm_id, create.size, create.flags, create.placement, create.handle, create.cpu_caching, ret);
    DEBUG_BREAK_IF(ret != 0);
    return create.handle;
}

CacheRegion IoctlHelperXe::closAlloc(CacheLevel cacheLevel) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return CacheRegion::none;
}

uint16_t IoctlHelperXe::closAllocWays(CacheRegion closIndex, uint16_t cacheLevel, uint16_t numWays) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return 0;
}

CacheRegion IoctlHelperXe::closFree(CacheRegion closIndex) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return CacheRegion::none;
}

void IoctlHelperXe::setupXeWaitUserFenceStruct(void *arg, uint32_t ctxId, uint16_t op, uint64_t addr, uint64_t value, int64_t timeout) {
    auto waitUserFence = reinterpret_cast<drm_xe_wait_user_fence *>(arg);
    waitUserFence->addr = addr;
    waitUserFence->op = op;
    waitUserFence->value = value;
    waitUserFence->mask = std::numeric_limits<uint64_t>::max();
    waitUserFence->timeout = timeout;
    waitUserFence->exec_queue_id = ctxId;
}

int IoctlHelperXe::xeWaitUserFence(uint32_t ctxId, uint16_t op, uint64_t addr, uint64_t value, int64_t timeout, bool userInterrupt, uint32_t externalInterruptId, GraphicsAllocation *allocForInterruptWait) {
    UNRECOVERABLE_IF(addr == 0x0)
    drm_xe_wait_user_fence waitUserFence = {};

    setupXeWaitUserFenceStruct(&waitUserFence, ctxId, op, addr, value, timeout);

    auto retVal = IoctlHelper::ioctl(DrmIoctl::gemWaitUserFence, &waitUserFence);
    XELOG(" -> IoctlHelperXe::%s a=0x%llx v=0x%llx T=0x%llx F=0x%x ctx=0x%x retVal=0x%x\n", NEO_FUNCTION_NAME,
          addr, value, timeout, waitUserFence.flags, ctxId, retVal);
    return retVal;
}

int IoctlHelperXe::waitUserFence(uint32_t ctxId, uint64_t address,
                                 uint64_t value, uint32_t dataWidth, int64_t timeout, uint16_t flags,
                                 bool userInterrupt, uint32_t externalInterruptId, GraphicsAllocation *allocForInterruptWait) {
    XELOG(" -> IoctlHelperXe::%s a=0x%llx v=0x%llx w=0x%x T=0x%llx F=0x%x ctx=0x%x\n", NEO_FUNCTION_NAME, address, value, dataWidth, timeout, flags, ctxId);
    UNRECOVERABLE_IF(dataWidth != static_cast<uint32_t>(Drm::ValueWidth::u64));
    if (address) {
        return xeWaitUserFence(ctxId, DRM_XE_UFENCE_WAIT_OP_GTE, address, value, timeout, userInterrupt, externalInterruptId, allocForInterruptWait);
    }
    return 0;
}

int IoctlHelperXe::waitUserFence(UserFenceWaitOperation operation, uint32_t ctxId, uint64_t address,
                                 uint64_t value, uint32_t dataWidth, int64_t timeout, uint16_t flags,
                                 bool userInterrupt, uint32_t externalInterruptId, GraphicsAllocation *allocForInterruptWait) {
    XELOG(" -> IoctlHelperXe::%s a=0x%llx v=0x%llx w=0x%x T=0x%llx F=0x%x ctx=0x%x\n", NEO_FUNCTION_NAME, address, value, dataWidth, timeout, flags, ctxId);
    if (!address) {
        return 0;
    }

    uint16_t xeOperation = DRM_XE_UFENCE_WAIT_OP_GTE;
    switch (operation) {
    case UserFenceWaitOperation::notEqual:
        xeOperation = DRM_XE_UFENCE_WAIT_OP_NEQ;
        break;
    case UserFenceWaitOperation::greaterOrEqual:
        xeOperation = DRM_XE_UFENCE_WAIT_OP_GTE;
        break;
    }

    uint64_t mask = std::numeric_limits<uint64_t>::max();
    switch (static_cast<Drm::ValueWidth>(dataWidth)) {
    case Drm::ValueWidth::u32:
        mask = std::numeric_limits<uint32_t>::max();
        break;
    case Drm::ValueWidth::u64:
        mask = std::numeric_limits<uint64_t>::max();
        break;
    default:
        DEBUG_BREAK_IF(true);
        return -1;
    }

    drm_xe_wait_user_fence waitUserFence = {};
    setupXeWaitUserFenceStruct(&waitUserFence, ctxId, xeOperation, address, value, timeout);
    waitUserFence.mask = mask;

    auto retVal = IoctlHelper::ioctl(DrmIoctl::gemWaitUserFence, &waitUserFence);
    XELOG(" -> IoctlHelperXe::%s a=0x%llx v=0x%llx T=0x%llx F=0x%x ctx=0x%x retVal=0x%x\n", NEO_FUNCTION_NAME,
          address, value, timeout, waitUserFence.flags, ctxId, retVal);
    return retVal;
}

uint32_t IoctlHelperXe::getAtomicAdvise(bool /* isNonAtomic */) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return DRM_XE_MEM_RANGE_ATTR_ATOMIC;
}

uint32_t IoctlHelperXe::getAtomicAccess(AtomicAccessMode mode) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);

    uint32_t retVal = 0;
    switch (mode) {
    case AtomicAccessMode::device:
        retVal = static_cast<uint32_t>(this->getDrmParamValue(DrmParam::atomicClassDevice));
        break;
    case AtomicAccessMode::system:
        retVal = static_cast<uint32_t>(this->getDrmParamValue(DrmParam::atomicClassGlobal));
        break;
    case AtomicAccessMode::host:
        retVal = static_cast<uint32_t>(this->getDrmParamValue(DrmParam::atomicClassSystem));
        break;
    case AtomicAccessMode::none:
        retVal = static_cast<uint32_t>(this->getDrmParamValue(DrmParam::atomicClassUndefined));
        break;
    default:
        XELOG(" Invalid advise mode %s\n", NEO_FUNCTION_NAME);
        break;
    }

    return retVal;
}

uint64_t IoctlHelperXe::getPreferredLocationArgs(int deviceFd, MemAdvise memAdviseOp, const std::vector<MemoryRegion> &memoryInfo) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    uint64_t param = 0;
    uint64_t regionInstance = 0;

    switch (memAdviseOp) {
    case MemAdvise::clearPreferredLocation:
    case MemAdvise::clearSystemMemoryPreferredLocation: {
        // Assumes that the default location is Device VRAM.
        const auto preferredLocation = static_cast<uint64_t>(getDrmParamValue(DrmParam::memoryAdviseLocationDevice));
        const auto policy = static_cast<uint64_t>(getDrmParamValue(DrmParam::memoryAdviseMigrationPolicyAllPages));
        param = (preferredLocation << 32) | (policy << 16) | regionInstance;
    } break;
    case MemAdvise::setPreferredLocation: {
        const auto preferredLocation = static_cast<uint64_t>(deviceFd);
        const auto policy = static_cast<uint64_t>(getDrmParamValue(DrmParam::memoryAdviseMigrationPolicyAllPages));
        for (auto &region : memoryInfo) {
            if (region.region.memoryClass == getDrmParamValue(DrmParam::memoryClassDevice)) {
                regionInstance = region.region.memoryInstance;
                break;
            }
        }
        param = (preferredLocation << 32) | (policy << 16) | regionInstance;
    } break;
    case MemAdvise::setSystemMemoryPreferredLocation: {
        const auto preferredLocation = static_cast<uint64_t>(getDrmParamValue(DrmParam::memoryAdviseLocationSystem));
        const auto policy = static_cast<uint64_t>(getDrmParamValue(DrmParam::memoryAdviseMigrationPolicySystemPages));
        for (auto &region : memoryInfo) {
            if (region.region.memoryClass == getDrmParamValue(DrmParam::memoryClassSystem)) {
                regionInstance = region.region.memoryInstance;
                break;
            }
        }
        param = (preferredLocation << 32) | (policy << 16) | regionInstance;
    } break;
    default:
        XELOG(" Invalid advise operation %s\n", NEO_FUNCTION_NAME);
        break;
    }
    return param;
}

uint32_t IoctlHelperXe::getPreferredLocationAdvise() {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return DRM_XE_MEM_RANGE_ATTR_PREFERRED_LOC;
}

std::optional<MemoryClassInstance> IoctlHelperXe::getPreferredLocationRegion(PreferredLocation memoryLocation, uint32_t memoryInstance) {
    return std::nullopt;
}

bool IoctlHelperXe::setVmBoAdvise(int32_t handle, uint32_t attribute, void *region) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return true;
}

bool IoctlHelperXe::setVmSharedSystemMemAdvise(uint64_t handle, const size_t size, const uint32_t attribute, const uint64_t param, const StackVec<uint32_t, 2> &vmIds, uint32_t numSubDevices) {
    XELOG(" -> IoctlHelperXe::%s h=0x%x s=0x%lx numSub=%d\n", NEO_FUNCTION_NAME, handle, size, numSubDevices);

    drm_xe_madvise vmAdvise{};
    vmAdvise.start = alignDown(handle, MemoryConstants::pageSize);
    vmAdvise.range = alignSizeWholePage(reinterpret_cast<void *>(handle), size);

    vmAdvise.type = attribute;

    if (vmAdvise.type == this->getPreferredLocationAdvise()) {
        // Set preferred location param.
        uint32_t devmemFd = static_cast<uint32_t>(param >> 32);
        uint16_t migrationPolicy = static_cast<uint16_t>((param >> 16) & 0xFFFF);
        uint16_t regionInstance = static_cast<uint16_t>(param & 0xFFFF);
        vmAdvise.preferred_mem_loc.devmem_fd = devmemFd;
        vmAdvise.preferred_mem_loc.migration_policy = migrationPolicy;
        vmAdvise.preferred_mem_loc.region_instance = regionInstance;
    } else if (vmAdvise.type == this->getAtomicAdvise(false)) {
        // Set atomic access param.
        uint32_t val = static_cast<uint32_t>(param);
        vmAdvise.atomic.val = val;
    } else {
        XELOG(" Invalid advise operation %s\n", NEO_FUNCTION_NAME);
        return false;
    }

    for (uint32_t i = 0; i < numSubDevices; i++) {

        // Call madvise on all VM Ids.
        vmAdvise.vm_id = vmIds[i];
        auto ret = IoctlHelper::ioctl(DrmIoctl::gemVmAdvise, &vmAdvise);

        XELOG(" vm=%d start=0x%lx size=0x%lx param=0x%lx operation=%d(%s) ret=%d\n",
              vmAdvise.vm_id,
              vmAdvise.start,
              vmAdvise.range,
              param,
              vmAdvise.type,
              xeGetAdviseOperationName(vmAdvise.type),
              ret);

        if (ret != 0) {
            XELOG("error: %s ret=%d\n", xeGetAdviseOperationName(vmAdvise.type), ret);
            return false;
        }
    }

    return true;
}

AtomicAccessMode IoctlHelperXe::getVmSharedSystemAtomicAttribute(uint64_t handle, const size_t size, const uint32_t vmId) {

    XELOG(" -> IoctlHelperXe::%s h=0x%x s=0x%lx vmids=%d\n", NEO_FUNCTION_NAME, handle, size, vmId);

    drm_xe_vm_query_mem_range_attr query{};

    query.vm_id = vmId;
    query.start = handle;
    query.range = size;

    // First ioctl call to get num of mem regions and sizeof each attribute
    auto ret = IoctlHelper::ioctl(DrmIoctl::gemVmGetMemRangeAttr, &query);

    XELOG(" vm=%d start=0x%lx size=0x%lx num_mem_ranges=%d sizeof_mem_range_attr=%d ret=%d\n",
          query.vm_id, query.start, query.range, query.num_mem_ranges, query.sizeof_mem_range_attr, ret);

    if (ret != 0) {
        XELOG("error: %s ret=%d\n", "QUERY RANGE ATTR", ret);
        return AtomicAccessMode::invalid;
    }

    if (sizeof(drm_xe_mem_range_attr) != query.sizeof_mem_range_attr) {
        XELOG("Error: sizeof(drm_xe_mem_range_attr) != query.sizeof_mem_range_attr\n");
        return AtomicAccessMode::invalid;
    }

    if (query.num_mem_ranges > 1) {
        XELOG("Error: More than one memory ranges found for vmId %d\n", query.vm_id);
        return AtomicAccessMode::invalid;
    }

    // Allocate buffer for the memory region attributes.
    drm_xe_mem_range_attr attr = {};
    query.vector_of_mem_attr = reinterpret_cast<uintptr_t>(&attr);

    // Second ioctl call to actually fill the memory attributes.
    ret = IoctlHelper::ioctl(DrmIoctl::gemVmGetMemRangeAttr, &query);

    XELOG(" vm=%d start=0x%lx size=0x%lx num_mem_ranges=%d sizeof_mem_range_attr=%d ret=%d\n",
          query.vm_id, query.start, query.range, query.num_mem_ranges, query.sizeof_mem_range_attr, ret);

    uint32_t val = attr.atomic.val;
    XELOG("Found atomic attribute: val=0x%x\n", val);

    int atomicValue = static_cast<int>(val);
    if (atomicValue == this->getDrmParamValue(DrmParam::atomicClassDevice)) {
        return AtomicAccessMode::device;
    } else if (atomicValue == this->getDrmParamValue(DrmParam::atomicClassGlobal)) {
        return AtomicAccessMode::system;
    } else if (atomicValue == this->getDrmParamValue(DrmParam::atomicClassSystem)) {
        return AtomicAccessMode::host;
    } else if (atomicValue == this->getDrmParamValue(DrmParam::atomicClassUndefined)) {
        return AtomicAccessMode::none;
    } else {
        XELOG("Unknown atomic access mode: 0x%x\n", val);
    }
    return AtomicAccessMode::invalid;
}

bool IoctlHelperXe::setVmBoAdviseForChunking(int32_t handle, uint64_t start, uint64_t length, uint32_t attribute, void *region) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return true;
}

bool IoctlHelperXe::setVmPrefetch(uint64_t start, uint64_t length, uint32_t region, uint32_t vmId) {
    XELOG(" -> IoctlHelperXe::%s s=0x%llx l=0x%llx align_s=0x%llx align_l=0x%llx vmid=0x%x\n", NEO_FUNCTION_NAME, start, length, alignDown(start, MemoryConstants::pageSize), alignSizeWholePage(reinterpret_cast<void *>(start), length), vmId);
    drm_xe_vm_bind bind = {};
    bind.vm_id = vmId;
    bind.num_binds = 1;

    bind.bind.range = alignSizeWholePage(reinterpret_cast<void *>(start), length);
    bind.bind.addr = alignDown(start, MemoryConstants::pageSize);
    bind.bind.op = DRM_XE_VM_BIND_OP_PREFETCH;

    auto pHwInfo = this->drm.getRootDeviceEnvironment().getHardwareInfo();
    constexpr uint32_t subDeviceMaskSize = DeviceBitfield().size();
    constexpr uint32_t subDeviceMaskMax = (1u << subDeviceMaskSize) - 1u;
    uint32_t subDeviceId = region & subDeviceMaskMax;
    DeviceBitfield subDeviceMask = (1u << subDeviceId);
    MemoryClassInstance regionInstanceClass = this->drm.getMemoryInfo()->getMemoryRegionClassAndInstance(subDeviceMask, *pHwInfo);
    bind.bind.prefetch_mem_region_instance = regionInstanceClass.memoryInstance;

    int ret = IoctlHelper::ioctl(DrmIoctl::gemVmBind, &bind);

    XELOG(" vm=%d addr=0x%lx range=0x%lx region=0x%x operation=%d(%s) ret=%d\n",
          bind.vm_id,
          bind.bind.addr,
          bind.bind.range,
          bind.bind.prefetch_mem_region_instance,
          bind.bind.op,
          xeGetBindOperationName(bind.bind.op),
          ret);

    if (ret != 0) {
        XELOG("error: %s ret=%d\n", xeGetBindOperationName(bind.bind.op), ret);
        return false;
    }

    return true;
}

bool IoctlHelperXe::setVmSharedSystemMemPrefetch(uint64_t start, uint64_t length, uint32_t region, uint32_t vmId) {
    XELOG(" -> IoctlHelperXe::%s s=0x%llx l=0x%llx align_s=0x%llx align_l=0x%llx vmid=0x%x\n", NEO_FUNCTION_NAME, start, length, alignDown(start, MemoryConstants::pageSize), alignSizeWholePage(reinterpret_cast<void *>(start), length), vmId);
    drm_xe_vm_bind bind = {};
    bind.vm_id = vmId;
    bind.num_binds = 1;

    bind.bind.range = alignSizeWholePage(reinterpret_cast<void *>(start), length);
    bind.bind.addr = alignDown(start, MemoryConstants::pageSize);
    bind.bind.op = DRM_XE_VM_BIND_OP_PREFETCH;

    auto pHwInfo = this->drm.getRootDeviceEnvironment().getHardwareInfo();
    if (debugManager.flags.OverrideMadviseSharedSystemPrefetchRegion.get() != -1) {
        constexpr uint32_t subDeviceMaskSize = DeviceBitfield().size();
        constexpr uint32_t subDeviceMaskMax = (1u << subDeviceMaskSize) - 1u;
        uint32_t subDeviceId = region & subDeviceMaskMax;
        DeviceBitfield subDeviceMask = (debugManager.flags.OverrideMadviseSharedSystemPrefetchRegion.get() << subDeviceId);
        MemoryClassInstance regionInstanceClass = this->drm.getMemoryInfo()->getMemoryRegionClassAndInstance(subDeviceMask, *pHwInfo);
        bind.bind.prefetch_mem_region_instance = regionInstanceClass.memoryInstance;
    } else {
        bind.bind.prefetch_mem_region_instance = DRM_XE_CONSULT_MEM_ADVISE_PREF_LOC;
    }

    int ret = IoctlHelper::ioctl(DrmIoctl::gemVmBind, &bind);

    XELOG(" vm=%d addr=0x%lx range=0x%lx region=0x%x operation=%d(%s) ret=%d\n",
          bind.vm_id,
          bind.bind.addr,
          bind.bind.range,
          bind.bind.prefetch_mem_region_instance,
          bind.bind.op,
          xeGetBindOperationName(bind.bind.op),
          ret);

    if (ret != 0) {
        XELOG("error: %s ret=%d\n", xeGetBindOperationName(bind.bind.op), ret);
        return false;
    }

    return true;
}

uint32_t IoctlHelperXe::getDirectSubmissionFlag() {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return 0;
}

uint16_t IoctlHelperXe::getWaitUserFenceSoftFlag() {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return 0;
};

void IoctlHelperXe::fillExecObject(ExecObject &execObject, uint32_t handle, uint64_t gpuAddress, uint32_t drmContextId, bool bindInfo, bool isMarkedForCapture) {

    auto execObjectXe = reinterpret_cast<ExecObjectXe *>(execObject.data);
    execObjectXe->gpuAddress = gpuAddress;
    execObjectXe->handle = handle;
}

void IoctlHelperXe::logExecObject(const ExecObject &execObject, std::stringstream &logger, size_t size) {
    auto execObjectXe = reinterpret_cast<const ExecObjectXe *>(execObject.data);
    logger << "ExecBufferXe = { handle: BO-" << execObjectXe->handle
           << ", address range: 0x" << reinterpret_cast<void *>(execObjectXe->gpuAddress) << " }\n";
}

void IoctlHelperXe::fillExecBuffer(ExecBuffer &execBuffer, uintptr_t buffersPtr, uint32_t bufferCount, uint32_t startOffset, uint32_t size, uint64_t flags, uint32_t drmContextId) {
    auto execBufferXe = reinterpret_cast<ExecBufferXe *>(execBuffer.data);
    execBufferXe->execObject = reinterpret_cast<ExecObjectXe *>(buffersPtr);
    execBufferXe->startOffset = startOffset;
    execBufferXe->drmContextId = drmContextId;
}

void IoctlHelperXe::logExecBuffer(const ExecBuffer &execBuffer, std::stringstream &logger) {
    auto execBufferXe = reinterpret_cast<const ExecBufferXe *>(execBuffer.data);
    logger << "ExecBufferXe { "
           << "exec object: " + std::to_string(reinterpret_cast<uintptr_t>(execBufferXe->execObject))
           << ", start offset: " + std::to_string(execBufferXe->startOffset)
           << ", drm context id: " + std::to_string(execBufferXe->drmContextId)
           << " }\n";
}

int IoctlHelperXe::execBuffer(ExecBuffer *execBuffer, uint64_t completionGpuAddress, TaskCountType counterValue) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    int ret = 0;
    if (execBuffer) {
        auto execBufferXe = reinterpret_cast<ExecBufferXe *>(execBuffer->data);
        if (execBufferXe) {
            auto execObject = execBufferXe->execObject;
            uint32_t engine = execBufferXe->drmContextId;

            XELOG("EXEC ofs=%d ctx=0x%x ptr=0x%p\n",
                  execBufferXe->startOffset, execBufferXe->drmContextId, execBufferXe->execObject);

            XELOG(" -> IoctlHelperXe::%s CA=0x%llx v=0x%x ctx=0x%x\n", NEO_FUNCTION_NAME,
                  completionGpuAddress, counterValue, engine);

            struct drm_xe_sync sync[1] = {};
            sync[0].type = DRM_XE_SYNC_TYPE_USER_FENCE;
            sync[0].flags = DRM_XE_SYNC_FLAG_SIGNAL;
            sync[0].addr = completionGpuAddress;
            sync[0].timeline_value = counterValue;
            struct drm_xe_exec exec = {};

            exec.exec_queue_id = engine;
            exec.num_syncs = 1;
            exec.syncs = reinterpret_cast<uintptr_t>(&sync);
            exec.address = execObject->gpuAddress + execBufferXe->startOffset;
            exec.num_batch_buffer = 1;

            ret = IoctlHelper::ioctl(DrmIoctl::gemExecbuffer2, &exec);
            XELOG("r=0x%x batch=0x%lx\n", ret, exec.address);

            if (debugManager.flags.PrintCompletionFenceUsage.get()) {
                std::cout << "Completion fence submitted."
                          << " GPU address: " << std::hex << completionGpuAddress << std::dec
                          << ", value: " << counterValue << std::endl;
            }
        }
    }
    return ret;
}

bool IoctlHelperXe::completionFenceExtensionSupported(const bool isVmBindAvailable) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return isVmBindAvailable;
}

uint64_t IoctlHelperXe::getFlagsForVmBind(bool bindCapture, bool bindImmediate, bool bindMakeResident, bool bindLock, bool readOnlyResource, bool resolveResource) {
    uint64_t flags = 0;
    XELOG(" -> IoctlHelperXe::%s %d %d %d %d %d %d\n", NEO_FUNCTION_NAME, bindCapture, bindImmediate, bindMakeResident, bindLock, readOnlyResource, resolveResource);
    if (bindCapture) {
        flags |= DRM_XE_VM_BIND_FLAG_DUMPABLE;
    }
    if (bindImmediate || bindMakeResident) {
        flags |= DRM_XE_VM_BIND_FLAG_IMMEDIATE;
    }

    if (readOnlyResource) {
        flags |= DRM_XE_VM_BIND_FLAG_READONLY;
    }

    if (resolveResource) {
        flags |= DRM_XE_VM_BIND_FLAG_DECOMPRESS;
    }
    return flags;
}

bool IoctlHelperXe::isPageFaultSupported() {
    auto checkVmCreateFlagsSupport = [&](uint32_t flags) -> bool {
        struct drm_xe_vm_create vmCreate = {};
        vmCreate.flags = flags;

        auto ret = IoctlHelper::ioctl(DrmIoctl::gemVmCreate, &vmCreate);
        if (ret == 0) {
            struct drm_xe_vm_destroy vmDestroy = {};
            vmDestroy.vm_id = vmCreate.vm_id;
            ret = IoctlHelper::ioctl(DrmIoctl::gemVmDestroy, &vmDestroy);
            DEBUG_BREAK_IF(ret != 0);
            return true;
        }
        return false;
    };
    bool pageFaultSupport = checkVmCreateFlagsSupport(DRM_XE_VM_CREATE_FLAG_LR_MODE | DRM_XE_VM_CREATE_FLAG_FAULT_MODE);

    XELOG(" -> IoctlHelperXe::%s %d\n", NEO_FUNCTION_NAME, pageFaultSupport);

    return pageFaultSupport;
}

uint32_t IoctlHelperXe::getEuStallFdParameter() {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return 0u;
}

std::unique_ptr<uint8_t[]> IoctlHelperXe::createVmControlExtRegion(const std::optional<MemoryClassInstance> &regionInstanceClass) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return {};
}

void IoctlHelperXe::checkNoVmOvercommitFlag() {
    if ((!debugManager.flags.DisableNoVmOvercommitFlag.get()) && (drm.hasPageFaultSupport())) {
        GemVmControl ctl{};
        setNoVmOvercommitFlagAllowed(true);
        ctl.flags = getFlagsForVmCreate(true, true, true);
        if (ioctl(DrmIoctl::gemVmCreate, &ctl) != 0) {
            setNoVmOvercommitFlagAllowed(false);
            return;
        }
        GemVmControl destroyCtl{};
        destroyCtl.vmId = ctl.vmId;
        [[maybe_unused]] auto ret = ioctl(DrmIoctl::gemVmDestroy, &destroyCtl);
        DEBUG_BREAK_IF(ret != 0);
    }
}

uint32_t IoctlHelperXe::getFlagsForVmCreate(bool disableScratch, bool enablePageFault, bool useVmBind) {
    XELOG(" -> IoctlHelperXe::%s %d,%d,%d\n", NEO_FUNCTION_NAME, disableScratch, enablePageFault, useVmBind);
    uint32_t flags = DRM_XE_VM_CREATE_FLAG_LR_MODE;
    bool debuggingEnabled = drm.getRootDeviceEnvironment().executionEnvironment.isDebuggingEnabled();
    if (enablePageFault || debuggingEnabled) {
        flags |= DRM_XE_VM_CREATE_FLAG_FAULT_MODE;
        if (getNoVmOvercommitFlagAllowed()) {
            flags |= DRM_XE_VM_CREATE_FLAG_NO_VM_OVERCOMMIT;
        }
    }
    if (!disableScratch) {
        flags |= DRM_XE_VM_CREATE_FLAG_SCRATCH_PAGE;
    }
    return flags;
}

uint32_t IoctlHelperXe::createContextWithAccessCounters(GemContextCreateExt &gcc) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return 0;
}

uint32_t IoctlHelperXe::createCooperativeContext(GemContextCreateExt &gcc) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return 0;
}

void IoctlHelperXe::fillVmBindExtSetPat(VmBindExtSetPatT &vmBindExtSetPat, uint64_t patIndex, uint64_t nextExtension) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
}

void IoctlHelperXe::fillVmBindExtUserFence(VmBindExtUserFenceT &vmBindExtUserFence, uint64_t fenceAddress, uint64_t fenceValue, uint64_t nextExtension) {
    XELOG(" -> IoctlHelperXe::%s 0x%lx 0x%lx\n", NEO_FUNCTION_NAME, fenceAddress, fenceValue);
    auto xeBindExtUserFence = reinterpret_cast<UserFenceExtension *>(vmBindExtUserFence);
    UNRECOVERABLE_IF(!xeBindExtUserFence);
    xeBindExtUserFence->tag = UserFenceExtension::tagValue;
    xeBindExtUserFence->addr = fenceAddress;
    xeBindExtUserFence->value = fenceValue;
}

void IoctlHelperXe::setVmBindUserFence(VmBindParams &vmBind, VmBindExtUserFenceT vmBindUserFence) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    vmBind.userFence = castToUint64(vmBindUserFence);
    return;
}

std::optional<uint32_t> IoctlHelperXe::getVmAdviseAtomicAttribute() {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    // There is no vmAdvise attribute in Xe
    return {};
}

int IoctlHelperXe::vmBind(const VmBindParams &vmBindParams) {
    return xeVmBind(vmBindParams, true);
}

int IoctlHelperXe::vmUnbind(const VmBindParams &vmBindParams) {
    return xeVmBind(vmBindParams, false);
}

int IoctlHelperXe::getContextHealth(ContextHealth &contextHealth) {
    drm_xe_exec_queue_get_property getProperty{};
    getProperty.exec_queue_id = contextHealth.contextId;
    getProperty.property = DRM_XE_EXEC_QUEUE_GET_PROPERTY_BAN;

    const auto ret = this->ioctl(DrmIoctl::queryContextHealth, &getProperty);
    XELOG(" -> IoctlHelperXe::getContextHealth ctx=0x%x r=%d value=%llu\n",
          contextHealth.contextId, ret, getProperty.value);
    if (ret != 0) {
        return ret;
    }
    contextHealth.banned = getProperty.value != 0;
    if (!contextHealth.banned) {
        contextHealth.banReason = ContextBanReason::none;
    } else if ((getProperty.value & DRM_XE_EXEC_QUEUE_BAN_REASON_PAGE_OFFLINE) != 0) {
        contextHealth.banReason = ContextBanReason::pageOffline;
    } else {
        contextHealth.banReason = ContextBanReason::gpuHang;
    }

    return 0;
}

UuidRegisterResult IoctlHelperXe::registerUuid(const std::string &uuid, uint32_t uuidClass, uint64_t ptr, uint64_t size) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return {};
}

UuidRegisterResult IoctlHelperXe::registerStringClassUuid(const std::string &uuid, uint64_t ptr, uint64_t size) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return {};
}

int IoctlHelperXe::unregisterUuid(uint32_t handle) {
    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);
    return 0;
}

bool IoctlHelperXe::isContextDebugSupported() {
    return false;
}

int IoctlHelperXe::setContextDebugFlag(uint32_t drmContextId) {
    return 0;
}

bool IoctlHelperXe::isDebugAttachAvailable() {
    return true;
}

int IoctlHelperXe::getDrmParamValue(DrmParam drmParam) const {
    XELOG(" -> IoctlHelperXe::%s 0x%x %s\n", NEO_FUNCTION_NAME, drmParam, getDrmParamString(drmParam).c_str());
    switch (drmParam) {
    case DrmParam::atomicClassUndefined:
        return DRM_XE_ATOMIC_UNDEFINED;
    case DrmParam::atomicClassDevice:
        return DRM_XE_ATOMIC_DEVICE;
    case DrmParam::atomicClassGlobal:
        return DRM_XE_ATOMIC_GLOBAL;
    case DrmParam::atomicClassSystem:
        return DRM_XE_ATOMIC_CPU;
    case DrmParam::memoryClassDevice:
        return DRM_XE_MEM_REGION_CLASS_VRAM;
    case DrmParam::memoryClassSystem:
        return DRM_XE_MEM_REGION_CLASS_SYSMEM;
    case DrmParam::memoryAdviseLocationDevice:
        return DRM_XE_PREFERRED_LOC_DEFAULT_DEVICE;
    case DrmParam::memoryAdviseLocationSystem:
        return DRM_XE_PREFERRED_LOC_DEFAULT_SYSTEM;
    case DrmParam::memoryAdviseMigrationPolicyAllPages:
        return DRM_XE_MIGRATE_ALL_PAGES;
    case DrmParam::memoryAdviseMigrationPolicySystemPages:
        return DRM_XE_MIGRATE_ONLY_SYSTEM_PAGES;
    case DrmParam::engineClassRender:
        return DRM_XE_ENGINE_CLASS_RENDER;
    case DrmParam::engineClassCopy:
        return DRM_XE_ENGINE_CLASS_COPY;
    case DrmParam::engineClassVideo:
        return DRM_XE_ENGINE_CLASS_VIDEO_DECODE;
    case DrmParam::engineClassVideoEnhance:
        return DRM_XE_ENGINE_CLASS_VIDEO_ENHANCE;
    case DrmParam::engineClassCompute:
        return DRM_XE_ENGINE_CLASS_COMPUTE;
    case DrmParam::engineClassInvalid:
        return -1;
    case DrmParam::execDefault:
        return DRM_XE_ENGINE_CLASS_COMPUTE;
    case DrmParam::execBlt:
        return DRM_XE_ENGINE_CLASS_COPY;
    case DrmParam::execRender:
        return DRM_XE_ENGINE_CLASS_RENDER;

    default:
        return getDrmParamValueBase(drmParam);
    }
}

int IoctlHelperXe::getDrmParamValueBase(DrmParam drmParam) const {
    return static_cast<int>(drmParam);
}

int IoctlHelperXe::ioctl(DrmIoctl request, void *arg) {
    int ret = -1;
    XELOG(" => IoctlHelperXe::%s 0x%x\n", NEO_FUNCTION_NAME, request);
    switch (request) {
    case DrmIoctl::getparam: {
        auto getParam = reinterpret_cast<GetParam *>(arg);
        ret = 0;
        switch (getParam->param) {
        case static_cast<int>(DrmParam::paramCsTimestampFrequency): {
            *getParam->value = xeGtListData->gt_list[defaultEngine->gt_id].reference_clock;
        } break;
        default:
            ret = -1;
        }
        XELOG(" -> IoctlHelperXe::ioctl Getparam 0x%x/0x%x r=%d\n", getParam->param, *getParam->value, ret);
    } break;

    case DrmIoctl::query: {

        Query *query = static_cast<Query *>(arg);

        QueryItem *queryItems = reinterpret_cast<QueryItem *>(query->itemsPtr);
        for (auto i = 0u; i < query->numItems; i++) {
            auto &queryItem = queryItems[i];

            if (queryItem.queryId != static_cast<int>(DrmParam::queryHwconfigTable)) {
                XELOG("error: bad query 0x%x\n", queryItem.queryId);
                return -1;
            }
            auto queryDataSize = static_cast<int32_t>(hwconfig.size() * sizeof(uint32_t));
            if (queryItem.length == 0) {
                queryItem.length = queryDataSize;
            } else {
                UNRECOVERABLE_IF(queryItem.length != queryDataSize);
                memcpy_s(reinterpret_cast<void *>(queryItem.dataPtr),
                         queryItem.length, hwconfig.data(), queryItem.length);
            }
            XELOG(" -> IoctlHelperXe::ioctl Query id=0x%x f=0x%x len=%d\n",
                  static_cast<int>(queryItem.queryId), static_cast<int>(queryItem.flags), queryItem.length);
            ret = 0;
        }
    } break;
    case DrmIoctl::gemUserptr: {
        GemUserPtr *d = static_cast<GemUserPtr *>(arg);
        updateBindInfo(d->userPtr);
        ret = 0;
        XELOG(" -> IoctlHelperXe::ioctl GemUserptr p=0x%llx s=0x%llx f=0x%x h=0x%x r=%d\n", d->userPtr,
              d->userSize, d->flags, d->handle, ret);
        xeShowBindTable();
    } break;
    case DrmIoctl::gemContextDestroy: {
        GemContextDestroy *d = static_cast<GemContextDestroy *>(arg);
        struct drm_xe_exec_queue_destroy destroy = {};
        destroy.exec_queue_id = d->contextId;
        ret = IoctlHelper::ioctl(request, &destroy);
        XELOG(" -> IoctlHelperXe::ioctl GemContextDestrory ctx=0x%x r=%d\n",
              d->contextId, ret);
    } break;
    case DrmIoctl::gemContextGetparam: {
        GemContextParam *d = static_cast<GemContextParam *>(arg);

        auto addressSpace = drm.getRootDeviceEnvironment().getHardwareInfo()->capabilityTable.gpuAddressSpace;
        ret = 0;
        switch (d->param) {
        case static_cast<int>(DrmParam::contextParamGttSize):
            d->value = addressSpace + 1u;
            break;
        default:
            ret = -1;
            break;
        }
        XELOG(" -> IoctlHelperXe::ioctl GemContextGetparam r=%d\n", ret);
    } break;
    case DrmIoctl::gemContextSetparam: {
        GemContextParam *gemContextParam = static_cast<GemContextParam *>(arg);
        switch (gemContextParam->param) {
        case static_cast<int>(DrmParam::contextParamEngines): {
            auto contextEngine = reinterpret_cast<ContextParamEngines<> *>(gemContextParam->value);
            if (!contextEngine || contextEngine->numEnginesInContext == 0) {
                break;
            }
            auto numEngines = contextEngine->numEnginesInContext;
            contextParamEngine.resize(numEngines);
            memcpy_s(contextParamEngine.data(), numEngines * sizeof(uint64_t), contextEngine->enginesData, numEngines * sizeof(uint64_t));
            ret = 0;
        } break;
        default:
            ret = -1;
            break;
        }
        XELOG(" -> IoctlHelperXe::ioctl GemContextSetparam r=%d\n", ret);
    } break;
    case DrmIoctl::gemClose: {
        std::unique_lock<std::mutex> lock(gemCloseLock);
        struct GemClose *d = static_cast<struct GemClose *>(arg);
        xeShowBindTable();
        bool isUserptr = false;
        if (d->userptr) {
            std::unique_lock<std::mutex> lock(xeLock);
            for (unsigned int i = 0; i < bindInfo.size(); i++) {
                if (d->userptr == bindInfo[i].userptr) {
                    isUserptr = true;
                    XELOG(" removing 0x%x 0x%lx\n",
                          bindInfo[i].userptr,
                          bindInfo[i].addr);
                    bindInfo.erase(bindInfo.begin() + i);
                    ret = 0;
                    break;
                }
            }
        }
        if (!isUserptr) {
            ret = IoctlHelper::ioctl(request, arg);
        }
        XELOG(" -> IoctlHelperXe::ioctl GemClose h=0x%x r=%d\n", d->handle, ret);
    } break;
    case DrmIoctl::gemVmCreate: {
        GemVmControl *vmControl = static_cast<GemVmControl *>(arg);
        struct drm_xe_vm_create args = {};
        args.flags = vmControl->flags;
        ret = IoctlHelper::ioctl(request, &args);
        vmControl->vmId = args.vm_id;
        XELOG(" -> IoctlHelperXe::ioctl gemVmCreate f=0x%x vmid=0x%x r=%d\n", vmControl->flags, vmControl->vmId, ret);

    } break;
    case DrmIoctl::gemVmDestroy: {
        GemVmControl *d = static_cast<GemVmControl *>(arg);
        struct drm_xe_vm_destroy args = {};
        args.vm_id = d->vmId;
        ret = IoctlHelper::ioctl(request, &args);
        XELOG(" -> IoctlHelperXe::ioctl GemVmDestroy vmid=0x%x r=%d\n", d->vmId, ret);

    } break;

    case DrmIoctl::gemMmapOffset: {
        GemMmapOffset *d = static_cast<GemMmapOffset *>(arg);
        struct drm_xe_gem_mmap_offset mmo = {};
        mmo.handle = d->handle;
        mmo.flags = static_cast<uint32_t>(d->flags);
        ret = IoctlHelper::ioctl(request, &mmo);
        d->offset = mmo.offset;
        XELOG(" -> IoctlHelperXe::ioctl GemMmapOffset h=0x%x o=0x%x f=0x%x r=%d\n",
              d->handle, d->offset, d->flags, ret);
    } break;
    case DrmIoctl::primeFdToHandle: {
        PrimeHandle *prime = static_cast<PrimeHandle *>(arg);
        ret = IoctlHelper::ioctl(request, arg);
        XELOG(" ->PrimeFdToHandle h=0x%x f=0x%x d=0x%x r=%d\n",
              prime->handle, prime->flags, prime->fileDescriptor, ret);
    } break;
    case DrmIoctl::primeHandleToFd: {
        PrimeHandle *prime = static_cast<PrimeHandle *>(arg);
        ret = IoctlHelper::ioctl(request, arg);
        XELOG(" ->PrimeHandleToFd h=0x%x f=0x%x d=0x%x r=%d\n",
              prime->handle, prime->flags, prime->fileDescriptor, ret);
    } break;
    case DrmIoctl::syncObjFdToHandle: {
        ret = IoctlHelper::ioctl(request, arg);
        XELOG(" -> IoctlHelperXe::ioctl SyncObjFdToHandle r=%d\n", ret);
    } break;
    case DrmIoctl::syncObjDestroy: {
        ret = IoctlHelper::ioctl(request, arg);
        XELOG(" -> IoctlHelperXe::ioctl SyncObjDestroy r=%d\n", ret);
    } break;
    case DrmIoctl::queryContextHealth: {
        ret = IoctlHelper::ioctl(request, arg);
        XELOG(" -> IoctlHelperXe::ioctl QueryContextHealth r=%d\n", ret);
    } break;
    case DrmIoctl::syncObjTimelineWait: {
        ret = IoctlHelper::ioctl(request, arg);
        XELOG(" -> IoctlHelperXe::ioctl SyncObjTimelineWait r=%d\n", ret);
    } break;
    case DrmIoctl::syncObjWait: {
        ret = IoctlHelper::ioctl(request, arg);
        XELOG(" -> IoctlHelperXe::ioctl SyncObjWait r=%d\n", ret);
    } break;
    case DrmIoctl::syncObjSignal: {
        ret = IoctlHelper::ioctl(request, arg);
        XELOG(" -> IoctlHelperXe::ioctl SyncObjSignal r=%d\n", ret);
    } break;
    case DrmIoctl::syncObjTimelineSignal: {
        ret = IoctlHelper::ioctl(request, arg);
        XELOG(" -> IoctlHelperXe::ioctl SyncObjTimelineSignal r=%d\n", ret);
    } break;
    case DrmIoctl::gemCreate: {
        drm_xe_gem_create *gemCreate = static_cast<drm_xe_gem_create *>(arg);
        ret = IoctlHelper::ioctl(request, arg);
        XELOG(" -> IoctlHelperXe::ioctl GemCreate h=0x%x s=0x%lx p=0x%x f=0x%x vmid=0x%x r=%d\n",
              gemCreate->handle, gemCreate->size, gemCreate->placement, gemCreate->flags, gemCreate->vm_id, ret);
    } break;
    case DrmIoctl::debuggerOpen: {
        ret = debuggerOpenIoctl(request, arg);
    } break;
    case DrmIoctl::metadataCreate: {
        ret = debuggerMetadataCreateIoctl(request, arg);
    } break;
    case DrmIoctl::metadataDestroy: {
        ret = debuggerMetadataDestroyIoctl(request, arg);
    } break;
    case DrmIoctl::perfQuery:
    case DrmIoctl::perfOpen: {
        ret = perfOpenIoctl(request, arg);
    } break;

    default:
        XELOG("Not handled 0x%x\n", request);
        UNRECOVERABLE_IF(true);
    }

    return ret;
}

void IoctlHelperXe::xeShowBindTable() {
    if (debugManager.flags.PrintXeLogs.get()) {
        std::unique_lock<std::mutex> lock(xeLock);
        XELOG("show bind: (<index> <userptr> <addr>)\n", "");
        for (unsigned int i = 0; i < bindInfo.size(); i++) {
            XELOG(" %3d x%016lx x%016lx\n", i,
                  bindInfo[i].userptr,
                  bindInfo[i].addr);
        }
    }
}

void IoctlHelperXe::applyContextFlags(void *execQueueCreate) {
    if (this->isLowLatencyHintAvailable) {
        reinterpret_cast<drm_xe_exec_queue_create *>(execQueueCreate)->flags |= DRM_XE_EXEC_QUEUE_LOW_LATENCY_HINT;
    }
}

int IoctlHelperXe::createDrmContext(Drm &drm, OsContextLinux &osContext, uint32_t drmVmId, uint32_t deviceIndex) {
    uint32_t drmContextId = 0;

    XELOG("createDrmContext VM=0x%x\n", drmVmId);
    std::lock_guard<std::mutex> lock(this->contextCreateLock);
    this->contextParamEngine.clear();
    const auto engineType = osContext.getEngineType();
    const auto engineInfo = drm.getEngineInfo();
    const auto engineTileIndex = (engineInfo && engineInfo->getEngineInstance(deviceIndex, engineType)) ? deviceIndex : 0u;
    drm.bindDrmContext(drmContextId, engineTileIndex, engineType);

    UNRECOVERABLE_IF(contextParamEngine.empty());
    auto priority = getPriorityValue(osContext);
    osContext.overrideHwPriority(HwQueuePriority{priority});

    std::array<drm_xe_ext_set_property, maxContextSetProperties> extProperties{};
    uint32_t extPropertyIndex{0U};
    setOptionalContextProperties(osContext, drm, &extProperties, extPropertyIndex);
    setContextProperties(osContext, deviceIndex, &extProperties, extPropertyIndex);

    drm_xe_exec_queue_create create{};
    create.width = 1;
    create.num_placements = contextParamEngine.size();
    create.vm_id = drmVmId;
    create.instances = castToUint64(contextParamEngine.data());
    create.extensions = (extPropertyIndex > 0U ? castToUint64(extProperties.data()) : 0UL);
    applyContextFlags(&create);

    int ret = IoctlHelper::ioctl(DrmIoctl::gemContextCreateExt, &create);
    drmContextId = create.exec_queue_id;

    XELOG("%s:%d (%d) vmid=0x%x ctx=0x%x r=0x%x\n", xeGetClassName(contextParamEngine[0].engine_class),
          contextParamEngine[0].engine_instance, create.num_placements, drmVmId, drmContextId, ret);
    if (ret != 0) {
        UNRECOVERABLE_IF(true);
    }

    auto &rootDeviceEnvironment = drm.getRootDeviceEnvironment();
    auto &productHelper = rootDeviceEnvironment.getProductHelper();
    auto hwInfo = rootDeviceEnvironment.getHardwareInfo();
    if (productHelper.isVmBindDecompressionProbeAllowed(*hwInfo)) {
        auto ret = isVmBindDecompressAvailable(drmVmId);
        rootDeviceEnvironment.executionEnvironment.setResourceDecompressionEnabled(ret);
    }

    return drmContextId;
}

int IoctlHelperXe::xeVmBind(const VmBindParams &vmBindParams, bool isBind) {
    auto gmmHelper = drm.getRootDeviceEnvironment().getGmmHelper();
    int ret = -1;
    const char *operation = isBind ? "bind" : "unbind";

    uint64_t userptr = 0u;
    {
        std::unique_lock<std::mutex> lock(xeLock);
        if (isBind) {
            if (vmBindParams.userptr) {
                for (auto i = 0u; i < bindInfo.size(); i++) {
                    if (vmBindParams.userptr == bindInfo[i].userptr) {
                        userptr = bindInfo[i].userptr;
                        bindInfo[i].addr = gmmHelper->decanonize(vmBindParams.start);
                        break;
                    }
                }
            }
        } else // unbind
        {
            auto address = gmmHelper->decanonize(vmBindParams.start);
            for (auto i = 0u; i < bindInfo.size(); i++) {
                if (address == bindInfo[i].addr) {
                    userptr = bindInfo[i].userptr;
                    break;
                }
            }
        }
    }

    drm_xe_vm_bind bind = {};
    drm_xe_vm_bind_op bindOps[2] = {};
    bind.vm_id = vmBindParams.vmId;

    bind.num_binds = 1;

    bind.bind.range = vmBindParams.length;
    bind.bind.obj_offset = vmBindParams.offset;
    bind.bind.pat_index = static_cast<uint16_t>(vmBindParams.patIndex);
    bind.bind.extensions = vmBindParams.extensions;
    bind.bind.flags = static_cast<uint32_t>(vmBindParams.flags);

    drm_xe_sync sync[1] = {};
    if (vmBindParams.sharedSystemUsmBind == true) {
        bind.bind.addr = 0;
    } else {
        bind.bind.addr = gmmHelper->decanonize(vmBindParams.start);
    }
    bind.num_syncs = 1;
    UNRECOVERABLE_IF(vmBindParams.userFence == 0x0);
    auto xeBindExtUserFence = reinterpret_cast<UserFenceExtension *>(vmBindParams.userFence);
    UNRECOVERABLE_IF(xeBindExtUserFence->tag != UserFenceExtension::tagValue);
    sync[0].type = DRM_XE_SYNC_TYPE_USER_FENCE;
    sync[0].flags = DRM_XE_SYNC_FLAG_SIGNAL;
    sync[0].addr = xeBindExtUserFence->addr;
    sync[0].timeline_value = xeBindExtUserFence->value;
    bind.syncs = reinterpret_cast<uintptr_t>(&sync);

    if (isBind) {
        bind.bind.op = DRM_XE_VM_BIND_OP_MAP;
        bind.bind.obj = vmBindParams.handle;
        if (userptr) {
            bind.bind.op = DRM_XE_VM_BIND_OP_MAP_USERPTR;
            bind.bind.obj = 0;
            bind.bind.obj_offset = userptr;
            if (debugManager.flags.ValidateUserptrPatIndex.get()) {
                const auto &rootDeviceEnvironment = drm.getRootDeviceEnvironment();
                const bool valid = rootDeviceEnvironment.getProductHelper().isPatIndexValidForUserptr(bind.bind.pat_index);

                PRINT_STRING(true, stderr,
                             "MAP_USERPTR PAT: valid=%s pat=%hu vm=%u userptr=0x%llx gpu=0x%llx size=0x%llx flags=0x%x\n",
                             valid ? "true" : "false",
                             bind.bind.pat_index,
                             bind.vm_id,
                             bind.bind.obj_offset,
                             bind.bind.addr,
                             bind.bind.range,
                             bind.bind.flags);
            }
        }
    } else {
        if ((vmBindParams.sharedSystemUsmEnabled) && ((bind.bind.addr + bind.bind.range) <= drm.getSharedSystemAllocAddressRange())) {
            // Use of MAP on unbind required for restoring the address space to the system allocator
            memcpy(&bindOps[0], &bind.bind, sizeof(drm_xe_vm_bind_op));
            memcpy(&bindOps[1], &bind.bind, sizeof(drm_xe_vm_bind_op));
            bindOps[0].op = DRM_XE_VM_BIND_OP_UNMAP;
            bindOps[1].op = DRM_XE_VM_BIND_OP_MAP;
            bindOps[1].flags |= DRM_XE_VM_BIND_FLAG_CPU_ADDR_MIRROR;
            bindOps[1].pat_index = static_cast<uint16_t>(drm.getSharedSystemPatIndex());
            // CPU_ADDR_MIRROR maps have no backing object, so obj/obj_offset must be zero
            bindOps[1].obj = 0;
            bindOps[1].obj_offset = 0;
            bind.num_binds = 2;
            bind.vector_of_binds = (uintptr_t)bindOps;
        } else {
            bind.bind.op = DRM_XE_VM_BIND_OP_UNMAP;
            if (userptr) {
                bind.bind.obj_offset = userptr;
            }
        }
        bind.bind.obj = 0;
    }

    ret = IoctlHelper::ioctl(DrmIoctl::gemVmBind, &bind);

    if (bind.num_binds == 1) {
        XELOG(" vm=%d obj=0x%x off=0x%llx range=0x%llx addr=0x%llx operation=%d(%s) flags=%d(%s) nsy=%d num_bind=%d pat=%hu ret=%d\n",
              bind.vm_id,
              bind.bind.obj,
              bind.bind.obj_offset,
              bind.bind.range,
              bind.bind.addr,
              bind.bind.op,
              xeGetBindOperationName(bind.bind.op),
              bind.bind.flags,
              xeGetBindFlagNames(bind.bind.flags).c_str(),
              bind.num_syncs,
              bind.num_binds,
              bind.bind.pat_index,
              ret);
    } else if (bind.num_binds == 2) {
        XELOG(" vm=%d obj=0x%x off=0x%llx range=0x%llx addr=0x%llx operation[0]=%d(%s) flags[0]=%d(%s) operation[1]=%d(%s) flags[1]=%d(%s) nsy=%d num_bind=%d pat=%hu ret=%d\n",
              bind.vm_id,
              bind.bind.obj,
              bind.bind.obj_offset,
              bind.bind.range,
              bind.bind.addr,
              bindOps[0].op,
              xeGetBindOperationName(bindOps[0].op),
              bindOps[0].flags,
              xeGetBindFlagNames(bindOps[0].flags).c_str(),
              bindOps[1].op,
              xeGetBindOperationName(bindOps[1].op),
              bindOps[1].flags,
              xeGetBindFlagNames(bindOps[1].flags).c_str(),
              bind.num_syncs,
              bind.num_binds,
              bind.bind.pat_index,
              ret);
    }

    if (ret != 0) {
        XELOG("error: %s\n", operation);
        return ret;
    }

    constexpr auto oneSecTimeout = 1000000000ll;
    constexpr auto infiniteTimeout = -1;
    bool debuggingEnabled = drm.getRootDeviceEnvironment().executionEnvironment.isDebuggingEnabled();
    uint64_t timeout = debuggingEnabled ? infiniteTimeout : oneSecTimeout;
    if (debugManager.flags.VmBindWaitUserFenceTimeout.get() != -1) {
        timeout = debugManager.flags.VmBindWaitUserFenceTimeout.get();
    }
    ret = xeWaitUserFence(bind.exec_queue_id, DRM_XE_UFENCE_WAIT_OP_EQ,
                          sync[0].addr,
                          sync[0].timeline_value, timeout,
                          false, NEO::InterruptId::notUsed, nullptr);
    if (ret != 0 && !isBind) {
        XELOG("error: %s user fence wait ret=%d ignored, UNMAP already committed by the ioctl\n", operation, ret);
        return 0;
    }
    return ret;
}

std::string IoctlHelperXe::getDrmParamString(DrmParam drmParam) const {
    switch (drmParam) {
    case DrmParam::atomicClassUndefined:
        return "AtomicClassUndefined";
    case DrmParam::atomicClassDevice:
        return "AtomicClassDevice";
    case DrmParam::atomicClassGlobal:
        return "AtomicClassGlobal";
    case DrmParam::atomicClassSystem:
        return "AtomicClassSystem";
    case DrmParam::contextCreateExtSetparam:
        return "ContextCreateExtSetparam";
    case DrmParam::contextCreateFlagsUseExtensions:
        return "ContextCreateFlagsUseExtensions";
    case DrmParam::contextEnginesExtLoadBalance:
        return "ContextEnginesExtLoadBalance";
    case DrmParam::contextParamEngines:
        return "ContextParamEngines";
    case DrmParam::contextParamGttSize:
        return "ContextParamGttSize";
    case DrmParam::contextParamPersistence:
        return "ContextParamPersistence";
    case DrmParam::contextParamPriority:
        return "ContextParamPriority";
    case DrmParam::contextParamRecoverable:
        return "ContextParamRecoverable";
    case DrmParam::contextParamSseu:
        return "ContextParamSseu";
    case DrmParam::contextParamVm:
        return "ContextParamVm";
    case DrmParam::memoryAdviseLocationDevice:
        return "MemoryAdviseLocationDevice";
    case DrmParam::memoryAdviseLocationSystem:
        return "MemoryAdviseLocationSystem";
    case DrmParam::memoryAdviseMigrationPolicyAllPages:
        return "MemoryAdviseMigrationPolicyAllPages";
    case DrmParam::memoryAdviseMigrationPolicySystemPages:
        return "MemoryAdviseMigrationPolicySystemPages";
    case DrmParam::engineClassRender:
        return "EngineClassRender";
    case DrmParam::engineClassCompute:
        return "EngineClassCompute";
    case DrmParam::engineClassCopy:
        return "EngineClassCopy";
    case DrmParam::engineClassVideo:
        return "EngineClassVideo";
    case DrmParam::engineClassVideoEnhance:
        return "EngineClassVideoEnhance";
    case DrmParam::engineClassInvalid:
        return "EngineClassInvalid";
    case DrmParam::engineClassInvalidNone:
        return "EngineClassInvalidNone";
    case DrmParam::execBlt:
        return "ExecBlt";
    case DrmParam::execDefault:
        return "ExecDefault";
    case DrmParam::execNoReloc:
        return "ExecNoReloc";
    case DrmParam::execRender:
        return "ExecRender";
    case DrmParam::memoryClassDevice:
        return "MemoryClassDevice";
    case DrmParam::memoryClassSystem:
        return "MemoryClassSystem";
    case DrmParam::mmapOffsetWb:
        return "MmapOffsetWb";
    case DrmParam::mmapOffsetWc:
        return "MmapOffsetWc";
    case DrmParam::paramHasPooledEu:
        return "ParamHasPooledEu";
    case DrmParam::paramEuTotal:
        return "ParamEuTotal";
    case DrmParam::paramSubsliceTotal:
        return "ParamSubsliceTotal";
    case DrmParam::paramMinEuInPool:
        return "ParamMinEuInPool";
    case DrmParam::paramCsTimestampFrequency:
        return "ParamCsTimestampFrequency";
    case DrmParam::paramHasVmBind:
        return "ParamHasVmBind";
    case DrmParam::paramHasPageFault:
        return "ParamHasPageFault";
    case DrmParam::queryEngineInfo:
        return "QueryEngineInfo";
    case DrmParam::queryHwconfigTable:
        return "QueryHwconfigTable";
    case DrmParam::queryComputeSlices:
        return "QueryComputeSlices";
    case DrmParam::queryMemoryRegions:
        return "QueryMemoryRegions";
    case DrmParam::queryTopologyInfo:
        return "QueryTopologyInfo";
    case DrmParam::tilingNone:
        return "TilingNone";
    case DrmParam::tilingY:
        return "TilingY";
    default:
        return "DrmParam::<missing>";
    }
}

inline std::string getDirectoryWithGTFrequencyFiles(int tileId, int gtId) {
    return "/device/tile" + std::to_string(tileId) + "/gt" + std::to_string(gtId) + "/freq0";
}

inline std::string getDirectoryWithMemFiles(int tileId) {
    return "/device/tile" + std::to_string(tileId) + "/memory";
}

inline std::string getDirectoryWithMemFrequencyFiles(int tileId) {
    return getDirectoryWithMemFiles(tileId) + "/freq0";
}

std::string IoctlHelperXe::getFileForMaxGpuFrequency() const {
    return getFileForMaxGpuFrequencyOfSubDevice(0 /* tileId */);
}

std::string IoctlHelperXe::getFileForMaxGpuFrequencyOfSubDevice(int tileId) const {
    return getDirectoryWithGTFrequencyFiles(tileId, tileIdToGtId[tileId]) + "/max_freq";
}

std::string IoctlHelperXe::getFileForMaxMemoryFrequencyOfSubDevice(int tileId) const {
    return getDirectoryWithMemFrequencyFiles(tileId) + "/max_freq";
}

std::string IoctlHelperXe::getFileForMaxMemoryFrequencyWithoutFreqDomainOfSubDevice(int tileId) const {
    return getDirectoryWithMemFiles(tileId) + "/max_freq";
}

std::string IoctlHelperXe::getFileForMaxMemoryBandwidthOfSubDevice(int tileId) const {
    return getDirectoryWithMemFiles(tileId) + "/max_bw";
}

void IoctlHelperXe::configureCcsMode(std::vector<std::string> &files, const std::string expectedFilePrefix, uint32_t ccsMode,
                                     std::vector<std::tuple<std::string, uint32_t>> &deviceCcsModeVec) {

    // On Xe, path is /sys/class/drm/card0/device/tile*/gt*/ccs_mode
    for (const auto &file : files) {
        if (file.find(expectedFilePrefix.c_str()) == std::string::npos) {
            continue;
        }

        std::string tilePath = file + "/device/tile";
        auto tileFiles = Directory::getFiles(tilePath);
        for (const auto &tileFile : tileFiles) {
            std::string gtPath = tileFile + "/gt";
            auto gtFiles = Directory::getFiles(gtPath);
            for (const auto &gtFile : gtFiles) {
                writeCcsMode(gtFile, ccsMode, deviceCcsModeVec);
            }
        }
    }
}

bool IoctlHelperXe::getFabricLatency(uint32_t fabricId, uint32_t &latency, uint32_t &bandwidth) {
    return false;
}

bool IoctlHelperXe::requiresUserFenceSetup(bool bind) const {
    return true;
}

bool IoctlHelperXe::setGemTiling(void *setTiling) {
    return true;
}

bool IoctlHelperXe::getGemTiling(void *setTiling) {
    return true;
}

bool IoctlHelperXe::isImmediateVmBindRequired() const {
    return true;
}

bool IoctlHelperXe::isDeferBackingEnabledForAllocation(size_t allocationSize, AllocationType allocationType) const {
    if (!this->isDeferBackingSupported()) {
        return false;
    }

    // Global threshold: once defer backing is enabled, -1 means defer unconditionally (host threshold ignored), while
    // 0-100 defers only once the projected device footprint (used local memory + this allocation)
    // reaches threshold% of max local memory (overcommit onset), so normal-load allocations keep
    // immediate backing and avoid the cold first-submit latency hit. Preemption surfaces are always
    // deferred, since HW needs their memory only once it preempts a thread.
    const int32_t thresholdPercent = debugManager.flags.DeferBackingMemoryPressurePercent.get();
    const int32_t hostThresholdPercent = debugManager.flags.DeferBackingHostMemoryPressurePercent.get();
    if (thresholdPercent == -1 || allocationType == AllocationType::preemption) {
        return true;
    }

    auto memoryManager = static_cast<DrmMemoryManager *>(drm.getRootDeviceEnvironment().executionEnvironment.memoryManager.get());
    UNRECOVERABLE_IF(memoryManager == nullptr);
    if (thresholdPercent >= 0) {
        const uint32_t rootDeviceIndex = memoryManager->getRootDeviceIndex(&drm);
        if (!memoryManager->isDeferBackingMemoryPressureReached(rootDeviceIndex, allocationSize, thresholdPercent)) {
            return false;
        }
    }
    return hostThresholdPercent < 0 || !memoryManager->isDeferBackingHostMemoryPressureReached(allocationSize, hostThresholdPercent);
}

bool IoctlHelperXe::isDeferBackingSupported() const {
    std::call_once(checkDeferBackingOnce, [this]() {
        deferBackingSupported = !drm.getHardwareInfo()->capabilityTable.isIntegratedDevice;
        if (debugManager.flags.EnableDeferBacking.get() != -1) {
            deferBackingSupported = debugManager.flags.EnableDeferBacking.get();
        }

        if (deferBackingSupported) {
            const auto csrType = obtainCsrTypeFromIntegerValue(debugManager.flags.SetCommandStreamReceiver.get(),
                                                               CommandStreamReceiverType::hardware);
            if (csrType == CommandStreamReceiverType::hardwareWithAub) {
                deferBackingSupported = false;
            }
        }
    });
    return deferBackingSupported;
}

void IoctlHelperXe::insertEngineToContextParams(ContextParamEngines<> &contextParamEngines, uint32_t engineId, const EngineClassInstance *engineClassInstance, uint32_t tileId, bool hasVirtualEngines) {
    auto engines = reinterpret_cast<drm_xe_engine_class_instance *>(contextParamEngines.enginesData);
    if (engineClassInstance) {
        engines[engineId].engine_class = engineClassInstance->engineClass;
        engines[engineId].engine_instance = engineClassInstance->engineInstance;
        engines[engineId].gt_id = tileIdToGtId[tileId];
        contextParamEngines.numEnginesInContext = std::max(contextParamEngines.numEnginesInContext, engineId + 1);
    }
}

void IoctlHelperXe::registerBOBindHandle(Drm *drm, DrmAllocation *drmAllocation) {
    DrmResourceClass resourceClass = DrmResourceClass::maxSize;

    switch (drmAllocation->getAllocationType()) {
    case AllocationType::debugContextSaveArea:
        resourceClass = DrmResourceClass::contextSaveArea;
        break;
    case AllocationType::debugSbaTrackingBuffer:
        resourceClass = DrmResourceClass::sbaTrackingBuffer;
        break;
    case AllocationType::debugModuleArea:
        resourceClass = DrmResourceClass::moduleHeapDebugArea;
        break;
    case AllocationType::kernelIsa:
        if (drmAllocation->storageInfo.tileInstanced) {
            auto &bos = drmAllocation->getBOs();
            for (auto bo : bos) {
                if (!bo) {
                    continue;
                }
                bo->setRegisteredBindHandleCookie(drmAllocation->storageInfo.subDeviceBitfield.to_ulong());
            }
        }
        return;
    default:
        return;
    }

    if (euDebugInterface->getInterfaceType() == EuDebugInterfaceType::upstream) {
        auto &bos = drmAllocation->getBOs();
        for (auto bo : bos) {
            if (!bo) {
                continue;
            }
            bo->setDrmResourceClass(resourceClass);
            bo->markForCapture();
            bo->requireImmediateBinding(true);
        }
    } else {
        uint64_t gpuAddress = drmAllocation->getGpuAddress();
        auto handle = drm->registerResource(resourceClass, &gpuAddress, sizeof(gpuAddress));
        drmAllocation->addRegisteredBoBindHandle(handle);
        auto &bos = drmAllocation->getBOs();
        for (auto bo : bos) {
            if (!bo) {
                continue;
            }
            bo->addBindExtHandle(handle);
            bo->markForCapture();
            bo->requireImmediateBinding(true);
        }
    }
}

bool IoctlHelperXe::getFdFromVmExport(uint32_t vmId, uint32_t flags, int32_t *fd) {
    return false;
}

void IoctlHelperXe::setOptionalContextProperties(const OsContextLinux &osContext, Drm &drm, void *extProperties, uint32_t &extIndexInOut) {

    auto &ext = *reinterpret_cast<std::array<drm_xe_ext_set_property, maxContextSetProperties> *>(extProperties);

    if ((contextParamEngine[0].engine_class == DRM_XE_ENGINE_CLASS_RENDER) || (contextParamEngine[0].engine_class == DRM_XE_ENGINE_CLASS_COMPUTE)) {
        const bool isSecondaryContext = osContext.isPartOfContextGroup() && (nullptr != osContext.getPrimaryContext());
        if (!isSecondaryContext && drm.getRootDeviceEnvironment().executionEnvironment.isDebuggingEnabled()) {
            ext[extIndexInOut].base.next_extension = 0;
            ext[extIndexInOut].base.name = DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY;
            ext[extIndexInOut].property = getEudebugExtProperty();
            ext[extIndexInOut].value = getEudebugExtPropertyValue();
            extIndexInOut++;
        }
    }
}

void IoctlHelperXe::setContextProperties(const OsContextLinux &osContext, uint32_t deviceIndex, void *extProperties, uint32_t &extIndexInOut) {
    auto &ext = *reinterpret_cast<std::array<drm_xe_ext_set_property, maxContextSetProperties> *>(extProperties);

    XELOG(" -> IoctlHelperXe::%s\n", NEO_FUNCTION_NAME);

    const bool isPrimaryOrStandaloneContext = !osContext.isPartOfContextGroup() || isPrimaryContext(osContext, deviceIndex);
    if (osContext.isLowPriority() && isPrimaryOrStandaloneContext) {
        UNRECOVERABLE_IF(extIndexInOut >= maxContextSetProperties);
        XELOG(" -> low priority ctx, DRM_XE_EXEC_QUEUE_SET_PROPERTY_PRIORITY value = 0\n");
        ext[extIndexInOut].base.name = DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY;
        ext[extIndexInOut].property = DRM_XE_EXEC_QUEUE_SET_PROPERTY_PRIORITY;
        ext[extIndexInOut].value = 0;
        if (extIndexInOut > 0) {
            ext[extIndexInOut - 1].base.next_extension = castToUint64(&ext[extIndexInOut]);
        }
        extIndexInOut++;
    }

    if (osContext.isPartOfContextGroup()) {
        UNRECOVERABLE_IF(extIndexInOut >= maxContextSetProperties);
        ext[extIndexInOut].base.name = DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY;
        ext[extIndexInOut].property = DRM_XE_EXEC_QUEUE_SET_PROPERTY_MULTI_GROUP;
        if (extIndexInOut > 0) {
            ext[extIndexInOut - 1].base.next_extension = castToUint64(&ext[extIndexInOut]);
        }

        auto currentContextIndex = osContext.getDrmContextIds().size();

        const bool isPrimary = isPrimaryContext(osContext, deviceIndex);

        if (isPrimary) {
            XELOG(" -> multi group create\n");
            ext[extIndexInOut].value = getPrimaryContextProperties();
        } else {
            XELOG(" -> multi group secondary queue\n");
            // For MultiTile, match currently created context index with the primary context index
            ext[extIndexInOut].value = getPrimaryContextId(osContext, deviceIndex, currentContextIndex);
        }

        extIndexInOut++;
        if (osContext.isRootDevice()) {
            setContextPropertiesForRootDeviceContext(osContext, deviceIndex, extProperties, extIndexInOut);
        }

        UNRECOVERABLE_IF(extIndexInOut >= maxContextSetProperties);
        ext[extIndexInOut - 1].base.next_extension = castToUint64(&ext[extIndexInOut]);
        ext[extIndexInOut].base.name = DRM_XE_EXEC_QUEUE_EXTENSION_SET_PROPERTY;
        ext[extIndexInOut].property = DRM_XE_EXEC_QUEUE_SET_PROPERTY_MULTI_QUEUE_PRIORITY;
        ext[extIndexInOut].value = static_cast<uint32_t>(osContext.getHwPriority());

        PRINT_STRING(debugManager.flags.PrintSecondaryContextEngineInfo.get(), stdout, "DRM_XE_EXEC_QUEUE_SET_PROPERTY_MULTI_QUEUE_PRIORITY Context priority value = %d\n", static_cast<int>(ext[extIndexInOut].value));

        XELOG(" -> DRM_XE_EXEC_QUEUE_SET_PROPERTY_MULTI_QUEUE_PRIORITY value = %d\n", ext[extIndexInOut].value);
        extIndexInOut++;
    }
}

uint64_t IoctlHelperXe::getPrimaryContextProperties() const {
    return DRM_XE_MULTI_GROUP_CREATE;
}

uint32_t IoctlHelperXe::getPriorityValue(const OsContextLinux &osContext) {
    uint32_t priorityValue = 0;
    if (osContext.isHighPriority()) {
        priorityValue = 2;
    }
    return priorityValue;
}

bool IoctlHelperXe::setContextGroupPriority(uint32_t drmContextId, uint32_t hwPriority) {

    drm_xe_exec_queue_set_property setProperty{};
    setProperty.exec_queue_id = drmContextId;
    setProperty.property = DRM_XE_EXEC_QUEUE_SET_PROPERTY_MULTI_QUEUE_PRIORITY;
    setProperty.value = hwPriority;

    return IoctlHelper::ioctl(DrmIoctl::gemContextSetparam, &setProperty) == 0;
}

uint32_t IoctlHelperXe::getPrimaryContextId(const OsContextLinux &osContext, uint32_t deviceIndex, size_t contextIndex) {
    auto osContextLinuxPrimary = static_cast<const OsContextLinux *>(osContext.getPrimaryContext());
    UNRECOVERABLE_IF(nullptr == osContextLinuxPrimary);

    return osContextLinuxPrimary->getDrmContextIds()[contextIndex];
}

bool IoctlHelperXe::isPrimaryContext(const OsContextLinux &osContext, uint32_t deviceIndex) {
    return (nullptr == osContext.getPrimaryContext());
}

unsigned int IoctlHelperXe::getIoctlRequestValue(DrmIoctl ioctlRequest) const {
    XELOG(" -> IoctlHelperXe::%s 0x%x\n", NEO_FUNCTION_NAME, ioctlRequest);
    switch (ioctlRequest) {
    case DrmIoctl::gemClose:
        RETURN_ME(DRM_IOCTL_GEM_CLOSE);
    case DrmIoctl::gemVmCreate:
        RETURN_ME(DRM_IOCTL_XE_VM_CREATE);
    case DrmIoctl::gemVmDestroy:
        RETURN_ME(DRM_IOCTL_XE_VM_DESTROY);
    case DrmIoctl::gemMmapOffset:
        RETURN_ME(DRM_IOCTL_XE_GEM_MMAP_OFFSET);
    case DrmIoctl::gemCreate:
        RETURN_ME(DRM_IOCTL_XE_GEM_CREATE);
    case DrmIoctl::gemExecbuffer2:
        RETURN_ME(DRM_IOCTL_XE_EXEC);
    case DrmIoctl::gemVmBind:
        RETURN_ME(DRM_IOCTL_XE_VM_BIND);
    case DrmIoctl::gemVmAdvise:
        RETURN_ME(DRM_IOCTL_XE_MADVISE);
    case DrmIoctl::gemVmGetMemRangeAttr:
        RETURN_ME(DRM_IOCTL_XE_VM_QUERY_MEM_RANGE_ATTRS);
    case DrmIoctl::query:
        RETURN_ME(DRM_IOCTL_XE_DEVICE_QUERY);
    case DrmIoctl::gemContextCreateExt:
        RETURN_ME(DRM_IOCTL_XE_EXEC_QUEUE_CREATE);
    case DrmIoctl::gemContextDestroy:
        RETURN_ME(DRM_IOCTL_XE_EXEC_QUEUE_DESTROY);
    case DrmIoctl::gemContextSetparam:
        RETURN_ME(DRM_IOCTL_XE_EXEC_QUEUE_SET_PROPERTY);
    case DrmIoctl::gemWaitUserFence:
        RETURN_ME(DRM_IOCTL_XE_WAIT_USER_FENCE);
    case DrmIoctl::primeFdToHandle:
        RETURN_ME(DRM_IOCTL_PRIME_FD_TO_HANDLE);
    case DrmIoctl::primeHandleToFd:
        RETURN_ME(DRM_IOCTL_PRIME_HANDLE_TO_FD);
    case DrmIoctl::syncObjFdToHandle:
        RETURN_ME(DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE);
    case DrmIoctl::syncObjDestroy:
        RETURN_ME(DRM_IOCTL_SYNCOBJ_DESTROY);
    case DrmIoctl::syncObjWait:
        RETURN_ME(DRM_IOCTL_SYNCOBJ_WAIT);
    case DrmIoctl::syncObjSignal:
        RETURN_ME(DRM_IOCTL_SYNCOBJ_SIGNAL);
    case DrmIoctl::syncObjTimelineWait:
        RETURN_ME(DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT);
    case DrmIoctl::syncObjTimelineSignal:
        RETURN_ME(DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL);
    case DrmIoctl::queryContextHealth:
        RETURN_ME(DRM_IOCTL_XE_EXEC_QUEUE_GET_PROPERTY);
    case DrmIoctl::debuggerOpen:
    case DrmIoctl::metadataCreate:
    case DrmIoctl::metadataDestroy:
        return getIoctlRequestValueDebugger(ioctlRequest);
    case DrmIoctl::perfOpen:
    case DrmIoctl::perfEnable:
    case DrmIoctl::perfDisable:
    case DrmIoctl::perfQuery:
        return getIoctlRequestValuePerf(ioctlRequest);
    default:
        UNRECOVERABLE_IF(true);
        return 0;
    }
}

int IoctlHelperXe::ioctl(int fd, DrmIoctl request, void *arg) {
    return NEO::SysCalls::ioctl(fd, getIoctlRequestValue(request), arg);
}

bool IoctlHelperXe::checkIfIoctlReinvokeRequired(int error, DrmIoctl ioctlRequest) const {
    switch (ioctlRequest) {
    case DrmIoctl::debuggerOpen:
        return (error == EINTR || error == EAGAIN);
    default:
        break;
    }
    return IoctlHelper::checkIfIoctlReinvokeRequired(error, ioctlRequest);
}

std::string IoctlHelperXe::getIoctlString(DrmIoctl ioctlRequest) const {
    switch (ioctlRequest) {
    case DrmIoctl::gemClose:
        STRINGIFY_ME(DRM_IOCTL_GEM_CLOSE);
    case DrmIoctl::gemVmCreate:
        STRINGIFY_ME(DRM_IOCTL_XE_VM_CREATE);
    case DrmIoctl::gemVmDestroy:
        STRINGIFY_ME(DRM_IOCTL_XE_VM_DESTROY);
    case DrmIoctl::gemMmapOffset:
        STRINGIFY_ME(DRM_IOCTL_XE_GEM_MMAP_OFFSET);
    case DrmIoctl::gemCreate:
        STRINGIFY_ME(DRM_IOCTL_XE_GEM_CREATE);
    case DrmIoctl::gemVmAdvise:
        STRINGIFY_ME(DRM_IOCTL_XE_MADVISE);
    case DrmIoctl::gemExecbuffer2:
        STRINGIFY_ME(DRM_IOCTL_XE_EXEC);
    case DrmIoctl::gemVmBind:
        STRINGIFY_ME(DRM_IOCTL_XE_VM_BIND);
    case DrmIoctl::query:
        STRINGIFY_ME(DRM_IOCTL_XE_DEVICE_QUERY);
    case DrmIoctl::gemContextCreateExt:
        STRINGIFY_ME(DRM_IOCTL_XE_EXEC_QUEUE_CREATE);
    case DrmIoctl::gemContextDestroy:
        STRINGIFY_ME(DRM_IOCTL_XE_EXEC_QUEUE_DESTROY);
    case DrmIoctl::gemContextSetparam:
        STRINGIFY_ME(DRM_IOCTL_XE_EXEC_QUEUE_SET_PROPERTY);
    case DrmIoctl::gemWaitUserFence:
        STRINGIFY_ME(DRM_IOCTL_XE_WAIT_USER_FENCE);
    case DrmIoctl::primeFdToHandle:
        STRINGIFY_ME(DRM_IOCTL_PRIME_FD_TO_HANDLE);
    case DrmIoctl::primeHandleToFd:
        STRINGIFY_ME(DRM_IOCTL_PRIME_HANDLE_TO_FD);
    case DrmIoctl::syncObjFdToHandle:
        STRINGIFY_ME(DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE);
    case DrmIoctl::syncObjDestroy:
        STRINGIFY_ME(DRM_IOCTL_SYNCOBJ_DESTROY);
    case DrmIoctl::syncObjWait:
        STRINGIFY_ME(DRM_IOCTL_SYNCOBJ_WAIT);
    case DrmIoctl::syncObjSignal:
        STRINGIFY_ME(DRM_IOCTL_SYNCOBJ_SIGNAL);
    case DrmIoctl::syncObjTimelineWait:
        STRINGIFY_ME(DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT);
    case DrmIoctl::syncObjTimelineSignal:
        STRINGIFY_ME(DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL);
    case DrmIoctl::debuggerOpen:
        STRINGIFY_ME(DRM_IOCTL_XE_EUDEBUG_CONNECT);
    case DrmIoctl::metadataCreate:
        STRINGIFY_ME(DRM_IOCTL_XE_DEBUG_METADATA_CREATE);
    case DrmIoctl::metadataDestroy:
        STRINGIFY_ME(DRM_IOCTL_XE_DEBUG_METADATA_DESTROY);
    case DrmIoctl::queryContextHealth:
        STRINGIFY_ME(DRM_IOCTL_XE_EXEC_QUEUE_GET_PROPERTY);
    default:
        return "???";
    }
}

void *IoctlHelperXe::pciBarrierMmap() {
    GemMmapOffset mmapOffset = {};
    mmapOffset.flags = DRM_XE_MMAP_OFFSET_FLAG_PCI_BARRIER;
    auto ret = ioctl(DrmIoctl::gemMmapOffset, &mmapOffset);
    if (ret != 0) {
        return MAP_FAILED;
    }

    return SysCalls::mmap(NULL, MemoryConstants::pageSize, PROT_WRITE, MAP_SHARED, drm.getFileDescriptor(), static_cast<off_t>(mmapOffset.offset));
}

bool IoctlHelperXe::retrieveMmapOffsetForBufferObject(BufferObject &bo, uint64_t flags, uint64_t &offset) {
    GemMmapOffset mmapOffset = {};
    mmapOffset.handle = bo.peekHandle();

    auto &rootDeviceEnvironment = drm.getRootDeviceEnvironment();
    auto memoryManager = rootDeviceEnvironment.executionEnvironment.memoryManager.get();

    auto ret = ioctl(DrmIoctl::gemMmapOffset, &mmapOffset);
    if (ret != 0 && memoryManager->isLocalMemorySupported(bo.getRootDeviceIndex())) {
        mmapOffset.flags = flags;
        ret = ioctl(DrmIoctl::gemMmapOffset, &mmapOffset);
    }
    if (ret != 0) {
        int err = drm.getErrno();

        CREATE_DEBUG_STRING(str, "ioctl(%s) failed with %d. errno=%d(%s)\n",
                            getIoctlString(DrmIoctl::gemMmapOffset).c_str(), ret, err, strerror(err));
        drm.getRootDeviceEnvironment().executionEnvironment.setErrorDescription(std::string(str.get()));
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, str.get());
        DEBUG_BREAK_IF(true);

        return false;
    }

    offset = mmapOffset.offset;
    return true;
}

bool IoctlHelperXe::is2MBSizeAlignmentRequired(AllocationType allocationType) const {
    if (debugManager.flags.Disable2MBSizeAlignment.get()) {
        return false;
    }

    auto &rootDeviceEnvironment = drm.getRootDeviceEnvironment();
    auto hwInfo = rootDeviceEnvironment.getHardwareInfo();
    auto memoryManager = rootDeviceEnvironment.executionEnvironment.memoryManager.get();
    if (hwInfo->capabilityTable.isIntegratedDevice) {
        return memoryManager->isExternalAllocation(allocationType);
    }
    return false;
}

EuDebugInterfaceType IoctlHelperXe::getEuDebugInterfaceType() {
    return euDebugInterface->getInterfaceType();
}

} // namespace NEO
