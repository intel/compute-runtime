/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "offline_compiler.h"

#include "shared/offline_compiler/source/ocloc_api.h"
#include "shared/offline_compiler/source/ocloc_arg_helper.h"
#include "shared/offline_compiler/source/ocloc_fatbinary.h"
#include "shared/offline_compiler/source/ocloc_fcl_facade.h"
#include "shared/offline_compiler/source/ocloc_igc_facade.h"
#include "shared/offline_compiler/source/ocloc_supported_devices_helper.h"
#include "shared/offline_compiler/source/queries.h"
#include "shared/offline_compiler/source/utilities/get_git_version_info.h"
#include "shared/source/compiler_interface/compiler_cache.h"
#include "shared/source/compiler_interface/compiler_options.h"
#include "shared/source/compiler_interface/default_cache_config.h"
#include "shared/source/compiler_interface/intermediate_representations.h"
#include "shared/source/compiler_interface/oclc_extensions.h"
#include "shared/source/compiler_interface/spirv_capabilities_parser.h"
#include "shared/source/compiler_interface/tokenized_string.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device_binary_format/device_binary_formats.h"
#include "shared/source/device_binary_format/elf/elf_encoder.h"
#include "shared/source/device_binary_format/elf/ocl_elf.h"
#include "shared/source/helpers/compiler_options_parser.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/file_io.h"
#include "shared/source/helpers/hash.h"
#include "shared/source/helpers/string.h"
#include "shared/source/helpers/validators.h"
#include "shared/source/utilities/io_functions.h"
#include "shared/source/utilities/span_helper.h"

#include "platforms.h"

#include <filesystem>
#include <iomanip>
#include <iterator>
#include <list>
#include <map>
#include <set>

namespace NEO {

namespace {

std::string prefixNonEmptyLines(const std::string &log, ConstStringRef deviceName) {
    if (log.empty()) {
        return log;
    }

    const auto prefix = "[" + deviceName.str() + "] ";

    std::string prefixedLog;
    prefixedLog.reserve(log.size() + prefix.size());

    size_t lineStart = 0;
    while (lineStart < log.size()) {
        const auto newlinePos = log.find('\n', lineStart);
        const auto lineEnd = newlinePos == std::string::npos ? log.size() : newlinePos;
        const auto lineLength = lineEnd - lineStart;
        const bool emptyLine = lineLength == 0 || (lineLength == 1 && log[lineStart] == '\r');

        if (!emptyLine) {
            prefixedLog.append(prefix);
        }
        prefixedLog.append(log, lineStart, lineLength);

        if (newlinePos == std::string::npos) {
            break;
        }
        prefixedLog.push_back('\n');
        lineStart = newlinePos + 1;
    }

    return prefixedLog;
}

} // namespace

std::string convertToPascalCase(const std::string &inString) {
    std::string outString;
    bool capitalize = true;

    for (unsigned int i = 0; i < inString.length(); i++) {
        if (isalpha(inString[i]) && capitalize == true) {
            outString += toupper(inString[i]);
            capitalize = false;
        } else if (inString[i] == '_') {
            capitalize = true;
        } else {
            outString += inString[i];
        }
    }
    return outString;
}

std::string getDeprecatedDevices(OclocArgHelper *helper) {
    auto acronyms = helper->productConfigHelper->getDeprecatedAcronyms();
    return helper->createStringForArgs(acronyms);
}

std::string getSupportedDevices(OclocArgHelper *helper) {
    auto devices = helper->productConfigHelper->getAllProductAcronyms();
    auto families = helper->productConfigHelper->getFamiliesAcronyms();
    auto releases = helper->productConfigHelper->getReleasesAcronyms();
    auto familiesAndReleases = helper->getArgsWithoutDuplicate(families, releases);

    return helper->createStringForArgs(devices, familiesAndReleases);
}

OfflineCompiler::OfflineCompiler() = default;
OfflineCompiler::~OfflineCompiler() {
    pBuildInfo.reset();
    delete[] irBinary;
    delete[] genBinary;
    delete[] debugDataBinary;
}

OfflineCompiler *OfflineCompiler::create(size_t numArgs, const std::vector<std::string> &allArgs, bool dumpFiles, int &retVal, OclocArgHelper *helper) {
    retVal = OCLOC_SUCCESS;
    auto pOffCompiler = new OfflineCompiler();

    pOffCompiler->argHelper = helper;
    pOffCompiler->fclFacade = std::make_unique<OclocFclFacade>(helper);
    pOffCompiler->igcFacade = std::make_unique<OclocIgcFacade>(helper);
    retVal = pOffCompiler->initialize(numArgs, allArgs, dumpFiles);
    if (pOffCompiler->useIgcAsFcl()) {
        pOffCompiler->fclFacade = std::make_unique<OclocIgcAsFcl>(helper);
    }

    if (retVal != OCLOC_SUCCESS) {
        delete pOffCompiler;
        pOffCompiler = nullptr;
    }

    return pOffCompiler;
}

void printQueryHelp(OclocArgHelper *helper) {
    helper->printf(OfflineCompiler::queryHelp.data());
}

NameVersionPair::NameVersionPair(ConstStringRef name, unsigned int version) {
    this->version = version;
    this->name[OCLOC_NAME_VERSION_MAX_NAME_SIZE - 1] = '\0';
    strncpy_s(this->name, sizeof(this->name), name.data(), name.size());
};

std::pair<int, std::vector<NameVersionPair>> OfflineCompiler::getExtensions(ConstStringRef product, bool needVersions, OclocArgHelper *helper) {
    std::vector<NameVersionPair> ret;
    std::vector<std::string> args;
    args.push_back("ocloc");
    args.push_back("-device");
    args.push_back(product.str());
    int retVal = OCLOC_SUCCESS;
    std::unique_ptr<OfflineCompiler> compiler{OfflineCompiler::create(args.size(), args, true, retVal, helper)};
    if (nullptr == compiler) {
        return {retVal, {}};
    }
    auto extensionsStr = compiler->compilerProductHelper->getDeviceExtensions(compiler->hwInfo);
    auto extensions = NEO::CompilerOptions::tokenize(extensionsStr, ' ');
    ret.reserve(extensions.size());
    for (const auto &ext : extensions) {
        unsigned int version = 0;
        if (needVersions) {
            version = NEO::getOclCExtensionVersion(ext, CL_MAKE_VERSION(1u, 0, 0));
        }
        ret.emplace_back(ext, version);
    }
    return {OCLOC_SUCCESS, std::move(ret)};
}

std::pair<int, std::vector<NameVersionPair>> OfflineCompiler::getOpenCLCVersions(ConstStringRef product, OclocArgHelper *helper) {
    std::vector<std::string> args;
    args.push_back("ocloc");
    args.push_back("-device");
    args.push_back(product.str());
    int retVal = OCLOC_SUCCESS;
    std::unique_ptr<OfflineCompiler> compiler{OfflineCompiler::create(args.size(), args, true, retVal, helper)};
    if (nullptr == compiler) {
        return {retVal, {}};
    }

    auto deviceOpenCLCVersions = compiler->compilerProductHelper->getDeviceOpenCLCVersions({});
    NameVersionPair openClCVersion{"OpenCL C", 0};

    std::vector<NameVersionPair> allSupportedVersions;
    for (auto &ver : deviceOpenCLCVersions) {
        openClCVersion.version = CL_MAKE_VERSION(ver.major, ver.minor, 0);
        allSupportedVersions.push_back(openClCVersion);
    }
    return {OCLOC_SUCCESS, std::move(allSupportedVersions)};
}

std::pair<int, std::vector<NameVersionPair>> OfflineCompiler::getOpenCLCFeatures(ConstStringRef product, OclocArgHelper *helper) {
    std::vector<std::string> args;
    args.push_back("ocloc");
    args.push_back("-device");
    args.push_back(product.str());
    int retVal = OCLOC_SUCCESS;
    std::unique_ptr<OfflineCompiler> compiler{OfflineCompiler::create(args.size(), args, true, retVal, helper)};
    if (nullptr == compiler) {
        return {retVal, {}};
    }

    OpenClCFeaturesContainer availableFeatures;
    NEO::getOpenclCFeaturesList(compiler->getHardwareInfo(), availableFeatures);

    std::vector<NameVersionPair> allSupportedFeatures;
    for (auto &feature : availableFeatures) {
        allSupportedFeatures.emplace_back(feature.name, feature.version);
    }
    return {OCLOC_SUCCESS, std::move(allSupportedFeatures)};
}

std::pair<int, std::vector<NameVersionPair>> OfflineCompiler::getSpirvExtensions(ConstStringRef product, OclocArgHelper *helper) {
    std::vector<std::string> args{"ocloc", "-device", product.str()};
    int retVal = OCLOC_SUCCESS;
    std::unique_ptr<OfflineCompiler> compiler{OfflineCompiler::create(args.size(), args, true, retVal, helper)};
    if (nullptr == compiler) {
        return {retVal, {}};
    }
    retVal = compiler->igcFacade->initialize(compiler->hwInfo);
    if (OCLOC_SUCCESS != retVal) {
        return {retVal, {}};
    }

    const auto yaml = compiler->igcFacade->getSpirvExtensionsYAML();
    if (yaml.empty()) {
        return {OCLOC_SUCCESS, {}};
    }

    std::vector<SpirvExtensionInfo> extensions;
    std::string errReason;
    std::string warning;
    if (!SpirvCapabilitiesParser::parseSpirvExtensionsYAML(yaml, extensions, errReason, warning)) {
        helper->printf("Error! Cannot parse SPIR-V extensions reported by IGC:\n%s", errReason.c_str());
        return {OCLOC_OUT_OF_HOST_MEMORY, {}};
    }
    if (!warning.empty()) {
        helper->printf("Warning! Issues found while parsing SPIR-V extensions reported by IGC:\n%s", warning.c_str());
    }

    std::vector<NameVersionPair> spirvExtensions;
    spirvExtensions.reserve(extensions.size());
    for (const auto &extension : extensions) {
        spirvExtensions.emplace_back(extension.name, 0);
    }
    return {OCLOC_SUCCESS, std::move(spirvExtensions)};
}

std::vector<NameVersionPair> getCommonNameVersion(const std::vector<std::vector<NameVersionPair>> &perTarget) {
    std::vector<NameVersionPair> commonExtensionsVec;
    if (perTarget.size() == 1) {
        commonExtensionsVec = perTarget[0];
    } else {
        std::map<std::string, std::map<unsigned int, int>> allExtensions;
        for (const auto &targetExt : perTarget) {
            for (const auto &ext : targetExt) {
                ++allExtensions[ext.name][ext.version];
            }
        }
        int numTargets = static_cast<int>(perTarget.size());
        for (const auto &extScore : allExtensions) {
            for (const auto &version : extScore.second) {
                if ((version.second == numTargets)) {
                    commonExtensionsVec.emplace_back(ConstStringRef(extScore.first), version.first);
                }
            }
        }
    }
    return commonExtensionsVec;
}

template <typename GetPerProductT>
std::pair<int, std::vector<NameVersionPair>> getCommonNameVersionForProducts(const std::vector<ConstStringRef> &products, GetPerProductT getPerProduct, OclocArgHelper *helper) {
    std::vector<std::vector<NameVersionPair>> perTarget;
    perTarget.reserve(products.size());
    for (const auto &product : products) {
        auto [retVal, nameVersions] = getPerProduct(product, helper);
        if (OCLOC_SUCCESS != retVal) {
            return {retVal, {}};
        }
        perTarget.push_back(std::move(nameVersions));
    }

    return {OCLOC_SUCCESS, getCommonNameVersion(perTarget)};
}

std::pair<int, std::vector<NameVersionPair>> getExtensionsWithoutVersions(ConstStringRef product, OclocArgHelper *helper) {
    return OfflineCompiler::getExtensions(product, false, helper);
}

std::pair<int, std::vector<NameVersionPair>> getExtensionsWithVersions(ConstStringRef product, OclocArgHelper *helper) {
    return OfflineCompiler::getExtensions(product, true, helper);
}

std::string formatNameVersionString(std::vector<NameVersionPair> extensions, bool needVersions) {
    std::vector<std::string> formatedExtensions;
    formatedExtensions.reserve(extensions.size());
    for (const auto &ext : extensions) {
        formatedExtensions.push_back({});
        auto it = formatedExtensions.rbegin();
        bool needsQuoutes = (nullptr != strchr(ext.name, ' '));
        it->reserve(strnlen_s(ext.name, sizeof(ext.name)) + (needsQuoutes ? 2 : 0) + (needVersions ? 16 : 0));
        if (needsQuoutes) {
            it->append("\"");
        }
        it->append(ext.name);
        if (needsQuoutes) {
            it->append("\"");
        }
        if (needVersions) {
            it->append(":");
            it->append(std::to_string(CL_VERSION_MAJOR(ext.version)));
            it->append(".");
            it->append(std::to_string(CL_VERSION_MINOR(ext.version)));
            it->append(".");
            it->append(std::to_string(CL_VERSION_PATCH(ext.version)));
        }
    }
    return ConstStringRef(" ").join(formatedExtensions);
}

int OfflineCompiler::query(size_t numArgs, const std::vector<std::string> &allArgs, OclocArgHelper *helper) {
    if (allArgs.size() < 3) {
        helper->printf("Error: Invalid command line. Expected ocloc query <argument>. See ocloc query --help\n");
        return OCLOC_INVALID_COMMAND_LINE;
    }

    Ocloc::SupportedDevicesMode supportedDevicesMode = Ocloc::SupportedDevicesMode::concat;

    std::vector<ConstStringRef> targetProducts;
    std::vector<Queries::QueryType> queries;
    auto argIt = allArgs.begin() + 2;
    std::string deviceArg = "*";
    while (argIt != allArgs.end()) {
        if ("-device" == *argIt) {
            if (argIt + 1 == allArgs.end()) {
                helper->printf("Error: Invalid command line : -device must be followed by device name\n");
                return OCLOC_INVALID_COMMAND_LINE;
            }
            ++argIt;
            deviceArg = *argIt;
        } else if (Queries::queryNeoRevision == *argIt) {
            queries.push_back(Queries::QueryType::neoRevision);
        } else if (Queries::queryOCLDriverVersion == *argIt) {
            queries.push_back(Queries::QueryType::oclDriverVersion);
        } else if (Queries::queryIgcRevision == *argIt) {
            queries.push_back(Queries::QueryType::igcRevision);
        } else if (Queries::queryOCLDeviceExtensions == *argIt) {
            queries.push_back(Queries::QueryType::oclDeviceExtensions);
        } else if (Queries::queryOCLDeviceExtensionsWithVersion == *argIt) {
            queries.push_back(Queries::QueryType::oclDeviceExtensionsWithVersion);
        } else if (Queries::queryOCLDeviceProfile == *argIt) {
            queries.push_back(Queries::QueryType::oclDeviceProfile);
        } else if (Queries::queryOCLDeviceOpenCLCAllVersions == *argIt) {
            queries.push_back(Queries::QueryType::oclDeviceOpenCLCAllVersions);
        } else if (Queries::queryOCLDeviceOpenCLCFeatures == *argIt) {
            queries.push_back(Queries::QueryType::oclDeviceOpenCLCFeatures);
        } else if (Queries::querySpirvExtensions == *argIt) {
            queries.push_back(Queries::QueryType::spirvExtensions);
        } else if (Queries::querySupportedDevices == *argIt) {
            queries.push_back(Queries::QueryType::supportedDevices);
            if (argIt + 1 != allArgs.end()) {
                auto newMode = Ocloc::parseSupportedDevicesMode(*(argIt + 1));
                if (newMode != Ocloc::SupportedDevicesMode::unknown) {
                    supportedDevicesMode = newMode;
                    ++argIt;
                }
            }
        } else if ("--help" == *argIt || "-h" == *argIt) {
            printQueryHelp(helper);
            return 0;
        } else {
            helper->printf("Error: Invalid command line.\nUnknown argument %s\n", argIt->c_str());
            return OCLOC_INVALID_COMMAND_LINE;
        }

        ++argIt;
    }

    if (NEO::requestedFatBinary(deviceArg, helper)) {
        targetProducts = NEO::getTargetProductsForFatbinary(deviceArg, helper);
        if (targetProducts.empty()) {
            return OCLOC_INVALID_DEVICE;
        }
    } else {
        targetProducts.push_back(deviceArg);
    }

    for (const auto &queryType : queries) {
        switch (queryType) {
        default:
            helper->printf("Error: Invalid command line. See ocloc query --help\n");
            break;
        case Queries::QueryType::neoRevision: {
            auto revision = NEO::getRevision();
            helper->saveOutput(Queries::queryNeoRevision.str(), revision.c_str(), revision.size() + 1);
            helper->printf("%s\n", revision.c_str());
        } break;
        case Queries::QueryType::oclDriverVersion: {
            auto driverVersion = NEO::getOclDriverVersion();
            helper->saveOutput(Queries::queryOCLDriverVersion.str(), driverVersion.c_str(), driverVersion.size() + 1);
            helper->printf("%s\n", driverVersion.c_str());
        } break;
        case Queries::QueryType::igcRevision: {
            auto igcFacade = std::make_unique<OclocIgcFacade>(helper);
            NEO::HardwareInfo hwInfo{};
            auto initResult = igcFacade->initialize(hwInfo);
            if (initResult == OCLOC_SUCCESS) {
                auto igcRev = igcFacade->getIgcRevision();
                helper->saveOutput(Queries::queryIgcRevision.str(), igcRev, strlen(igcRev) + 1);
                helper->printf("%s\n", igcRev);
            }
        } break;
        case Queries::QueryType::oclDeviceExtensions: {
            auto [retVal, commonExtensionsVec] = getCommonNameVersionForProducts(targetProducts, getExtensionsWithoutVersions, helper);
            if (OCLOC_SUCCESS != retVal) {
                return retVal;
            }
            auto commonExtString = formatNameVersionString(commonExtensionsVec, false);
            helper->saveOutput(Queries::queryOCLDeviceExtensions.str(), commonExtString.c_str(), commonExtString.size());
            helper->printf("%s\n", commonExtString.c_str());
        } break;
        case Queries::QueryType::oclDeviceExtensionsWithVersion: {
            auto [retVal, commonExtensionsVec] = getCommonNameVersionForProducts(targetProducts, getExtensionsWithVersions, helper);
            if (OCLOC_SUCCESS != retVal) {
                return retVal;
            }
            auto commonExtString = formatNameVersionString(commonExtensionsVec, true);
            helper->saveOutput(Queries::queryOCLDeviceExtensionsWithVersion.str(), commonExtensionsVec.data(), commonExtensionsVec.size() * sizeof(NameVersionPair));
            helper->printf("%s\n", commonExtString.c_str());
        } break;
        case Queries::QueryType::oclDeviceProfile: {
            ConstStringRef profile{"FULL_PROFILE\n"};
            helper->saveOutput(Queries::queryOCLDeviceProfile.str(), profile.data(), profile.size());
            helper->printf("%s\n", profile.data());
        } break;
        case Queries::QueryType::oclDeviceOpenCLCAllVersions: {
            auto [retVal, commonVersionsVec] = getCommonNameVersionForProducts(targetProducts, OfflineCompiler::getOpenCLCVersions, helper);
            if (OCLOC_SUCCESS != retVal) {
                return retVal;
            }
            auto commonVersionsString = formatNameVersionString(commonVersionsVec, true);
            helper->saveOutput(Queries::queryOCLDeviceOpenCLCAllVersions.str(), commonVersionsVec.data(), commonVersionsVec.size() * sizeof(NameVersionPair));
            helper->printf("%s\n", commonVersionsString.c_str());
        } break;
        case Queries::QueryType::oclDeviceOpenCLCFeatures: {
            auto [retVal, commonFeaturesVec] = getCommonNameVersionForProducts(targetProducts, OfflineCompiler::getOpenCLCFeatures, helper);
            if (OCLOC_SUCCESS != retVal) {
                return retVal;
            }
            auto commonFeaturesString = formatNameVersionString(commonFeaturesVec, true);
            helper->saveOutput(Queries::queryOCLDeviceOpenCLCFeatures.str(), commonFeaturesVec.data(), commonFeaturesVec.size() * sizeof(NameVersionPair));
            helper->printf("%s\n", commonFeaturesString.c_str());
        } break;
        case Queries::QueryType::spirvExtensions: {
            auto [retVal, commonExtensionsVec] = getCommonNameVersionForProducts(targetProducts, OfflineCompiler::getSpirvExtensions, helper);
            if (OCLOC_SUCCESS != retVal) {
                return retVal;
            }
            auto commonExtString = formatNameVersionString(commonExtensionsVec, false);
            helper->saveOutput(Queries::querySpirvExtensions.str(), commonExtString.c_str(), commonExtString.size());
            helper->printf("%s\n", commonExtString.c_str());
        } break;
        case Queries::QueryType::supportedDevices: {
            querySupportedDevices(supportedDevicesMode, helper);
        } break;
        }
    }

    return OCLOC_SUCCESS;
}

void printAcronymIdsHelp(OclocArgHelper *helper) {
    helper->printf(OfflineCompiler::idsHelp.data(), getSupportedDevices(helper).c_str());
}

int OfflineCompiler::queryAcronymIds(size_t numArgs, const std::vector<std::string> &allArgs, OclocArgHelper *helper) {
    const size_t numArgRequested = 3u;
    auto retVal = OCLOC_SUCCESS;

    if (numArgs != numArgRequested) {
        helper->printf("Error: Invalid command line. Expected ocloc ids <acronym>.\n");
        retVal = OCLOC_INVALID_COMMAND_LINE;
        return retVal;
    } else if ((ConstStringRef("-h") == allArgs[2] || ConstStringRef("--help") == allArgs[2])) {
        printAcronymIdsHelp(helper);
        return retVal;
    }

    std::string queryAcronym = allArgs[2];
    ProductConfigHelper::adjustDeviceName(queryAcronym);

    auto &enabledDevices = helper->productConfigHelper->getDeviceAotInfo();
    std::vector<std::string> matchedVersions{};

    auto family = helper->productConfigHelper->getFamilyFromDeviceName(queryAcronym);
    auto release = helper->productConfigHelper->getReleaseFromDeviceName(queryAcronym);
    auto product = helper->productConfigHelper->getProductConfigFromDeviceName(queryAcronym);

    if (family != AOT::UNKNOWN_FAMILY) {
        for (const auto &device : enabledDevices) {
            if (device.family == family) {
                matchedVersions.push_back(ProductConfigHelper::parseMajorMinorRevisionValue(device.aotConfig));
            }
        }
    } else if (release != AOT::UNKNOWN_RELEASE) {
        for (const auto &device : enabledDevices) {
            if (device.release == release) {
                matchedVersions.push_back(ProductConfigHelper::parseMajorMinorRevisionValue(device.aotConfig));
            }
        }
    } else if (product != AOT::UNKNOWN_ISA) {
        for (const auto &device : enabledDevices) {
            if (device.aotConfig.value == product) {
                matchedVersions.push_back(ProductConfigHelper::parseMajorMinorRevisionValue(device.aotConfig));
            }
        }
    } else {
        bool isMatched{false};
        if (auto hwInfoDepAcr = getHwInfoForDeprecatedAcronym(queryAcronym); hwInfoDepAcr) {
            if (auto compilerProductHelper = NEO::CompilerProductHelper::create(hwInfoDepAcr->platform.eProductFamily); compilerProductHelper) {
                matchedVersions.push_back(ProductConfigHelper::parseMajorMinorRevisionValue(compilerProductHelper->getDefaultHwIpVersion()));
                isMatched = true;
            }
        }
        if (!isMatched) {
            helper->printf("Error: Invalid command line. Unknown acronym %s.\n", allArgs[2].c_str());
            retVal = OCLOC_INVALID_COMMAND_LINE;
            return retVal;
        }
    }

    std::ostringstream os;
    for (const auto &prefix : matchedVersions) {
        if (os.tellp()) {
            os << "\n";
        }
        os << prefix;
    }
    helper->printf("Matched ids:\n%s\n", os.str().c_str());

    return retVal;
}

int OfflineCompiler::querySupportedDevices(Ocloc::SupportedDevicesMode mode, OclocArgHelper *helper) {
    const auto &enabledDevices = helper->productConfigHelper->getDeviceAotInfo();

    Ocloc::SupportedDevicesHelper supportedDevicesHelper(mode, helper->productConfigHelper.get());
    auto supportedDevicesData = supportedDevicesHelper.collectSupportedDevicesData(enabledDevices);

    std::string output;

    if (mode == Ocloc::SupportedDevicesMode::merge) {
        output = supportedDevicesHelper.mergeAndSerializeWithFormerData(supportedDevicesData);
    } else {
        output = supportedDevicesHelper.concatAndSerializeWithFormerData(supportedDevicesData);
    }

    helper->saveOutput(supportedDevicesHelper.getCurrentOclocOutputFilename(), output.data(), output.size());

    return 0;
}

int OfflineCompiler::cacheCommand(size_t numArgs, const std::vector<std::string> &allArgs, OclocArgHelper *helper) {
    enum class CacheCommandOption {
        none,
        version,
        showStats,
        zeroStats,
        clearCache,
    };

    CacheCommandOption commandOption = CacheCommandOption::none;
    bool helpRequested = false;
    bool multipleActionsDetected = false;
    bool verbose = false;
    std::string cacheDir;

    for (size_t i = 2; i < numArgs; ++i) {
        if (allArgs[i] == "-dir") {
            if (i + 1 >= numArgs) {
                helper->printf("Error: Invalid command line : -dir must be followed by path to directory\n");
                return OCLOC_INVALID_COMMAND_LINE;
            }
            cacheDir = allArgs[++i];

        } else if (allArgs[i] == "-verbose") {
            verbose = true;

        } else if (allArgs[i] == "-version") {
            if (commandOption != CacheCommandOption::none) {
                multipleActionsDetected = true;
            }
            commandOption = CacheCommandOption::version;

        } else if (allArgs[i] == "-show-stats") {
            if (commandOption != CacheCommandOption::none) {
                multipleActionsDetected = true;
            }
            commandOption = CacheCommandOption::showStats;

        } else if (allArgs[i] == "-zero-stats") {
            if (commandOption != CacheCommandOption::none) {
                multipleActionsDetected = true;
            }
            commandOption = CacheCommandOption::zeroStats;

        } else if (allArgs[i] == "-clear") {
            if (commandOption != CacheCommandOption::none) {
                multipleActionsDetected = true;
            }
            commandOption = CacheCommandOption::clearCache;

        } else if (allArgs[i] == "-help") {
            helpRequested = true;
            break;

        } else {
            helper->printf("Error: Invalid command line.\nUnknown argument %s.\nSee ocloc cache -help\n", allArgs[i].c_str());
            return OCLOC_INVALID_COMMAND_LINE;
        }
    }

    if (helpRequested) {
        helper->printf("Usage: ocloc cache [action] [options]\n\n"
                       "Actions:\n"
                       "  -show-stats         Show cache statistics. With -verbose, it shows stats from all subdirectories.\n"
                       "  -zero-stats         Reset cache statistics.\n"
                       "  -clear              Clear all cached files from the cache directory.\n"
                       "  -version            Show the current compiler cache version.\n"
                       "  -help               Print this help message.\n\n"
                       "Options:\n"
                       "  -dir <path>         Set the compiler cache directory.\n"
                       "  -verbose            Show verbose messages.\n");
        return OCLOC_SUCCESS;
    }

    if (multipleActionsDetected) {
        helper->printf("Error: Multiple cache actions specified. Use exactly one of: -version, -show-stats, -zero-stats, -clear. See ocloc cache -help\n");
        return OCLOC_INVALID_COMMAND_LINE;
    }

    if (commandOption == CacheCommandOption::none) {
        helper->printf("Error: No cache action provided. Nothing to do. See ocloc cache -help\n");
        return OCLOC_INVALID_COMMAND_LINE;
    }

    if (commandOption == CacheCommandOption::version) {
        helper->printf("Ocloc cache version: %i\n", NEO::CompilerCache::cacheVersion);
        return OCLOC_SUCCESS;
    }

    auto cacheConfig = NEO::getDefaultCompilerCacheConfig();
    if (!cacheDir.empty()) {
        cacheConfig.cacheDir = std::move(cacheDir);
        if (verbose) {
            helper->printf("Ocloc cache directory changed to: %s\n", cacheConfig.cacheDir.c_str());
        }
    }

    auto compilerCache = std::make_unique<CompilerCache>(cacheConfig);

    if (commandOption == CacheCommandOption::showStats) {
        if (verbose) {
            helper->printf("Reading cache statistics from path: %s\n", cacheConfig.cacheDir.c_str());
        }

        std::string statsOutput;
        if (!compilerCache->showStats(verbose, statsOutput)) {
            return OCLOC_INVALID_COMMAND_LINE;
        }
        helper->printf("%s", statsOutput.c_str());

    } else if (commandOption == CacheCommandOption::zeroStats) {
        if (verbose) {
            helper->printf("Resetting cache statistics in path: %s\n", cacheConfig.cacheDir.c_str());
        }

        auto zeroResult = compilerCache->zeroStats();
        if (zeroResult == CompilerCache::StatsResult::error) {
            return OCLOC_INVALID_COMMAND_LINE;
        } else if (zeroResult == CompilerCache::StatsResult::notFound) {
            helper->printf("No stats found to reset.\n");
        }

    } else if (commandOption == CacheCommandOption::clearCache) {
        if (verbose) {
            helper->printf("Clearing cache in path: %s\n", cacheConfig.cacheDir.c_str());
        }

        if (!compilerCache->clear()) {
            return OCLOC_INVALID_COMMAND_LINE;
        }
    }

    return OCLOC_SUCCESS;
}

struct OfflineCompiler::BuildInfo {
    std::unique_ptr<CIF::Builtins::BufferLatest, CIF::RAII::ReleaseHelper<CIF::Builtins::BufferLatest>> fclOptions;
    std::unique_ptr<CIF::Builtins::BufferLatest, CIF::RAII::ReleaseHelper<CIF::Builtins::BufferLatest>> fclInternalOptions;
    std::unique_ptr<NEO::OclTranslationOutputTag, CIF::RAII::ReleaseHelper<NEO::OclTranslationOutputTag>> fclOutput;
    IGC::CodeType::CodeType_t intermediateRepresentation;
};

int OfflineCompiler::buildToIrBinary() {
    int retVal = OCLOC_SUCCESS;

    if (allowCaching) {
        const std::string igcRevision = igcFacade->getIgcRevision();
        const auto &igcRegKeys = igcFacade->getIgcRegKeys();
        const auto igcLibSize = igcFacade->getIgcLibSize();
        const auto igcLibMTime = igcFacade->getIgcLibMTime();
        irHash = cache->getCachedFileName(getHardwareInfo(),
                                          sourceCode,
                                          options,
                                          internalOptions, std::span<const char>(), std::span<const char>(), igcRevision, igcRegKeys, igcLibSize, igcLibMTime);
        irBinary = cache->loadCachedBinary(irHash, irBinarySize).release();
        if (irBinary) {
            return retVal;
        }
    }

    UNRECOVERABLE_IF(!fclFacade->isInitialized());

    // sourceCode.size() returns the number of characters without null terminated char
    CIF::RAII::UPtr_t<CIF::Builtins::BufferLatest> fclSrc = nullptr;
    pBuildInfo->fclOptions = fclFacade->createConstBuffer(options.c_str(), options.size());
    pBuildInfo->fclInternalOptions = fclFacade->createConstBuffer(internalOptions.c_str(), internalOptions.size());
    auto err = fclFacade->createConstBuffer(nullptr, 0);

    auto srcType = IGC::CodeType::undefined;
    std::vector<uint8_t> tempSrcStorage;
    if (this->argHelper->hasHeaders()) {
        srcType = IGC::CodeType::elf;

        NEO::Elf::ElfEncoder<> elfEncoder(true, true, 1U);
        elfEncoder.getElfFileHeader().type = NEO::Elf::ET_OPENCL_SOURCE;
        elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_SOURCE, "CLMain", sourceCode);

        for (const auto &header : this->argHelper->getHeaders()) {
            std::span<const uint8_t> headerData(header.data, header.length);
            ConstStringRef headerName = header.name;

            elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_HEADER, headerName, headerData);
        }
        tempSrcStorage = elfEncoder.encode();
        fclSrc = fclFacade->createConstBuffer(tempSrcStorage.data(), tempSrcStorage.size());
    } else {
        srcType = IGC::CodeType::oclC;
        fclSrc = fclFacade->createConstBuffer(sourceCode.c_str(), sourceCode.size() + 1);
    }

    if (false == NEO::areNotNullptr(fclSrc.get(), pBuildInfo->fclOptions.get(), pBuildInfo->fclInternalOptions.get())) {
        retVal = OCLOC_OUT_OF_HOST_MEMORY;
        return retVal;
    }

    pBuildInfo->fclOutput = fclFacade->translate(srcType, intermediateRepresentation, err.get(),
                                                 fclSrc.get(), pBuildInfo->fclOptions.get(),
                                                 pBuildInfo->fclInternalOptions.get(), nullptr, 0);

    if (true == NEO::areNotNullptr(err->GetMemory<char>())) {
        updateBuildLog(err->GetMemory<char>(), err->GetSizeRaw());
        retVal = OCLOC_BUILD_PROGRAM_FAILURE;
        return retVal;
    }

    if (pBuildInfo->fclOutput == nullptr) {
        retVal = OCLOC_OUT_OF_HOST_MEMORY;
        return retVal;
    }

    UNRECOVERABLE_IF(pBuildInfo->fclOutput->GetBuildLog() == nullptr);
    UNRECOVERABLE_IF(pBuildInfo->fclOutput->GetOutput() == nullptr);

    if (pBuildInfo->fclOutput->Successful() == false) {
        updateBuildLog(pBuildInfo->fclOutput->GetBuildLog()->GetMemory<char>(), pBuildInfo->fclOutput->GetBuildLog()->GetSizeRaw());
        retVal = OCLOC_BUILD_PROGRAM_FAILURE;
        return retVal;
    }

    pBuildInfo->intermediateRepresentation = intermediateRepresentation;
    storeBinary(irBinary, irBinarySize, pBuildInfo->fclOutput->GetOutput()->GetMemory<char>(), pBuildInfo->fclOutput->GetOutput()->GetSizeRaw());

    updateBuildLog(pBuildInfo->fclOutput->GetBuildLog()->GetMemory<char>(), pBuildInfo->fclOutput->GetBuildLog()->GetSizeRaw());

    if (allowCaching) {
        cache->cacheBinary(irHash, irBinary, static_cast<uint32_t>(irBinarySize));
    }

    return retVal;
}

std::string OfflineCompiler::validateInputType(const std::string &input, bool isLlvm, bool isSpirv) {
    auto asBitcode = reinterpretSpan<const uint8_t>(input);
    if (isSpirv) {
        if (NEO::isSpirVBitcode(asBitcode)) {
            return "";
        }
        return "Warning : file does not look like spirv bitcode (wrong magic numbers)";
    }

    if (isLlvm) {
        if (NEO::isLlvmBitcode(asBitcode)) {
            return "";
        }
        return "Warning : file does not look like llvm bitcode (wrong magic numbers)";
    }

    if (NEO::isSpirVBitcode(asBitcode)) {
        return "Warning : file looks like spirv bitcode (based on magic numbers) - please make sure proper CLI flags are present";
    }

    if (NEO::isLlvmBitcode(asBitcode)) {
        return "Warning : file looks like llvm bitcode (based on magic numbers) - please make sure proper CLI flags are present";
    }

    return "";
}

int OfflineCompiler::buildSourceCode() {
    int retVal = OCLOC_SUCCESS;

    if (sourceCode.empty()) {
        return OCLOC_INVALID_PROGRAM;
    }

    auto inputTypeWarnings = validateInputType(sourceCode, inputFileLlvm(), inputFileSpirV());
    this->argHelper->printf(inputTypeWarnings.c_str());

    if (isIntermediateRepresentation(this->inputCodeType)) {
        storeBinary(irBinary, irBinarySize, sourceCode.c_str(), sourceCode.size());
        pBuildInfo->intermediateRepresentation = this->inputCodeType;
    } else {
        pBuildInfo->intermediateRepresentation = (this->intermediateRepresentation != IGC::CodeType::undefined) ? this->intermediateRepresentation : this->preferredIntermediateRepresentation;
        retVal = buildToIrBinary();
        if (retVal != OCLOC_SUCCESS) {
            return retVal;
        }
    }

    std::string igcRevision = igcFacade->getIgcRevision();
    if (this->outBinFormat == NEO::pisaCodeType) {
        igcRevision.append("-pisa");
    }
    const auto &igcRegKeys = igcFacade->getIgcRegKeys();
    const auto igcLibSize = igcFacade->getIgcLibSize();
    const auto igcLibMTime = igcFacade->getIgcLibMTime();
    const bool generateDebugInfo = CompilerOptions::contains(options, CompilerOptions::generateDebugInfo);

    const bool useSpecConsts = (!specConstants.empty()) &&
                               ((pBuildInfo->intermediateRepresentation == IGC::CodeType::spirV) ||
                                (pBuildInfo->intermediateRepresentation == NEO::pisaCodeType));
    std::vector<uint32_t> specConstantIds;
    std::vector<uint64_t> specConstantValues;

    auto igcOptions = igcFacade->createConstBuffer(options.c_str(), options.size());
    auto igcInternalOptions = igcFacade->createConstBuffer(internalOptions.c_str(), internalOptions.size());

    CIF::RAII::UPtr_t<CIF::Builtins::BufferLatest> igcSpecConstantsIds = nullptr;
    CIF::RAII::UPtr_t<CIF::Builtins::BufferLatest> igcSpecConstantsValues = nullptr;

    if (useSpecConsts) {
        specConstantIds.reserve(specConstants.size());
        specConstantValues.reserve(specConstants.size());
        for (const auto &entry : specConstants) {
            specConstantIds.push_back(entry.first);
            specConstantValues.push_back(entry.second);
        }
        igcSpecConstantsIds = igcFacade->createConstBuffer(specConstantIds.data(),
                                                           specConstantIds.size() * sizeof(uint32_t));
        igcSpecConstantsValues = igcFacade->createConstBuffer(specConstantValues.data(),
                                                              specConstantValues.size() * sizeof(uint64_t));
    }

    if (allowCaching) {
        std::span<const char> specIdsRef = useSpecConsts ? reinterpretSpan<const char>(specConstantIds)
                                                         : std::span<const char>();

        std::span<const char> specValuesRef = useSpecConsts ? reinterpretSpan<const char>(specConstantValues)
                                                            : std::span<const char>();

        genHash = cache->getCachedFileName(getHardwareInfo(),
                                           std::span<const char>(irBinary, irBinarySize),
                                           options, internalOptions,
                                           specIdsRef, specValuesRef,
                                           igcRevision, igcRegKeys, igcLibSize, igcLibMTime);

        if (generateDebugInfo) {
            dbgHash = cache->getCachedFileName(getHardwareInfo(),
                                               irHash,
                                               options, internalOptions,
                                               specIdsRef, specValuesRef,
                                               igcRevision, igcRegKeys, igcLibSize, igcLibMTime);
        }

        genBinary = cache->loadCachedBinary(genHash, genBinarySize).release();
        if (genBinary) {
            bool isZebin = isDeviceBinaryFormat<DeviceBinaryFormat::zebin>(std::span<uint8_t>(reinterpret_cast<uint8_t *>(genBinary), genBinarySize));

            if (!generateDebugInfo || isZebin) {
                return retVal;
            }

            debugDataBinary = cache->loadCachedBinary(dbgHash, debugDataBinarySize).release();
            if (debugDataBinary) {
                return retVal;
            }
        }

        delete[] genBinary;
        genBinary = nullptr;
        genBinarySize = 0;
    }

    UNRECOVERABLE_IF(!igcFacade->isInitialized());

    auto igcTranslationCtx = igcFacade->createTranslationContext(pBuildInfo->intermediateRepresentation, this->outBinFormat);
    auto igcSrc = igcFacade->createConstBuffer(irBinary, irBinarySize);

    auto igcOutput = (useSpecConsts && igcSpecConstantsIds && igcSpecConstantsValues)
                         ? igcTranslationCtx->Translate(
                               igcSrc.get(),
                               igcSpecConstantsIds.get(),
                               igcSpecConstantsValues.get(),
                               igcOptions.get(),
                               igcInternalOptions.get(),
                               nullptr,
                               0,
                               nullptr)
                         : igcTranslationCtx->Translate(
                               igcSrc.get(),
                               igcOptions.get(),
                               igcInternalOptions.get(),
                               nullptr, 0);

    if (igcOutput == nullptr) {
        return OCLOC_OUT_OF_HOST_MEMORY;
    }

    UNRECOVERABLE_IF(igcOutput->GetBuildLog() == nullptr);
    UNRECOVERABLE_IF(igcOutput->GetOutput() == nullptr);

    updateBuildLog(igcOutput->GetBuildLog()->GetMemory<char>(), igcOutput->GetBuildLog()->GetSizeRaw(), deviceName);

    if (igcOutput->GetOutput()->GetSizeRaw() != 0) {
        storeBinary(genBinary, genBinarySize, igcOutput->GetOutput()->GetMemory<char>(), igcOutput->GetOutput()->GetSizeRaw());
    }

    if (igcOutput->GetDebugData()->GetSizeRaw() != 0) {
        storeBinary(debugDataBinary, debugDataBinarySize, igcOutput->GetDebugData()->GetMemory<char>(), igcOutput->GetDebugData()->GetSizeRaw());
    }

    if (allowCaching) {
        cache->cacheBinary(genHash, genBinary, static_cast<uint32_t>(genBinarySize));
        cache->cacheBinary(dbgHash, debugDataBinary, static_cast<uint32_t>(debugDataBinarySize));
    }

    retVal = igcOutput->Successful() ? OCLOC_SUCCESS : OCLOC_BUILD_PROGRAM_FAILURE;

    return retVal;
}

int OfflineCompiler::build() {
    if (inputFile.empty()) {
        argHelper->printf("Error: Input file name missing.\n");
        return OCLOC_INVALID_COMMAND_LINE;
    } else if (!argHelper->fileExists(inputFile)) {
        argHelper->printf("Error: Input file %s missing.\n", inputFile.c_str());
        return OCLOC_INVALID_FILE;
    }
    const char *source = nullptr;
    std::unique_ptr<char[]> sourceFromFile;
    size_t sourceFromFileSize = 0;
    sourceFromFile = argHelper->loadDataFromFile(inputFile, sourceFromFileSize);
    if (sourceFromFileSize == 0) {
        argHelper->printf("Error: Input file %s is empty.\n", inputFile.c_str());
        return OCLOC_INVALID_FILE;
    }
    if (this->inputCodeType == IGC::CodeType::oclC) {
        // for text input, we also accept files used as runtime builtins
        source = strstr((const char *)sourceFromFile.get(), "R\"===(");
        sourceCode = (source != nullptr) ? getStringWithinDelimiters(sourceFromFile.get()) : sourceFromFile.get();
    } else {
        // use the binary input "as is"
        sourceCode.assign(sourceFromFile.get(), sourceFromFileSize);
    }

    if (this->inputCodeType == IGC::CodeType::oclC) {
        const auto fclInitializationResult = fclFacade->initialize(hwInfo);
        if (fclInitializationResult != OCLOC_SUCCESS) {
            argHelper->printf("Error! FCL initialization failure. Error code = %d\n", fclInitializationResult);
            return fclInitializationResult;
        }

        preferredIntermediateRepresentation = fclFacade->getPreferredIntermediateRepresentation();
    } else {
        if (!isQuiet()) {
            argHelper->printf("Compilation from IR - skipping loading of FCL\n");
        }
        preferredIntermediateRepresentation = IGC::CodeType::spirV;
    }

    if (intermediateRepresentation == IGC::CodeType::undefined) {
        intermediateRepresentation = preferredIntermediateRepresentation;
    }

    const auto igcInitializationResult = igcFacade->initialize(hwInfo);
    if (igcInitializationResult != OCLOC_SUCCESS) {
        argHelper->printf("Error! IGC initialization failure. Error code = %d\n", igcInitializationResult);
        return igcInitializationResult;
    }

    if (this->inputCodeType == IGC::CodeType::oclC) {
        createTempSourceFileForDebug();
    }

    int retVal = OCLOC_SUCCESS;
    if (isOnlyIr()) {
        retVal = buildToIrBinary();
    } else {
        retVal = buildSourceCode();
    }

    if (dumpFiles) {
        writeOutAllFiles();
    }

    return retVal;
}

void OfflineCompiler::updateBuildLog(const char *pErrorString, const size_t errorStringSize) {
    updateBuildLog(pErrorString, errorStringSize, ConstStringRef{});
}

void OfflineCompiler::updateBuildLog(const char *pErrorString, const size_t errorStringSize, ConstStringRef deviceName) {
    if (pErrorString != nullptr) {
        std::string log(pErrorString, pErrorString + errorStringSize);
        ConstStringRef errorString(log);
        const bool warningFound = errorString.containsCaseInsensitive("warning");
        if (!isQuiet() || !warningFound) {
            log.resize(std::char_traits<char>::length(log.c_str()));
            if (!deviceName.empty()) {
                log = prefixNonEmptyLines(log, deviceName);
            }
            if (buildLog.empty()) {
                buildLog.assign(log);
            } else {
                buildLog.append("\n");
                buildLog.append(log);
            }
        }
    }
}

std::string &OfflineCompiler::getBuildLog() {
    return buildLog;
}

const HardwareInfo *getHwInfoForDeprecatedAcronym(const std::string &deviceName) {
    std::vector<PRODUCT_FAMILY> allSupportedProduct{ALL_SUPPORTED_PRODUCT_FAMILIES};
    auto deviceNameLowered = deviceName;
    std::transform(deviceNameLowered.begin(), deviceNameLowered.end(), deviceNameLowered.begin(), ::tolower);
    auto abbreviation = resolveLegacyProductAbbreviation(deviceNameLowered);
    for (const auto &product : allSupportedProduct) {
        if (abbreviation == hardwarePrefix[product]) {
            return hardwareInfoTable[product];
        }
    }
    return nullptr;
}

int OfflineCompiler::initHardwareInfoForDeprecatedAcronyms(const std::string &deviceName, std::unique_ptr<NEO::CompilerProductHelper> &compilerProductHelper) {
    auto foundHwInfo = getHwInfoForDeprecatedAcronym(deviceName);
    if (nullptr == foundHwInfo) {
        return OCLOC_INVALID_DEVICE;
    }
    hwInfo = *foundHwInfo;
    if (revisionId != -1) {
        hwInfo.platform.usRevId = revisionId;
    }
    compilerProductHelper = NEO::CompilerProductHelper::create(hwInfo.platform.eProductFamily);
    auto defaultIpVersion = compilerProductHelper->getDefaultHwIpVersion();
    auto productConfig = compilerProductHelper->matchRevisionIdWithProductConfig(defaultIpVersion, revisionId);
    hwInfo.ipVersion = argHelper->productConfigHelper->isSupportedProductConfig(productConfig) ? productConfig : defaultIpVersion;

    uint64_t config = hwInfoConfig ? hwInfoConfig : compilerProductHelper->getHwInfoConfig(hwInfo);
    setHwInfoValuesFromConfig(config, hwInfo);
    hardwareInfoBaseSetup[hwInfo.platform.eProductFamily](&hwInfo, true);
    UNRECOVERABLE_IF(compilerProductHelper == nullptr);
    productFamilyName = hardwarePrefix[hwInfo.platform.eProductFamily];

    return OCLOC_SUCCESS;
}

bool OfflineCompiler::isArgumentDeviceId(const std::string &argument) const {
    const char hexPrefixLength = 2;
    return argument.starts_with("0x") && std::all_of(argument.begin() + hexPrefixLength, argument.end(), (::isxdigit));
}

int OfflineCompiler::initHardwareInfoForProductConfig(std::string deviceName) {
    uint32_t productConfig = AOT::UNKNOWN_ISA;
    ProductConfigHelper::adjustDeviceName(deviceName);

    if (isArgumentDeviceId(deviceName)) {
        auto deviceID = static_cast<unsigned short>(std::stoi(deviceName, 0, 16));
        productConfig = argHelper->getProductConfigAndSetHwInfoBasedOnDeviceAndRevId(hwInfo, deviceID, revisionId, compilerProductHelper);
        if (productConfig == AOT::UNKNOWN_ISA) {
            return OCLOC_INVALID_DEVICE;
        }
        auto product = argHelper->productConfigHelper->getAcronymForProductConfig(productConfig);
        argHelper->printf("Auto-detected target based on %s device id: %s\n", deviceName.c_str(), product.c_str());
    } else if (revisionId == -1) {
        productConfig = argHelper->productConfigHelper->getProductConfigFromDeviceName(deviceName);
        if (!argHelper->setHwInfoForProductConfig(productConfig, hwInfo, compilerProductHelper)) {
            return OCLOC_INVALID_DEVICE;
        }
    } else {
        return OCLOC_INVALID_DEVICE;
    }
    argHelper->setHwInfoForHwInfoConfig(hwInfo, hwInfoConfig, compilerProductHelper);
    deviceConfig = hwInfo.ipVersion.value;
    productFamilyName = hardwarePrefix[hwInfo.platform.eProductFamily];
    return OCLOC_SUCCESS;
}

int OfflineCompiler::initHardwareInfo(const std::string &deviceName) {
    int retVal = OCLOC_INVALID_DEVICE;
    if (deviceName.empty()) {
        return retVal;
    }

    retVal = initHardwareInfoForProductConfig(deviceName);
    if (retVal != OCLOC_SUCCESS) {
        retVal = initHardwareInfoForDeprecatedAcronyms(deviceName, compilerProductHelper);
    }

    if (retVal != OCLOC_SUCCESS) {
        argHelper->printf("Could not determine device target: %s.\n", deviceName.c_str());
        return retVal;
    }

    return retVal;
}

std::string OfflineCompiler::getStringWithinDelimiters(const std::string &src) {
    size_t start = src.find("R\"===(");
    size_t stop = src.find(")===\"");

    DEBUG_BREAK_IF(std::string::npos == start);
    DEBUG_BREAK_IF(std::string::npos == stop);

    start += strlen("R\"===(");
    size_t size = stop - start;

    std::string dst(src, start, size + 1);
    dst[size] = '\0'; // put null char at the end

    return dst;
}

int OfflineCompiler::initialize(size_t numArgs, const std::vector<std::string> &allArgs, bool dumpFiles) {
    this->dumpFiles = dumpFiles;
    int retVal = OCLOC_SUCCESS;
    this->pBuildInfo = std::make_unique<BuildInfo>();
    retVal = parseCommandLine(numArgs, allArgs);
    if (showHelp) {
        printUsage();
        return retVal;
    } else if (retVal != OCLOC_SUCCESS) {
        return retVal;
    }

    if (options.empty()) {
        // try to read options from file if not provided by commandline
        size_t extStart = inputFile.find_last_of('.');
        if (extStart != std::string::npos) {
            std::string oclocOptionsFileName = inputFile.substr(0, extStart);
            oclocOptionsFileName.append("_ocloc_options.txt");

            std::string oclocOptionsFromFile;
            bool oclocOptionsRead = readOptionsFromFile(oclocOptionsFromFile, oclocOptionsFileName, argHelper);
            if (oclocOptionsRead) {
                if (!isQuiet()) {
                    argHelper->printf("Building with ocloc options:\n%s\n", oclocOptionsFromFile.c_str());
                }
                std::istringstream iss(allArgs[0] + " " + oclocOptionsFromFile);
                std::vector<std::string> tokens{
                    std::istream_iterator<std::string>{iss}, std::istream_iterator<std::string>{}};

                argHelper->removeXePrefixFromDeviceNames(tokens);
                retVal = parseCommandLine(tokens.size(), tokens);
                if (retVal != OCLOC_SUCCESS) {
                    argHelper->printf("Failed with ocloc options from file:\n%s\n", oclocOptionsFromFile.c_str());
                    return retVal;
                }
            }

            std::string optionsFileName = inputFile.substr(0, extStart);
            optionsFileName.append("_options.txt");

            bool optionsRead = readOptionsFromFile(options, optionsFileName, argHelper);
            if (optionsRead) {
                optionsReadFromFile = std::string(options);
            }
            if (optionsRead && !isQuiet()) {
                argHelper->printf("Building with options:\n%s\n", options.c_str());
            }

            std::string internalOptionsFileName = inputFile.substr(0, extStart);
            internalOptionsFileName.append("_internal_options.txt");

            std::string internalOptionsFromFile;
            bool internalOptionsRead = readOptionsFromFile(internalOptionsFromFile, internalOptionsFileName, argHelper);
            if (internalOptionsRead) {
                internalOptionsReadFromFile = std::string(internalOptionsFromFile);
            }
            if (internalOptionsRead && !isQuiet()) {
                argHelper->printf("Building with internal options:\n%s\n", internalOptionsFromFile.c_str());
            }
            CompilerOptions::concatenateAppend(internalOptions, internalOptionsFromFile);
        }
    }

    if (emitPisa) {
        if (inputCodeType == NEO::pisaCodeType) {
            argHelper->printf("Error: -emit_pisa cannot be used with -pisa_input.\n");
            return OCLOC_INVALID_COMMAND_LINE;
        }
        if (isIntermediateRepresentation(inputCodeType)) {
            outBinFormat = NEO::pisaCodeType;
        } else {
            intermediateRepresentation = NEO::pisaCodeType;
        }
    }

    retVal = deviceName.empty() ? OCLOC_SUCCESS : initHardwareInfo(deviceName);
    if (retVal != OCLOC_SUCCESS) {
        argHelper->printf("Error: Cannot get HW Info for device %s.\n", deviceName.c_str());
        return retVal;
    }

    adjustHeaplessMode();

    if (!formatToEnforce.empty()) {
        enforceFormat(formatToEnforce);
    }
    if (CompilerOptions::contains(options, CompilerOptions::generateDebugInfo.str())) {
        const bool isInputInMemory = argHelper->sourceFileExists(inputFile);
        const bool isSourcePathSet = CompilerOptions::contains(options, CompilerOptions::generateSourcePath);
        const bool isCmCompilation = CompilerOptions::contains(options, CompilerOptions::useCMCompiler);
        if (false == inputFileSpirV() && false == isInputInMemory && false == isSourcePathSet && false == isCmCompilation) {
            auto sourcePathStringOption = CompilerOptions::generateSourcePath.str();
            sourcePathStringOption.append(" ");
            sourcePathStringOption.append(CompilerOptions::wrapInQuotes(inputFile));
            options = CompilerOptions::concatenate(options, sourcePathStringOption);
        }
    }
    if (deviceName.empty()) {
        std::string emptyDeviceOptions{oclVersionCompilerInternalOption};
        emptyDeviceOptions += "-cl-ext=-all,+cl_khr_3d_image_writes,"
                              "+__opencl_c_3d_image_writes,+__opencl_c_images";
        internalOptions = CompilerOptions::concatenate(emptyDeviceOptions, internalOptions);
        CompilerOptions::concatenateAppend(internalOptions, CompilerOptions::enableImageSupport);
    } else {
        appendExtensionsToInternalOptions(hwInfo, options, internalOptions);
        retVal = appendExtraInternalOptions(internalOptions);
        if (retVal != OCLOC_SUCCESS) {
            return retVal;
        }
    }
    if (NEO::debugManager.flags.EnvOneapiPvcSendWarWa.get() == false) {
        CompilerOptions::concatenateAppend(internalOptions, NEO::CompilerOptions::optDisableSendWarWa);
    }
    parseDebugSettings();

    if (allowCaching) {
        auto cacheConfig = NEO::getDefaultCompilerCacheConfig();
        if (cacheConfig.cacheDir.empty() && !cacheDir.empty()) {
            cacheConfig.cacheDir = cacheDir;
        }
        cache = std::make_unique<CompilerCache>(cacheConfig);
        retVal = createDir(cacheConfig.cacheDir);
        if (retVal != OCLOC_SUCCESS) {
            argHelper->printf("Error: Failed to create directory '%s'.\n", cacheConfig.cacheDir.c_str());
            return retVal;
        }
    }

    if (!specConstantsFile.empty()) {
        retVal = loadSpecializationConstants(specConstantsFile);
        if (retVal == OCLOC_SUCCESS) {
            if (argHelper->isVerbose()) {
                argHelper->printf("Loaded %zu specialization constants from: %s\n",
                                  specConstants.size(), specConstantsFile.c_str());
            }
        } else {
            return retVal;
        }
    }
    return retVal;
}

int OfflineCompiler::parseCommandLine(size_t numArgs, const std::vector<std::string> &argv) {
    int retVal = OCLOC_SUCCESS;
    bool compile32 = false;
    bool compile64 = false;
    std::set<std::string> deviceAcronymsFromDeviceOptions;

    for (uint32_t argIndex = 1; argIndex < argv.size(); argIndex++) {
        const auto &currArg = argv[argIndex];
        const bool hasMoreArgs = (argIndex + 1 < numArgs);
        const bool hasAtLeast2MoreArgs = (argIndex + 2 < numArgs);
        if ("compile" == currArg) {
            // skip it
        } else if (("-file" == currArg) && hasMoreArgs) {
            inputFile = argv[argIndex + 1];
            argIndex++;
        } else if (("-output" == currArg) && hasMoreArgs) {
            outputFile = argv[argIndex + 1];
            argIndex++;
        } else if (("-o" == currArg) && hasMoreArgs) {
            binaryOutputFile = argv[argIndex + 1];
            argIndex++;
        } else if ((CompilerOptions::arch32bit == currArg) || ("-32" == currArg)) {
            compile32 = true;
            CompilerOptions::concatenateAppend(internalOptions, CompilerOptions::arch32bit);
        } else if ((CompilerOptions::arch64bit == currArg) || ("-64" == currArg)) {
            compile64 = true;
            CompilerOptions::concatenateAppend(internalOptions, CompilerOptions::arch64bit);
        } else if (CompilerOptions::greaterThan4gbBuffersRequired == currArg) {
            CompilerOptions::concatenateAppend(internalOptions, CompilerOptions::greaterThan4gbBuffersRequired);
        } else if (("-device" == currArg) && hasMoreArgs) {
            deviceName = argv[argIndex + 1];
            argIndex++;
        } else if ("-llvm_text" == currArg) {
            if (this->inputCodeType == IGC::CodeType::llvmBc) {
                this->inputCodeType = IGC::CodeType::llvmLl;
            }
            this->intermediateRepresentation = IGC::CodeType::llvmLl;
        } else if ("-llvm_bc" == currArg) {
            if (this->inputCodeType == IGC::CodeType::llvmLl) {
                this->inputCodeType = IGC::CodeType::llvmBc;
            }
            this->intermediateRepresentation = IGC::CodeType::llvmBc;
        } else if ("-llvm_input" == currArg) {
            this->inputCodeType = (this->intermediateRepresentation == IGC::CodeType::llvmLl) ? IGC::CodeType::llvmLl : IGC::CodeType::llvmBc;
            this->intermediateRepresentation = this->inputCodeType;
        } else if ("-spirv_input" == currArg) {
            this->inputCodeType = IGC::CodeType::spirV;
            this->intermediateRepresentation = IGC::CodeType::spirV;
        } else if ("-cpp_file" == currArg) {
            useCppFile = true;
        } else if ("-gen_file" == currArg) {
            useGenFile = true;
        } else if (("-options" == currArg) && hasMoreArgs) {
            CompilerOptions::concatenateAppend(options, argv[argIndex + 1]);
            argIndex++;
        } else if (("-device_options" == currArg) && hasAtLeast2MoreArgs) {
            const auto deviceAcronyms = CompilerOptions::tokenize(argv[argIndex + 1], ',');
            const auto &options = argv[argIndex + 2];

            for (const auto &deviceAcronym : deviceAcronyms) {
                std::string deviceStr = deviceAcronym.str();
                ProductConfigHelper::adjustDeviceName(deviceStr);

                bool isValidDevice = false;

                if (deviceStr.find('.') != std::string::npos) {
                    auto config = argHelper->productConfigHelper->getProductConfigFromVersionValue(deviceStr);
                    if (config != AOT::UNKNOWN_ISA && argHelper->productConfigHelper->isSupportedProductConfig(config)) {
                        isValidDevice = true;
                    }
                } else if (!std::all_of(deviceStr.begin(), deviceStr.end(), ::isdigit)) {
                    auto config = argHelper->productConfigHelper->getProductConfigFromAcronym(deviceStr);
                    if (config != AOT::UNKNOWN_ISA) {
                        isValidDevice = true;
                    } else {
                        if (getHwInfoForDeprecatedAcronym(deviceStr) != nullptr) {
                            isValidDevice = true;
                        }
                    }
                } else {
                    auto config = static_cast<uint32_t>(std::stoul(deviceStr));
                    if (argHelper->productConfigHelper->isSupportedProductConfig(config)) {
                        isValidDevice = true;
                    }
                }

                if (!isValidDevice) {
                    argHelper->printf("Error: Invalid device in -device_options: %s\n", deviceAcronym.str().c_str());
                    retVal = OCLOC_INVALID_COMMAND_LINE;
                    break;
                }

                deviceAcronymsFromDeviceOptions.insert(deviceAcronym.str());
                CompilerOptions::concatenateAppend(perDeviceOptions[deviceAcronym.str()], options);
            }

            if (retVal != OCLOC_SUCCESS) {
                return retVal;
            }

            argIndex += 2;
        } else if (("-internal_options" == currArg) && hasMoreArgs) {
            CompilerOptions::concatenateAppend(internalOptions, argv[argIndex + 1]);
            argIndex++;
        } else if ("-options_name" == currArg) {
            useOptionsSuffix = true;
        } else if ("-force_stos_opt" == currArg) {
            forceStatelessToStatefulOptimization = true;
        } else if (("-out_dir" == currArg) && hasMoreArgs) {
            outputDirectory = argv[argIndex + 1];
            argIndex++;
        } else if (("-cache_dir" == currArg) && hasMoreArgs) {
            cacheDir = argv[argIndex + 1];
            argIndex++;
        } else if ("-q" == currArg) {
            quiet = true;
        } else if ("-qq" == currArg) {
            argHelper->getPrinterRef().setSuppressMessages(true);
            quiet = true;
        } else if ("-v" == currArg) {
            argHelper->setVerbose(true);
        } else if ("-spv_only" == currArg) {
            onlyIr = true;
        } else if ("-output_no_suffix" == currArg) {
            outputNoSuffix = true;
        } else if ("--help" == currArg || "-h" == currArg) {
            showHelp = true;
            return OCLOC_SUCCESS;
        } else if (("-revision_id" == currArg) && hasMoreArgs) {
            revisionId = std::stoi(argv[argIndex + 1], nullptr, 0);
            argIndex++;
        } else if ("-exclude_ir" == currArg) {
            excludeIr = true;
        } else if ("--format" == currArg) {
            formatToEnforce = argv[argIndex + 1];
            argIndex++;
        } else if ("-stateful_address_mode" == currArg) {
            addressingMode = argv[argIndex + 1];
            argIndex++;
        } else if (("-heapless_mode" == currArg) && hasMoreArgs) {
            if (argv[argIndex + 1] == "enable") {
                heaplessMode = CompilerOptions::HeaplessMode::enabled;
            } else if (argv[argIndex + 1] == "disable") {
                heaplessMode = CompilerOptions::HeaplessMode::disabled;
            } else if (argv[argIndex + 1] == "default") {
                heaplessMode = CompilerOptions::HeaplessMode::defaultMode;
            } else {
                argHelper->printf("Error: Invalid heapless mode.\n");
                retVal = OCLOC_INVALID_COMMAND_LINE;
                break;
            }
            argIndex++;
        } else if (("-config" == currArg) && hasMoreArgs) {
            parseHwInfoConfigString(argv[argIndex + 1], hwInfoConfig);
            if (!hwInfoConfig) {
                argHelper->printf("Error: Invalid config.\n");
                retVal = OCLOC_INVALID_COMMAND_LINE;
                break;
            }
            argIndex++;
        } else if ("-allow_caching" == currArg) {
            allowCaching = true;
        } else if ("-spec_const" == currArg && hasMoreArgs) {
            specConstantsFile = argv[argIndex + 1];
            argIndex++;
        } else if ("-pisa_input" == currArg) {
            this->inputCodeType = NEO::pisaCodeType;
            this->intermediateRepresentation = NEO::pisaCodeType;
        } else if ("-emit_pisa" == currArg) {
            this->emitPisa = true;
        } else {
            argHelper->printf("Invalid option (arg %u): %s\n", argIndex, argv[argIndex].c_str());
            retVal = OCLOC_INVALID_COMMAND_LINE;
            break;
        }
    }

    if (this->emitPisa) {
        this->onlyIr = !isIntermediateRepresentation(this->inputCodeType);
    }

    if (!deviceName.empty() && !perDeviceOptions.empty()) {
        auto deviceNameCopy = deviceName;
        ProductConfigHelper::adjustDeviceName(deviceNameCopy);

        std::vector<std::string> deviceNamesToCheck;
        deviceNamesToCheck.push_back(deviceName);

        if (deviceNameCopy.find('.') != std::string::npos) {
            auto productConfig = argHelper->productConfigHelper->getProductConfigFromVersionValue(deviceNameCopy);
            if (productConfig != AOT::UNKNOWN_ISA) {
                auto acronym = argHelper->productConfigHelper->getAcronymForProductConfig(productConfig);
                if (!acronym.empty()) {
                    deviceNamesToCheck.emplace_back(std::move(acronym));
                }
            }
        } else if (isArgumentDeviceId(deviceNameCopy)) {
            auto deviceID = static_cast<unsigned short>(std::stoi(deviceNameCopy.c_str(), 0, 16));

            auto &allDeviceConfigs = argHelper->productConfigHelper->getDeviceAotInfo();
            for (const auto &deviceConfig : allDeviceConfigs) {
                if (deviceConfig.deviceIds) {
                    for (auto id : *deviceConfig.deviceIds) {
                        if (id == deviceID) {
                            for (const auto &acronym : deviceConfig.deviceAcronyms) {
                                deviceNamesToCheck.push_back(acronym.str());
                            }
                            if (revisionId == -1 || deviceConfig.aotConfig.revision == static_cast<uint32_t>(revisionId)) {
                                std::string ipVersion = ProductConfigHelper::parseMajorMinorRevisionValue(deviceConfig.aotConfig);
                                if (!ipVersion.empty()) {
                                    deviceNamesToCheck.emplace_back(std::move(ipVersion));
                                }
                            }
                            break;
                        }
                    }
                }
            }
        } else {
            auto productConfig = argHelper->productConfigHelper->getProductConfigFromDeviceName(deviceNameCopy);
            if (productConfig != AOT::UNKNOWN_ISA) {
                auto &allDeviceConfigs = argHelper->productConfigHelper->getDeviceAotInfo();
                for (const auto &deviceConfig : allDeviceConfigs) {
                    if (deviceConfig.aotConfig.value == productConfig) {
                        if (revisionId == -1 || deviceConfig.aotConfig.revision == static_cast<uint32_t>(revisionId)) {
                            std::string ipVersion = ProductConfigHelper::parseMajorMinorRevisionValue(deviceConfig.aotConfig);
                            if (!ipVersion.empty()) {
                                deviceNamesToCheck.push_back(std::move(ipVersion));
                            }
                            if (revisionId != -1) {
                                break;
                            }
                        }
                    }
                }
            }
        }

        for (const auto &name : deviceNamesToCheck) {
            auto it = perDeviceOptions.find(name);
            if (it != perDeviceOptions.end()) {
                CompilerOptions::concatenateAppend(options, it->second);
            }
        }
    }

    if (!binaryOutputFile.empty() && (useGenFile || useCppFile || outputNoSuffix || !outputFile.empty())) {
        argHelper->printf("Error: options: -gen_file/-cpp_file/-output_no_suffix/-output cannot be used with -o\n");
        retVal = OCLOC_INVALID_COMMAND_LINE;
        return retVal;
    }
    if (!addressingMode.empty()) {

        if (addressingMode != "bindless" && addressingMode != "bindful" && addressingMode != "default") {
            argHelper->printf("Error: -stateful_address_mode value: %s is invalid\n", addressingMode.c_str());
            retVal = OCLOC_INVALID_COMMAND_LINE;
        }
        if (nullptr != strstr(internalOptions.c_str(), "-cl-intel-use-bindless") && addressingMode == "bindful") {
            argHelper->printf("Error: option -stateful_address_mode cannot be used with internal_options containing \"-cl-intel-use-bindless\"\n");
            retVal = OCLOC_INVALID_COMMAND_LINE;
        }
    }
    unifyExcludeIrFlags();

    if (debugManager.flags.OverrideRevision.get() != -1) {
        revisionId = static_cast<unsigned short>(debugManager.flags.OverrideRevision.get());
    }

    if (retVal == OCLOC_SUCCESS) {
        if (compile32 && compile64) {
            argHelper->printf("Error: Cannot compile for 32-bit and 64-bit, please choose one.\n");
            retVal |= OCLOC_INVALID_COMMAND_LINE;
        }

        if (deviceName.empty() && (false == onlyIr)) {
            argHelper->printf("Error: Device name missing.\n");
            retVal = OCLOC_INVALID_COMMAND_LINE;
        }
    }

    return retVal;
}

void OfflineCompiler::adjustHeaplessMode() {
    if (this->heaplessMode == CompilerOptions::HeaplessMode::disabled) {
        hwInfo.featureTable.flags.ftrHeaplessMode = 0;
    }
}

void OfflineCompiler::unifyExcludeIrFlags() {
    const auto excludeIrFromZebin{internalOptions.find(CompilerOptions::excludeIrFromZebin.data()) != std::string::npos};
    if (!excludeIr && excludeIrFromZebin) {
        excludeIr = true;
    } else if (excludeIr && !excludeIrFromZebin) {
        const std::string prefix{"-ze"};
        CompilerOptions::concatenateAppend(internalOptions, prefix + CompilerOptions::excludeIrFromZebin.data());
    }
}

void OfflineCompiler::setStatelessToStatefulBufferOffsetFlag() {
    bool isStatelessToStatefulBufferOffsetSupported = true;
    if (debugManager.flags.EnableStatelessToStatefulBufferOffsetOpt.get() != -1) {
        isStatelessToStatefulBufferOffsetSupported = debugManager.flags.EnableStatelessToStatefulBufferOffsetOpt.get() != 0;
    }
    if (isStatelessToStatefulBufferOffsetSupported) {
        CompilerOptions::concatenateAppend(internalOptions, CompilerOptions::hasBufferOffsetArg);
    }
}

int OfflineCompiler::appendExtraInternalOptions(std::string &internalOptions) {
    if (addressingMode == "bindful" && compilerProductHelper->isHeaplessModeEnabled(hwInfo)) {
        argHelper->printf("Error: bindful addressing mode is not supported on this device (heapless platform). Use bindless or default mode.\n");
        return OCLOC_INVALID_COMMAND_LINE;
    }
    if (compilerProductHelper->isForceToStatelessRequired() && !forceStatelessToStatefulOptimization) {
        CompilerOptions::concatenateAppend(internalOptions, CompilerOptions::greaterThan4gbBuffersRequired);
    }
    if (hwInfo.caps.forceEmuInt32DivRemSPRequired) {
        CompilerOptions::concatenateAppend(internalOptions, CompilerOptions::forceEmuInt32DivRemSP);
    }
    if ((!hwInfo.caps.bindlessAddressingDisabled && addressingMode != "bindful") ||
        addressingMode == "bindless" ||
        compilerProductHelper->isHeaplessModeEnabled(hwInfo)) {
        if (internalOptions.find("-cl-intel-use-bindless") == std::string::npos) {
            CompilerOptions::concatenateAppend(internalOptions, CompilerOptions::bindlessMode);
        }
    }

    CompilerOptions::concatenateAppend(internalOptions, compilerProductHelper->getCachingPolicyOptions(false));
    CompilerOptions::applyExtraInternalOptions(internalOptions, hwInfo, *compilerProductHelper, this->heaplessMode);
    return OCLOC_SUCCESS;
}

void OfflineCompiler::parseDebugSettings() {
    setStatelessToStatefulBufferOffsetFlag();
}

std::string OfflineCompiler::parseBinAsCharArray(uint8_t *binary, size_t size, std::string &fileName) {
    std::string builtinName = convertToPascalCase(fileName);
    std::ostringstream out;

    // Convert binary to cpp
    out << "#include <cstddef>\n";
    out << "#include <cstdint>\n\n";
    out << "size_t " << builtinName << "BinarySize_" << productFamilyName << " = " << size << ";\n";
    out << "uint32_t " << builtinName << "Binary_" << productFamilyName << "[" << (size + 3) / 4 << "] = {"
        << std::endl
        << "    ";

    uint32_t *binaryUint = (uint32_t *)binary;
    for (size_t i = 0; i < (size + 3) / 4; i++) {
        if (i != 0) {
            out << ", ";
            if (i % 8 == 0) {
                out << std::endl
                    << "    ";
            }
        }
        if (i < size / 4) {
            out << "0x" << std::hex << std::setw(8) << std::setfill('0') << binaryUint[i];
        } else {
            uint32_t lastBytes = size & 0x3;
            uint32_t lastUint = 0;
            uint8_t *pLastUint = (uint8_t *)&lastUint;
            for (uint32_t j = 0; j < lastBytes; j++) {
                pLastUint[j] = binary[i * 4 + j];
            }
            out << "0x" << std::hex << std::setw(8) << std::setfill('0') << lastUint;
        }
    }
    out << "};" << std::endl;

    return out.str();
}

std::string OfflineCompiler::getFileNameTrunk(std::string &filePath) {
    size_t slashPos = filePath.find_last_of("\\/", filePath.size()) + 1;
    size_t extPos = filePath.find_last_of('.', filePath.size());
    if (extPos == std::string::npos) {
        extPos = filePath.size();
    }

    std::string fileTrunk = filePath.substr(slashPos, (extPos - slashPos));

    return fileTrunk;
}

void OfflineCompiler::printUsage() {
    argHelper->printf(R"OCLOC_HELP(Compiles input file to Intel Compute GPU device binary (*.bin).
Additionally, outputs intermediate representation (e.g. spirV).
Different input and intermediate file formats are available.

Usage: ocloc [compile] -file <filename> -device <device_type> [-output <filename>] [-out_dir <output_dir>] [-options <options>] [-device_options <device_type> <options>] [-32|-64] [-internal_options <options>] [-llvm_text|-llvm_input|-spirv_input] [-options_name] [-q] [-cpp_file] [-output_no_suffix] [--help]

  -file <filename>                          The input file to be compiled
                                            (by default input source format is
                                            OpenCL C kernel language).

  -device <device_type>                     Target device.
                                            <device_type> can be: %s, ip version  or hexadecimal value with 0x prefix
                                            - can be single or multiple target devices.
                                            The ip version can be a representation of the
                                            <major>.<minor>.<revision> or a decimal value that
                                            can be queried using the L0 ZE_extension_device_ip_version.
                                            The hexadecimal value represents device ID.
                                            If such value is provided, ocloc will try to
                                            match it with corresponding device type.
                                            For example, 0x9A49 device ID will be translated
                                            to tgllp.
                                            If multiple target devices are provided, ocloc
                                            will compile for each of these targets and will
                                            create a fatbinary archive that contains all of
                                            device binaries produced this way.
                                            Device acronyms may use '-' or '_' as a separator
                                            interchangeably (e.g. acm-g10 or acm_g10), including
                                            for each entry of a comma-separated list.
                                            Device acronyms without a stepping suffix can
                                            also be prefixed with "xe-" (e.g. xe-dg1, but not
                                            xe-dg2-g10-a0), and ip versions in the
                                            <major>.<minor>.<revision> form with "xe_"
                                            (e.g. xe_12.10.0).
                                            Supported -device patterns examples:
                                            -device 0x4905        ; will compile 1 target (dg1)
                                            -device 12.10.0       ; will compile 1 target (dg1)
                                            -device 50495488      ; will compile 1 target (dg1)
                                            -device dg1           ; will compile 1 target
                                            -device dg1,acm-g10   ; will compile 2 targets
                                            -device dg1:acm-g10   ; will compile all targets
                                                                    in range (inclusive)
                                            -device dg1:          ; will compile all targets
                                                                    newer/same as provided
                                            -device :dg1          ; will compile all targets
                                                                    older/same as provided
                                            -device xe-hpg        ; will compile all targets
                                                                    matching the same release
                                            -device xe            ; will compile all targets
                                                                    matching the same family
                                            -device xe-hpg:xe-hpc ; will compile all targets
                                                                    in range (inclusive)
                                            -device xe-hpg:       ; will compile all targets
                                                                    newer/same as provided
                                            -device :xe-hpg       ; will compile all targets
                                                                    older/same as provided
                                                                    known to ocloc

                                            Deprecated notation that is still supported:
                                            <device_type> can be: %s
                                            - can be single target device.

  -o <filename>                             Optional output file name.
                                            Must not be used with:
                                            -gen_file | -cpp_file | -output_no_suffix | -output

  -output <filename>                        Optional output file base name.
                                            Default is input file's base name.
                                            This base name will be used for all output files.
                                            For single target device proper suffixes (describing file formats)
                                            will be added automatically.

  -out_dir <output_dir>                     Optional output directory.
                                            Default is current working directory.

  -allow_caching                            Allows caching binaries from compilation (like spirv,
                                            gen or debug data) and loading them by ocloc
                                            when the same program is compiled again.

  -cache_dir <output_dir>                   Optional caching directory.
                                            Default directory is "ocloc_cache".

  -options <options>                        Optional OpenCL C compilation options
                                            as defined by OpenCL specification.
                                            Special options for Vector Compute:
                                            -vc-codegen <vc options> compile from SPIRV
                                            -cmc <cm-options> compile from CM sources

  -device_options <device_type> <options>   Optional OpenCL C compilation options
                                            as defined by OpenCL specification - specific to a single target device.
                                            Multiple product acronyms may be provided - separated by commas.
                                            <device_type> can be product acronym or version passed in -device i.e. dg1 or 12.10.0

  -32                                       Forces target architecture to 32-bit pointers.
                                            Default pointer size is inherited from
                                            ocloc's pointer size.
                                            This option is exclusive with -64.

  -64                                       Forces target architecture to 64-bit pointers.
                                            Default pointer size is inherited from
                                            ocloc's pointer size.
                                            This option is exclusive with -32.

  -internal_options <options>               Optional compiler internal options
                                            as defined by compilers used underneath.
                                            Check intel-graphics-compiler (IGC) project
                                            for details on available internal options.
                                            You also may provide explicit --help to inquire
                                            information about option, mentioned in -options

  -llvm_text                                Forces intermediate representation (IR) format
                                            to human-readable LLVM IR (.ll).
                                            This option affects only output files
                                            and should not be used in combination with
                                            '-llvm_input' option.
                                            Default IR is spirV.
                                            This option is exclusive with -spirv_input.
                                            This option is exclusive with -llvm_input.

  -llvm_input                               Indicates that input file is an llvm binary.
                                            Default is OpenCL C kernel language.
                                            This option is exclusive with -spirv_input.
                                            This option is exclusive with -llvm_text.

  -spirv_input                              Indicates that input file is a spirV binary.
                                            Default is OpenCL C kernel language format.
                                            This option is exclusive with -llvm_input.
                                            This option is exclusive with -llvm_text.

  -options_name                             Will add suffix to output files.
                                            This suffix will be generated based on input
                                            options (useful when rebuilding with different
                                            set of options so that results won't get
                                            overwritten).
                                            This suffix is added always as the last part
                                            of the filename (even after file's extension).
                                            It does not affect '--output' parameter and can
                                            be used along with it ('--output' parameter
                                            defines the base name - i.e. prefix).

  -force_stos_opt                           Will forcibly enable stateless to stateful optimization,
                                            i.e. skip "-cl-intel-greater-than-4GB-buffer-required".

  -q                                        Will silence output messages (except errors).

  -qq                                       Will silence most of output messages.

  -v                                        Verbose mode.

  -spv_only                                 Will generate only spirV file.

  -cpp_file                                 Will generate c++ file with C-array
                                            containing Intel Compute device binary.

  -gen_file                                 Will generate gen file.

  -output_no_suffix                         Prevents ocloc from adding family name suffix.

  --help                                    Print this usage message.

  -revision_id <revision_id>                Target stepping. Can be decimal or hexadecimal value.

  -exclude_ir                               Excludes IR from the output binary file.

  --format                                  Enforce given binary format. The possible values are:
                                            --format zebin - Enforce generating zebin binary

  -stateful_address_mode                    Enforce given addressing mode. The possible values are:
                                            -stateful_address_mode bindful - enforce generating in bindful mode
                                            -stateful_address_mode bindless - enforce generating in bindless mode
                                            -stateful_address_mode default - default mode
                                            not defined: default mode.

  -heapless_mode                            Enforce heapless mode for the binary. The possible values are:
                                            -heapless_mode enable  - enforce generating in heapless mode
                                            -heapless_mode disable - enforce generating in heapful mode
                                            -heapless_mode default - default mode for current platform

  -config                                   Target hardware info config for a single device,
                                            e.g 1x4x8.

-spec_const <filename>                      File containing specialization constants for SPIR-V
                                            or PISA input.
                                            Each line should contain: <spec_constant_id>: <value>
                                            Example: 0: 32505859

  -pisa_input                               Indicates that input file is a pisa file.
                                            This option is exclusive with -spirv_input.
                                            This option is exclusive with -llvm_text.
                                            This option is exclusive with -llvm_input.

  -emit_pisa                                Will emit pisa file. Works with OpenCL C,
                                            SPIR-V and LLVM input.
                                            This option is exclusive with -spv_only.
                                            This option is exclusive with -pisa_input.

Examples :
  Compile file to Intel Compute GPU device binary (out = source_file_Xe3Core.bin)
    ocloc -file source_file.cl -device ptl-h
)OCLOC_HELP",
                      getSupportedDevices(argHelper).c_str(),
                      getDeprecatedDevices(argHelper).c_str());
}

void OfflineCompiler::storeBinary(
    char *&pDst,
    size_t &dstSize,
    const void *pSrc,
    const size_t srcSize) {
    dstSize = 0;

    DEBUG_BREAK_IF(!(pSrc && srcSize > 0));

    delete[] pDst;
    pDst = new char[srcSize];

    dstSize = static_cast<uint32_t>(srcSize);
    memcpy_s(pDst, dstSize, pSrc, srcSize);
}

void OfflineCompiler::createTempSourceFileForDebug() {
    if (!CompilerOptions::contains(options, CompilerOptions::generateDebugInfo) || CompilerOptions::contains(options, CompilerOptions::useCMCompiler) ||
        CompilerOptions::contains(options, CompilerOptions::generateSourcePath)) {
        return;
    }

    auto sourceHash = std::to_string(NEO::Hash::hash(sourceCode.c_str(), sourceCode.size()));
    std::error_code errorCode;
    auto temporarySourceCodeDirectory = std::filesystem::absolute(std::filesystem::temp_directory_path(errorCode) / ("ocloc_" + sourceHash));
    createDir(temporarySourceCodeDirectory.string());
    auto temporarySourceCodeFile = (temporarySourceCodeDirectory / ("main_" + sourceHash + ".cl")).string();

    NEO::writeDataToFile(temporarySourceCodeFile.c_str(), std::string_view(sourceCode.c_str(), sourceCode.size()), false);

    auto sourcePathForDebugInfo = inputFile;
    if (argHelper->fileExists(temporarySourceCodeFile)) {
        sourcePathForDebugInfo = temporarySourceCodeFile;
        if (!isQuiet()) {
            argHelper->printf("Temporary source file for debug info created: %s\n", temporarySourceCodeFile.c_str());
        }
    } else {
        argHelper->printf("Warning: could not create temporary source file for debug info: %s\n", temporarySourceCodeFile.c_str());
    }
    std::string sourcePathWithFile = CompilerOptions::generateSourcePath.str() + " " + CompilerOptions::wrapInQuotes(sourcePathForDebugInfo);
    options = CompilerOptions::concatenate(options, sourcePathWithFile);
}

void OfflineCompiler::writeOutAllFiles() {
    std::string fileBase;
    std::string fileTrunk = getFileNameTrunk(inputFile);
    if (outputNoSuffix) {
        if (outputFile.empty()) {
            fileBase = fileTrunk;
        } else {
            fileBase = outputFile;
        }
    } else {
        if (outputFile.empty()) {
            fileBase = fileTrunk + "_" + productFamilyName;
        } else {
            fileBase = outputFile + "_" + productFamilyName;
        }
    }

    if (outputDirectory != "") {
        std::list<std::string> dirList;
        std::string tmp = outputDirectory;
        size_t pos = outputDirectory.size() + 1;

        do {
            dirList.push_back(tmp);
            pos = tmp.find_last_of("/\\", pos);
            tmp = tmp.substr(0, pos);
        } while (pos != std::string::npos && !tmp.empty());

        while (!dirList.empty()) {
            int retVal = createDir(dirList.back());
            if (retVal != OCLOC_SUCCESS) {
                argHelper->printf("Error: Failed to create directory '%s'.\n", dirList.back().c_str());
            }
            dirList.pop_back();
        }
    }

    if (!binaryOutputFile.empty()) {
        std::string outputFile = generateFilePath(outputDirectory, binaryOutputFile, "");
        if (isOnlyIr()) {
            argHelper->saveOutput(outputFile, irBinary, irBinarySize);
        } else if (genBinary) {
            argHelper->saveOutput(outputFile, genBinary, genBinarySize);
        }
        return;
    }

    if (irBinary && (this->inputCodeType == IGC::CodeType::oclC)) {
        std::string irOutputFileName = generateFilePathForIr(fileBase) + generateOptsSuffix();

        argHelper->saveOutput(irOutputFileName, irBinary, irBinarySize);
    }

    if (genBinary) {
        if (useGenFile) {
            std::string genOutputFile = generateFilePath(outputDirectory, fileBase, ".gen") + generateOptsSuffix();
            argHelper->saveOutput(genOutputFile, genBinary, genBinarySize);
        }

        if (useCppFile) {
            std::string cppOutputFile = generateFilePath(outputDirectory, fileBase, ".cpp");
            std::string cpp = parseBinAsCharArray((uint8_t *)genBinary, genBinarySize, fileTrunk);
            argHelper->saveOutput(cppOutputFile, cpp.c_str(), cpp.size());
        }

        auto outBinFormatExt = getFileExtension(this->outBinFormat);
        std::string genOutputFile = generateFilePath(outputDirectory, fileBase, outBinFormatExt.c_str()) + generateOptsSuffix();
        if (outputNoSuffix) {
            // temporary fix for backwards compatibility with oneAPI 2023.1 and older
            // after adding ".bin" extension to name of binary output file
            // if "-output filename" is passed with ".out" or ".exe" extension - do not append ".bin"
            if (outputFile.empty()) {
                genOutputFile = generateFilePath(outputDirectory, fileBase, ".bin");
            } else {
                size_t extPos = fileBase.find_last_of('.', fileBase.size());
                std::string fileExt = ".bin";
                if (extPos != std::string::npos) {
                    auto existingExt = fileBase.substr(extPos, fileBase.size());
                    if (existingExt == ".out" || existingExt == ".exe") {
                        fileExt = "";
                    }
                }
                genOutputFile = generateFilePath(outputDirectory, fileBase, fileExt.c_str());
            }
        }
        argHelper->saveOutput(genOutputFile, genBinary, genBinarySize);
    }

    if (debugDataBinary) {
        std::string debugOutputFile = generateFilePath(outputDirectory, fileBase, ".dbg") + generateOptsSuffix();

        argHelper->saveOutput(
            debugOutputFile,
            debugDataBinary,
            debugDataBinarySize);
    }
}

int OfflineCompiler::createDir(const std::string &path) {
    auto result = IoFunctions::mkdirPtr(path.c_str());
    if (result != 0) {
        if (errno == EEXIST) {
            // Directory already exists, not an error
            return OCLOC_SUCCESS;
        } else {
            return OCLOC_INVALID_FILE;
        }
    }
    return OCLOC_SUCCESS;
}

bool OfflineCompiler::readOptionsFromFile(std::string &options, const std::string &file, OclocArgHelper *helper) {
    if (!helper->fileExists(file)) {
        return false;
    }
    size_t optionsSize = 0U;
    auto optionsFromFile = helper->loadDataFromFile(file, optionsSize);
    if (optionsSize > 0) {
        // Remove comment containing copyright header
        options = optionsFromFile.get();
        size_t commentBegin = options.find("/*");
        size_t commentEnd = options.rfind("*/");
        if (commentBegin != std::string::npos && commentEnd != std::string::npos) {
            auto sizeToReplace = commentEnd - commentBegin + 2;
            options = options.replace(commentBegin, sizeToReplace, "");
            size_t optionsBegin = options.find_first_not_of(" \t\n\r");
            if (optionsBegin != std::string::npos) {
                options = options.substr(optionsBegin, options.length());
            }
        }
        auto trimPos = options.find_last_not_of(" \n\r");
        options = options.substr(0, trimPos + 1);
    }
    return true;
}

void OfflineCompiler::enforceFormat(std::string &format) {
    std::transform(format.begin(), format.end(), format.begin(),
                   [](auto c) { return std::tolower(c); });
    if (format == "zebin") {
        // zebin is enabled by default
    } else {
        argHelper->printf("Invalid format passed: %s. Ignoring.\n", format.c_str());
    }
}

std::string generateFilePath(const std::string &directory, const std::string &fileNameBase, const char *extension) {
    UNRECOVERABLE_IF(extension == nullptr);

    if (directory.empty()) {
        return fileNameBase + extension;
    }

    bool hasTrailingSlash = (*directory.rbegin() == '/');
    std::string ret;
    ret.reserve(directory.size() + (hasTrailingSlash ? 0 : 1) + fileNameBase.size() + strlen(extension) + 1);
    ret.append(directory);
    if (false == hasTrailingSlash) {
        ret.append("/", 1);
    }
    ret.append(fileNameBase);
    ret.append(extension);

    return ret;
}

bool OfflineCompiler::useIgcAsFcl() {
    if (0 != debugManager.flags.UseIgcAsFcl.get()) {
        if (1 == debugManager.flags.UseIgcAsFcl.get()) {
            return true;
        } else if (2 == debugManager.flags.UseIgcAsFcl.get()) {
            return false;
        }
    }

    if (nullptr == compilerProductHelper) {
        return false;
    }
    return compilerProductHelper->useIgcAsFcl();
}
int OfflineCompiler::loadSpecializationConstants(const std::string &filename) {
    if (!argHelper) {
        return OCLOC_OUT_OF_HOST_MEMORY;
    }
    if (!argHelper->fileExists(filename)) {
        argHelper->printf("Error: Spec constants file not found: %s\n", filename.c_str());
        return OCLOC_INVALID_FILE;
    }

    std::vector<std::string> lines;
    argHelper->readFileToVectorOfStrings(filename, lines);

    if (lines.empty()) {
        argHelper->printf("Error: Spec constants file is empty\n");
        return OCLOC_INVALID_FILE;
    }

    std::map<uint32_t, uint64_t> tempSpecConstants;

    for (size_t i = 0; i < lines.size(); ++i) {
        const auto &line = lines[i];

        if (line.empty() || std::all_of(line.begin(), line.end(), ::isspace)) {
            argHelper->printf("Error: Line %zu is empty or contains only whitespace\n", i + 1);
            return OCLOC_INVALID_COMMAND_LINE;
        }

        size_t colonPos = line.find(':');
        if (colonPos == std::string::npos || colonPos == 0 || colonPos >= line.length() - 2 ||
            line[colonPos + 1] != ' ') {
            argHelper->printf("Error: Invalid format in line %zu: %s\n", i + 1, line.c_str());
            argHelper->printf("       Expected format: \"ID: value\" (with space after colon)\n");
            return OCLOC_INVALID_COMMAND_LINE;
        }

        std::string idStr = line.substr(0, colonPos);
        std::string valueStr = line.substr(colonPos + 2);

        auto isNotDigit = [](char c) { return !std::isdigit(static_cast<unsigned char>(c)); };

        if (std::any_of(idStr.begin(), idStr.end(), isNotDigit)) {
            argHelper->printf("Error: ID in line %zu contains non-digit character: %s\n", i + 1, idStr.c_str());
            return OCLOC_INVALID_COMMAND_LINE;
        }

        if (std::any_of(valueStr.begin(), valueStr.end(), isNotDigit)) {
            argHelper->printf("Error: Value in line %zu contains non-digit character: %s\n", i + 1, valueStr.c_str());
            return OCLOC_INVALID_COMMAND_LINE;
        }

        uint32_t id;
        uint64_t value;

        try {
            id = static_cast<uint32_t>(std::stoul(idStr));
            value = static_cast<uint64_t>(std::stoull(valueStr));
        } catch (...) {
            argHelper->printf("Error: Failed to convert ID or value to number in line %zu\n", i + 1);
            return OCLOC_INVALID_COMMAND_LINE;
        }

        auto [iter, inserted] = tempSpecConstants.emplace(id, value);
        if (!inserted) {
            argHelper->printf("Error: Duplicate ID %u found in line %zu\n", id, i + 1);
            return OCLOC_INVALID_COMMAND_LINE;
        }
    }

    if (tempSpecConstants.size() > 1) {
        uint32_t expectedId = 0;
        for (const auto &[id, value] : tempSpecConstants) {
            if (id != expectedId) {
                argHelper->printf("Error: IDs must form a continuous sequence starting from 0. Missing ID: %u\n", expectedId);
                return OCLOC_INVALID_COMMAND_LINE;
            }
            ++expectedId;
        }
    }

    specConstants = std::move(tempSpecConstants);
    return OCLOC_SUCCESS;
}
} // namespace NEO
