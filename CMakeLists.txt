cmake_minimum_required(VERSION 3.22)

project(MAGNETIC VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# Windows: link the C++ runtime statically so users need no Visual C++ redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
endif()

option(MAGNETIC_CLAP "Build the CLAP format (clap-juce-extensions)" ON)
option(MAGNETIC_TOOLS "Build the offline render tool used for testing" OFF)

include(FetchContent)

# JUCE: use a local checkout if given (-DMAGNETIC_JUCE_DIR=...), otherwise download it.
set(MAGNETIC_JUCE_DIR "" CACHE PATH "Path to a local JUCE checkout")
if(MAGNETIC_JUCE_DIR)
    add_subdirectory(${MAGNETIC_JUCE_DIR} JUCE)
else()
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.12
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

set(MAGNETIC_FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND MAGNETIC_FORMATS AU)
endif()

juce_add_plugin(Magnetic
    PRODUCT_NAME "MAGNETIC"
    COMPANY_NAME "fiftyONE3"
    COMPANY_WEBSITE "https://github.com/Kowloyd/magnetic"
    BUNDLE_ID "com.fiftyone3.magnetic"
    PLUGIN_MANUFACTURER_CODE Fone
    PLUGIN_CODE Mgnt
    DESCRIPTION "Electromagnetic 6-voice drum machine"
    FORMATS ${MAGNETIC_FORMATS}
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    NEEDS_WEB_BROWSER TRUE
    NEEDS_WEBVIEW2 TRUE
    VST3_CATEGORIES Instrument Drum
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    COPY_PLUGIN_AFTER_BUILD FALSE)

juce_add_binary_data(MagneticUI
    HEADER_NAME BinaryData.h
    NAMESPACE BinaryData
    SOURCES
        ui/index.html
        ui/logo.png
        ui/fonts.css
        ui/default_state.json
        ui/fonts/barlowsc-500-latin.woff2
        ui/fonts/barlowsc-500-latin-ext.woff2
        ui/fonts/barlowsc-600-latin.woff2
        ui/fonts/barlowsc-600-latin-ext.woff2
        ui/fonts/barlowsc-700-latin.woff2
        ui/fonts/barlowsc-700-latin-ext.woff2
        ui/fonts/barlowsc-800-latin.woff2
        ui/fonts/barlowsc-800-latin-ext.woff2)

target_sources(Magnetic PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

target_compile_definitions(Magnetic PUBLIC
    JUCE_WEB_BROWSER=1
    JUCE_USE_CURL=0
    JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0)

target_link_libraries(Magnetic
    PRIVATE
        MagneticUI
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags)

if(MAGNETIC_CLAP)
    FetchContent_Declare(clap-juce-extensions
        GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
        GIT_TAG 6da5b6dc5b3c342c99409410c2251c3f95a0b761
        GIT_SUBMODULES_RECURSE TRUE)
    FetchContent_MakeAvailable(clap-juce-extensions)
    clap_juce_extensions_plugin(TARGET Magnetic
        CLAP_ID "com.fiftyone3.magnetic"
        CLAP_FEATURES instrument drum-machine synthesizer stereo)
endif()

if(MAGNETIC_TOOLS)
    juce_add_console_app(magnetic_render PRODUCT_NAME "magnetic_render")
    target_sources(magnetic_render PRIVATE tools/render/main.cpp)
    target_compile_definitions(magnetic_render PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
    target_link_libraries(magnetic_render PRIVATE juce::juce_audio_formats juce::juce_dsp
        PUBLIC juce::juce_recommended_config_flags)
endif()
