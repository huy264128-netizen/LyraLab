include(GNUInstallDirs)

option(LYRALAB_PACKAGE_SPLIT
    "Split CPack output into separate desktop and helper packages" ON)
option(LYRALAB_DEPLOY_QT
    "Bundle Qt runtime dependencies during install and packaging (non-Android)" OFF)

install(TARGETS Helper
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    COMPONENT helper
)

if(LYRALAB_BUILD_DESKTOP AND NOT ANDROID)
    install(TARGETS Desktop ExtensionHost
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        COMPONENT desktop
    )
endif()

if(TARGET office_runtime)
    set(_office_stage "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/onlyoffice")
    install(CODE "
        foreach(resource IN ITEMS sources.lock converter/x2t converter/allfontsgen
                converter/DoctRenderer.config converter/libdoctrenderer.so
                editors/web-apps/apps/api/documents/index.html
                editors/sdkjs/word/sdk-all.js editors/sdkjs/cell/sdk-all.js
                editors/sdkjs/slide/sdk-all.js editors/sdkjs/pdf/src/engine/drawingfile.wasm)
            if(NOT EXISTS \"${_office_stage}/\${resource}\")
                message(FATAL_ERROR \"Missing Office runtime file \${resource}. Build the office_runtime target before packaging.\")
            endif()
        endforeach()
    " COMPONENT desktop)
    install(DIRECTORY "${_office_stage}/"
        DESTINATION "${CMAKE_INSTALL_BINDIR}/onlyoffice"
        USE_SOURCE_PERMISSIONS COMPONENT desktop)
    unset(_office_stage)
endif()

if(TARGET WebView2Loader)
    FetchContent_GetProperties(webview2)
    install(FILES "$<TARGET_FILE:WebView2Loader>"
        DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT desktop)
    install(FILES "${webview2_SOURCE_DIR}/LICENSE.txt"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/LyraLab"
        RENAME WebView2.txt COMPONENT desktop)
endif()

if(LYRALAB_DEPLOY_QT AND NOT ANDROID)
    qt_generate_deploy_app_script(
        TARGET Helper
        OUTPUT_SCRIPT _lyralab_helper_deploy_script
        NO_UNSUPPORTED_PLATFORM_ERROR
    )
    install(SCRIPT "${_lyralab_helper_deploy_script}" COMPONENT helper)

    if(LYRALAB_BUILD_DESKTOP)
        qt_generate_deploy_app_script(
            TARGET Desktop
            OUTPUT_SCRIPT _lyralab_desktop_deploy_script
            NO_UNSUPPORTED_PLATFORM_ERROR
        )
        install(SCRIPT "${_lyralab_desktop_deploy_script}" COMPONENT desktop)
    endif()
endif()

set(CPACK_PACKAGE_NAME "LyraLab")
set(CPACK_PACKAGE_VENDOR "LyraLab")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "LyraLab Qt 6 / C++26 desktop agent experiment")

if(ANDROID)
    set(_lyralab_pkg_arch "${CMAKE_ANDROID_ARCH_ABI}")
else()
    set(_lyralab_pkg_arch "${CMAKE_SYSTEM_PROCESSOR}")
endif()
set(CPACK_SYSTEM_NAME "${LYRALAB_TARGET_PLATFORM}-${_lyralab_pkg_arch}")
unset(_lyralab_pkg_arch)

if(NOT CPACK_GENERATOR)
    if(LYRALAB_TARGET_PLATFORM STREQUAL "win")
        set(CPACK_GENERATOR "ZIP")
    elseif(LYRALAB_TARGET_PLATFORM STREQUAL "linux")
        set(CPACK_GENERATOR "TGZ")
    elseif(LYRALAB_TARGET_PLATFORM STREQUAL "android")
        set(CPACK_GENERATOR "TGZ")
    endif()
endif()

set(_lyralab_components helper)
if(LYRALAB_BUILD_DESKTOP AND NOT ANDROID)
    list(APPEND _lyralab_components desktop)
endif()
set(CPACK_COMPONENTS_ALL ${_lyralab_components})
unset(_lyralab_components)

set(CPACK_ARCHIVE_COMPONENT_INSTALL "${LYRALAB_PACKAGE_SPLIT}")
set(CPACK_DEB_COMPONENT_INSTALL "${LYRALAB_PACKAGE_SPLIT}")
set(CPACK_RPM_COMPONENT_INSTALL "${LYRALAB_PACKAGE_SPLIT}")
if(LYRALAB_PACKAGE_SPLIT)
    set(CPACK_COMPONENTS_GROUPING "IGNORE")
else()
    set(CPACK_COMPONENTS_GROUPING "ALL_COMPONENTS_IN_ONE")
endif()

set(CPACK_DEBIAN_PACKAGE_MAINTAINER "LyraLab Maintainers")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_FILE_NAME "DEB-DEFAULT")
set(CPACK_RPM_FILE_NAME "RPM-DEFAULT")

include(CPack)

cpack_add_component(helper
    DISPLAY_NAME "LyraLab Helper"
    DESCRIPTION "Standalone Qt Core RPC helper process"
    REQUIRED
)

if(LYRALAB_BUILD_DESKTOP AND NOT ANDROID)
    cpack_add_component(desktop
        DISPLAY_NAME "LyraLab Desktop"
        DESCRIPTION "Qt Widgets desktop client"
        DEPENDS helper
    )
endif()
