/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/enum_cast.h"
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/helpers/options.h"
#include "shared/source/utilities/io_functions.h"

#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>

#if defined(_WIN32)
#include <process.h>
#pragma warning(disable : 4996)
#else
#include <unistd.h>
#endif

enum class DebugFunctionalityLevel {
    none,   // Debug functionality disabled
    full,   // Debug functionality fully enabled
    regKeys // Only registry key reads enabled
};

#if defined(_DEBUG)
constexpr DebugFunctionalityLevel globalDebugFunctionalityLevel = DebugFunctionalityLevel::full;
#elif defined(_RELEASE_INTERNAL) || defined(_RELEASE_BUILD_WITH_REGKEYS) || defined(OCLOC_ALLOW_REGKEYS)
constexpr DebugFunctionalityLevel globalDebugFunctionalityLevel = DebugFunctionalityLevel::regKeys;
#else
constexpr DebugFunctionalityLevel globalDebugFunctionalityLevel = DebugFunctionalityLevel::none;
#endif

namespace NEO {
template <typename StreamT, typename... Args>
void flushDebugStream(StreamT stream, Args &&...args) {
    IoFunctions::fflushPtr(stream);
}

void logDebugString(std::string_view debugString);

#if defined(__clang__)
#define NO_SANITIZE __attribute__((no_sanitize("undefined")))
#else
#define NO_SANITIZE
#endif

class SettingsReader;

enum class DebugVarPrefix : uint8_t {
    none = 1,
    neo = 2,
    neoL0 = 3,
    neoOcl = 4,
    neoOcloc = 5
};

using DVarsScopeMask = std::underlying_type_t<DebugVarPrefix>;
constexpr auto getDebugVarScopeMaskFor(DebugVarPrefix v) {
    return static_cast<DVarsScopeMask>(1U) << static_cast<DVarsScopeMask>(v);
}

template <DebugVarPrefix... vs>
constexpr auto getDebugVarScopeMaskFor() {
    return (0 | ... | getDebugVarScopeMaskFor(vs));
}

// compatibility with "old" behavior (prior to introducing scope masks)
constexpr inline DVarsScopeMask compatibilityMask = getDebugVarScopeMaskFor<DebugVarPrefix::neoL0, DebugVarPrefix::neoOcl>();

template <typename T>
struct DebugVarBase {
    using ChangeHook = void (*)(DebugVarBase<T> &variable, const T &newValue);
    static inline ChangeHook changeHook = nullptr;

    explicit DebugVarBase(const T &defaultValue) : value(defaultValue), defaultValue(defaultValue) {}
    explicit DebugVarBase(const T &defaultValue, DVarsScopeMask scopeMask) : value(defaultValue), defaultValue(defaultValue), scopeMask(scopeMask) {}
    T get() const {
        return value;
    }
    void set(T data) {
        if (changeHook) {
            changeHook(*this, data);
        }
        value = std::move(data);
    }
    const T &getRef() const {
        return value;
    }
    void setIfDefault(T data) {
        if (value == defaultValue) {
            this->set(data);
        }
    }

    void setPrefixType(DebugVarPrefix data) {
        prefixType = std::move(data);
    }
    DebugVarPrefix getPrefixType() const {
        return prefixType;
    }
    DVarsScopeMask getScopeMask() const {
        return scopeMask;
    }

    template <typename UserType>
    UserType getIfNotDefault(UserType userValue) const {
        return (value != defaultValue) ? static_cast<UserType>(value) : userValue;
    }

    template <typename UserType>
    void assignIfNotDefault(UserType &userDataForAssignment) const {
        if (value != defaultValue) {
            userDataForAssignment = static_cast<UserType>(value);
        }
    }

  private:
    T value;
    T defaultValue;
    DebugVarPrefix prefixType = DebugVarPrefix::none;
    DVarsScopeMask scopeMask = compatibilityMask;
};

// Represents immutable debug defaults as compile-time values,
// allowing release builds to eliminate disabled code paths.
template <typename T, auto defaultValueProvider, DVarsScopeMask scopeMask = compatibilityMask>
struct CompileTimeDebugVariable {
    static constexpr T get() {
        return defaultValueProvider();
    }

    static const T &getRef() {
        static const T value = defaultValueProvider();
        return value;
    }

    static constexpr DebugVarPrefix getPrefixType() {
        return DebugVarPrefix::none;
    }

    static constexpr DVarsScopeMask getScopeMask() {
        return scopeMask;
    }

    template <typename UserType>
    static constexpr UserType getIfNotDefault(UserType userValue) {
        return userValue;
    }

    template <typename UserType>
    static constexpr void assignIfNotDefault(UserType &) {
    }

    void setIfDefault(T) = delete;
};

template <bool useCompileTimeVariables, typename T, auto defaultValueProvider, DVarsScopeMask scopeMask = compatibilityMask>
struct DebugVariableSelector : DebugVarBase<T> {
    using DebugVarBase<T>::DebugVarBase;

    DebugVariableSelector() : DebugVarBase<T>(defaultValueProvider(), scopeMask) {}
};

template <typename T, auto defaultValueProvider, DVarsScopeMask scopeMask>
struct DebugVariableSelector<true, T, defaultValueProvider, scopeMask> : CompileTimeDebugVariable<T, defaultValueProvider, scopeMask> {};

template <bool useCompileTimeVariablesEnabled>
struct DebugVariablesT {                                // NOLINT(clang-analyzer-optin.performance.Padding)
    struct DEBUGGER_LOG_BITMASK {                       // NOLINT(readability-identifier-naming)
        constexpr static int32_t LOG_INFO{1};           // NOLINT(readability-identifier-naming)
        constexpr static int32_t LOG_ERROR{1 << 1};     // NOLINT(readability-identifier-naming)
        constexpr static int32_t LOG_THREADS{1 << 2};   // NOLINT(readability-identifier-naming)
        constexpr static int32_t LOG_MEM{1 << 3};       // NOLINT(readability-identifier-naming)
        constexpr static int32_t LOG_FIFO{1 << 4};      // NOLINT(readability-identifier-naming)
        constexpr static int32_t DUMP_ELF{1 << 10};     // NOLINT(readability-identifier-naming)
        constexpr static int32_t DUMP_TO_FILE{1 << 16}; // NOLINT(readability-identifier-naming)
    };

    static constexpr bool useCompileTimeVariables = useCompileTimeVariablesEnabled;
#define DECLARE_DEBUG_VARIABLE(dataType, variableName, defaultValue, description)                       \
    static constexpr dataType variableName##DefaultValueProvider() {                                    \
        return defaultValue;                                                                            \
    }                                                                                                   \
    DebugVariableSelector<useCompileTimeVariablesEnabled, dataType, variableName##DefaultValueProvider> \
        variableName;
#define DECLARE_DEBUG_SCOPED_V(dataType, variableName, defaultValue, scope, description)                       \
    static constexpr dataType variableName##DefaultValueProvider() {                                           \
        return defaultValue;                                                                                   \
    }                                                                                                          \
    DebugVariableSelector<useCompileTimeVariablesEnabled, dataType, variableName##DefaultValueProvider, scope> \
        variableName;
#define DECLARE_RUNTIME_DEBUG_VARIABLE(dataType, variableName, defaultValue, description) \
    DebugVarBase<dataType> variableName{defaultValue};
#define S_NONE getDebugVarScopeMaskFor(DebugVarPrefix::none)
#define S_NEO getDebugVarScopeMaskFor(DebugVarPrefix::neo)
#define S_OCL getDebugVarScopeMaskFor(DebugVarPrefix::neoOcl)
#define S_L0 getDebugVarScopeMaskFor(DebugVarPrefix::neoL0)
#define S_RT (S_NEO | S_OCL | S_L0 | S_NONE)
#define S_OCLOC getDebugVarScopeMaskFor(DebugVarPrefix::neoOcloc)
#define DECLARE_DEBUG_VARIABLE_OPT(enabled, dataType, variableName, defaultValue, description) DECLARE_DEBUG_VARIABLE(dataType, variableName, defaultValue, description)
#include "debug_variables.inl"
#define DECLARE_RELEASE_VARIABLE(dataType, variableName, defaultValue, description) \
    DebugVarBase<dataType> variableName{defaultValue};
#define DECLARE_RELEASE_VARIABLE_OPT(enabled, dataType, variableName, defaultValue, description) DECLARE_RELEASE_VARIABLE(dataType, variableName, defaultValue, description)
#include "release_variables.inl"
#undef DECLARE_RELEASE_VARIABLE_OPT
#undef DECLARE_RELEASE_VARIABLE
#define DECLARE_RAW_ENV_VARIABLE(dataType, variableName, envVarName, defaultValue, description) \
    DECLARE_RUNTIME_DEBUG_VARIABLE(dataType, variableName, defaultValue, description)
#define DECLARE_RAW_ENV_SCOPED_V(dataType, variableName, envVarName, defaultValue, scope, description) \
    DebugVarBase<dataType> variableName{defaultValue, scope};
#define DECLARE_RAW_ENV_VARIABLE_OPT(enabled, dataType, variableName, envVarName, defaultValue, description) \
    DECLARE_RAW_ENV_VARIABLE(dataType, variableName, envVarName, defaultValue, description)
#include "env_variables.inl"
#undef DECLARE_RAW_ENV_VARIABLE_OPT
#undef DECLARE_RAW_ENV_SCOPED_V
#undef DECLARE_RAW_ENV_VARIABLE
#undef S_OCLOC
#undef S_RT
#undef S_L0
#undef S_OCL
#undef S_NEO
#undef S_NONE
#undef DECLARE_DEBUG_VARIABLE_OPT
#undef DECLARE_DEBUG_SCOPED_V
#undef DECLARE_RUNTIME_DEBUG_VARIABLE
#undef DECLARE_DEBUG_VARIABLE
};

#if defined(NEO_USE_CONSTEXPR_DEBUG_VARIABLES)
struct DebugVariables : DebugVariablesT<true> {
#else
struct DebugVariables : DebugVariablesT<false> {
#endif
    DebugVariables();
    DebugVariables(const DebugVariables &other);
    DebugVariables(DebugVariables &&other);
    DebugVariables &operator=(const DebugVariables &other);
    DebugVariables &operator=(DebugVariables &&other);
    ~DebugVariables();

    bool operator==(const DebugVariables &other) const;
};

template <DebugFunctionalityLevel debugLevel>
class DebugSettingsManager : NEO::NonCopyableAndNonMovableClass {
  public:
    DebugSettingsManager(const char *registryPath);
    ~DebugSettingsManager();

    static consteval bool registryReadAvailable() {
        return (debugLevel == DebugFunctionalityLevel::full) || (debugLevel == DebugFunctionalityLevel::regKeys);
    }

    static consteval bool disabled() {
        return debugLevel == DebugFunctionalityLevel::none;
    }

    void getHardwareInfoOverride(std::string &hwInfoConfig);

    void injectSettingsFromReader();

    void refreshEnvVariables();

    DebugVariables flags;
    void *injectFcn = nullptr;

    void setReaderImpl(SettingsReader *newReaderImpl) {
        readerImpl.reset(newReaderImpl);
    }
    SettingsReader *getReaderImpl() {
        return readerImpl.get();
    }

    static consteval const char *getNonReleaseKeyName(const char *key) {
        return (disabled() && PURGE_DEBUG_KEY_NAMES) ? "" : key;
    }

    void getStringWithFlags(std::string &allFlags, std::string &changedFlags) const;

    template <typename FT>
    void logLazyEvaluateArgs(FT &&callable) {
        if (!disabled()) {
            callable();
        }
    }

    inline bool isTbxPageFaultManagerEnabled() {
        auto setCsr = flags.SetCommandStreamReceiver.get();
        auto isTbxMode = (setCsr == static_cast<int32_t>(CommandStreamReceiverType::tbx)) ||
                         (setCsr == static_cast<int32_t>(CommandStreamReceiverType::tbxWithAub));
        auto isFaultManagerEnabledInEnvVars = true;
        if (flags.EnableTbxPageFaultManager.get() == 0) {
            isFaultManagerEnabledInEnvVars = false;
        }
        return isFaultManagerEnabledInEnvVars && isTbxMode;
    }

    inline bool isDirectSubmissionInSimulationModeEnabled() {
        auto directSubmissionInSimulationMode = flags.EnableDirectSubmissionInSimulationMode.get();
        if (directSubmissionInSimulationMode != -1) {
            return directSubmissionInSimulationMode > 0;
        }
        auto isTbxOnlyMode = flags.SetCommandStreamReceiver.get() == static_cast<int32_t>(CommandStreamReceiverType::tbx);
        return isTbxOnlyMode && !isAllocationDumpSelected();
    }

    inline bool isAllocationDumpSelected() {
        return flags.AUBDumpBufferFormat.get() != "unk" || flags.AUBDumpImageFormat.get() != "unk";
    }

  protected:
    DVarsScopeMask scope = 0;
    std::unique_ptr<SettingsReader> readerImpl;
    bool isLoopAtDriverInitEnabled() const {
        auto loopingEnabled = flags.LoopAtDriverInit.get();
        return loopingEnabled;
    }

    void dumpFlags() const;
    static const char *settingsDumpFileName;
};

static_assert(NEO::NonCopyableAndNonMovable<DebugSettingsManager<DebugFunctionalityLevel::none>>);
static_assert(NEO::NonCopyableAndNonMovable<DebugSettingsManager<DebugFunctionalityLevel::full>>);
static_assert(NEO::NonCopyableAndNonMovable<DebugSettingsManager<DebugFunctionalityLevel::regKeys>>);

extern DebugSettingsManager<globalDebugFunctionalityLevel> debugManager;

struct DebugMessagesBitmask {
    constexpr static int32_t withPid = 1 << 0;
    constexpr static int32_t withTimestamp = 1 << 1;
};

class DurationLog {
    DurationLog() = delete;

  public:
    static std::string getTimeString();
    static std::string getTimestamp();
};

std::string getDebugPrintPrefix();

template <bool useFileBackend = true>
struct FileLoggerProxy {
    void logString(std::string_view data);
};

template <bool useRealFile, typename... Args>
void logStringToFile(FileLoggerProxy<useRealFile> &loggerProvider, const std::string &prefix, Args... args) {
    constexpr int buffSz = 4096;
    char buff[buffSz];

    int bytes = 0;
    if (not prefix.empty()) {
        bytes += IoFunctions::snprintf(buff, buffSz, "%s", prefix.c_str());
    }
    bytes += IoFunctions::snprintf(buff, buffSz - bytes, args...);

    const int bytesToCopy = std::min(buffSz, bytes + 1);
    buff[bytesToCopy - 1] = '\0';
    loggerProvider.logString({buff, static_cast<size_t>(bytesToCopy)});
}

template <bool useRealFile, typename... Args>
void printStringForMacroUseOnly(FileLoggerProxy<useRealFile> &loggerProvider, FILE *stream, Args... args) {

    enum class RedirectionMode : int32_t {
        inactive = 0,
        toStdout = 1,
        toStderr = 2,
        toFile = 3,
        maxSentinel = 4
    };

    const auto prefix = getDebugPrintPrefix();

    const auto redirectionMode = [&]() {
        const auto flag = NEO::debugManager.flags.ForcePrintsRedirection.get();
        if (flag > -1 && flag < toUnderlying(RedirectionMode::maxSentinel)) {
            return toEnum<RedirectionMode>(flag);
        }
        return RedirectionMode::inactive;
    }();

    switch (redirectionMode) {
    case RedirectionMode::toFile:
        NEO::logStringToFile(loggerProvider, prefix, args...);
        return;
    case RedirectionMode::toStdout:
        stream = stdout;
        break;
    case RedirectionMode::toStderr:
        stream = stderr;
        break;
    default:
        break;
    }

    if (not prefix.empty()) {
        IoFunctions::fprintf(stream, "%s", prefix.c_str());
    }
    IoFunctions::fprintf(stream, args...);
    flushDebugStream(stream, args...);
}

#define PRINT_STRING(flag, stream, ...)                                   \
    if (flag) {                                                           \
        auto fileLogger = NEO::FileLoggerProxy{};                         \
        NEO::printStringForMacroUseOnly(fileLogger, stream, __VA_ARGS__); \
    }

template <DebugFunctionalityLevel debugLevel>
const char *DebugSettingsManager<debugLevel>::settingsDumpFileName = "igdrcl_dumped.config";
}; // namespace NEO
