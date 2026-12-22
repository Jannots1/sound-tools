cmake_minimum_required(VERSION 3.24)
project(ExtremePitchEngine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Static MSVC runtime: epe.exe runs on a PC without the Visual C++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(EPE_WITH_RUBBERBAND
    "Build the Rubber Band engines. Rubber Band is GPL-2.0-or-later: a binary built with it is GPL." ON)
option(EPE_BUILD_TESTS "Build the test suite" ON)

# ---------------------------------------------------------------------------
# Dependencies, fetched at configure time and pinned to exact commits.
# SOURCE_SUBDIR points to a folder that does not exist when a project's own
# CMake files must not be used (we only need its sources / headers).
# ---------------------------------------------------------------------------
include(FetchContent)

FetchContent_Declare(dr_libs                        # WAV I/O, public domain / MIT-0
    GIT_REPOSITORY https://github.com/mackron/dr_libs.git
    GIT_TAG        35b5c392cc15456736c440a68dbe073178bbffe0   # wav-0.14.6
    SOURCE_SUBDIR  do-not-add)

FetchContent_Declare(signalsmith-linear             # FFT used by Signalsmith Stretch, MIT
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/linear.git
    GIT_TAG        de55e6a50ffcf6f8f43f649692d94691c7025151   # 0.6.4
    GIT_SHALLOW    OFF)

FetchContent_Declare(signalsmith-stretch            # pitch engine, MIT
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
    GIT_TAG        a670068d9aeb64913331d5cc29337b19a457a7df   # 1.4.0
    SOURCE_SUBDIR  do-not-add)

FetchContent_MakeAvailable(dr_libs signalsmith-linear signalsmith-stretch)

if(EPE_WITH_RUBBERBAND)
    FetchContent_Declare(rubberband                 # pitch engine, GPL-2.0-or-later
        GIT_REPOSITORY https://github.com/breakfastquay/rubberband.git
        GIT_TAG        1d95888bec3ae0a17c0c4af791810d5a63f6bc35   # v4.0.0
        SOURCE_SUBDIR  do-not-add)
    FetchContent_MakeAvailable(rubberband)

    # Single compilation unit build (built-in FFT and resampler, double precision internally).
    add_library(rubberband STATIC ${rubberband_SOURCE_DIR}/single/RubberBandSingle.cpp)
    target_include_directories(rubberband PUBLIC ${rubberband_SOURCE_DIR})
    if(MSVC)
        target_compile_definitions(rubberband PRIVATE _USE_MATH_DEFINES NOMINMAX)
        target_compile_options(rubberband PRIVATE /W0 /bigobj)
    else()
        target_compile_options(rubberband PRIVATE -w)
        find_package(Threads REQUIRED)
        target_link_libraries(rubberband PUBLIC Threads::Threads)
    endif()
    if(APPLE)
        target_link_libraries(rubberband PUBLIC "-framework Accelerate")
    endif()
endif()

# ---------------------------------------------------------------------------
# Engine library
# ---------------------------------------------------------------------------
add_library(epe_core STATIC
    src/core/AudioFile.cpp
    src/analysis/Loudness.cpp
    src/analysis/Onset.cpp
    src/pitch/Resampler.cpp
    src/pitch/VarispeedEngine.cpp
    src/pitch/SelectionEngine.cpp
    src/pitch/SignalsmithEngine.cpp
    src/pitch/PitchEngineFactory.cpp
    src/app/Benchmark.cpp
    src/app/TestSignals.cpp)

if(EPE_WITH_RUBBERBAND)
    target_sources(epe_core PRIVATE src/pitch/RubberBandEngine.cpp)
    target_link_libraries(epe_core PUBLIC rubberband)
    target_compile_definitions(epe_core PUBLIC EPE_WITH_RUBBERBAND=1)
endif()

target_include_directories(epe_core PUBLIC src
    PRIVATE ${dr_libs_SOURCE_DIR} ${signalsmith-stretch_SOURCE_DIR}/include)
target_link_libraries(epe_core PRIVATE signalsmith-linear)
target_compile_definitions(epe_core PUBLIC EPE_VERSION="${PROJECT_VERSION}")

if(MSVC)
    target_compile_options(epe_core PRIVATE /W4 /bigobj /permissive-)
    target_compile_definitions(epe_core PRIVATE _USE_MATH_DEFINES NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(epe_core PRIVATE -Wall -Wextra)
endif()

add_executable(epe src/app/main.cpp src/app/CommandLine.cpp)
if(WIN32)
    target_link_libraries(epe PRIVATE shell32)
endif()
target_link_libraries(epe PRIVATE epe_core)
if(MSVC)
    target_compile_definitions(epe PRIVATE _USE_MATH_DEFINES NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

if(EPE_BUILD_TESTS)
    enable_testing()
    add_executable(epe_tests tests/test_main.cpp)
    target_link_libraries(epe_tests PRIVATE epe_core)
    if(MSVC)
        target_compile_definitions(epe_tests PRIVATE _USE_MATH_DEFINES NOMINMAX)
    endif()
    add_test(NAME epe_tests COMMAND epe_tests)
endif()
