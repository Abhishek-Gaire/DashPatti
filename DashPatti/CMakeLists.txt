cmake_minimum_required(VERSION 3.16)
# One version for every package (CPack, Info.plist, Windows .rc).
project(DashPatti VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(DASHPATTI_BUILD_RAYLIB "Build the native raylib client" ON)
option(DASHPATTI_BUILD_TESTS "Build the unit tests" ON)

# Shipped DashPatti brand icons (see assets/icons/README.md).
set(DASHPATTI_ICON_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons")

# core: pure rules, meld validation and AI.  No raylib, no sockets.
# json_lite.hpp (the dependency-free JSON in net/) is included by the
# GameSession snapshot (core -> net/json_lite.hpp only for the data type).
add_library(dashpatti_core STATIC
    core/melds.cpp
    core/game_core.cpp
    core/ai.cpp
    core/serialize.cpp)
target_include_directories(dashpatti_core PUBLIC core net ${CMAKE_CURRENT_SOURCE_DIR})

# net: seat routing, the event vocabulary, the stores and the multiplayer
# transports (TCP/Bluetooth relay, discovery, QR).
add_library(dashpatti_net STATIC
    net/game_room.cpp
    net/json_lite.cpp
    net/settings_store.cpp
    net/stats_store.cpp
    net/wire.cpp
    net/snapshot_store.cpp
    net/tcp_transport.cpp
    net/client_transport.cpp
    net/host_address.cpp)
target_include_directories(dashpatti_net PUBLIC net ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(dashpatti_net PUBLIC dashpatti_core)
find_package(Threads REQUIRED)
target_link_libraries(dashpatti_net PUBLIC Threads::Threads)
if(WIN32)
    target_link_libraries(dashpatti_net PUBLIC ws2_32)
endif()

# the headless AI-vs-AI simulator
add_executable(dashpatti_sim sim/sim_main.cpp sim/simulator.cpp)
target_include_directories(dashpatti_sim PRIVATE sim)
target_link_libraries(dashpatti_sim PRIVATE dashpatti_core Threads::Threads)

if(DASHPATTI_BUILD_TESTS)
    enable_testing()
    add_executable(dashpatti_core_tests tests/test_main.cpp tests/test_game_core.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/net/json_lite.cpp)
    target_include_directories(dashpatti_core_tests PRIVATE third_party .)
    target_link_libraries(dashpatti_core_tests PRIVATE dashpatti_core)
    add_test(NAME core COMMAND dashpatti_core_tests)

    add_executable(dashpatti_melds_tests tests/test_main.cpp tests/test_melds.cpp)
    target_include_directories(dashpatti_melds_tests PRIVATE third_party .)
    target_link_libraries(dashpatti_melds_tests PRIVATE dashpatti_core)
    add_test(NAME melds COMMAND dashpatti_melds_tests)

    add_executable(dashpatti_room_tests tests/test_main.cpp tests/test_room.cpp tests/test_i18n.cpp
        tests/test_ai.cpp client_rl/client_state.cpp)
    target_include_directories(dashpatti_room_tests PRIVATE third_party .)
    target_link_libraries(dashpatti_room_tests PRIVATE dashpatti_net)
    add_test(NAME room COMMAND dashpatti_room_tests)

    add_executable(dashpatti_net_tests tests/test_main.cpp tests/test_net.cpp)
    target_include_directories(dashpatti_net_tests PRIVATE third_party . client_rl)
    target_link_libraries(dashpatti_net_tests PRIVATE dashpatti_net)
    add_test(NAME net COMMAND dashpatti_net_tests)
endif()

if(DASHPATTI_BUILD_RAYLIB)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/raylib EXCLUDE_FROM_ALL)

    add_executable(dashpatti_rl_client
        client_rl/main.cpp
        client_rl/app.cpp
        client_rl/client_state.cpp
        client_rl/coach.cpp
        client_rl/card_view.cpp
        client_rl/card_art.cpp
        client_rl/i18n.cpp
        client_rl/text_atlas.cpp
        client_rl/sound.cpp
        client_rl/px/px_ui.cpp
        client_rl/px/px_style.cpp
        client_rl/px/px_gameplay.cpp)
    target_include_directories(dashpatti_rl_client PRIVATE client_rl .)
    target_link_libraries(dashpatti_rl_client PRIVATE dashpatti_net raylib)
    if(ANDROID)
        # JNI entry points (Bluetooth + IME); the Android app builds through
        # android/app/src/main/cpp/CMakeLists.txt instead.
        target_sources(dashpatti_rl_client PRIVATE client_rl/android_bluetooth.cpp)
    endif()

    if(WIN32)
        # dashpatti.rc references dashpatti.ico in the same directory.
        # Cross builds without a resource compiler can turn this off.
        option(DASHPATTI_WINDOWS_ICON "Embed the Windows .rc icon" ON)
        if(DASHPATTI_WINDOWS_ICON)
            enable_language(RC)
            configure_file("${DASHPATTI_ICON_ROOT}/windows/dashpatti.ico"
                           "${CMAKE_CURRENT_BINARY_DIR}/dashpatti.ico" COPYONLY)
            configure_file("${DASHPATTI_ICON_ROOT}/windows/dashpatti.rc"
                           "${CMAKE_CURRENT_BINARY_DIR}/dashpatti.rc" COPYONLY)
            target_sources(dashpatti_rl_client PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/dashpatti.rc")
        endif()
    endif()
endif()

# Linux desktop integration: hicolor icons + launcher + AppStream metadata.
if(UNIX AND NOT APPLE)
    install(FILES "${DASHPATTI_ICON_ROOT}/linux/dashpatti.desktop"
            DESTINATION share/applications)
    install(FILES "${DASHPATTI_ICON_ROOT}/linux/dashpatti.appdata.xml"
            DESTINATION share/metainfo)
    install(DIRECTORY "${DASHPATTI_ICON_ROOT}/linux/icons/hicolor"
            DESTINATION share/icons)
endif()

# Installable desktop client. Windows/Linux keep the flat layout the
# client's executable-relative lookup expects; macOS gets a real .app so
# Finder, Dock and Launchpad treat it as an application.
if(DASHPATTI_BUILD_RAYLIB)
    include(GNUInstallDirs)
    if(APPLE)
        # The bundle name (OUTPUT_NAME) is what the user sees; the executable
        # inside Contents/MacOS carries the same name.
        set_target_properties(dashpatti_rl_client PROPERTIES
            MACOSX_BUNDLE TRUE
            OUTPUT_NAME "DashPatti"
            MACOSX_BUNDLE_BUNDLE_NAME "DashPatti"
            MACOSX_BUNDLE_GUI_IDENTIFIER "dashpatti"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
            MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
            MACOSX_BUNDLE_ICON_FILE "AppIcon"
            MACOSX_BUNDLE_COPYRIGHT "GPL-3.0-only"
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Info.plist.in")
        install(TARGETS dashpatti_rl_client BUNDLE DESTINATION .)
        # app.cpp checks Contents/Resources before the install dir (see
        # useInstalledAssetsDir), so the .app needs no C++ change.
        install(DIRECTORY client_rl/assets
                DESTINATION "DashPatti.app/Contents/Resources/client_rl")
        install(FILES "${DASHPATTI_ICON_ROOT}/macos/dashpatti.icns"
                DESTINATION "DashPatti.app/Contents/Resources")
    else()
        install(TARGETS dashpatti_rl_client RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(DIRECTORY client_rl/assets
                DESTINATION ${CMAKE_INSTALL_DATADIR}/dashpatti/client_rl)
    endif()
endif()

# DEB/RPM (and a tarball) through CPack; AppImage is built by
# tools/make_appimage.sh.
set(CPACK_PACKAGE_NAME "dashpatti")
set(CPACK_PACKAGE_VENDOR "Abhishek Gaire")
set(CPACK_PACKAGE_CONTACT "Abhishek Gaire")
if(NOT CPACK_PACKAGE_VERSION)
    set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
endif()
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Nepali 10 Patti rummy-style card game")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE")
set(CPACK_DEBIAN_PACKAGE_NAME "dashpatti")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Abhishek Gaire")
set(CPACK_DEBIAN_PACKAGE_SECTION "games")
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libc6, libstdc++6, libgl1, libx11-6")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "arm64")
else()
    set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "amd64")
endif()
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
if(UNIX AND NOT APPLE)
    # Refresh the desktop/icon caches after dpkg installs or removes the game.
    set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/debian/postinst;${CMAKE_CURRENT_SOURCE_DIR}/packaging/debian/postrm")
endif()
set(CPACK_RPM_PACKAGE_NAME "dashpatti")
set(CPACK_RPM_PACKAGE_LICENSE "GPLv3")
set(CPACK_RPM_PACKAGE_GROUP "Amusements/Games")
# Windows installers: NSIS .exe and WiX .msi (CI installs NSIS).
if(WIN32)
    # The WiX generator only converts .txt licenses to RTF; LICENSE has no
    # extension, so hand it a .txt copy.
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE" "${CMAKE_BINARY_DIR}/LICENSE.txt" COPYONLY)
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_BINARY_DIR}/LICENSE.txt")
    set(CPACK_PACKAGE_EXECUTABLES "dashpatti_rl_client" "DashPatti")
    set(CPACK_NSIS_DISPLAY_NAME "DashPatti")
    set(CPACK_NSIS_PACKAGE_NAME "DashPatti")
    set(CPACK_NSIS_MUI_ICON "${DASHPATTI_ICON_ROOT}/windows/dashpatti.ico")
    set(CPACK_NSIS_INSTALLED_ICON_NAME "bin\\\\dashpatti_rl_client.exe")
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    set(CPACK_CREATE_DESKTOP_LINKS "DashPatti")
    set(CPACK_WIX_PRODUCT_ICON "${DASHPATTI_ICON_ROOT}/windows/dashpatti.ico")
    set(CPACK_WIX_PROGRAM_MENU_FOLDER "DashPatti")
    set(CPACK_WIX_ARCHITECTURE "x64")
endif()
set(CPACK_GENERATOR "TGZ;DEB;RPM")
include(CPack)
