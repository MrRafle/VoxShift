cmake_minimum_required(VERSION 3.22)

project(VoxShift VERSION 1.0.0)

# Статическая MSVC runtime: .exe и плагин запускаются без VC++ Redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Локальный JUCE: -DJUCE_PATH=D:/Dev/JUCE. Без него JUCE скачается сам.
if(JUCE_PATH)
    add_subdirectory("${JUCE_PATH}" JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.15
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

juce_add_plugin(VoxShift
    COMPANY_NAME "VoxShift"
    PLUGIN_MANUFACTURER_CODE VxSh
    PLUGIN_CODE Vxs1
    FORMATS VST3 Standalone
    PRODUCT_NAME "VoxShift"

    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    MICROPHONE_PERMISSION_ENABLED TRUE
)

juce_generate_juce_header(VoxShift)

target_sources(VoxShift PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)

target_compile_features(VoxShift PUBLIC cxx_std_17)

# Комментарии в исходниках на русском, в UTF-8.
if(MSVC)
    target_compile_options(VoxShift PUBLIC /utf-8)
endif()

target_compile_definitions(VoxShift PUBLIC
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
)

target_link_libraries(VoxShift PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)
