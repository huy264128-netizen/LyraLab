add_executable(stdio_test stdio.cpp)
target_link_libraries(stdio_test PRIVATE General)
add_dependencies(stdio_test Helper)
add_test(NAME stdio_ping COMMAND stdio_test $<TARGET_FILE:Helper>)
set_tests_properties(stdio_ping PROPERTIES TIMEOUT 10)

add_executable(reflection_test reflection.cpp)
target_link_libraries(reflection_test PRIVATE General)
add_test(NAME maotl_reflection COMMAND reflection_test)

# Opt-in comparison benchmark. Takes a baseline and Block RPC Helper path.
add_executable(stdio_benchmark EXCLUDE_FROM_ALL stdio_benchmark.cpp)
target_link_libraries(stdio_benchmark PRIVATE General)

add_executable(serde_test serde.cpp)
target_link_libraries(serde_test PRIVATE General)
add_test(NAME qstring_serde COMMAND serde_test)

add_executable(async_rpc_test async_rpc.cpp)
target_link_libraries(async_rpc_test PRIVATE General)
add_dependencies(async_rpc_test Helper)
add_test(NAME qt_async_rpc COMMAND async_rpc_test $<TARGET_FILE:Helper>)
set_tests_properties(qt_async_rpc PROPERTIES TIMEOUT 15)

add_executable(platform_test platform.cpp)
target_link_libraries(platform_test PRIVATE General)
add_test(NAME platform_defines COMMAND platform_test)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    add_executable(io_benchmark EXCLUDE_FROM_ALL io_benchmark.cpp)
    target_link_libraries(io_benchmark PRIVATE General)
endif()

if(LYRALAB_BUILD_DESKTOP)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    if(NOT ANDROID)
        add_executable(launch_server_test launch_server.cpp
            ../Desktop/src/app/launchServer.cpp)
        target_include_directories(launch_server_test PRIVATE ../Desktop/src)
        target_link_libraries(launch_server_test PRIVATE Qt6::Network Qt6::Test)
        add_test(NAME launch_server COMMAND launch_server_test)
        set_tests_properties(launch_server PROPERTIES TIMEOUT 20)

        foreach(fixture IN ITEMS zulu broken)
            lyralab_add_extension(extension_${fixture} extension_fixture.cpp)
            target_compile_definitions(extension_${fixture} PRIVATE EXT_ID="${fixture}")
        endforeach()
        target_compile_definitions(extension_broken PRIVATE EXT_FAIL_INIT)
        add_executable(extension_host_test extension_host.cpp)
        target_link_libraries(extension_host_test PRIVATE Qt6::Core LyraLab::CABI)
        add_dependencies(extension_host_test ExtensionHost extension_zulu extension_broken
            text_stats markdown_quote)
        add_test(NAME extension_host COMMAND extension_host_test
            $<TARGET_FILE:ExtensionHost> $<TARGET_FILE:extension_zulu> $<TARGET_FILE:extension_broken>
            $<TARGET_FILE:text_stats> $<TARGET_FILE:markdown_quote>)
        set_tests_properties(extension_host PROPERTIES TIMEOUT 30)
    endif()

    add_executable(window_reorder_test window_reorder.cpp)
    target_link_libraries(window_reorder_test PRIVATE Window Qt6::Test)
    add_test(NAME window_reorder COMMAND window_reorder_test)
    set_tests_properties(window_reorder PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic" TIMEOUT 10)

    add_executable(window_layout_test window_layout.cpp)
    target_link_libraries(window_layout_test PRIVATE Window)
    add_test(NAME window_layout COMMAND window_layout_test)
    set_tests_properties(window_layout PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic" TIMEOUT 10)

    add_executable(page_identity_test page_identity.cpp)
    target_link_libraries(page_identity_test PRIVATE Page)
    add_test(NAME page_identity COMMAND page_identity_test)
    set_tests_properties(page_identity PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic" TIMEOUT 10)


    add_executable(chatgpt_oauth_test chatgpt_oauth.cpp testCredentials.cpp
        ../Desktop/src/auth/chatGPTOAuth.cpp)
    target_include_directories(chatgpt_oauth_test PRIVATE ../Desktop/src)
    target_link_libraries(chatgpt_oauth_test PRIVATE General Qt6::Network OpenSSL::Crypto)
    add_test(NAME chatgpt_oauth COMMAND chatgpt_oauth_test)
    set_tests_properties(chatgpt_oauth PROPERTIES TIMEOUT 15)

endif()

if(LYRALAB_BUILD_DESKTOP)
    add_executable(resource_manager_test
        resource_manager.cpp
        ../Desktop/src/resource/resourceManager.cpp)
    target_include_directories(resource_manager_test PRIVATE ../Desktop/src)
    target_link_libraries(resource_manager_test PRIVATE General)
    add_test(NAME resource_manager COMMAND resource_manager_test)
    set_tests_properties(resource_manager PROPERTIES TIMEOUT 30)
endif()

if(LYRALAB_BUILD_DESKTOP)
    set(agent_runtime_without_registry
        ../Desktop/src/auth/authenticationManager.cpp
        ../Desktop/src/agent/providers/providerDefaults.cpp
        ../Desktop/src/context/windowManager.cpp
        ../Desktop/src/context/sessionManager.cpp
        ../Desktop/src/agent/types/displayMessage.cpp
        ../Desktop/src/dream/recordQueue.cpp
        ../Desktop/src/dream/dreamJob.cpp
        ../Desktop/src/dream/dreamProvider.cpp
        ../Desktop/src/dream/dreamWorkspace.cpp
        ../Desktop/src/agent/agent.cpp
        ../Desktop/src/agent/agentSnapshot.cpp
        ../Desktop/src/agent/agentNotifications.hpp
        ../Desktop/src/agent/types/streamTypes.hpp
        ../Desktop/src/tool/toolResultEmitter.hpp
        ../Desktop/src/tool/memoryTools.cpp
        ../Desktop/src/tool/pageTools.cpp
        ../Desktop/src/agent/types/restoredMessage.cpp
        ../Desktop/src/memory/memoryStore.cpp
        ../Desktop/src/resource/resourceManager.cpp)

    # Share the runtime across test binaries. tool_registry supplies its own catalog.
    add_library(test_agent_runtime OBJECT ${agent_runtime_without_registry})
    set_target_properties(test_agent_runtime PROPERTIES AUTOMOC ON)
    target_include_directories(test_agent_runtime PRIVATE ../Desktop/src)
    target_link_libraries(test_agent_runtime PUBLIC General Window Qt6::Network)

    add_library(test_provider_protocols OBJECT
        ../Desktop/src/agent/providers/responsesAPIProvider.cpp
        ../Desktop/src/agent/providers/geminiAPIProvider.cpp)
    target_link_libraries(test_provider_protocols PUBLIC General Window Qt6::Network)

    foreach(protocol IN ITEMS responses gemini)
        add_executable(${protocol}_api_test ${protocol}_api.cpp ../Desktop/src/tool/tool_reg.cpp)
        target_link_libraries(${protocol}_api_test PRIVATE test_agent_runtime test_provider_protocols)
        add_test(NAME ${protocol}_api COMMAND ${protocol}_api_test)
        set_tests_properties(${protocol}_api PROPERTIES TIMEOUT 15)
    endforeach()

    add_library(test_provider_settings OBJECT
        testCredentials.cpp
        ../Desktop/src/auth/chatGPTOAuth.cpp
        ../Desktop/src/app/chatGPTAccount.cpp
        ../Desktop/src/app/providerSettings.cpp
        ../Desktop/src/chat/modelPicker.cpp)
    set_target_properties(test_provider_settings PROPERTIES AUTOMOC ON)
    target_link_libraries(test_provider_settings PUBLIC General Window Qt6::Network OpenSSL::Crypto)

    if(NOT ANDROID)
        add_executable(provider_settings_test provider_settings.cpp
            ../Desktop/src/tool/tool_reg.cpp)
        set_target_properties(provider_settings_test PROPERTIES AUTOMOC ON)
        target_link_libraries(provider_settings_test PRIVATE test_agent_runtime test_provider_protocols test_provider_settings Qt6::Test)
        add_test(NAME provider_settings COMMAND provider_settings_test)
        set_tests_properties(provider_settings PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic" TIMEOUT 15)

        # CTest always uses a loopback fixture. Live requests require an explicit flag.
        add_executable(provider_tool_test provider_tool.cpp ../Desktop/src/tool/tool_reg.cpp)
        target_link_libraries(provider_tool_test PRIVATE test_agent_runtime test_provider_protocols test_provider_settings Qt6::Test)
        add_test(NAME provider_tool COMMAND provider_tool_test)
        set_tests_properties(provider_tool PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic" TIMEOUT 15)

        add_executable(window_lifecycle_test window_lifecycle.cpp
            ../Desktop/src/app/mainWindow.cpp
            ../Desktop/src/app/startPage.cpp
            ../Desktop/src/app/settingsPage.cpp
            ../Desktop/src/app/chatGPTSignIn.cpp
            ../Desktop/src/chat/chatPage.cpp
            ../Desktop/src/chat/chatWindow.cpp
            ../Desktop/src/tool/tool_reg.cpp)
        target_include_directories(window_lifecycle_test PRIVATE ../Desktop/src)
        set_target_properties(window_lifecycle_test PROPERTIES AUTOMOC ON)
        target_link_libraries(window_lifecycle_test PRIVATE test_agent_runtime test_provider_protocols test_provider_settings test_message_widgets Office Qt6::Test)
        add_test(NAME window_lifecycle COMMAND window_lifecycle_test)
        set_tests_properties(window_lifecycle PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu" TIMEOUT 20)
    endif()

    add_executable(restored_message_test
        restored_message.cpp
        ../Desktop/src/tool/tool_reg.cpp)
    set_target_properties(restored_message_test PROPERTIES AUTOMOC ON)
    target_include_directories(restored_message_test PRIVATE ../Desktop/src)
    target_link_libraries(restored_message_test PRIVATE test_agent_runtime)
    add_test(NAME restored_message COMMAND restored_message_test)
    set_tests_properties(restored_message PROPERTIES TIMEOUT 15)
endif()

if(LYRALAB_BUILD_DESKTOP)
    add_library(test_message_widgets OBJECT
        ../Desktop/src/gui/messageListWidget.cpp
        ../Desktop/src/gui/markdownWidget.cpp)
    target_include_directories(test_message_widgets PUBLIC ../Desktop/src)
    target_link_libraries(test_message_widgets PUBLIC General Qt6::Widgets Qt6::Svg md4qt::md4qt lyralab_merman)
    add_executable(message_list_widget_test message_list_widget.cpp)
    target_link_libraries(message_list_widget_test PRIVATE test_message_widgets)
    add_test(NAME message_list_widget COMMAND message_list_widget_test)
    set_tests_properties(message_list_widget PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        TIMEOUT 15)

    add_executable(office_pages_test office_pages.cpp)
    target_link_libraries(office_pages_test PRIVATE Office)
    add_test(NAME office_pages COMMAND office_pages_test)
    set_tests_properties(office_pages PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic" TIMEOUT 15)

    add_executable(chat_page_test chat_page.cpp
        ../Desktop/src/chat/chatPage.cpp
        ../Desktop/src/chat/chatWindow.cpp
        ../Desktop/src/tool/tool_reg.cpp)
    set_target_properties(chat_page_test PROPERTIES AUTOMOC ON)
    target_link_libraries(chat_page_test PRIVATE test_message_widgets test_agent_runtime test_provider_protocols test_provider_settings)
    add_test(NAME chat_page COMMAND chat_page_test)
    set_tests_properties(chat_page PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic" TIMEOUT 15)

    add_executable(tool_registry_test tool_registry.cpp)
    set_target_properties(tool_registry_test PROPERTIES AUTOMOC ON)
    target_include_directories(tool_registry_test PRIVATE ../Desktop/src)
    target_link_libraries(tool_registry_test PRIVATE test_agent_runtime)
    add_test(NAME tool_registry COMMAND tool_registry_test)
    set_tests_properties(tool_registry PROPERTIES TIMEOUT 15)

    add_executable(agent_state_test agent_state.cpp ../Desktop/src/tool/tool_reg.cpp)
    set_target_properties(agent_state_test PROPERTIES AUTOMOC ON)
    target_include_directories(agent_state_test PRIVATE ../Desktop/src)
    target_link_libraries(agent_state_test PRIVATE test_agent_runtime Office)
    add_test(NAME agent_state COMMAND agent_state_test)
    set_tests_properties(agent_state PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic" TIMEOUT 15)

    add_executable(session_resume_test session_resume.cpp
        ../Desktop/src/session/sessionStore.cpp
        ../Desktop/src/tool/tool_reg.cpp)
    set_target_properties(session_resume_test PROPERTIES AUTOMOC ON)
    target_include_directories(session_resume_test PRIVATE ../Desktop/src)
    target_link_libraries(session_resume_test PRIVATE test_agent_runtime)
    add_test(NAME session_resume COMMAND session_resume_test)
    set_tests_properties(session_resume PROPERTIES TIMEOUT 15)

    add_executable(record_queue_test record_queue.cpp
        ../Desktop/src/dream/recordQueue.cpp
        ../Desktop/src/agent/types/restoredMessage.cpp
        ../Desktop/src/resource/resourceManager.cpp)
    set_target_properties(record_queue_test PROPERTIES AUTOMOC ON)
    target_include_directories(record_queue_test PRIVATE ../Desktop/src)
    target_link_libraries(record_queue_test PRIVATE General)
    add_test(NAME record_queue COMMAND record_queue_test)

    add_executable(memory_store_test memory_store.cpp
        ../Desktop/src/tool/tool_reg.cpp)
    set_target_properties(memory_store_test PROPERTIES AUTOMOC ON)
    target_include_directories(memory_store_test PRIVATE ../Desktop/src)
    target_link_libraries(memory_store_test PRIVATE test_agent_runtime)
    add_test(NAME memory_store COMMAND memory_store_test)
    set_tests_properties(memory_store PROPERTIES TIMEOUT 15)
endif()

if(TARGET Browser AND ANDROID)
    target_sources(tool_registry_test PRIVATE ../Desktop/src/tool/android/webViewTools.cpp)
    target_compile_definitions(tool_registry_test PRIVATE LYRALAB_HAS_BROWSER)
    target_link_libraries(tool_registry_test PRIVATE Browser)
elseif(TARGET Browser)
    add_library(test_web_tools OBJECT ../Desktop/src/tool/webTools.cpp)
    target_compile_definitions(test_web_tools PUBLIC LYRALAB_HAS_BROWSER)
    target_link_libraries(test_web_tools PRIVATE General Window Qt6::Network)
    target_link_libraries(tool_registry_test PRIVATE Browser test_web_tools)
    target_link_libraries(window_lifecycle_test PRIVATE Browser test_web_tools)
    if(WIN32)
        lyralab_stage_webview2(tool_registry_test)
        lyralab_stage_webview2(window_lifecycle_test)
    endif()
    foreach(test IN ITEMS browser browser_cdp)
        add_executable(${test}_test ${test}.cpp)
        target_include_directories(${test}_test PRIVATE ../Desktop/src)
        target_sources(${test}_test PRIVATE ../Desktop/src/tool/tool_reg.cpp)
        target_link_libraries(${test}_test PRIVATE Browser test_agent_runtime test_web_tools)
        if(WIN32)
            lyralab_stage_webview2(${test}_test)
        endif()
    endforeach()
    add_test(NAME browser_navigation COMMAND browser_test)
    add_test(NAME browser_cdp COMMAND browser_cdp_test)
    set_tests_properties(browser_navigation browser_cdp PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --remote-allow-origins=http://127.0.0.1;QT_FORCE_STDERR_LOGGING=1" TIMEOUT 25)
endif()

# Exercise the Android WebView adapter against Qt's Linux WebView plugin, when
# present, in a separate executable without the desktop CDP implementation.
if(TARGET Browser AND LYRALAB_TARGET_PLATFORM STREQUAL "linux")
    find_package(Qt6WebView 6.11 QUIET)
    if(TARGET Qt6::WebView AND TARGET Qt6::QWebEngineWebViewPlugin)
        add_executable(browser_webview_test browser_webview.cpp
            ../Desktop/src/browser/browserWindow.cpp
            ../Desktop/src/browser/navigationMenu.cpp
            ../Desktop/src/browser/page.hpp
            ../Desktop/src/browser/android/webViewPage.cpp
            ../Desktop/src/browser/android/webViewPage.hpp
            ../Desktop/src/tool/android/webViewTools.cpp
            ../Desktop/src/tool/tool_reg.cpp)
        set_target_properties(browser_webview_test PROPERTIES AUTOMOC ON)
        target_compile_definitions(browser_webview_test PRIVATE LYRALAB_HAS_BROWSER LYRALAB_USE_WEBVIEW)
        target_link_libraries(browser_webview_test PRIVATE test_agent_runtime Qt6::WebView Qt6::Network)
        add_test(NAME browser_webview COMMAND browser_webview_test)
        set_tests_properties(browser_webview PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu;QT_FORCE_STDERR_LOGGING=1" TIMEOUT 30)
    endif()
endif()

if(TARGET Office)
    get_target_property(office_engine Office LYRALAB_OFFICE_WEBENGINE)
endif()
if(office_engine)
    find_package(Qt6 6.8 REQUIRED COMPONENTS WebEngineWidgets)
    add_executable(office_offline_test office_offline.cpp)
    target_link_libraries(office_offline_test PRIVATE Office Qt6::WebEngineWidgets)
    foreach(ext docx xlsx pptx pdf)
        add_test(NAME office_offline_${ext} COMMAND office_offline_test ${ext})
        set_tests_properties(office_offline_${ext} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=generic;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu;QT_FORCE_STDERR_LOGGING=1"
            SKIP_RETURN_CODE 77 TIMEOUT 45)
    endforeach()
endif()
