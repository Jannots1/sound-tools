cmake_minimum_required(VERSION 3.24)
project(ExtremePitchEngine VERSION 0.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Static MSVC runtime: epe.exe runs on a PC without the Visual C++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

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

# ---------------------------------------------------------------------------
# Engine library
# ---------------------------------------------------------------------------
add_library(epe_core STATIC
    src/core/AudioFile.cpp
    src/core/Fft.cpp
    src/core/Parallel.cpp
    src/analysis/Bandwidth.cpp
    src/analysis/Loudness.cpp
    src/analysis/Onset.cpp
    src/pitch/Resampler.cpp
    src/pitch/SourceSound.cpp
    src/pitch/VarispeedEngine.cpp
    src/pitch/SelectionEngine.cpp
    src/pitch/SignalsmithEngine.cpp
    src/pitch/PitchEngineFactory.cpp
    src/reconstruction/SpectralReconstruction.cpp
    src/app/Benchmark.cpp
    src/app/CommandLine.cpp
    src/app/ProgressBar.cpp
    src/app/TestSignals.cpp)

find_package(Threads REQUIRED)
target_link_libraries(epe_core PUBLIC Threads::Threads)

target_include_directories(epe_core PUBLIC src
    PRIVATE ${dr_libs_SOURCE_DIR} ${signalsmith-stretch_SOURCE_DIR}/include)
target_link_libraries(epe_core PRIVATE signalsmith-linear)
target_compile_definitions(epe_core PUBLIC EPE_VERSION="${PROJECT_VERSION}")

if(MSVC)
    target_compile_options(epe_core PRIVATE /W4 /we4293 /bigobj /permissive-)   # 4293: long is 32 bits on Windows
    target_compile_definitions(epe_core PRIVATE _USE_MATH_DEFINES NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(epe_core PRIVATE -Wall -Wextra)
endif()

add_executable(epe src/app/main.cpp)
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
    foreach(part RANGE 3)   # four parts, so that ctest -j runs them side by side
        add_test(NAME epe_tests_${part} COMMAND epe_tests ${part} 4)
    endforeach()
endif()
