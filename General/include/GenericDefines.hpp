#pragma once

#if defined(_MSC_VER) && !defined(__clang__)
static_assert(false,
              "LyraLab does not support MSVC: C++26 reflection is required.");
#endif

#include <array>
#include <bit>
#include <climits>
#include <string_view>

#if defined(__APPLE__) && defined(__MACH__)
#include <TargetConditionals.h>
#endif

namespace platform {

// Target operating system.
#if defined(_WIN32)
inline constexpr auto os = "windows";
#elif defined(__ANDROID__)
inline constexpr auto os = "android";
#elif defined(__linux__)
inline constexpr auto os = "linux";
#elif defined(__APPLE__) && defined(__MACH__)
#if TARGET_OS_MACCATALYST
inline constexpr auto os = "maccatalyst";
#elif TARGET_OS_TV
inline constexpr auto os = "tvos";
#elif TARGET_OS_WATCH
inline constexpr auto os = "watchos";
#elif TARGET_OS_VISION
inline constexpr auto os = "visionos";
#elif TARGET_OS_IOS
inline constexpr auto os = "ios";
#elif TARGET_OS_OSX
inline constexpr auto os = "macos";
#else
inline constexpr auto os = "apple";
#endif
#elif defined(__FreeBSD__)
inline constexpr auto os = "freebsd";
#elif defined(__EMSCRIPTEN__)
inline constexpr auto os = "emscripten";
#else
inline constexpr auto os = "unknown";
#endif

inline constexpr bool isWindows = std::string_view{os} == "windows";
inline constexpr bool isLinux = std::string_view{os} == "linux";
inline constexpr bool isAndroid = std::string_view{os} == "android";
inline constexpr std::array<std::string_view, 3> supportedPlatforms{
    "windows", "linux", "android"};
inline constexpr bool isSupportedPlatform = isWindows || isLinux || isAndroid;
inline constexpr bool isMacOS = std::string_view{os} == "macos";
#if defined(__APPLE__) && defined(__MACH__)
inline constexpr bool isApple = true;
#else
inline constexpr bool isApple = false;
#endif

// Target CPU architecture.
#if defined(_M_ARM64EC)
inline constexpr auto arch = "arm64ec";
#elif defined(__x86_64__) || defined(_M_X64) || defined(_M_AMD64)
inline constexpr auto arch = "x86_64";
#elif defined(__i386__) || defined(_M_IX86)
inline constexpr auto arch = "x86";
#elif defined(__aarch64__) || defined(_M_ARM64)
inline constexpr auto arch = "arm64";
#elif defined(__arm__) || defined(_M_ARM)
inline constexpr auto arch = "arm";
#elif defined(__riscv) && __riscv_xlen == 64
inline constexpr auto arch = "riscv64";
#elif defined(__riscv) && __riscv_xlen == 32
inline constexpr auto arch = "riscv32";
#elif defined(__powerpc64__)
inline constexpr auto arch = "ppc64";
#elif defined(__powerpc__)
inline constexpr auto arch = "ppc";
#elif defined(__loongarch64)
inline constexpr auto arch = "loongarch64";
#elif defined(__wasm64__)
inline constexpr auto arch = "wasm64";
#elif defined(__wasm32__)
inline constexpr auto arch = "wasm32";
#else
inline constexpr auto arch = "unknown";
#endif

inline constexpr auto pointerBits = sizeof(void *) * CHAR_BIT;
inline constexpr bool is32Bit = pointerBits == 32;
inline constexpr bool is64Bit = pointerBits == 64;
inline constexpr auto endian = std::endian::native;
inline constexpr bool isLittleEndian = endian == std::endian::little;
inline constexpr bool isBigEndian = endian == std::endian::big;

// Compiler identity and version (Clang also defines GCC-compatible macros).
#if defined(__clang__)
inline constexpr auto compiler = "clang";
inline constexpr int compilerMajor = __clang_major__;
inline constexpr int compilerMinor = __clang_minor__;
inline constexpr int compilerPatch = __clang_patchlevel__;
#elif defined(_MSC_VER)
inline constexpr auto compiler = "msvc";
inline constexpr int compilerMajor = _MSC_VER / 100;
inline constexpr int compilerMinor = _MSC_VER % 100;
inline constexpr int compilerPatch = _MSC_FULL_VER % 100000;
#elif defined(__GNUC__)
inline constexpr auto compiler = "gcc";
inline constexpr int compilerMajor = __GNUC__;
inline constexpr int compilerMinor = __GNUC_MINOR__;
inline constexpr int compilerPatch = __GNUC_PATCHLEVEL__;
#else
inline constexpr auto compiler = "unknown";
inline constexpr int compilerMajor = 0;
inline constexpr int compilerMinor = 0;
inline constexpr int compilerPatch = 0;
#endif

// C++ language mode and standard library.
#if defined(_MSVC_LANG)
inline constexpr long cppVersion = _MSVC_LANG;
#else
inline constexpr long cppVersion = __cplusplus;
#endif

#if defined(_LIBCPP_VERSION)
inline constexpr auto standardLibrary = "libc++";
inline constexpr long standardLibraryVersion = _LIBCPP_VERSION;
#elif defined(__GLIBCXX__)
inline constexpr auto standardLibrary = "libstdc++";
inline constexpr long standardLibraryVersion = __GLIBCXX__;
#elif defined(_MSVC_STL_VERSION)
inline constexpr auto standardLibrary = "msvc-stl";
inline constexpr long standardLibraryVersion = _MSVC_STL_VERSION;
#else
inline constexpr auto standardLibrary = "unknown";
inline constexpr long standardLibraryVersion = 0;
#endif

// NDEBUG controls whether standard assertions are enabled.
#ifdef NDEBUG
inline constexpr bool assertionsEnabled = false;
#else
inline constexpr bool assertionsEnabled = true;
#endif

} // namespace platform
