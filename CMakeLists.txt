cmake_minimum_required (VERSION 3.22)

# No Mac: Universal (Apple Silicon + Intel), macOS 11 ou superior.
set (CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set (CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

project (CompensacaoAutomatica VERSION 1.0.2 LANGUAGES C CXX)

set (CMAKE_CXX_STANDARD 17)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

set (JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../JUCE" CACHE PATH "Pasta do JUCE 8")
add_subdirectory ("${JUCE_DIR}" JUCE)

if (APPLE)
    set (AL_FORMATS AU)
else()
    set (AL_FORMATS VST3)   # só para checar a compilação fora do Mac
endif()

juce_add_plugin (CompensacaoAutomatica
    COMPANY_NAME             "Keneth"
    PLUGIN_MANUFACTURER_CODE Knth
    PLUGIN_CODE              Kcmp
    PRODUCT_NAME             "Compensacao Automatica"
    PLUGIN_NAME              "Compensação Automática"
    DESCRIPTION              "Compensação automática de latência para o Logic"
    BUNDLE_ID                com.keneth.compensacaoautomatica
    FORMATS                  ${AL_FORMATS}
    AU_MAIN_TYPE             kAudioUnitType_Effect
    IS_SYNTH                 FALSE
    NEEDS_MIDI_INPUT         FALSE
    NEEDS_MIDI_OUTPUT        FALSE
    IS_MIDI_EFFECT           FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD  FALSE)

target_sources (CompensacaoAutomatica PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

target_compile_definitions (CompensacaoAutomatica PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries (CompensacaoAutomatica
    PRIVATE
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# Testes: núcleo sem JUCE e plugin completo sem host.
option (AL_BUILD_TESTS "Compilar os testes" OFF)
if (AL_BUILD_TESTS)
    add_executable (test_core tests/test_core.cpp)
    find_package (Threads REQUIRED)
    target_link_libraries (test_core PRIVATE Threads::Threads)

    juce_add_console_app (test_plugin PRODUCT_NAME "test_plugin")
    target_sources (test_plugin PRIVATE tests/test_plugin.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
    target_compile_definitions (test_plugin PRIVATE
        JucePlugin_Name="Compensacao Automatica" JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries (test_plugin PRIVATE juce::juce_audio_utils juce::juce_recommended_config_flags)
endif()
