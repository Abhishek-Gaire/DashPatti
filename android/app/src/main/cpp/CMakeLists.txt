# Native Android build of the exact desktop client sources (port of 10 Mahra's
# android/app/src/main/cpp/CMakeLists.txt). Gradle supplies DASHPATTI_ROOT
# (the repository root) as a CMake argument.
cmake_minimum_required(VERSION 3.22)
project(dashpatti_android C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED DASHPATTI_ROOT OR DASHPATTI_ROOT STREQUAL "")
    message(FATAL_ERROR "Pass -DDASHPATTI_ROOT=<repo root> (see android/app/build.gradle)")
endif()

set(DASHPATTI_SRC "${DASHPATTI_ROOT}/DashPatti")

# Use the vendored raylib (no downloads) in its Android configuration.
# The sound bank is already baked into client_rl/sounds.hpp, so no
# embedding step is needed like 10 Mahra's.
set(PLATFORM "Android" CACHE STRING "Raylib target platform" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
# A static raylib archive linked into our shared library must be PIC.
set(WITH_PIC ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory("${DASHPATTI_SRC}/third_party/raylib" "${CMAKE_BINARY_DIR}/raylib" EXCLUDE_FROM_ALL)

add_library(dashpatti_game SHARED
    "${DASHPATTI_SRC}/core/melds.cpp"
    "${DASHPATTI_SRC}/core/game_core.cpp"
    "${DASHPATTI_SRC}/core/ai.cpp"
    "${DASHPATTI_SRC}/core/serialize.cpp"
    "${DASHPATTI_SRC}/net/game_room.cpp"
    "${DASHPATTI_SRC}/net/json_lite.cpp"
    "${DASHPATTI_SRC}/net/settings_store.cpp"
    "${DASHPATTI_SRC}/net/stats_store.cpp"
    "${DASHPATTI_SRC}/net/wire.cpp"
    "${DASHPATTI_SRC}/net/snapshot_store.cpp"
    "${DASHPATTI_SRC}/net/tcp_transport.cpp"
    "${DASHPATTI_SRC}/net/client_transport.cpp"
    "${DASHPATTI_SRC}/net/host_address.cpp"
    "${DASHPATTI_SRC}/client_rl/main.cpp"
    "${DASHPATTI_SRC}/client_rl/app.cpp"
    "${DASHPATTI_SRC}/client_rl/android_bluetooth.cpp"  # JNI callbacks (BT + IME)
    "${DASHPATTI_SRC}/client_rl/client_state.cpp"
    "${DASHPATTI_SRC}/client_rl/coach.cpp"
    "${DASHPATTI_SRC}/client_rl/card_view.cpp"
    "${DASHPATTI_SRC}/client_rl/card_art.cpp"
    "${DASHPATTI_SRC}/client_rl/i18n.cpp"
    "${DASHPATTI_SRC}/client_rl/text_atlas.cpp"
    "${DASHPATTI_SRC}/client_rl/sound.cpp"
    "${DASHPATTI_SRC}/client_rl/px/px_ui.cpp"
    "${DASHPATTI_SRC}/client_rl/px/px_style.cpp"
    "${DASHPATTI_SRC}/client_rl/px/px_gameplay.cpp"
)

# Android's toolchain may keep its own normal-scope Debug flags, so overriding
# CMAKE_CXX_FLAGS_DEBUG in the cache does not reliably enable optimisation.
# Apply it directly to our CPU-heavy client target while retaining debug symbols.
target_compile_options(dashpatti_game PRIVATE $<$<CONFIG:Debug>:-O2>)

target_include_directories(dashpatti_game PRIVATE
    "${DASHPATTI_SRC}/core"
    "${DASHPATTI_SRC}/net"
    "${DASHPATTI_SRC}"
    "${DASHPATTI_SRC}/client_rl"
    "${DASHPATTI_SRC}/client_rl/px"
    "${DASHPATTI_SRC}/third_party"
    "${DASHPATTI_SRC}/third_party/raylib/src"
    "${DASHPATTI_SRC}/third_party/raylib/src/external"
    "${ANDROID_NDK}/sources/android/native_app_glue"
)

# Linking raylib propagates PLATFORM_ANDROID and -Wl,--wrap=fopen to this final
# link step. The wrapper makes fopen() read APK assets and write to internal
# storage; our std::fstream files additionally chdir there in App::init().
target_link_libraries(dashpatti_game PRIVATE raylib)

# raylib is a static archive, so its android_native_app_glue object is only
# pulled in if we force the entry point undefined. NativeActivity dlopen()s
# libdashpatti_game.so and looks up ANativeActivity_onCreate directly.
target_link_options(dashpatti_game PRIVATE -u ANativeActivity_onCreate)

find_library(android_log log)
target_link_libraries(dashpatti_game PRIVATE ${android_log})
