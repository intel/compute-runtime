/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/product_config_helper.h"

#include "shared/source/helpers/hw_info.h"

#include "device_ids_configs.h"
#include "igca_targets.h"
#include "platforms.h"

#include <charconv>

ProductConfigHelper::ProductConfigHelper() : deviceAotInfo({
#define DEVICE_CONFIG(productConfig, productFamily, deviceIds, aotFamily, release) {{AOT::productConfig}, NEO::hardwareInfoTable[productFamily], &NEO::deviceIds, AOT::aotFamily, AOT::release, {}, {}},
#include "product_config.inl"
#undef DEVICE_CONFIG
                                             }) {
    std::sort(deviceAotInfo.begin(), deviceAotInfo.end(), compareConfigs);
    initialize();
}

bool ProductConfigHelper::compareConfigs(DeviceAotInfo deviceAotInfo0, DeviceAotInfo deviceAotInfo1) {
    return deviceAotInfo0.aotConfig.value < deviceAotInfo1.aotConfig.value;
}

std::vector<DeviceAotInfo> &ProductConfigHelper::getDeviceAotInfo() {
    return deviceAotInfo;
}

bool ProductConfigHelper::getDeviceAotInfoForProductConfig(uint32_t config, DeviceAotInfo &out) const {
    auto ret = std::find_if(deviceAotInfo.begin(), deviceAotInfo.end(), findProductConfig(config));
    if (ret == deviceAotInfo.end()) {
        return false;
    }
    out = *ret;
    return true;
}

void ProductConfigHelper::adjustDeviceName(std::string &device) {
    std::transform(device.begin(), device.end(), device.begin(), ::tolower);

    auto findCore = device.find("_core");
    if (findCore != std::string::npos) {
        device = device.substr(0, findCore);
    }

    std::erase(device, '_');
}

void ProductConfigHelper::adjustClosedRangeDeviceLegacyAcronyms(std::string &rangeFromStr, std::string &rangeToStr) {
    // gen12lp is allowed for backwards compatibility, but it only functions as a release.
    // When gen12lp is used in a range with a family this function translates the family to a matching release
    bool isGen12lpAcronymPresent = (rangeFromStr == "gen12lp" || rangeToStr == "gen12lp");
    if (isGen12lpAcronymPresent) {
        auto &allSuppportedProducts = getDeviceAotInfo();

        auto adjustFamilyAcronymToRelease = [&](std::string &device) {
            AOT::FAMILY family = getFamilyFromDeviceName(device);
            if (family == AOT::UNKNOWN_FAMILY) {
                return;
            }
            auto latestReleaseInFamily = AOT::UNKNOWN_RELEASE;
            for (const auto &product : allSuppportedProducts) {
                if (product.family == family) {
                    latestReleaseInFamily = std::max(product.release, latestReleaseInFamily);
                }
            }
            device = getAcronymFromARelease(latestReleaseInFamily).str();
        };

        adjustFamilyAcronymToRelease(rangeFromStr);
        adjustFamilyAcronymToRelease(rangeToStr);
    }
}

AOT::PRODUCT_CONFIG ProductConfigHelper::getLastProductConfigFromFamilyName(AOT::FAMILY family) {
    uint32_t lastProduct = AOT::UNKNOWN_ISA;
    for (const auto &device : deviceAotInfo) {
        if (device.family == family) {
            lastProduct = device.aotConfig.value;
        }
    }
    return static_cast<AOT::PRODUCT_CONFIG>(lastProduct);
}

AOT::PRODUCT_CONFIG ProductConfigHelper::getLastProductConfigFromReleaseName(AOT::RELEASE release) {
    uint32_t lastProduct = AOT::UNKNOWN_ISA;
    for (const auto &device : deviceAotInfo) {
        if (device.release == release) {
            lastProduct = device.aotConfig.value;
        }
    }
    return static_cast<AOT::PRODUCT_CONFIG>(lastProduct);
}

NEO::ConstStringRef ProductConfigHelper::getAcronymFromAFamily(AOT::FAMILY family) {
    for (const auto &[acronym, value] : AOT::familyAcronyms) {
        if (value == family) {
            return NEO::ConstStringRef(acronym);
        }
    }
    return {};
}

NEO::ConstStringRef ProductConfigHelper::getAcronymFromARelease(AOT::RELEASE release) {
    for (const auto &[acronym, value] : AOT::releaseAcronyms) {
        if (value == release) {
            return NEO::ConstStringRef(acronym);
        }
    }
    return {};
}

AOT::RELEASE ProductConfigHelper::getReleaseFromDeviceName(const std::string &device) const {
    auto it = std::find_if(AOT::releaseAcronyms.begin(), AOT::releaseAcronyms.end(), findMapAcronymWithoutDash(device));
    if (it == AOT::releaseAcronyms.end()) {
        return AOT::UNKNOWN_RELEASE;
    }
    return isSupportedRelease(it->second) ? it->second : AOT::UNKNOWN_RELEASE;
}

AOT::FAMILY ProductConfigHelper::getFamilyFromDeviceName(const std::string &device) const {
    auto it = std::find_if(AOT::familyAcronyms.begin(), AOT::familyAcronyms.end(), findMapAcronymWithoutDash(device));
    if (it == AOT::familyAcronyms.end()) {
        return AOT::UNKNOWN_FAMILY;
    }
    return isSupportedFamily(it->second) ? it->second : AOT::UNKNOWN_FAMILY;
}

const std::string ProductConfigHelper::getAcronymForProductConfig(uint32_t config) const {
    auto it = std::find_if(deviceAotInfo.begin(), deviceAotInfo.end(), findProductConfig(config));
    if (it == deviceAotInfo.end()) {
        return {};
    }
    if (!it->deviceAcronyms.empty()) {
        return it->deviceAcronyms.front().str();
    } else if (!it->rtlIdAcronyms.empty()) {
        return it->rtlIdAcronyms.front().str();
    } else {
        return parseMajorMinorRevisionValue(it->aotConfig);
    }
}

uint32_t ProductConfigHelper::getDeviceIdFromIpVersion(uint32_t ipVersion) const {
    auto it = std::find_if(deviceAotInfo.begin(), deviceAotInfo.end(), findProductConfig(ipVersion));
    if (it != deviceAotInfo.end()) {
        return it->deviceIds->front();
    }

    auto compatibilityMappingIt = AOT::compatibilityMapping.find(static_cast<AOT::PRODUCT_CONFIG>(ipVersion));
    if (compatibilityMappingIt != AOT::compatibilityMapping.end()) {
        for (const auto &compatibleConfig : compatibilityMappingIt->second) {
            auto compatibleIt = std::find_if(deviceAotInfo.begin(), deviceAotInfo.end(), findProductConfig(compatibleConfig));
            if (compatibleIt != deviceAotInfo.end()) {
                return compatibleIt->deviceIds->front();
            }
        }
    }

    return 0;
}

bool ProductConfigHelper::isSupportedFamily(uint32_t family) const {
    if (family == AOT::UNKNOWN_FAMILY) {
        return false;
    }
    return std::any_of(deviceAotInfo.begin(), deviceAotInfo.end(), findFamily(family));
}

bool ProductConfigHelper::isSupportedRelease(uint32_t release) const {
    if (release == AOT::UNKNOWN_RELEASE) {
        return false;
    }
    return std::any_of(deviceAotInfo.begin(), deviceAotInfo.end(), findRelease(release));
}

bool ProductConfigHelper::isSupportedProductConfig(uint32_t config) const {
    if (config == AOT::UNKNOWN_ISA) {
        return false;
    }
    return std::any_of(deviceAotInfo.begin(), deviceAotInfo.end(), findProductConfig(config));
}

AOT::PRODUCT_CONFIG ProductConfigHelper::getProductConfigFromDeviceName(const std::string &device) const {
    uint32_t config = AOT::UNKNOWN_ISA;
    if (device.find('.') != std::string::npos) {
        config = getProductConfigFromVersionValue(device);
    } else if (std::all_of(device.begin(), device.end(), (::isdigit))) {
        config = static_cast<uint32_t>(std::stoul(device));
    } else {
        config = getProductConfigFromAcronym(device);
    }

    if (!isSupportedProductConfig(config)) {
        return AOT::UNKNOWN_ISA;
    }

    return static_cast<AOT::PRODUCT_CONFIG>(config);
}

std::vector<NEO::ConstStringRef> ProductConfigHelper::getRepresentativeProductAcronyms() {
    std::vector<NEO::ConstStringRef> enabledAcronyms{};
    for (const auto &device : deviceAotInfo) {
        if (!device.deviceAcronyms.empty()) {
            enabledAcronyms.push_back(device.deviceAcronyms.front());
        } else if (!device.rtlIdAcronyms.empty()) {
            enabledAcronyms.push_back(device.rtlIdAcronyms.front());
        }
    }

    return enabledAcronyms;
}

std::vector<NEO::ConstStringRef> ProductConfigHelper::getReleasesAcronyms() {
    std::vector<NEO::ConstStringRef> ret;
    for (const auto &[acronym, value] : AOT::releaseAcronyms) {
        if (std::any_of(deviceAotInfo.begin(), deviceAotInfo.end(), findRelease(value))) {
            ret.push_back(NEO::ConstStringRef(acronym));
        }
    }
    return ret;
}

std::vector<NEO::ConstStringRef> ProductConfigHelper::getFamiliesAcronyms() {
    std::vector<NEO::ConstStringRef> enabledAcronyms;
    for (const auto &[acronym, value] : AOT::familyAcronyms) {
        if (std::any_of(deviceAotInfo.begin(), deviceAotInfo.end(), findFamily(value))) {
            enabledAcronyms.push_back(NEO::ConstStringRef(acronym));
        }
    }
    return enabledAcronyms;
}

std::vector<NEO::ConstStringRef> ProductConfigHelper::getDeviceAcronyms() {
    std::vector<NEO::ConstStringRef> allSupportedAcronyms{};
    for (const auto &device : AOT::deviceAcronyms) {
        allSupportedAcronyms.push_back(NEO::ConstStringRef(device.first));
    }
    return allSupportedAcronyms;
}

std::vector<NEO::ConstStringRef> ProductConfigHelper::getAllProductAcronyms() {
    std::vector<NEO::ConstStringRef> allSupportedAcronyms{};
    for (const auto &device : deviceAotInfo) {
        allSupportedAcronyms.insert(allSupportedAcronyms.end(), device.deviceAcronyms.begin(), device.deviceAcronyms.end());
        allSupportedAcronyms.insert(allSupportedAcronyms.end(), device.rtlIdAcronyms.begin(), device.rtlIdAcronyms.end());
    }
    return allSupportedAcronyms;
}

PRODUCT_FAMILY ProductConfigHelper::getProductFamilyFromDeviceName(const std::string &device) const {
    std::vector<DeviceAotInfo>::const_iterator it;
    if (device.find('.') != std::string::npos) {
        it = std::find_if(deviceAotInfo.begin(), deviceAotInfo.end(), findProductConfig(getProductConfigFromVersionValue(device)));
    } else {
        it = std::find_if(deviceAotInfo.begin(), deviceAotInfo.end(), findAcronym(device));
    }
    if (it != deviceAotInfo.end()) {
        return it->hwInfo->platform.eProductFamily;
    }
    return IGFX_UNKNOWN;
}

std::vector<NEO::ConstStringRef> ProductConfigHelper::getDeprecatedAcronyms() {
    std::vector<NEO::ConstStringRef> prefixes{}, deprecatedAcronyms{};
    for (int j = 0; j < NEO::maxProductEnumValue; j++) {
        if (NEO::hardwarePrefix[j] == nullptr) {
            continue;
        }
        prefixes.push_back(NEO::hardwarePrefix[j]);
    }

    for (const auto &prefix : prefixes) {
        std::string prefixCopy = prefix.str();
        ProductConfigHelper::adjustDeviceName(prefixCopy);

        if (std::any_of(deviceAotInfo.begin(), deviceAotInfo.end(), findAcronym(prefixCopy))) {
            continue;
        }
        deprecatedAcronyms.push_back(prefix);
    }
    return deprecatedAcronyms;
}

std::string ProductConfigHelper::parseMajorMinorRevisionValue(NEO::HardwareIpVersion config) {
    std::stringstream stringConfig;
    stringConfig << config.architecture << "." << config.release << "." << config.revision;
    return stringConfig.str();
}

std::string ProductConfigHelper::parseMajorMinorValue(NEO::HardwareIpVersion config) {
    std::stringstream stringConfig;
    stringConfig << config.architecture << "." << config.release;
    return stringConfig.str();
}

int ProductConfigHelper::parseProductConfigFromString(const std::string &device, size_t begin, size_t end) {
    if (begin == end) {
        return ConfigStatus::MismatchedValue;
    }
    if (end == std::string::npos) {
        if (!std::all_of(device.begin() + begin, device.end(), (::isdigit))) {
            return ConfigStatus::MismatchedValue;
        }
        return std::stoi(device.substr(begin, device.size() - begin));
    } else {
        if (!std::all_of(device.begin() + begin, device.begin() + end, (::isdigit))) {
            return ConfigStatus::MismatchedValue;
        }
        return std::stoi(device.substr(begin, end - begin));
    }
}

uint32_t ProductConfigHelper::getProductConfigFromVersionValue(const std::string &device) {
    auto majorPos = device.find('.');
    auto major = parseProductConfigFromString(device, 0, majorPos);
    if (major == ConfigStatus::MismatchedValue || majorPos == std::string::npos) {
        return AOT::UNKNOWN_ISA;
    }

    auto minorPos = device.find('.', ++majorPos);
    auto minor = parseProductConfigFromString(device, majorPos, minorPos);

    if (minor == ConfigStatus::MismatchedValue || minorPos == std::string::npos) {
        return AOT::UNKNOWN_ISA;
    }

    auto revision = parseProductConfigFromString(device, minorPos + 1, device.size());
    if (revision == ConfigStatus::MismatchedValue) {
        return AOT::UNKNOWN_ISA;
    }

    NEO::HardwareIpVersion product = {0};
    product.architecture = major;
    product.release = minor;
    product.revision = revision;

    return product.value;
}
void ProductConfigHelper::initialize() {
    for (auto &device : deviceAotInfo) {
        for (const auto &[acronym, value] : AOT::deviceAcronyms) {
            if (value == device.aotConfig.value) {
                device.deviceAcronyms.push_back(NEO::ConstStringRef(acronym));
            }
        }

        for (const auto &[acronym, value] : AOT::rtlIdAcronyms) {
            if (value == device.aotConfig.value) {
                device.rtlIdAcronyms.push_back(NEO::ConstStringRef(acronym));
            }
        }

        for (const auto &[acronym, value] : AOT::genericIdAcronyms) {
            if (value == device.aotConfig.value) {
                device.deviceAcronyms.push_back(NEO::ConstStringRef(acronym));
            }
        }
    }
}

AOT::PRODUCT_CONFIG ProductConfigHelper::getProductConfigFromAcronym(const std::string &device) {
    auto deviceAcronymIt = std::find_if(AOT::deviceAcronyms.begin(), AOT::deviceAcronyms.end(), findMapAcronymWithoutDash(device));
    if (deviceAcronymIt != AOT::deviceAcronyms.end()) {
        return deviceAcronymIt->second;
    }

    auto rtlIdAcronymIt = std::find_if(AOT::rtlIdAcronyms.begin(), AOT::rtlIdAcronyms.end(), findMapAcronymWithoutDash(device));
    if (rtlIdAcronymIt != AOT::rtlIdAcronyms.end()) {
        return rtlIdAcronymIt->second;
    }

    auto genericIdAcronymIt = std::find_if(AOT::genericIdAcronyms.begin(), AOT::genericIdAcronyms.end(), findMapAcronymWithoutDash(device));
    if (genericIdAcronymIt != AOT::genericIdAcronyms.end()) {
        return genericIdAcronymIt->second;
    }
    return AOT::UNKNOWN_ISA;
}

const std::map<AOT::PRODUCT_CONFIG, std::vector<AOT::PRODUCT_CONFIG>> &ProductConfigHelper::getInvertedCompatibilityMapping() {
    static const std::map<AOT::PRODUCT_CONFIG, std::vector<AOT::PRODUCT_CONFIG>> invertedMapping = []() {
        std::map<AOT::PRODUCT_CONFIG, std::vector<AOT::PRODUCT_CONFIG>> inverted;

        for (const auto &[targetConfig, compatibleConfigs] : AOT::compatibilityMapping) {
            for (const auto &compatConfig : compatibleConfigs) {
                inverted[compatConfig].push_back(targetConfig);
            }
        }

        return inverted;
    }();

    return invertedMapping;
}

std::vector<std::string> ProductConfigHelper::getCompatibilityFallbackProductAbbreviations(AOT::PRODUCT_CONFIG requestedConfig) {
    std::vector<std::string> result;

    const auto &invertedMapping = getInvertedCompatibilityMapping();

    auto it = invertedMapping.find(requestedConfig);
    if (it != invertedMapping.end()) {
        for (const auto &compatConfig : it->second) {
            for (const auto &acronymEntry : AOT::deviceAcronyms) {
                if (acronymEntry.second == compatConfig) {
                    std::string name = acronymEntry.first;
                    if (auto pos = name.find('-'); pos != std::string::npos) {
                        name = name.substr(0, pos);
                    }
                    if (std::find(result.begin(), result.end(), name) == result.end()) {
                        result.push_back(std::move(name));
                    }
                    break;
                }
            }
        }
    }

    return result;
}

static_assert(IgcaFeatureSet::compute == AOT::IGCA_FEATURE_SET_COMPUTE);
static_assert(IgcaFeatureSet::render == AOT::IGCA_FEATURE_SET_RENDER);
static_assert(IgcaFeatureSet::exact == AOT::IGCA_FEATURE_SET_EXACT);

bool ProductConfigHelper::getIgcaTarget(NEO::HardwareIpVersion ipVersion, IgcaTarget &igcaTarget) {
    NEO::HardwareIpVersion productIpVersion(0u);
    productIpVersion.architecture = ipVersion.architecture;
    productIpVersion.release = ipVersion.release;
    auto igcaTargetIt = AOT::igcaProductTargets.find(static_cast<AOT::IgcaProduct>(productIpVersion.value));
    if (igcaTargetIt == AOT::igcaProductTargets.end()) {
        return false;
    }
    igcaTarget.target = igcaTargetIt->second >> AOT::igcaTargetVersionShift;
    igcaTarget.featureSets = igcaTargetIt->second & AOT::igcaTargetFeatureSetMask;
    return true;
}

IgcaTarget ProductConfigHelper::parseIgcaTarget(std::string_view igcaTargetName) {
    IgcaTarget igcaTarget{};
    const auto igcaTargetNameEnd = igcaTargetName.data() + igcaTargetName.size();
    auto [featureSet, error] = std::from_chars(igcaTargetName.data(), igcaTargetNameEnd, igcaTarget.target);
    if ((std::errc() != error) || (0u == igcaTarget.target)) {
        return {};
    }
    for (; featureSet != igcaTargetNameEnd; ++featureSet) {
        const auto flag = ('c' == *featureSet)   ? IgcaFeatureSet::compute
                          : ('r' == *featureSet) ? IgcaFeatureSet::render
                          : ('a' == *featureSet) ? IgcaFeatureSet::exact
                                                 : 0u;
        // Each letter at most once, and 'a' only at the end.
        if ((0u == flag) || (0u != (igcaTarget.featureSets & (flag | IgcaFeatureSet::exact)))) {
            return {};
        }
        igcaTarget.featureSets |= flag;
    }
    if (IgcaFeatureSet::exact == igcaTarget.featureSets) {
        return {};
    }
    return igcaTarget;
}

bool ProductConfigHelper::isIgcaTargetCompatible(const IgcaTarget &moduleIgcaTarget, const IgcaTarget &deviceIgcaTarget) {
    if (0u == moduleIgcaTarget.target) {
        return true;
    }
    if (0u != (moduleIgcaTarget.featureSets & ~IgcaFeatureSet::exact & ~deviceIgcaTarget.featureSets)) {
        return false;
    }
    if (0u != (moduleIgcaTarget.featureSets & IgcaFeatureSet::exact)) {
        return moduleIgcaTarget.target == deviceIgcaTarget.target;
    }
    return moduleIgcaTarget.target <= deviceIgcaTarget.target;
}
