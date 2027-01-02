cmake_minimum_required(VERSION 3.22)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Universal binary")
set(EBURKLANGTX_VERSION 3.5.0)
# Red comes in earlier on the knob (Source/Voicings.h, redTravel). Off = the later curve of 3.0.1.
option(EBURKLANGTX_EARLY_RED "Earlier Red knob curve" ON)
if(NOT EBURKLANGTX_EARLY_RED)
    set(EBURKLANGTX_VERSION 3.0.1)
endif()
# OFF builds "Eburklang TX v3 Dev", which can be installed next to the released plugin.
option(EBURKLANGTX_PRODUCTION_IDENTITY "Build as Eburklang TX" ON)
# The IDs and codes are FINAL and keep the plugin's former name, Lustre TX: hosts find the plugin in saved
# projects by them. See docs/BRAND_MIGRATION.md.
if(EBURKLANGTX_PRODUCTION_IDENTITY)
    set(EBURKLANGTX_NAME "Eburklang TX")
    set(EBURKLANGTX_ID ch.holtackers.lustretx)
    set(EBURKLANGTX_CODE Lstx)
else()
    set(EBURKLANGTX_NAME "Eburklang TX v3 Dev")
    set(EBURKLANGTX_ID ch.holtackers.lustretx.v3dev)
    set(EBURKLANGTX_CODE LtxD)
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # Windows: no separate runtime to install
project(EburklangTX VERSION ${EBURKLANGTX_VERSION})
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "On Windows, build with Clang: cmake -S . -B build -T ClangCL")   # FastMath.h
endif()


set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(EBURKLANGTX_FEEDBACK_MODE "dynamic" CACHE STRING "Feedback strategy")
set(feedback_modes reference scalar shaped coupled dynamic)
set_property(CACHE EBURKLANGTX_FEEDBACK_MODE PROPERTY STRINGS ${feedback_modes})
list(FIND feedback_modes "${EBURKLANGTX_FEEDBACK_MODE}" feedback_index)
if(feedback_index LESS 0)
    message(FATAL_ERROR "Expected reference, scalar, shaped, coupled or dynamic feedback mode")
endif()
option(EBURKLANGTX_BUILD_TOOLS "Build the DSP measurement harness and GUI snapshot tool" OFF)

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
include(cmake/EburklangClapState.cmake)

add_compile_definitions(EBURKLANGTX_VERSION="${PROJECT_VERSION}" EBURKLANGTX_EARLY_RED=$<BOOL:${EBURKLANGTX_EARLY_RED}>)

juce_add_plugin(EburklangTX
    COMPANY_NAME "Holtackers Audio"
    BUNDLE_ID "${EBURKLANGTX_ID}"
    PLUGIN_MANUFACTURER_CODE Hlta
    PLUGIN_CODE ${EBURKLANGTX_CODE}
    FORMATS VST3
    PRODUCT_NAME "${EBURKLANGTX_NAME}"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Distortion)

clap_juce_extensions_plugin(TARGET EburklangTX
    CLAP_ID "${EBURKLANGTX_ID}"
    CLAP_PROCESS_EVENTS_RESOLUTION_SAMPLES 1   # split the block at every automation event; with a coarser grid events land early
    CLAP_FEATURES audio-effect distortion stereo)
target_include_directories(EburklangTX_CLAP PRIVATE Source)

# The linker signs only the executable. Seal the completed local CLAP bundle too.
if(APPLE AND NOT EBURKLANGTX_PRODUCTION_IDENTITY AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
    add_custom_command(TARGET EburklangTX_CLAP POST_BUILD
        COMMAND /usr/bin/codesign --force --sign - "$<TARGET_BUNDLE_DIR:EburklangTX_CLAP>"
        COMMAND /usr/bin/codesign --verify --strict "$<TARGET_BUNDLE_DIR:EburklangTX_CLAP>"
        VERBATIM)
endif()

target_sources(EburklangTX PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/HarmonicsDrawer.cpp)

target_compile_definitions(EburklangTX PUBLIC
    EBURKLANGTX_PRODUCTION_IDENTITY=$<BOOL:${EBURKLANGTX_PRODUCTION_IDENTITY}>
    EBURKLANGTX_FEEDBACK_MODE=${feedback_index}
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(EburklangTX
    PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

# Rendered UI images (Blender, Tools/ui/render_assets.py). Without them the editor draws its
# own procedural knobs/buttons/panel, so a checkout without Resources/ui still builds.
file(GLOB EBURKLANGTX_UI_IMAGES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Resources/ui/*.png ${CMAKE_CURRENT_SOURCE_DIR}/Resources/ui/*.jpg)
list(FILTER EBURKLANGTX_UI_IMAGES EXCLUDE REGEX "contact_sheet|/_preview/")
if(EBURKLANGTX_UI_IMAGES)
    juce_add_binary_data(EburklangUiAssets HEADER_NAME EburklangUiAssets.h NAMESPACE EburklangUi SOURCES ${EBURKLANGTX_UI_IMAGES})
    set_target_properties(EburklangUiAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(EburklangTX PRIVATE EburklangUiAssets)
    target_compile_definitions(EburklangTX PRIVATE EBURKLANGTX_UI_ASSETS=1)
endif()

if(EBURKLANGTX_BUILD_TOOLS)
    juce_add_console_app(EburklangMeasure PRODUCT_NAME "EburklangMeasure")
    target_sources(EburklangMeasure PRIVATE Tools/Measure.cpp)
    target_compile_definitions(EburklangMeasure PRIVATE EBURKLANGTX_FEEDBACK_MODE=${feedback_index} JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(EburklangMeasure PRIVATE juce::juce_dsp juce::juce_audio_basics juce::juce_audio_formats
        PUBLIC juce::juce_recommended_config_flags)

    juce_add_console_app(EburklangPanel PRODUCT_NAME "EburklangPanel")
    target_sources(EburklangPanel PRIVATE Tools/Panel.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/HarmonicsDrawer.cpp)
    target_compile_definitions(EburklangPanel PRIVATE EBURKLANGTX_PRODUCTION_IDENTITY=$<BOOL:${EBURKLANGTX_PRODUCTION_IDENTITY}> EBURKLANGTX_FEEDBACK_MODE=${feedback_index}
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="${EBURKLANGTX_NAME}" EBURKLANGTX_SNAPSHOT=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(EburklangPanel PRIVATE juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
    if(EBURKLANGTX_UI_IMAGES)
        target_link_libraries(EburklangPanel PRIVATE EburklangUiAssets)
        target_compile_definitions(EburklangPanel PRIVATE EBURKLANGTX_UI_ASSETS=1)
    endif()

    juce_add_console_app(EburklangLevelTest PRODUCT_NAME "EburklangLevelTest")
    target_sources(EburklangLevelTest PRIVATE Tools/LevelTest.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/HarmonicsDrawer.cpp)
    target_compile_definitions(EburklangLevelTest PRIVATE EBURKLANGTX_PRODUCTION_IDENTITY=$<BOOL:${EBURKLANGTX_PRODUCTION_IDENTITY}> EBURKLANGTX_FEEDBACK_MODE=${feedback_index}
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="${EBURKLANGTX_NAME}" EBURKLANGTX_SNAPSHOT=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(EburklangLevelTest PRIVATE juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
    if(EBURKLANGTX_UI_IMAGES)
        target_link_libraries(EburklangLevelTest PRIVATE EburklangUiAssets)
        target_compile_definitions(EburklangLevelTest PRIVATE EBURKLANGTX_UI_ASSETS=1)
    endif()

    juce_add_console_app(EburklangBlendTest PRODUCT_NAME "EburklangBlendTest")
    target_sources(EburklangBlendTest PRIVATE Tools/BlendTest.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/HarmonicsDrawer.cpp)
    target_compile_definitions(EburklangBlendTest PRIVATE EBURKLANGTX_PRODUCTION_IDENTITY=$<BOOL:${EBURKLANGTX_PRODUCTION_IDENTITY}> EBURKLANGTX_FEEDBACK_MODE=${feedback_index}
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="${EBURKLANGTX_NAME}" EBURKLANGTX_SNAPSHOT=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(EburklangBlendTest PRIVATE juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
    if(EBURKLANGTX_UI_IMAGES)
        target_link_libraries(EburklangBlendTest PRIVATE EburklangUiAssets)
        target_compile_definitions(EburklangBlendTest PRIVATE EBURKLANGTX_UI_ASSETS=1)
    endif()

    juce_add_console_app(EburklangLoudnessTest PRODUCT_NAME "EburklangLoudnessTest")
    target_sources(EburklangLoudnessTest PRIVATE Tools/LoudnessTest.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/HarmonicsDrawer.cpp)
    target_compile_definitions(EburklangLoudnessTest PRIVATE EBURKLANGTX_PRODUCTION_IDENTITY=$<BOOL:${EBURKLANGTX_PRODUCTION_IDENTITY}> EBURKLANGTX_FEEDBACK_MODE=${feedback_index}
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="${EBURKLANGTX_NAME}" EBURKLANGTX_SNAPSHOT=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(EburklangLoudnessTest PRIVATE juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
    if(EBURKLANGTX_UI_IMAGES)
        target_link_libraries(EburklangLoudnessTest PRIVATE EburklangUiAssets)
        target_compile_definitions(EburklangLoudnessTest PRIVATE EBURKLANGTX_UI_ASSETS=1)
    endif()

    juce_add_console_app(EburklangLegacyStateTest PRODUCT_NAME "EburklangLegacyStateTest")
    target_sources(EburklangLegacyStateTest PRIVATE Tools/LegacyStateTest.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/HarmonicsDrawer.cpp)
    target_compile_definitions(EburklangLegacyStateTest PRIVATE EBURKLANGTX_PRODUCTION_IDENTITY=$<BOOL:${EBURKLANGTX_PRODUCTION_IDENTITY}> EBURKLANGTX_FEEDBACK_MODE=${feedback_index}
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="${EBURKLANGTX_NAME}" EBURKLANGTX_SNAPSHOT=1 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(EburklangLegacyStateTest PRIVATE juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
    if(EBURKLANGTX_UI_IMAGES)
        target_link_libraries(EburklangLegacyStateTest PRIVATE EburklangUiAssets)
        target_compile_definitions(EburklangLegacyStateTest PRIVATE EBURKLANGTX_UI_ASSETS=1)
    endif()

    juce_add_console_app(EburklangHostTest PRODUCT_NAME "EburklangHostTest")
    target_sources(EburklangHostTest PRIVATE Tools/HostTest.cpp)
    target_compile_definitions(EburklangHostTest PRIVATE EBURKLANGTX_FEEDBACK_MODE=${feedback_index} EBURKLANGTX_PLUGIN_ID="${EBURKLANGTX_ID}" JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=1)
    get_target_property(juce_modules juce::juce_audio_processors INTERFACE_JUCE_MODULE_PATH)
    target_include_directories(EburklangHostTest PRIVATE ${clap-juce-extensions_SOURCE_DIR}/clap-libs/clap/include
        ${juce_modules}/juce_audio_processors_headless/format_types/VST3_SDK)
    target_link_libraries(EburklangHostTest PRIVATE juce::juce_audio_processors ${CMAKE_DL_LIBS}
        PUBLIC juce::juce_recommended_config_flags)

endif()

if(EBURKLANGTX_BUILD_TOOLS)
    enable_testing()
    if(APPLE)
        add_test(NAME host.vst3 COMMAND EburklangHostTest vst3 "$<TARGET_BUNDLE_DIR:EburklangTX_VST3>")
    else()
        add_test(NAME host.vst3 COMMAND EburklangHostTest vst3 "$<GENEX_EVAL:$<TARGET_PROPERTY:EburklangTX_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>")
    endif()
    add_test(NAME host.clap COMMAND EburklangHostTest clap "$<TARGET_FILE:EburklangTX_CLAP>")
    # states saved by the released 3.4.9 in each format
    set(states "${CMAKE_CURRENT_SOURCE_DIR}/Tools/legacy/EburklangTX-3.4.9")
    if(APPLE)
        add_test(NAME state.vst3 COMMAND EburklangHostTest vst3 "$<TARGET_BUNDLE_DIR:EburklangTX_VST3>" recall "${states}.vst3state")
    else()
        add_test(NAME state.vst3 COMMAND EburklangHostTest vst3 "$<GENEX_EVAL:$<TARGET_PROPERTY:EburklangTX_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>" recall "${states}.vst3state")
    endif()
    add_test(NAME state.clap COMMAND EburklangHostTest clap "$<TARGET_FILE:EburklangTX_CLAP>" recall "${states}.clapstate")
    foreach(rate 44100 48000 88200 96000 176400 192000)
        add_test(NAME host.match.${rate} COMMAND EburklangHostTest match "$<TARGET_FILE:EburklangTX_CLAP>" ${rate})
        add_test(NAME host.matchSwitch.${rate} COMMAND EburklangHostTest matchSwitch "$<TARGET_FILE:EburklangTX_CLAP>" ${rate})
    endforeach()
    add_test(NAME levels.timing COMMAND EburklangLevelTest)
    add_test(NAME start.settings COMMAND EburklangLevelTest start "${CMAKE_CURRENT_SOURCE_DIR}/Tools/legacy")
    add_test(NAME start.clap COMMAND EburklangHostTest start "$<TARGET_FILE:EburklangTX_CLAP>")
    if(APPLE)
        add_test(NAME start.vst3 COMMAND EburklangHostTest start "$<TARGET_BUNDLE_DIR:EburklangTX_VST3>")
    else()
        add_test(NAME start.vst3 COMMAND EburklangHostTest start "$<GENEX_EVAL:$<TARGET_PROPERTY:EburklangTX_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>")
    endif()
    add_test(NAME blend.laws COMMAND EburklangBlendTest "${CMAKE_CURRENT_SOURCE_DIR}/Tools/legacy")
    add_test(NAME loudness.meters COMMAND EburklangLoudnessTest)
    add_test(NAME panel.drawer COMMAND EburklangPanel test)
    add_test(NAME state.legacy COMMAND EburklangLegacyStateTest "${CMAKE_CURRENT_SOURCE_DIR}/Tools/legacy")
endif()

if(EBURKLANGTX_BUILD_TOOLS)
    enable_testing()
    add_executable(ProgramFeedbackTest Tools/ProgramFeedbackTest.cpp)
    add_test(NAME feedback.program COMMAND ProgramFeedbackTest)
    add_executable(EburklangFeedbackTest Tools/FeedbackTest.cpp)
    add_test(NAME feedback.solver COMMAND EburklangFeedbackTest)
    juce_add_console_app(EburklangFeedbackProbe PRODUCT_NAME "EburklangFeedbackProbe")
    target_sources(EburklangFeedbackProbe PRIVATE Tools/FeedbackProbe.cpp)
    target_compile_definitions(EburklangFeedbackProbe PRIVATE EBURKLANGTX_FEEDBACK_MODE=2 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(EburklangFeedbackProbe PRIVATE juce::juce_dsp juce::juce_recommended_config_flags)
    add_test(NAME feedback.dynamicStress COMMAND EburklangFeedbackProbe dynamicStress)
    add_test(NAME feedback.sweep COMMAND EburklangFeedbackProbe sweep)
    add_test(NAME feedback.reference COMMAND EburklangFeedbackProbe reference reference.f32)
    add_test(NAME feedback.shaped COMMAND EburklangFeedbackProbe shaped shaped.f32)
    add_test(NAME feedback.compareShaped COMMAND EburklangFeedbackProbe compare reference.f32 shaped.f32)
    set_tests_properties(feedback.compareShaped PROPERTIES DEPENDS "feedback.reference;feedback.shaped")
    add_test(NAME feedback.transformerStress COMMAND EburklangFeedbackProbe transformerStress)
    add_test(NAME feedback.stress COMMAND EburklangFeedbackProbe stress)
    juce_add_console_app(EburklangDepthTest PRODUCT_NAME "EburklangDepthTest")
    target_sources(EburklangDepthTest PRIVATE Tools/DepthTest.cpp)
    target_compile_definitions(EburklangDepthTest PRIVATE EBURKLANGTX_FEEDBACK_MODE=${feedback_index} JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(EburklangDepthTest PRIVATE juce::juce_dsp juce::juce_recommended_config_flags)
    add_test(NAME depth.engine COMMAND EburklangDepthTest)
    add_executable(EburklangFastMathTest Tools/FastMathTest.cpp)
    add_test(NAME fast.math COMMAND EburklangFastMathTest)
    # The saturation stage written a second time, from the formulas in the wiki
    if(feedback_index EQUAL 4 AND EBURKLANGTX_EARLY_RED)
        juce_add_console_app(EburklangModelTest PRODUCT_NAME "EburklangModelTest")
        target_sources(EburklangModelTest PRIVATE Tools/wiki/model.cpp)
        target_compile_definitions(EburklangModelTest PRIVATE EBURKLANGTX_FEEDBACK_MODE=${feedback_index} JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
        target_link_libraries(EburklangModelTest PRIVATE juce::juce_dsp juce::juce_recommended_config_flags)
        add_test(NAME model.independent COMMAND EburklangModelTest)
    endif()
    add_test(NAME aliasing.limits COMMAND EburklangMeasure aliasing)
    add_test(NAME feedback.subsonics COMMAND EburklangMeasure subsonics)
    add_test(NAME feedback.zones COMMAND EburklangMeasure zones)
    add_test(NAME feedback.scalar COMMAND EburklangFeedbackProbe scalar scalar.f32)
    add_test(NAME feedback.compare COMMAND EburklangFeedbackProbe compare reference.f32 scalar.f32)
    set_tests_properties(feedback.compare PROPERTIES DEPENDS "feedback.reference;feedback.scalar")
endif()
