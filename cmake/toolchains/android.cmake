# LyraLab Android CMake toolchain wrapper.
#
# Resolves Android NDK/SDK and Qt for Android paths, enforces Qt 6 Android
# defaults (c++_shared, API >= 28, module-scan workaround), and optionally
# allows overriding the compiler for C++26 static reflection toolchains.

set(_lyralab_ndk "")
if(DEFINED LYRALAB_ANDROID_NDK AND NOT LYRALAB_ANDROID_NDK STREQUAL "")
    set(_lyralab_ndk "${LYRALAB_ANDROID_NDK}")
elseif(DEFINED ANDROID_NDK AND NOT ANDROID_NDK STREQUAL "")
    set(_lyralab_ndk "${ANDROID_NDK}")
elseif(DEFINED ANDROID_NDK_ROOT AND NOT ANDROID_NDK_ROOT STREQUAL "")
    set(_lyralab_ndk "${ANDROID_NDK_ROOT}")
elseif(DEFINED ENV{ANDROID_NDK_ROOT} AND NOT "$ENV{ANDROID_NDK_ROOT}" STREQUAL "")
    set(_lyralab_ndk "$ENV{ANDROID_NDK_ROOT}")
elseif(DEFINED ENV{ANDROID_NDK_HOME} AND NOT "$ENV{ANDROID_NDK_HOME}" STREQUAL "")
    set(_lyralab_ndk "$ENV{ANDROID_NDK_HOME}")
elseif(DEFINED ENV{ANDROID_NDK} AND NOT "$ENV{ANDROID_NDK}" STREQUAL "")
    set(_lyralab_ndk "$ENV{ANDROID_NDK}")
endif()

set(_lyralab_ndk_toolchain "${_lyralab_ndk}/build/cmake/android.toolchain.cmake")
if(NOT _lyralab_ndk OR NOT EXISTS "${_lyralab_ndk_toolchain}")
    message(FATAL_ERROR
        "Android NDK toolchain not found.\n"
        "Set one of -DLYRALAB_ANDROID_NDK=<path>, -DANDROID_NDK_ROOT=<path>, "
        "or environment variables ANDROID_NDK_ROOT / ANDROID_NDK_HOME / ANDROID_NDK.\n"
        "Expected file: <NDK>/build/cmake/android.toolchain.cmake")
endif()

set(ANDROID_NDK_ROOT "${_lyralab_ndk}" CACHE PATH "Path to the Android NDK")

if(NOT DEFINED ANDROID_SDK_ROOT OR ANDROID_SDK_ROOT STREQUAL "")
    if(DEFINED ENV{ANDROID_SDK_ROOT} AND NOT "$ENV{ANDROID_SDK_ROOT}" STREQUAL "")
        set(ANDROID_SDK_ROOT "$ENV{ANDROID_SDK_ROOT}" CACHE PATH "Path to the Android SDK")
    elseif(DEFINED ENV{ANDROID_HOME} AND NOT "$ENV{ANDROID_HOME}" STREQUAL "")
        set(ANDROID_SDK_ROOT "$ENV{ANDROID_HOME}" CACHE PATH "Path to the Android SDK")
    endif()
endif()

if(NOT DEFINED LYRALAB_QT_ANDROID_DIR OR LYRALAB_QT_ANDROID_DIR STREQUAL "")
    if(DEFINED ENV{QT_ANDROID_DIR} AND NOT "$ENV{QT_ANDROID_DIR}" STREQUAL "")
        set(LYRALAB_QT_ANDROID_DIR "$ENV{QT_ANDROID_DIR}" CACHE PATH "Path to Qt for Android prefix")
    endif()
endif()

if(NOT DEFINED QT_HOST_PATH OR QT_HOST_PATH STREQUAL "")
    if(DEFINED ENV{QT_HOST_PATH} AND NOT "$ENV{QT_HOST_PATH}" STREQUAL "")
        set(QT_HOST_PATH "$ENV{QT_HOST_PATH}" CACHE PATH "Path to host Qt installation")
    endif()
endif()

if(NOT DEFINED ANDROID_ABI OR ANDROID_ABI STREQUAL "")
    set(ANDROID_ABI "arm64-v8a" CACHE STRING "Target Android ABI")
endif()
set(_lyralab_supported_abis arm64-v8a armeabi-v7a x86_64 x86)
if(NOT ANDROID_ABI IN_LIST _lyralab_supported_abis)
    message(FATAL_ERROR
        "Unsupported ANDROID_ABI '${ANDROID_ABI}'. "
        "Supported ABIs: ${_lyralab_supported_abis}.")
endif()

if(NOT DEFINED ANDROID_PLATFORM OR ANDROID_PLATFORM STREQUAL "")
    set(ANDROID_PLATFORM "android-28" CACHE STRING "Target Android API level")
endif()

if(NOT DEFINED ANDROID_STL OR ANDROID_STL STREQUAL "")
    set(ANDROID_STL "c++_shared" CACHE STRING "Android C++ STL (Qt 6 requires c++_shared)")
endif()

# Work around CMake 3.29+ / C++20+ Android module scanning issue with Threads.
if(NOT DEFINED CMAKE_CXX_SCAN_FOR_MODULES)
    set(CMAKE_CXX_SCAN_FOR_MODULES OFF CACHE BOOL "Disable C++ module dependency scanning on Android")
endif()

list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES
    LYRALAB_ANDROID_NDK
    ANDROID_NDK_ROOT
    ANDROID_SDK_ROOT
    ANDROID_ABI
    ANDROID_PLATFORM
    ANDROID_STL
    LYRALAB_QT_ANDROID_DIR
    QT_HOST_PATH
    LYRALAB_ANDROID_C_COMPILER
    LYRALAB_ANDROID_CXX_COMPILER
    LYRALAB_ANDROID_CXX_FLAGS
)
list(REMOVE_DUPLICATES CMAKE_TRY_COMPILE_PLATFORM_VARIABLES)

set(_lyralab_qt_toolchain "")
if(LYRALAB_QT_ANDROID_DIR AND EXISTS "${LYRALAB_QT_ANDROID_DIR}/lib/cmake/Qt6/qt.toolchain.cmake")
    set(_lyralab_qt_toolchain "${LYRALAB_QT_ANDROID_DIR}/lib/cmake/Qt6/qt.toolchain.cmake")
endif()

if(_lyralab_qt_toolchain)
    set(QT_CHAINLOAD_TOOLCHAIN_FILE "${_lyralab_ndk_toolchain}" CACHE FILEPATH
        "Chainloaded Android NDK toolchain file" FORCE)
    include("${_lyralab_qt_toolchain}")
else()
    include("${_lyralab_ndk_toolchain}")
    if(LYRALAB_QT_ANDROID_DIR AND IS_DIRECTORY "${LYRALAB_QT_ANDROID_DIR}")
        list(APPEND CMAKE_FIND_ROOT_PATH "${LYRALAB_QT_ANDROID_DIR}")
        list(APPEND CMAKE_PREFIX_PATH "${LYRALAB_QT_ANDROID_DIR}")
    endif()
endif()

# Optional override for a C++26 static-reflection capable compiler targeting Android.
if(DEFINED LYRALAB_ANDROID_C_COMPILER AND NOT LYRALAB_ANDROID_C_COMPILER STREQUAL "")
    set(CMAKE_C_COMPILER "${LYRALAB_ANDROID_C_COMPILER}" CACHE FILEPATH
        "C compiler override for Android C++26 builds" FORCE)
endif()
if(DEFINED LYRALAB_ANDROID_CXX_COMPILER AND NOT LYRALAB_ANDROID_CXX_COMPILER STREQUAL "")
    set(CMAKE_CXX_COMPILER "${LYRALAB_ANDROID_CXX_COMPILER}" CACHE FILEPATH
        "C++ compiler override for Android C++26 builds" FORCE)
endif()
if(DEFINED LYRALAB_ANDROID_CXX_FLAGS AND NOT LYRALAB_ANDROID_CXX_FLAGS STREQUAL "")
    string(APPEND CMAKE_CXX_FLAGS_INIT " ${LYRALAB_ANDROID_CXX_FLAGS}")
endif()

unset(_lyralab_ndk)
unset(_lyralab_ndk_toolchain)
unset(_lyralab_supported_abis)
unset(_lyralab_qt_toolchain)
