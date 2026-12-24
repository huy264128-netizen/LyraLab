cmake_minimum_required(VERSION 3.25)
project(LyraLab VERSION 0.1.0 LANGUAGES CXX)

set(LYRALAB_SUPPORTED_PLATFORMS win linux android)
if(WIN32)
    set(LYRALAB_TARGET_PLATFORM win)
elseif(ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "Android")
    set(LYRALAB_TARGET_PLATFORM android)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(LYRALAB_TARGET_PLATFORM linux)
else()
    message(FATAL_ERROR
        "Unsupported target platform '${CMAKE_SYSTEM_NAME}'. "
        "LyraLab currently supports: ${LYRALAB_SUPPORTED_PLATFORMS}.")
endif()
message(STATUS "LyraLab target platform: ${LYRALAB_TARGET_PLATFORM}")

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

option(LYRALAB_BUILD_DESKTOP "Build the Qt Widgets client" ON)
if(LYRALAB_BUILD_DESKTOP AND NOT ANDROID AND
   NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ExtensionSDK/CMakeLists.txt")
    message(FATAL_ERROR
        "The native extension SDK is missing. From the LyraLab repository root, run "
        "'git submodule update --init -- ExtensionSDK' and configure again.")
endif()

find_package(Qt6 REQUIRED COMPONENTS Core)
include(FetchContent)
set(LYRALAB_MAOTL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../MaoTL" CACHE PATH
    "Local MaoTL checkout (empty to fetch the pinned revision)")
if(LYRALAB_MAOTL_DIR AND EXISTS "${LYRALAB_MAOTL_DIR}/CMakeLists.txt"
   AND NOT FETCHCONTENT_SOURCE_DIR_MAOTL)
    set(FETCHCONTENT_SOURCE_DIR_MAOTL "${LYRALAB_MAOTL_DIR}")
endif()
FetchContent_Declare(MaoTL
    URL https://codeload.github.com/huy264128-netizen/MaoTL/tar.gz/2dd68f5e88c192133ccffe61358731b4a5f798cd
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(MaoTL)

function(lyralab_add_sources target)
    cmake_parse_arguments(SRC "" "ROOT;EXCLUDE" "" ${ARGN})
    if(NOT SRC_ROOT)
        set(SRC_ROOT src)
    endif()
    file(GLOB_RECURSE sources CONFIGURE_DEPENDS
        RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
        "${SRC_ROOT}/*.cpp" "${SRC_ROOT}/*.cc" "${SRC_ROOT}/*.cxx"
        "${SRC_ROOT}/*.h" "${SRC_ROOT}/*.hpp" "${SRC_ROOT}/*.hh" "${SRC_ROOT}/*.hxx"
    )
    if(SRC_EXCLUDE)
        list(FILTER sources EXCLUDE REGEX "^${SRC_EXCLUDE}/")
    endif()
    foreach(platform_dir IN LISTS LYRALAB_SUPPORTED_PLATFORMS)
        if(NOT platform_dir STREQUAL LYRALAB_TARGET_PLATFORM)
            list(FILTER sources EXCLUDE REGEX "(^|/)${platform_dir}/")
        endif()
    endforeach()
    target_sources(${target} PRIVATE ${sources})
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/${SRC_ROOT}")
endfunction()

add_subdirectory(General)
add_subdirectory(Helper)
if(ANDROID)
    option(BUILD_TESTING "Build the testing tree." OFF)
endif()
include(CTest)
if(LYRALAB_BUILD_DESKTOP)
    find_package(Qt6 REQUIRED COMPONENTS Widgets Network Svg)
    find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
    find_package(Qt6Keychain CONFIG REQUIRED)
    include(cmake/Markdown.cmake)
    if(NOT ANDROID)
        if(BUILD_TESTING)
            # The host tests load both example libraries.
            enable_language(C)
            set(LYRALAB_BUILD_EXTENSION_EXAMPLES ON)
        endif()
        add_subdirectory(ExtensionSDK)
        add_subdirectory(ExtensionHost)
    endif()
    add_subdirectory(Desktop)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Packaging.cmake")

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "x86_64"
   AND EXISTS "${maotl_SOURCE_DIR}/clangd" AND IS_DIRECTORY "${maotl_SOURCE_DIR}/.clangd-support")
    foreach(item IN ITEMS clangd .clangd-support)
        file(CREATE_LINK "${maotl_SOURCE_DIR}/${item}" "${CMAKE_BINARY_DIR}/${item}" SYMBOLIC)
    endforeach()
endif()
