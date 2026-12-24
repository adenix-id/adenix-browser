cmake_minimum_required(VERSION 3.22)
project(AdenixBrowser VERSION 1.3.55 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Directories
set(SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(THIRD_PARTY_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

if(WIN32)
    # Use static CRT (/MT in Release) for ALL targets including sqlite3 so there is no /MD vs /MT mismatch
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# SQLite library (bundled, cross-platform)
add_library(sqlite3 STATIC
    ${THIRD_PARTY_DIR}/sqlite/sqlite3.c
)
target_include_directories(sqlite3 PUBLIC
    ${THIRD_PARTY_DIR}/sqlite
)
target_compile_definitions(sqlite3 PRIVATE
    SQLITE_ENABLE_RTREE=1
    SQLITE_ENABLE_FTS5=1
    SQLITE_ENABLE_JSON1=1
    SQLITE_THREADSAFE=1
)
if(UNIX AND NOT APPLE)
    target_link_libraries(sqlite3 PUBLIC dl pthread m)
endif()

# Shared cross-platform core sources
set(ADENIX_SHARED_CORE_SOURCES
    ${SRC_DIR}/localization/localization_manager.cpp
    ${SRC_DIR}/navigation/navigation_controller.cpp
    ${SRC_DIR}/tabs/tab_model.cpp
    ${SRC_DIR}/tabs/tab_manager.cpp
    ${SRC_DIR}/memory/memory_manager.cpp
    ${SRC_DIR}/storage/database_manager.cpp
    ${SRC_DIR}/profiles/profile_manager.cpp
    ${SRC_DIR}/profiles/profile_shortcut.cpp
    ${SRC_DIR}/profiles/browser_importer.cpp
    ${SRC_DIR}/downloads/download_manager.cpp
    ${SRC_DIR}/vpn/vpn_manager.cpp
    ${SRC_DIR}/tor/tor_manager.cpp
    ${SRC_DIR}/translate/page_translator.cpp
    ${SRC_DIR}/utils/qr_generator.cpp
    ${SRC_DIR}/integrations/nexafect/nexafect_client.cpp
    ${SRC_DIR}/shields/shields_engine.cpp
    ${SRC_DIR}/sessions/session_manager.cpp
)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

if(WIN32)
    # Use static CRT (/MT in Release) so the browser runs on any PC without requiring VC++ Redistributable
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

    add_compile_definitions(
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )

    if(MSVC)
        add_compile_options(/W4 /permissive- /sdl /utf-8 /guard:cf)
    endif()

    set(WEBVIEW2_INCLUDE_DIR ${THIRD_PARTY_DIR}/webview2/build/native/include)
    set(WEBVIEW2_LIB_DIR ${THIRD_PARTY_DIR}/webview2/build/native/x64)

    set(ADENIX_PLATFORM_SOURCES
        ${SRC_DIR}/utils/app_logger.cpp
        ${SRC_DIR}/browser/browser_engine_adapter.cpp
        ${SRC_DIR}/shell/modern_menu.cpp
        ${SRC_DIR}/shell/chrome_features.cpp
        ${SRC_DIR}/shell/shell_dialog_helper.cpp
        ${SRC_DIR}/shell/main_window.cpp
        ${SRC_DIR}/app/browser_app.cpp
    )

    add_library(AdenixCore STATIC ${ADENIX_SHARED_CORE_SOURCES} ${ADENIX_PLATFORM_SOURCES})

    target_include_directories(AdenixCore PUBLIC
        ${SRC_DIR}
        ${THIRD_PARTY_DIR}/sqlite
        ${WEBVIEW2_INCLUDE_DIR}
    )

    target_link_libraries(AdenixCore PUBLIC
        sqlite3
        ${WEBVIEW2_LIB_DIR}/WebView2Loader.dll.lib
        dwmapi
        uxtheme
        comctl32
        shlwapi
        crypt32
        bcrypt
        ws2_32
        winhttp
        psapi
        gdiplus
        dbghelp
    )

    add_executable(AdenixBrowser WIN32
        ${SRC_DIR}/app/main.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/resources/adenix.rc
        ${CMAKE_CURRENT_SOURCE_DIR}/resources/adenix.manifest
    )
    target_link_libraries(AdenixBrowser PRIVATE AdenixCore)

    add_executable(AdenixBrowserTests
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_main.cpp
    )
    target_link_libraries(AdenixBrowserTests PRIVATE AdenixCore)

    if(MSVC)
        # Reserve a 4 MB UI thread stack (vs default 1 MB) + enable CFG/DEP/ASLR/CET shadow stack hardening
        target_link_options(AdenixBrowser PRIVATE /STACK:4194304 /GUARD:CF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /CETCOMPAT)
        target_link_options(AdenixBrowserTests PRIVATE /STACK:4194304 /GUARD:CF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /CETCOMPAT)
    endif()

    add_custom_command(TARGET AdenixBrowser POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${WEBVIEW2_LIB_DIR}/WebView2Loader.dll
            ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/WebView2Loader.dll
        COMMENT "Copying WebView2Loader.dll to bin"
    )
    add_custom_command(TARGET AdenixBrowserTests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${WEBVIEW2_LIB_DIR}/WebView2Loader.dll
            ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/WebView2Loader.dll
        COMMENT "Copying WebView2Loader.dll to test bin"
    )
else()
    # Native Linux build (GTK3 + WebKitGTK 4.1 + OpenSSL + Cairo)
    find_package(PkgConfig REQUIRED)
    find_package(Threads REQUIRED)
    pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
    pkg_check_modules(WEBKIT2GTK REQUIRED IMPORTED_TARGET webkit2gtk-4.1)
    pkg_check_modules(OPENSSL REQUIRED IMPORTED_TARGET openssl)
    pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)

    add_compile_options(-Wall -Wextra -Wno-unused-parameter)

    set(ADENIX_PLATFORM_SOURCES
        ${SRC_DIR}/utils/app_logger.cpp
        ${SRC_DIR}/network/secure_dns_proxy_linux.cpp
        ${SRC_DIR}/downloads/download_accelerator_linux.cpp
        ${SRC_DIR}/browser/browser_engine_adapter_linux.cpp
        ${SRC_DIR}/shell/main_window_linux.cpp
        ${SRC_DIR}/shell/main_window_linux_render.cpp
        ${SRC_DIR}/shell/main_window_linux_messages.cpp
        ${SRC_DIR}/app/browser_app_linux.cpp
    )

    add_library(AdenixCore STATIC ${ADENIX_SHARED_CORE_SOURCES} ${ADENIX_PLATFORM_SOURCES})

    target_include_directories(AdenixCore PUBLIC
        ${SRC_DIR}
        ${THIRD_PARTY_DIR}/sqlite
    )

    target_link_libraries(AdenixCore PUBLIC
        sqlite3
        Threads::Threads
        PkgConfig::GTK3
        PkgConfig::WEBKIT2GTK
        PkgConfig::OPENSSL
        PkgConfig::CAIRO
    )

    add_executable(AdenixBrowser
        ${SRC_DIR}/app/main.cpp
    )
    target_link_libraries(AdenixBrowser PRIVATE AdenixCore)

    add_executable(AdenixBrowserTests
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_main_linux.cpp
    )
    target_link_libraries(AdenixBrowserTests PRIVATE AdenixCore)
endif()

# Always sync runtime resources on build
add_custom_target(AdenixResources ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/resources
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/resources
    COMMENT "Syncing runtime resources to bin"
)
add_dependencies(AdenixBrowser AdenixResources)
add_dependencies(AdenixBrowserTests AdenixResources)

if(UNIX AND NOT APPLE)
    include(GNUInstallDirs)
    install(TARGETS AdenixBrowser RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/resources/
            DESTINATION ${CMAKE_INSTALL_DATADIR}/adenix-browser/resources)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/packaging/adenix-browser.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/adenix_logo.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps
            RENAME adenix-browser.png)
endif()
