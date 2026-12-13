cmake_minimum_required(VERSION 3.16)
project(DashPatti LANGUAGES C CXX)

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

# Linux desktop integration: hicolor icons + launcher.
if(UNIX AND NOT APPLE)
    install(FILES "${DASHPATTI_ICON_ROOT}/linux/dashpatti.desktop"
            DESTINATION share/applications)
    install(DIRECTORY "${DASHPATTI_ICON_ROOT}/linux/icons/hicolor"
            DESTINATION share/icons)
endif()
