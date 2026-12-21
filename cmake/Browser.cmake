add_library(Browser OBJECT)
set_target_properties(Browser PROPERTIES AUTOMOC ON)
if(ANDROID)
    find_package(Qt6 6.11 REQUIRED COMPONENTS WebView)
    lyralab_add_sources(Browser ROOT src/browser EXCLUDE "src/browser/cdp")
    target_compile_definitions(Browser PUBLIC LYRALAB_USE_WEBVIEW)
    target_link_libraries(Browser PUBLIC Qt6::WebView)
else()
    lyralab_add_sources(Browser ROOT src/browser)
endif()
target_link_libraries(Browser PUBLIC Window Qt6::Widgets MaoTL::MaoTL)

if(WIN32)
    # Qt WebEngine and Qt's WebView2 plugin cannot be built with MinGW.
    FetchContent_Declare(webview2
        URL https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.3537.50/microsoft.web.webview2.1.0.3537.50.nupkg
        URL_HASH SHA256=5ea526bbd728adda0da4d31219267e96460494a427e4894c4e09d9f320f4b9aa
        DOWNLOAD_NAME webview2.zip
    )
    FetchContent_MakeAvailable(webview2)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
        set(arch arm64)
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(arch x64)
    else()
        set(arch x86)
    endif()
    set(native "${webview2_SOURCE_DIR}/build/native")
    add_library(WebView2Loader SHARED IMPORTED GLOBAL)
    set_target_properties(WebView2Loader PROPERTIES
        IMPORTED_LOCATION "${native}/${arch}/WebView2Loader.dll"
        IMPORTED_IMPLIB "${native}/${arch}/WebView2Loader.dll.lib"
        INTERFACE_INCLUDE_DIRECTORIES "${native}/include")
    if(MINGW AND NOT CMAKE_HOST_WIN32)
        # Microsoft's header refers to MinGW's eventtoken.h with mixed case.
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/EventToken.h" "#include <eventtoken.h>\n")
        target_include_directories(Browser PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    target_link_libraries(Browser PUBLIC WebView2Loader ole32 uuid)
    function(lyralab_stage_webview2 target)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:WebView2Loader>" "$<TARGET_FILE_DIR:${target}>"
            VERBATIM)
    endfunction()
    lyralab_stage_webview2(Desktop)
elseif(NOT ANDROID)
    find_package(Qt6 6.6 REQUIRED COMPONENTS WebEngineWidgets WebSockets)
    target_link_libraries(Browser PUBLIC Qt6::WebEngineWidgets Qt6::WebSockets)
endif()
