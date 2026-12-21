qt_add_executable(Desktop WIN32 MANUAL_FINALIZATION)
set_target_properties(Desktop PROPERTIES AUTOMOC ON)
lyralab_add_sources(Desktop EXCLUDE "src/(browser|page|window|office)")

add_library(Page STATIC)
set_target_properties(Page PROPERTIES AUTOMOC ON)
lyralab_add_sources(Page ROOT src/page)
target_include_directories(Page PUBLIC src)
target_link_libraries(Page PUBLIC Qt6::Widgets)
add_library(Window STATIC)
set_target_properties(Window PROPERTIES AUTOMOC ON)
lyralab_add_sources(Window ROOT src/window)
target_link_libraries(Window PUBLIC Page MaoTL::MaoTL)
add_library(Office STATIC)
set_target_properties(Office PROPERTIES AUTOMOC ON)
lyralab_add_sources(Office ROOT src/office)
target_link_libraries(Office PUBLIC Window)
if(NOT ANDROID AND NOT MINGW)
    find_package(Qt6 6.8 QUIET COMPONENTS WebEngineWidgets)
    if(TARGET Qt6::WebEngineWidgets AND Qt6WebEngineWidgets_VERSION VERSION_GREATER_EQUAL 6.8)
        target_link_libraries(Office PRIVATE Qt6::WebEngineWidgets)
        target_compile_definitions(Office PRIVATE LYRALAB_OFFICE_WEBENGINE)
        set_property(TARGET Office PROPERTY LYRALAB_OFFICE_WEBENGINE ON)
        qt_add_resources(Office office_bridge PREFIX "/" FILES src/office/offline.js)
    endif()
endif()
if(LYRALAB_TARGET_PLATFORM STREQUAL "linux" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
    option(LYRALAB_BUNDLE_OFFICE "Install the source-built ONLYOFFICE runtime" ON)
    if(LYRALAB_BUNDLE_OFFICE)
        get_property(office_engine TARGET Office PROPERTY LYRALAB_OFFICE_WEBENGINE)
        if(NOT office_engine)
            message(FATAL_ERROR "Bundled ONLYOFFICE requires Qt WebEngineWidgets 6.8+. Use -DLYRALAB_BUNDLE_OFFICE=OFF for a build without Office.")
        endif()
        add_custom_target(office_runtime
            COMMAND bash "${PROJECT_SOURCE_DIR}/tools/onlyoffice/build.sh" "${CMAKE_BINARY_DIR}"
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            USES_TERMINAL VERBATIM)
    endif()
endif()
target_link_libraries(Desktop PRIVATE Window Office)
if(ANDROID)
    option(LYRALAB_BUILD_BROWSER "Build the Android WebView browser module" OFF)
else()
    option(LYRALAB_BUILD_BROWSER "Build the Desktop browser module" ON)
endif()
if(LYRALAB_BUILD_BROWSER)
    include("${PROJECT_SOURCE_DIR}/cmake/Browser.cmake")
    target_link_libraries(Desktop PRIVATE Browser)
    target_compile_definitions(Desktop PRIVATE LYRALAB_HAS_BROWSER)
endif()
if(TARGET Qt6::WebEngineWidgets)
    # The browser and the offline Office editor can enable WebEngine independently.
    target_link_libraries(Desktop PRIVATE Qt6::WebEngineCore)
endif()
target_link_libraries(Desktop PRIVATE General Qt6::Widgets Qt6::Network Qt6::Svg Qt6Keychain::Qt6Keychain OpenSSL::Crypto md4qt::md4qt lyralab_merman)
target_compile_definitions(Desktop PRIVATE LYRALAB_VERSION="${PROJECT_VERSION}")
if(WIN32)
    target_link_libraries(Desktop PRIVATE advapi32)
endif()
add_dependencies(Desktop Helper)
set_target_properties(Desktop PROPERTIES OUTPUT_NAME LyraLab)

if(ANDROID)
    set(LYRALAB_ANDROID_PACKAGE_NAME "org.lyralab.desktop" CACHE STRING
        "Android application package name")
    set(LYRALAB_ANDROID_MIN_SDK_VERSION "28" CACHE STRING
        "Android minSdkVersion")
    set(LYRALAB_ANDROID_TARGET_SDK_VERSION "35" CACHE STRING
        "Android targetSdkVersion")
    set(LYRALAB_ANDROID_VERSION_CODE "1" CACHE STRING
        "Android versionCode")
    set(LYRALAB_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android" CACHE PATH
        "Template directory overlaid into the Qt Android package source dir")

    set(_lyralab_android_pkg_dir "${CMAKE_CURRENT_BINARY_DIR}/android-package-source")
    set(_lyralab_android_helper_dir "${_lyralab_android_pkg_dir}/libs/${CMAKE_ANDROID_ARCH_ABI}")
    file(COPY "${LYRALAB_ANDROID_PACKAGE_SOURCE_DIR}/" DESTINATION "${_lyralab_android_pkg_dir}")

    # Stage Helper as libLyraLabHelper.so under libs/<abi>/ rather than
    # QT_ANDROID_EXTRA_LIBS so Qt does not attempt System.loadLibrary() on it.
    add_custom_target(Desktop_stage_android_helper ALL
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_lyralab_android_helper_dir}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:Helper>"
            "${_lyralab_android_helper_dir}/libLyraLabHelper.so"
        DEPENDS Helper
        COMMENT "Staging Helper executable for Android ABI ${CMAKE_ANDROID_ARCH_ABI}"
        VERBATIM
    )
    add_dependencies(Desktop Desktop_stage_android_helper)

    set_target_properties(Desktop PROPERTIES
        QT_ANDROID_PACKAGE_SOURCE_DIR "${_lyralab_android_pkg_dir}"
        QT_ANDROID_PACKAGE_NAME "${LYRALAB_ANDROID_PACKAGE_NAME}"
        QT_ANDROID_MIN_SDK_VERSION "${LYRALAB_ANDROID_MIN_SDK_VERSION}"
        QT_ANDROID_TARGET_SDK_VERSION "${LYRALAB_ANDROID_TARGET_SDK_VERSION}"
        QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}"
        QT_ANDROID_VERSION_CODE "${LYRALAB_ANDROID_VERSION_CODE}"
    )
    if(QT_ANDROID_ABIS)
        set_target_properties(Desktop PROPERTIES QT_ANDROID_ABIS "${QT_ANDROID_ABIS}")
    endif()
    unset(_lyralab_android_pkg_dir)
    unset(_lyralab_android_helper_dir)
endif()

qt_finalize_executable(Desktop)

if(ANDROID)
    foreach(_lyralab_pkg_target IN ITEMS Desktop_make_apk Desktop_make_aab)
        if(TARGET "${_lyralab_pkg_target}")
            add_dependencies("${_lyralab_pkg_target}" Desktop_stage_android_helper)
        endif()
    endforeach()
    unset(_lyralab_pkg_target)
endif()
