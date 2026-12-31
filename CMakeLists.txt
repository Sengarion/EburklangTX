cmake_minimum_required(VERSION 3.22)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Universal binary")
set(ORLUMETX_VERSION 3.4.2)
# Red comes in earlier on the knob (Source/Voicings.h, redTravel). Off = the later curve of 3.0.1.
option(ORLUMETX_EARLY_RED "Earlier Red knob curve" ON)
if(NOT ORLUMETX_EARLY_RED)
    set(ORLUMETX_VERSION 3.0.1)
endif()
# OFF builds "Orlume TX v3 Dev", which can be installed next to the released plugin.
option(ORLUMETX_PRODUCTION_IDENTITY "Build as Orlume TX" ON)
# The IDs and codes are FINAL and keep the plugin's former name, Lustre TX: hosts find the plugin in saved
# projects by them. See docs/BRAND_MIGRATION.md.
if(ORLUMETX_PRODUCTION_IDENTITY)
    set(ORLUMETX_NAME "Orlume TX")
    set(ORLUMETX_ID ch.holtackers.lustretx)
    set(ORLUMETX_CODE Lstx)
else()
    set(ORLUMETX_NAME "Orlume TX v3 Dev")
    set(ORLUMETX_ID ch.holtackers.lustretx.v3dev)
    set(ORLUMETX_CODE LtxD)
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # Windows: no separate runtime to install
project(OrlumeTX VERSION ${ORLUMETX_VERSION})
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "On Windows, build with Clang: cmake -S . -B build -T ClangCL")   # FastMath.h
endif()


set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ORLUMETX_FEEDBACK_MODE "dynamic" CACHE STRING "Feedback strategy")
set(feedback_modes reference scalar shaped coupled dynamic)
set_property(CACHE ORLUMETX_FEEDBACK_MODE PROPERTY STRINGS ${feedback_modes})
list(FIND feedback_modes "${ORLUMETX_FEEDBACK_MODE}" feedback_index)
if(feedback_index LESS 0)
    message(FATAL_ERROR "Expected reference, scalar, shaped, coupled or dynamic feedback mode")
endif()
option(ORLUMETX_BUILD_TOOLS "Build the DSP measurement harness and GUI snapshot tool" OFF)

# Use a local JUCE checkout with -DJUCE_PATH=/path/to/JUCE, otherwise fetch it.
if(DEFINED JUCE_PATH)
    add_subdirectory(${JUCE_PATH} JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 9.0.5
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# CLAP support (JUCE 8 has none built in)
include(FetchContent)
FetchContent_Declare(clap-juce-extensions
    GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
    GIT_TAG 6da5b6dc5b3c342c99409410c2251c3f95a0b761
    GIT_SUBMODULES_RECURSE TRUE)
FetchContent_MakeAvailable(clap-juce-extensions)
include(cmake/OrlumeClapState.cmake)

add_compile_definitions(ORLUMETX_VERSION="${PROJECT_VERSION}" ORLUMETX_EARLY_RED=$<BOOL:${ORLUMETX_EARLY_RED}>)

juce_add_plugin(OrlumeTX
    COMPANY_NAME "Holtackers Audio"
    BUNDLE_ID "${ORLUMETX_ID}"
    PLUGIN_MANUFACTURER_CODE Hlta
    PLUGIN_CODE ${ORLUMETX_CODE}
    FORMATS VST3
    PRODUCT_NAME "${ORLUMETX_NAME}"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Distortion)

clap_juce_extensions_plugin(TARGET OrlumeTX
    CLAP_ID "${ORLUMETX_ID}"
    CLAP_FEATURES audio-effect distortion stereo)
target_include_directories(OrlumeTX_CLAP PRIVATE Source)

# The linker signs only the executable. Seal the completed local CLAP bundle too.
if(APPLE AND NOT ORLUMETX_PRODUCTION_IDENTITY AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
    add_custom_command(TARGET OrlumeTX_CLAP POST_BUILD
        COMMAND /usr/bin/codesign --force --sign - "$<TARGET_BUNDLE_DIR:OrlumeTX_CLAP>"
        COMMAND /usr/bin/codesign --verify --strict "$<TARGET_BUNDLE_DIR:OrlumeTX_CLAP>"
        VERBATIM)
endif()

target_sources(OrlumeTX PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/HarmonicsDrawer.cpp)

target_compile_definitions(OrlumeTX PUBLIC
    ORLUMETX_PRODUCTION_IDENTITY=$<BOOL:${ORLUMETX_PRODUCTION_IDENTITY}>
    ORLUMETX_FEEDBACK_MODE=${feedback_index}
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(OrlumeTX
    PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

# Rendered UI images (Blender, Tools/ui/render_assets.py). Without them the editor draws its
# own procedural knobs/buttons/panel, so a checkout without Resources/ui still builds.
file(GLOB ORLUMETX_UI_IMAGES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Resources/ui/*.png ${CMAKE_CURRENT_SOURCE_DIR}/Resources/ui/*.jpg)
list(FILTER ORLUMETX_UI_IMAGES EXCLUDE REGEX "contact_sheet|/_preview/")
if(ORLUMETX_UI_IMAGES)
    juce_add_binary_data(OrlumeUiAssets HEADER_NAME OrlumeUiAssets.h NAMESPACE OrlumeUi SOURCES ${ORLUMETX_UI_IMAGES})
    set_target_properties(OrlumeUiAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(OrlumeTX PRIVATE OrlumeUiAssets)
    target_compile_definitions(OrlumeTX PRIVATE ORLUMETX_UI_ASSETS=1)
endif()

if(ORLUMETX_BUILD_TOOLS)
    juce_add_console_app(OrlumeMeasure PRODUCT_NAME "OrlumeMeasure")
    target_sources(OrlumeMeasure PRIVATE Tools/Measure.cpp)
    target_compile_definitions(OrlumeMeasure PRIVATE ORLUMETX_FEEDBACK_MODE=${feedback_index} JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(OrlumeMeasure PRIVATE juce::juce_dsp juce::juce_audio_basics juce::juce_audio_formats
        PUBLIC juce::juce_recommended_config_flags)

    juce_add_console_app(OrlumePanel PRODUCT_NAME "OrlumePanel")
    target_sources(OrlumePanel PRIVATE Tools/Panel.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/HarmonicsDrawer.cpp)
    target_compile_definitions(OrlumePanel PRIVATE ORLUMETX_PRODUCTION_IDENTITY=$<BOOL:${ORLUMETX_PRODUCTION_IDENTITY}> ORLUMETX_FEEDBACK_MODE=${feedback_index}
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="${ORLUMETX_NAME}" ORLUMETX_SNAPSHOT=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(OrlumePanel PRIVATE juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
    if(ORLUMETX_UI_IMAGES)
        target_link_libraries(OrlumePanel PRIVATE OrlumeUiAssets)
        target_compile_definitions(OrlumePanel PRIVATE ORLUMETX_UI_ASSETS=1)
    endif()

    juce_add_console_app(OrlumeLevelTest PRODUCT_NAME "OrlumeLevelTest")
    target_sources(OrlumeLevelTest PRIVATE Tools/LevelTest.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/HarmonicsDrawer.cpp)
    target_compile_definitions(OrlumeLevelTest PRIVATE ORLUMETX_PRODUCTION_IDENTITY=$<BOOL:${ORLUMETX_PRODUCTION_IDENTITY}> ORLUMETX_FEEDBACK_MODE=${feedback_index}
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="${ORLUMETX_NAME}" ORLUMETX_SNAPSHOT=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(OrlumeLevelTest PRIVATE juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
    if(ORLUMETX_UI_IMAGES)
        target_link_libraries(OrlumeLevelTest PRIVATE OrlumeUiAssets)
        target_compile_definitions(OrlumeLevelTest PRIVATE ORLUMETX_UI_ASSETS=1)
    endif()

    juce_add_console_app(OrlumeLegacyStateTest PRODUCT_NAME "OrlumeLegacyStateTest")
    target_sources(OrlumeLegacyStateTest PRIVATE Tools/LegacyStateTest.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/HarmonicsDrawer.cpp)
    target_compile_definitions(OrlumeLegacyStateTest PRIVATE ORLUMETX_PRODUCTION_IDENTITY=$<BOOL:${ORLUMETX_PRODUCTION_IDENTITY}> ORLUMETX_FEEDBACK_MODE=${feedback_index}
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="${ORLUMETX_NAME}" ORLUMETX_SNAPSHOT=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(OrlumeLegacyStateTest PRIVATE juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
    if(ORLUMETX_UI_IMAGES)
        target_link_libraries(OrlumeLegacyStateTest PRIVATE OrlumeUiAssets)
        target_compile_definitions(OrlumeLegacyStateTest PRIVATE ORLUMETX_UI_ASSETS=1)
    endif()

    juce_add_console_app(OrlumeHostTest PRODUCT_NAME "OrlumeHostTest")
    target_sources(OrlumeHostTest PRIVATE Tools/HostTest.cpp)
    target_compile_definitions(OrlumeHostTest PRIVATE ORLUMETX_FEEDBACK_MODE=${feedback_index} ORLUMETX_PLUGIN_ID="${ORLUMETX_ID}" JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=1)
    get_target_property(juce_modules juce::juce_audio_processors INTERFACE_JUCE_MODULE_PATH)
    target_include_directories(OrlumeHostTest PRIVATE ${clap-juce-extensions_SOURCE_DIR}/clap-libs/clap/include
        ${juce_modules}/juce_audio_processors_headless/format_types/VST3_SDK)
    target_link_libraries(OrlumeHostTest PRIVATE juce::juce_audio_processors ${CMAKE_DL_LIBS}
        PUBLIC juce::juce_recommended_config_flags)

endif()

if(ORLUMETX_BUILD_TOOLS)
    enable_testing()
    if(APPLE)
        add_test(NAME host.vst3 COMMAND OrlumeHostTest vst3 "$<TARGET_BUNDLE_DIR:OrlumeTX_VST3>")
    else()
        add_test(NAME host.vst3 COMMAND OrlumeHostTest vst3 "$<GENEX_EVAL:$<TARGET_PROPERTY:OrlumeTX_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>")
    endif()
    add_test(NAME host.clap COMMAND OrlumeHostTest clap "$<TARGET_FILE:OrlumeTX_CLAP>")
    add_test(NAME levels.timing COMMAND OrlumeLevelTest)
    add_test(NAME state.legacy COMMAND OrlumeLegacyStateTest "${CMAKE_CURRENT_SOURCE_DIR}/Tools/legacy")
endif()

if(ORLUMETX_BUILD_TOOLS)
    enable_testing()
    add_executable(ProgramFeedbackTest Tools/ProgramFeedbackTest.cpp)
    add_test(NAME feedback.program COMMAND ProgramFeedbackTest)
    add_executable(OrlumeFeedbackTest Tools/FeedbackTest.cpp)
    add_test(NAME feedback.solver COMMAND OrlumeFeedbackTest)
    juce_add_console_app(OrlumeFeedbackProbe PRODUCT_NAME "OrlumeFeedbackProbe")
    target_sources(OrlumeFeedbackProbe PRIVATE Tools/FeedbackProbe.cpp)
    target_compile_definitions(OrlumeFeedbackProbe PRIVATE ORLUMETX_FEEDBACK_MODE=2 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(OrlumeFeedbackProbe PRIVATE juce::juce_dsp juce::juce_recommended_config_flags)
    add_test(NAME feedback.dynamicStress COMMAND OrlumeFeedbackProbe dynamicStress)
    add_test(NAME feedback.sweep COMMAND OrlumeFeedbackProbe sweep)
    add_test(NAME feedback.reference COMMAND OrlumeFeedbackProbe reference reference.f32)
    add_test(NAME feedback.shaped COMMAND OrlumeFeedbackProbe shaped shaped.f32)
    add_test(NAME feedback.compareShaped COMMAND OrlumeFeedbackProbe compare reference.f32 shaped.f32)
    set_tests_properties(feedback.compareShaped PROPERTIES DEPENDS "feedback.reference;feedback.shaped")
    add_test(NAME feedback.transformerStress COMMAND OrlumeFeedbackProbe transformerStress)
    add_test(NAME feedback.stress COMMAND OrlumeFeedbackProbe stress)
    juce_add_console_app(OrlumeDepthTest PRODUCT_NAME "OrlumeDepthTest")
    target_sources(OrlumeDepthTest PRIVATE Tools/DepthTest.cpp)
    target_compile_definitions(OrlumeDepthTest PRIVATE ORLUMETX_FEEDBACK_MODE=${feedback_index} JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(OrlumeDepthTest PRIVATE juce::juce_dsp juce::juce_recommended_config_flags)
    add_test(NAME depth.engine COMMAND OrlumeDepthTest)
    add_executable(OrlumeFastMathTest Tools/FastMathTest.cpp)
    add_test(NAME fast.math COMMAND OrlumeFastMathTest)
    add_test(NAME feedback.subsonics COMMAND OrlumeMeasure subsonics)
    add_test(NAME feedback.zones COMMAND OrlumeMeasure zones)
    add_test(NAME feedback.scalar COMMAND OrlumeFeedbackProbe scalar scalar.f32)
    add_test(NAME feedback.compare COMMAND OrlumeFeedbackProbe compare reference.f32 scalar.f32)
    set_tests_properties(feedback.compare PROPERTIES DEPENDS "feedback.reference;feedback.scalar")
endif()
