/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/is_pow2.h"

#include "level_zero/api/opencl/source/helpers/leo_base_object.h"

#include "CL/cl_ext.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <tuple>
#include <type_traits>

namespace NEO {

struct MemoryProperties;

namespace LEO {

class CommandBuffer;
class CommandQueue;
class MemObj;
class Buffer;
class Image;
class Kernel;
class Event;
class Context;
class ClDevice;
class Platform;
class Program;
class Sampler;

using EventWaitList = std::span<const cl_event>;
using DeviceList = std::span<const cl_device_id>;
using MemObjList = std::span<const cl_mem>;

enum class PatternSize : size_t {};

template <typename T>
struct TypedMemObj {
    const cl_mem memObj;

    constexpr explicit TypedMemObj(cl_mem memObj) noexcept : memObj(memObj) {}
};

using BufferObj = TypedMemObj<Buffer>;
using ImageObj = TypedMemObj<Image>;

template <typename Handle>
struct ClObjectTraits;

template <typename InternalType, cl_int invalidObjectError>
struct ClObjectTraitsBase {
    using type = InternalType;
    static constexpr cl_int invalidError = invalidObjectError;
};

// clang-format off
template <> struct ClObjectTraits<cl_context> : ClObjectTraitsBase<Context, CL_INVALID_CONTEXT> {};
template <> struct ClObjectTraits<cl_device_id> : ClObjectTraitsBase<ClDevice, CL_INVALID_DEVICE> {};
template <> struct ClObjectTraits<cl_platform_id> : ClObjectTraitsBase<Platform, CL_INVALID_PLATFORM> {};
template <> struct ClObjectTraits<cl_command_queue> : ClObjectTraitsBase<CommandQueue, CL_INVALID_COMMAND_QUEUE> {};
template <> struct ClObjectTraits<cl_command_buffer_khr> : ClObjectTraitsBase<CommandBuffer, CL_INVALID_COMMAND_BUFFER_KHR> {};
template <> struct ClObjectTraits<cl_event> : ClObjectTraitsBase<Event, CL_INVALID_EVENT> {};
template <> struct ClObjectTraits<cl_mem> : ClObjectTraitsBase<MemObj, CL_INVALID_MEM_OBJECT> {};
template <> struct ClObjectTraits<cl_sampler> : ClObjectTraitsBase<Sampler, CL_INVALID_SAMPLER> {};
template <> struct ClObjectTraits<cl_program> : ClObjectTraitsBase<Program, CL_INVALID_PROGRAM> {};
template <> struct ClObjectTraits<cl_kernel> : ClObjectTraitsBase<Kernel, CL_INVALID_KERNEL> {};
template <typename T> struct ClObjectTraits<TypedMemObj<T>> : ClObjectTraitsBase<T, CL_INVALID_MEM_OBJECT> {};
// clang-format on

template <typename Handle>
concept ClHandle = std::is_pointer_v<Handle> && requires { typename ClObjectTraits<Handle>::type; };

template <typename T>
using InternalObjectType = typename ClObjectTraits<std::decay_t<T>>::type;

[[nodiscard]] inline constexpr cl_int validateObject(const void *ptr) noexcept {
    return ptr != nullptr ? CL_SUCCESS : CL_INVALID_VALUE;
}

[[nodiscard]] inline constexpr cl_int validateObject(PatternSize ps) noexcept {
    const auto size = static_cast<size_t>(ps);
    return (size <= 128 && Math::isPow2(size)) ? CL_SUCCESS : CL_INVALID_VALUE;
}

template <ClHandle Handle>
[[nodiscard]] cl_int validateObject(Handle object) noexcept;

[[nodiscard]] cl_int validateObject(EventWaitList eventWaitList) noexcept;
[[nodiscard]] cl_int validateObject(DeviceList deviceList) noexcept;
[[nodiscard]] cl_int validateObject(MemObjList memObjList) noexcept;

template <typename T>
[[nodiscard]] inline T *castToInternalObject(TypedMemObj<T> typedMemObj) noexcept {
    return castToObject<T>(typedMemObj.memObj);
}

template <ClHandle Handle>
[[nodiscard]] inline InternalObjectType<Handle> *castToInternalObject(Handle object) noexcept {
    return castToObject<InternalObjectType<Handle>>(object);
}

template <typename T>
[[nodiscard]] inline cl_int validateObject(TypedMemObj<T> typedMemObj) noexcept {
    return castToInternalObject(typedMemObj) ? CL_SUCCESS : CL_INVALID_MEM_OBJECT;
}

namespace detail {

template <typename CastObj>
[[nodiscard]] inline InternalObjectType<CastObj> *castAndRecordFirstError(CastObj castObj, cl_int &errCode) noexcept {
    auto object = castToInternalObject(castObj);
    if (object == nullptr && errCode == CL_SUCCESS) [[unlikely]] {
        errCode = ClObjectTraits<CastObj>::invalidError;
    }
    return object;
}

template <typename... CastObjs>
[[nodiscard]] inline auto validateAndCastImpl(cl_int errCode, CastObjs... castObjs) noexcept {
    using Result = std::tuple<cl_int, InternalObjectType<CastObjs> *...>;
    if (errCode == CL_SUCCESS) [[likely]] {
        Result result{CL_SUCCESS, castAndRecordFirstError(castObjs, errCode)...};
        if (errCode == CL_SUCCESS) [[likely]] {
            return result;
        }
    }
    return Result{errCode, static_cast<InternalObjectType<CastObjs> *>(nullptr)...};
}

} // namespace detail

template <typename... CastObjs, typename... NonCastObjs>
[[nodiscard]] inline auto validateAndCast(std::tuple<CastObjs...> castObjs, std::tuple<NonCastObjs...> nonCastObjs) noexcept {
    const cl_int errCode = std::apply([](const auto &...args) {
        cl_int firstError = CL_SUCCESS;
        static_cast<void>((((firstError = validateObject(args)) == CL_SUCCESS) && ...));
        return firstError;
    },
                                      nonCastObjs);

    return std::apply([errCode](auto... args) { return detail::validateAndCastImpl(errCode, args...); }, castObjs);
}

template <typename... CastObjs>
[[nodiscard]] inline auto validateAndCast(std::tuple<CastObjs...> castObjs) noexcept {
    return validateAndCast(castObjs, std::tuple<>{});
}

template <ClHandle Handle>
[[nodiscard]] inline cl_int retainObject(Handle handle) {
    auto [retVal, object] = validateAndCast(std::make_tuple(handle));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return retVal;
    }

    object->incRefApi();
    return CL_SUCCESS;
}

template <ClHandle Handle>
[[nodiscard]] inline cl_int releaseObject(Handle handle) {
    auto [retVal, object] = validateAndCast(std::make_tuple(handle));
    if (retVal != CL_SUCCESS) [[unlikely]] {
        return retVal;
    }

    object->decRefApi();
    return CL_SUCCESS;
}

// Level Zero expresses copy regions and pitches in 32 bits (ze_copy_region_t and the pitch arguments of
// zeCommandListAppendMemoryCopyRegion / zeCommandListAppendImageCopy*Ext), while OpenCL passes them as size_t.
// A value that does not fit cannot be forwarded, so it has to be rejected instead of being silently truncated
// into a transfer at the wrong offset.
[[nodiscard]] inline constexpr bool fitsInUint32(size_t value) noexcept {
    return value <= std::numeric_limits<uint32_t>::max();
}

template <typename SourceT>
[[nodiscard]] inline std::array<uint32_t, 3> toUint32Dims(cl_uint workDim, const SourceT *values, uint32_t defaultValue) {
    std::array<uint32_t, 3> dims{defaultValue, defaultValue, defaultValue};
    for (cl_uint dim = 0; dim < workDim; ++dim) {
        dims[dim] = static_cast<uint32_t>(values[dim]);
    }
    return dims;
}

[[nodiscard]] inline constexpr bool rectArgsFitInUint32(const size_t *origin, const size_t *region,
                                                        size_t rowPitch, size_t slicePitch) noexcept {
    return std::ranges::all_of(std::array{origin[0], origin[1], origin[2], region[0], region[1], region[2], rowPitch, slicePitch}, fitsInUint32);
}

inline void applyDefaultRectPitches(const size_t *region, size_t &rowPitch, size_t &slicePitch, size_t elementSize) {
    if (rowPitch == 0) {
        rowPitch = region[0] * elementSize;
    }
    if (slicePitch == 0) {
        slicePitch = region[1] * rowPitch;
    }
}

inline uint32_t getUsedImageDimensions(cl_mem_object_type imageType) {
    switch (imageType) {
    case CL_MEM_OBJECT_IMAGE1D:
    case CL_MEM_OBJECT_IMAGE1D_BUFFER:
        return 1u;
    case CL_MEM_OBJECT_IMAGE2D:
    case CL_MEM_OBJECT_IMAGE1D_ARRAY:
        return 2u;
    default:
        return 3u;
    }
}

inline uint32_t getMipLevelOriginIndex(cl_mem_object_type imageType) {
    return getUsedImageDimensions(imageType);
}

[[nodiscard]] cl_int validateImageRegionAndOrigin(const size_t *origin, const size_t *region, const cl_image_desc &imageDesc) noexcept;
[[nodiscard]] cl_int validateYuvOperation(const size_t *origin, const size_t *region) noexcept;
[[nodiscard]] bool isPackedYuvImage(const cl_image_format *imageFormat) noexcept;
[[nodiscard]] cl_int validateYuvOperationIfPacked(const cl_image_format &imageFormat, const size_t *origin, const size_t *region) noexcept;
[[nodiscard]] bool areEventsInContext(EventWaitList eventWaitList, const Context *context) noexcept;
[[nodiscard]] bool isNV12Image(const cl_image_format *imageFormat) noexcept;

[[nodiscard]] cl_int validateImageFormat(const cl_image_format *imageFormat) noexcept;

[[nodiscard]] cl_int validateStandaloneImageDescriptor(const ClDevice &device,
                                                       const MemoryProperties &memoryProperties,
                                                       cl_mem_flags flags,
                                                       const cl_image_format *imageFormat,
                                                       const cl_image_desc *imageDesc,
                                                       const void *hostPtr) noexcept;

[[nodiscard]] cl_int validateImageCopy(const cl_image_format &srcFormat,
                                       const cl_image_format &dstFormat,
                                       const size_t *srcOrigin,
                                       const size_t *dstOrigin,
                                       const size_t *region) noexcept;

} // namespace LEO
} // namespace NEO
