// Minimal stand-in for Cemu's Common/precompiled.h, providing only what the
// files copied into third_party/cemu need. Part of botw-recomp (MIT).
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

using uint64 = uint64_t; using uint32 = uint32_t; using uint16 = uint16_t; using uint8 = uint8_t;
using sint64 = int64_t; using sint32 = int32_t; using sint16 = int16_t; using sint8 = int8_t;
#if defined(_MSC_VER)
typedef unsigned long DWORD;
#else
typedef uint32_t DWORD;
#endif
using uint64le = uint64_t; using uint32le = uint32_t; using uint16le = uint16_t; using uint8le = uint8_t;

#if defined(_MSC_VER)
#include <intrin.h>
#endif
#if defined(_MSC_VER) && !defined(__clang__)
inline uint64 _swapEndianU64(uint64 v) { return _byteswap_uint64(v); }
inline uint32 _swapEndianU32(uint32 v) { return _byteswap_ulong(v); }
inline uint16 _swapEndianU16(uint16 v) { return _byteswap_ushort(v); }
#else
inline uint64 _swapEndianU64(uint64 v) { return __builtin_bswap64(v); }
inline uint32 _swapEndianU32(uint32 v) { return __builtin_bswap32(v); }
inline uint16 _swapEndianU16(uint16 v) { return __builtin_bswap16(v); }
#endif
#if !defined(_MSC_VER)
inline uint8 _BitScanReverse(DWORD* index, uint32 mask) { if (!mask) return 0; *index = 31 - __builtin_clz(mask); return 1; }
inline uint8 _BitScanForward(DWORD* index, uint32 mask) { if (!mask) return 0; *index = __builtin_ctz(mask); return 1; }
#endif
inline sint32 _swapEndianS32(sint32 v) { return (sint32)_swapEndianU32((uint32)v); }
inline sint16 _swapEndianS16(sint16 v) { return (sint16)_swapEndianU16((uint16)v); }

void cemuCompatLog(const char* fmt, ...);
void cemuCompatAssertFailed(const char* what);
inline void cemu_assert(bool c) { if (!c) cemuCompatAssertFailed("cemu_assert"); }
inline void cemu_assert_debug(bool) {}
inline void cemu_assert_unimplemented() { cemuCompatLog("cemu_assert_unimplemented"); }
inline void cemu_assert_suspicious() {}
inline void cemu_assert_error() { cemuCompatAssertFailed("cemu_assert_error"); }

enum class LogType { Force, GX2, Graphics, CoreinitMem, CoreinitThread, APIErrors, UnsupportedAPI };
// Cemu formats with {} placeholders; we only surface messages logged as Force, verbatim.
template <typename... Args> inline void cemuLog_log(LogType t, const char* fmt, Args&&...) {
    if (t == LogType::Force) cemuCompatLog("%s", fmt);
}
template <typename... Args> inline void cemuLog_logDebug(LogType, const char*, Args&&...) {}
#define cemuLog_logOnce(...) do { static bool __once = false; if (!__once) { __once = true; cemuLog_log(__VA_ARGS__); } } while (0)
#define cemuLog_logDebugOnce(...) do {} while (0)
#define debug_printf(...) do {} while (0)
#define forceLog_printf(...) cemuCompatLog(__VA_ARGS__)

template <typename T> constexpr bool HAS_FLAG(T v, T f) { return (v & f) == f; }

#ifndef DEFINE_ENUM_FLAG_OPERATORS
#define DEFINE_ENUM_FLAG_OPERATORS(T) \
    inline T operator~(T a) { return static_cast<T>(~static_cast<std::underlying_type_t<T>>(a)); } \
    inline T operator|(T a, T b) { return static_cast<T>(static_cast<std::underlying_type_t<T>>(a) | static_cast<std::underlying_type_t<T>>(b)); } \
    inline T operator&(T a, T b) { return static_cast<T>(static_cast<std::underlying_type_t<T>>(a) & static_cast<std::underlying_type_t<T>>(b)); } \
    inline T operator^(T a, T b) { return static_cast<T>(static_cast<std::underlying_type_t<T>>(a) ^ static_cast<std::underlying_type_t<T>>(b)); } \
    inline T& operator|=(T& a, T b) { return a = a | b; } \
    inline T& operator&=(T& a, T b) { return a = a & b; } \
    inline T& operator^=(T& a, T b) { return a = a ^ b; }
#endif
template <typename T> inline T GetBits(T value, uint32 index, uint32 numBits) { T mask = (1 << numBits) - 1; return (value >> index) & mask; }
template <typename T> inline void SetBits(T& value, uint32 index, uint32 numBits, uint32 bitValue) { T mask = (1 << numBits) - 1; value &= ~(mask << index); value |= (bitValue << index); }

#include "enumFlags.h"
#include "betype.h"
#include "MemPtr.h"
