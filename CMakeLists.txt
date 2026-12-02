cmake_minimum_required(VERSION 3.22)
project(BeatSampler VERSION 0.1.0)

include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 7.0.12)
FetchContent_Declare(SignalsmithStretch GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git GIT_TAG main)
FetchContent_MakeAvailable(JUCE SignalsmithStretch)

juce_add_plugin(BeatSampler
    COMPANY_NAME "YourName"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    PLUGIN_MANUFACTURER_CODE Yrnm
    PLUGIN_CODE Bsmp
    FORMATS VST3 Standalone
    PRODUCT_NAME "BeatSampler")

juce_generate_juce_header(BeatSampler)

target_sources(BeatSampler PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

target_include_directories(BeatSampler PRIVATE ${signalsmithstretch_SOURCE_DIR})

target_compile_definitions(BeatSampler PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(BeatSampler PRIVATE
    juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
