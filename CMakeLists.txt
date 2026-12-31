cmake_minimum_required(VERSION 3.22)
project(BGVocalLab VERSION 0.4.0 LANGUAGES C CXX)

option(BGVL_BUILD_PLUGIN "Build the VST3 plugin and the standalone app (needs JUCE)" ON)
option(BGVL_BUILD_TESTS  "Build the automated tests" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Link the C++ runtime statically, so the plugin loads on machines that do not
# have the Visual C++ redistributable installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# --- Engine and DSP: plain C++20, no JUCE, no plugin format, no interface.
add_library(bgvl_engine STATIC
    Source/DSP/Filters.cpp
    Source/DSP/Oversampler.cpp
    Source/DSP/PitchTracker.cpp
    Source/DSP/Smoothing.cpp
    Source/Engine/ChainController.cpp
    Source/Engine/Engine.cpp
    Source/Engine/ModulePool.cpp
    Source/Engine/Plan.cpp
    Source/Modules/Air.cpp
    Source/Modules/Cleanup.cpp
    Source/Modules/DeEsser.cpp
    Source/Modules/Delay.cpp
    Source/Modules/Doubler.cpp
    Source/Modules/FetCompressor.cpp
    Source/Modules/Metering.cpp
    Source/Modules/Module.cpp
    Source/Modules/ParametricEq.cpp
    Source/Modules/Reverb.cpp
    Source/Modules/Saturator.cpp
    Source/Modules/SmoothCompressor.cpp
    Source/Modules/Tune.cpp
    Source/Modules/Stages.cpp
    Source/Sync/Align.cpp
    Source/Tracks/ChainReader.cpp
    Source/Tracks/EasyMix.cpp
    Source/Tracks/TrackMixer.cpp
    Source/Voice/VoiceAnalysis.cpp
    Source/Voice/VoiceFit.cpp)

target_include_directories(bgvl_engine PUBLIC Source)

if(MSVC)
    target_compile_options(bgvl_engine PRIVATE /W4 /permissive- /utf-8 /fp:precise)
else()
    target_compile_options(bgvl_engine PRIVATE -Wall -Wextra -Wpedantic)
endif()

# --- The mastering plugin's own processing, on top of the shared modules.
add_library(bgvl_master_engine STATIC
    Source/Master/Chain.cpp
    Source/Master/KeyFinder.cpp
    Source/Master/Limiter.cpp
    Source/Master/Loudness.cpp
    Source/Master/Match.cpp
    Source/Master/Mastering.cpp
    Source/Master/Tools.cpp)
target_link_libraries(bgvl_master_engine PUBLIC bgvl_engine)
if(MSVC)
    target_compile_options(bgvl_master_engine PRIVATE /W4 /permissive- /utf-8 /fp:precise)
else()
    target_compile_options(bgvl_master_engine PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BGVL_BUILD_PLUGIN)
    include(cmake/Dependencies.cmake)
    include(cmake/Plugin.cmake)
    include(cmake/MasterPlugin.cmake)
endif()

if(BGVL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(Tests)
endif()
