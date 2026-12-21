# md4qt is a Qt Core-only static library. Build its pinned source directly so
# Desktop does not need KDE's Extra CMake Modules on Windows or Android.
include(FetchContent)
include(GenerateExportHeader)

FetchContent_Declare(md4qt
    URL https://codeload.github.com/KDE/md4qt/tar.gz/439939520b45b088cd159cb71237ccd241d85562
    URL_HASH SHA256=0163d7a82939d39bb197225a706230ed53c872c12cb2c7d59c504c958a7e5121
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _lyralab_no_cmake)
FetchContent_MakeAvailable(md4qt)

file(GLOB md4qt_sources CONFIGURE_DEPENDS "${md4qt_SOURCE_DIR}/src/*.cpp")
add_library(lyralab_md4qt STATIC ${md4qt_sources})
add_library(md4qt::md4qt ALIAS lyralab_md4qt)
set_target_properties(lyralab_md4qt PROPERTIES
    CXX_STANDARD 17
    POSITION_INDEPENDENT_CODE ON)
set(md4qt_headers "${CMAKE_BINARY_DIR}/md4qt-headers")
file(MAKE_DIRECTORY "${md4qt_headers}/md4qt")
file(GLOB md4qt_public_headers CONFIGURE_DEPENDS "${md4qt_SOURCE_DIR}/src/*.h")
file(COPY ${md4qt_public_headers} DESTINATION "${md4qt_headers}/md4qt")
generate_export_header(lyralab_md4qt
    BASE_NAME md4qt
    EXPORT_FILE_NAME "${md4qt_headers}/md4qt/md4qt_export.h")
target_include_directories(lyralab_md4qt SYSTEM PUBLIC "${md4qt_headers}"
    PRIVATE "${md4qt_headers}/md4qt")
target_link_libraries(lyralab_md4qt PUBLIC Qt6::Core)

# The Rust bridge renders bounded SVGs in process and avoids a runtime CLI,
# JavaScript engine or additional packaged executable.
find_program(LYRALAB_CARGO_EXECUTABLE cargo REQUIRED)
find_package(Threads REQUIRED)
set(LYRALAB_CARGO_HOME "${CMAKE_BINARY_DIR}/cargo-home" CACHE PATH
    "Cargo registry and package cache for the Mermaid renderer")
set(LYRALAB_RUST_TARGET "" CACHE STRING
    "Rust target triple for the Mermaid renderer (empty selects the platform default)")

set(merman_target "${LYRALAB_RUST_TARGET}")
if(NOT merman_target)
    if(ANDROID)
        if(ANDROID_ABI STREQUAL "arm64-v8a")
            set(merman_target aarch64-linux-android)
        elseif(ANDROID_ABI STREQUAL "armeabi-v7a")
            set(merman_target armv7-linux-androideabi)
        elseif(ANDROID_ABI STREQUAL "x86_64")
            set(merman_target x86_64-linux-android)
        elseif(ANDROID_ABI STREQUAL "x86")
            set(merman_target i686-linux-android)
        else()
            message(FATAL_ERROR "Unsupported Rust Android ABI: ${ANDROID_ABI}")
        endif()
    elseif(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        if(CMAKE_SIZEOF_VOID_P EQUAL 8)
            set(merman_target x86_64-pc-windows-gnu)
        else()
            set(merman_target i686-pc-windows-gnu)
        endif()
    elseif(CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "Set LYRALAB_RUST_TARGET for cross-compiling the Mermaid renderer")
    endif()
endif()

set(merman_target_dir "${CMAKE_BINARY_DIR}/merman-target")
set(merman_output_dir "${merman_target_dir}")
set(merman_target_args "")
if(merman_target)
    list(APPEND merman_target_args --target "${merman_target}")
    set(merman_output_dir "${merman_output_dir}/${merman_target}")
endif()
if(merman_target MATCHES "windows-msvc$" OR (WIN32 AND MSVC AND NOT merman_target))
    set(merman_library "${merman_output_dir}/release/lyralab_mermaid.lib")
else()
    set(merman_library "${merman_output_dir}/release/liblyralab_mermaid.a")
endif()

set(merman_manifest "${CMAKE_CURRENT_SOURCE_DIR}/Desktop/merman/Cargo.toml")
set(merman_lock "${CMAKE_CURRENT_SOURCE_DIR}/Desktop/merman/Cargo.lock")
set(merman_source "${CMAKE_CURRENT_SOURCE_DIR}/Desktop/merman/src/lib.rs")
add_custom_command(
    OUTPUT "${merman_library}"
    COMMAND "${CMAKE_COMMAND}" -E env "CARGO_HOME=${LYRALAB_CARGO_HOME}"
        "${LYRALAB_CARGO_EXECUTABLE}" build --locked --release --jobs 4
        --manifest-path "${merman_manifest}" --target-dir "${merman_target_dir}"
        ${merman_target_args}
    DEPENDS "${merman_manifest}" "${merman_lock}" "${merman_source}"
    COMMENT "Building Merman Mermaid renderer"
    VERBATIM)
add_custom_target(lyralab_merman_build DEPENDS "${merman_library}")
add_library(lyralab_merman STATIC IMPORTED GLOBAL)
set_target_properties(lyralab_merman PROPERTIES IMPORTED_LOCATION "${merman_library}")
add_dependencies(lyralab_merman lyralab_merman_build)
target_link_libraries(lyralab_merman INTERFACE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(lyralab_merman INTERFACE ws2_32 userenv bcrypt ntdll advapi32)
elseif(ANDROID)
    target_link_libraries(lyralab_merman INTERFACE log m)
else()
    target_link_libraries(lyralab_merman INTERFACE m)
endif()
