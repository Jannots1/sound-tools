cmake_minimum_required(VERSION 3.24)
project(Undertow VERSION 0.7.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static MSVC runtime: the plug-in runs on a PC without the Visual C++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The sound engine does not depend on JUCE: the first tool runs it on files, the second one tries every route.
foreach(tool render routes)
    add_executable(undertow_${tool} tests/${tool}.cpp)
    target_include_directories(undertow_${tool} PRIVATE src)
    if(MSVC)
        target_compile_options(undertow_${tool} PRIVATE /W4 /wd4324 /fp:fast /permissive-)
        target_compile_definitions(undertow_${tool} PRIVATE NOMINMAX _USE_MATH_DEFINES)
    endif()
endforeach()

include(FetchContent)
FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 9.0.7 GIT_SHALLOW ON)
FetchContent_MakeAvailable(juce)

juce_add_plugin(Undertow
    PRODUCT_NAME "Undertow"
    COMPANY_NAME "SJANNOT"
    BUNDLE_ID com.sjannot.undertow
    PLUGIN_MANUFACTURER_CODE Sjan
    PLUGIN_CODE Undt
    FORMATS VST3
    VST3_CATEGORIES Fx Pitch\ Shift Filter
    IS_SYNTH FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)
target_sources(Undertow PRIVATE src/plugin/Processor.cpp src/plugin/Editor.cpp)
target_include_directories(Undertow PUBLIC src)
target_compile_definitions(Undertow PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0 NOMINMAX)
target_link_libraries(Undertow PRIVATE juce::juce_audio_utils PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
if(MSVC)
    target_compile_options(Undertow PRIVATE /fp:fast)
endif()

# Loads the finished VST3 like a DAW and checks it.
juce_add_console_app(undertow_host PRODUCT_NAME "undertow_host")
target_sources(undertow_host PRIVATE tests/host.cpp src/plugin/Processor.cpp src/plugin/Editor.cpp)
target_include_directories(undertow_host PRIVATE src)
target_compile_definitions(undertow_host PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 NOMINMAX)
target_link_libraries(undertow_host PRIVATE juce::juce_audio_utils juce::juce_audio_formats juce::juce_recommended_config_flags)
