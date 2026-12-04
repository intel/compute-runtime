/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/debug_settings/debug_settings_manager.h"

#include <level_zero/ze_api.h>
#include <level_zero/zet_api.h>

#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace L0::ExperimentalExtensions {

inline bool areDisabled() {
    return NEO::debugManager.flags.DisableExperimentalExtensions.get() > 0;
}

inline bool areStructuresDisabled() {
    return NEO::debugManager.flags.DisableExperimentalExtensions.get() == 1;
}

void printBlocked(const char *what, const char *name);
void printBlockedStructure(const char *action, const char *apiName, ze_structure_type_t stype);
void printBlockedStructure(const char *action, const char *apiName, zet_structure_type_t stype);

bool isExperimentalStructure(ze_structure_type_t stype);
bool isExperimentalStructure(zet_structure_type_t stype);

bool hasExperimentalInput(const char *apiName, const ze_base_desc_t *chain);
bool hasExperimentalInput(const char *apiName, const zet_base_desc_t *chain);
bool hasExperimentalInput(const char *apiName, const ze_host_mem_alloc_desc_t *hostDesc);

template <typename Structure>
bool hasExperimentalInput(const char *apiName, Structure *structure) {
    if constexpr (std::is_void_v<Structure>) {
        return hasExperimentalInput(apiName, static_cast<const ze_base_desc_t *>(structure));
    } else if constexpr (std::is_same_v<decltype(structure->stype), zet_structure_type_t>) {
        return hasExperimentalInput(apiName, reinterpret_cast<const zet_base_desc_t *>(structure));
    } else {
        return hasExperimentalInput(apiName, reinterpret_cast<const ze_base_desc_t *>(structure));
    }
}

template <typename BaseProperties>
class HiddenOutputStructures {
  public:
    HiddenOutputStructures(const char *apiName, BaseProperties *structure) {
        if (structure == nullptr) {
            return;
        }
        for (auto node = structure; node != nullptr; node = static_cast<BaseProperties *>(node->pNext)) {
            this->originalLinks.emplace_back(node, node->pNext);
        }
        auto lastKept = structure;
        for (auto node = static_cast<BaseProperties *>(structure->pNext); node != nullptr; node = static_cast<BaseProperties *>(node->pNext)) {
            if (isExperimentalStructure(node->stype)) {
                printBlockedStructure("hidden", apiName, node->stype);
                continue;
            }
            lastKept->pNext = node;
            lastKept = node;
        }
        lastKept->pNext = nullptr;
    }

    ~HiddenOutputStructures() {
        for (auto &[node, next] : this->originalLinks) {
            node->pNext = next;
        }
    }

    HiddenOutputStructures(const HiddenOutputStructures &) = delete;
    HiddenOutputStructures &operator=(const HiddenOutputStructures &) = delete;

  protected:
    std::vector<std::pair<BaseProperties *, void *>> originalLinks;
};

ze_result_t moduleCreate(ze_context_handle_t hContext, ze_device_handle_t hDevice, const ze_module_desc_t *desc,
                         ze_module_handle_t *phModule, ze_module_build_log_handle_t *phBuildLog);

template <typename Api, typename... Args>
ze_result_t callApi(const char *apiName, Api api, Args... args) {
    if (areDisabled()) {
        printBlocked("API", apiName);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    return api(args...);
}

template <size_t... inputIndices, typename Api, typename... Args>
ze_result_t callWithInput(const char *apiName, Api api, Args... args) {
    if (areStructuresDisabled()) {
        auto arguments = std::tie(args...);
        if ((hasExperimentalInput(apiName, std::get<inputIndices>(arguments)) || ...)) {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
    }
    return api(args...);
}

template <size_t outputIndex, typename Api, typename... Args>
ze_result_t callWithOutput(const char *apiName, Api api, Args... args) {
    if (!areStructuresDisabled()) {
        return api(args...);
    }
    auto output = std::get<outputIndex>(std::tie(args...));
    using BaseProperties = std::conditional_t<std::is_same_v<decltype(output->stype), zet_structure_type_t>, zet_base_properties_t, ze_base_properties_t>;
    HiddenOutputStructures<BaseProperties> hidden(apiName, reinterpret_cast<BaseProperties *>(output));
    return api(args...);
}

} // namespace L0::ExperimentalExtensions
