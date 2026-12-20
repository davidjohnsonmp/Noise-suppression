cmake_minimum_required(VERSION 3.22)

# Must be set before project() so it reaches the compiler checks.
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "Oldest macOS the plug-in supports")

project(NoiseSuppression VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Code shared by every Hiccup Audio plug-in: the FFT, the WAV helpers, the typeface
# and the installer script. Pinned to one commit, so a change there reaches this
# plug-in only when the hash here moves. To try a local checkout instead, configure with
# -DFETCHCONTENT_SOURCE_DIR_HICCUP_CORE=/path/to/hiccup-core.
include(FetchContent)
FetchContent_Declare(hiccup_core
    GIT_REPOSITORY https://github.com/davidjohnsonmp/hiccup-core.git
    GIT_TAG 17e67ee8944d06e19f0ecc149cf62ceef79f1989)   # hiccup-core 1.0.0
FetchContent_MakeAvailable(hiccup_core)

add_library(ns_engine STATIC
    source/engine/Declicker.cpp
    source/engine/HumRemover.cpp
    source/engine/RoomEcho.cpp
    source/engine/SteadyNoise.cpp
    source/engine/Engine.cpp)
target_include_directories(ns_engine PUBLIC source/engine)
target_link_libraries(ns_engine PUBLIC hiccup::core)
if(NOT MSVC)
    target_compile_options(ns_engine PRIVATE -O3 -Wall -Wextra -Wshadow)
endif()

enable_testing()
add_executable(ns_engine_tests tests/engine_tests.cpp)
target_link_libraries(ns_engine_tests PRIVATE ns_engine)
add_test(NAME engine COMMAND ns_engine_tests)

add_executable(noise-suppression-render tools/render.cpp)
target_link_libraries(noise-suppression-render PRIVATE ns_engine hiccup::core)

option(NS_BUILD_PLUGIN "Build the plug-in (downloads JUCE)" ON)
if(NS_BUILD_PLUGIN)
    add_subdirectory(source/plugin)
endif()
