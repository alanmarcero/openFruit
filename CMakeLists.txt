cmake_minimum_required(VERSION 3.22)

if(APPLE)
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
        set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS deployment target" FORCE)
    endif()
    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS Universal architectures" FORCE)
    endif()
endif()

project(OpenFruit VERSION 2.4.2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    add_compile_options(/utf-8)
    add_compile_definitions(_USE_MATH_DEFINES NOMINMAX)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(
            $<$<COMPILE_LANGUAGE:CXX>:/clang:-fdelayed-template-parsing>
            $<$<COMPILE_LANGUAGE:CXX>:/clang:-Wno-delayed-template-parsing-in-cxx20>)
    endif()
endif()

option(OF_BUILD_PLUGIN "Build the plugin" ON)
option(OF_BUILD_TESTS "Build the unit tests" ON)
option(OF_BUILD_TOOLS "Build developer tools" OFF)

include(FetchContent)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/OpenAMSuite.cmake)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../openClapper/build/_deps/juce-src/CMakeLists.txt")
    FetchContent_Declare(juce
        SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../openClapper/build/_deps/juce-src")
else()
    FetchContent_Declare(juce
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.9
        GIT_SHALLOW TRUE)
endif()
FetchContent_MakeAvailable(juce)

# Engine DSP: transport, sequencer, voices, mixing. Plain C++, no JUCE.
file(GLOB OF_DSP_SOURCES CONFIGURE_DEPENDS Source/Engine/Dsp/*.cpp)
add_library(openfruit_dsp STATIC ${OF_DSP_SOURCES})
target_include_directories(openfruit_dsp PUBLIC Source Source/Engine)
set_target_properties(openfruit_dsp PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(openfruit_dsp PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2> $<$<NOT:$<CONFIG:Debug>>:/clang:-O3>)
    else()
        target_compile_options(openfruit_dsp PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2> $<$<NOT:$<CONFIG:Debug>>:/Oi> $<$<NOT:$<CONFIG:Debug>>:/Ot>)
    endif()
else()
    target_compile_options(openfruit_dsp PRIVATE $<$<NOT:$<CONFIG:Debug>>:-O3>)
endif()

# Engine media: decoding, pitch analysis, tone cache, factory kits.
file(GLOB OF_MEDIA_SOURCES CONFIGURE_DEPENDS Source/Engine/Media/*.cpp)
add_library(openfruit_media INTERFACE)
target_sources(openfruit_media INTERFACE ${OF_MEDIA_SOURCES})
target_compile_definitions(openfruit_media INTERFACE
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_USE_FLAC=1
    JUCE_USE_OGGVORBIS=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)
target_link_libraries(openfruit_media INTERFACE
    openfruit_dsp
    juce::juce_audio_formats
    juce::juce_audio_basics
    juce::juce_core)

juce_add_binary_data(FruitAssets SOURCES
    assets/citrus-clock.svg
    assets/fonts/Jost-Medium.ttf
    assets/fonts/Jost-SemiBold.ttf
    assets/fonts/Jost-Bold.ttf
    assets/fonts/JetBrainsMono-Medium.ttf)
set_target_properties(FruitAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)

file(GLOB OF_PROCESSOR_SOURCES CONFIGURE_DEPENDS Source/Processor/*.cpp)
file(GLOB OF_EDITOR_SOURCES CONFIGURE_DEPENDS Source/Editor/*.cpp)
set(OF_SUITE_SOURCES
    Source/suite/UndoHistory.cpp
    Source/suite/AbCompare.cpp
    Source/suite/PresetLibrary.cpp
    Source/suite/PresetBrowser.cpp)

set(OF_APP_LIBRARIES
    openfruit_media
    FruitAssets
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_gui_basics
    juce::juce_gui_extra)

set(OF_APP_DEFINITIONS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

if(OF_BUILD_PLUGIN)
    juce_add_plugin(OpenFruit
        COMPANY_NAME "Alan Marcero"
        BUNDLE_ID "com.alanmarcero.openfruit"
        PRODUCT_NAME "openFruit"
        PLUGIN_MANUFACTURER_CODE Amrc
        PLUGIN_CODE Ofrt
        FORMATS VST3 AU LV2 Standalone
        LV2URI "https://github.com/alanmarcero/openFruit"
        VST3_CATEGORIES Instrument Drum Sampler
        AU_MAIN_TYPE kAudioUnitType_MusicDevice
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS TRUE
        COPY_PLUGIN_AFTER_BUILD FALSE
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png")

    target_sources(OpenFruit PRIVATE ${OF_PROCESSOR_SOURCES} ${OF_EDITOR_SOURCES} ${OF_SUITE_SOURCES})
    target_include_directories(OpenFruit PRIVATE Source)
    target_compile_definitions(OpenFruit PUBLIC ${OF_APP_DEFINITIONS})
    if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(OpenFruit PRIVATE $<$<NOT:$<CONFIG:Debug>>:/clang:-O3>)
    endif()
    set(OF_LTO_FLAGS juce::juce_recommended_lto_flags)
    if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set(OF_LTO_FLAGS "")
    endif()
    target_link_libraries(OpenFruit
        PRIVATE
            ${OF_APP_LIBRARIES}
        PUBLIC
            juce::juce_recommended_config_flags
            ${OF_LTO_FLAGS}
            juce::juce_recommended_warning_flags)

    openam_configure_audio_drivers(OpenFruit)
    openam_attach_low_latency_standalone(OpenFruit "${CMAKE_CURRENT_SOURCE_DIR}/Source/suite/LowLatencyStandaloneApp.cpp")
    openam_add_clap_target(OpenFruit "com.alanmarcero.openfruit" "instrument" "drum" "sampler")
    openam_sign_macos_bundles(OpenFruit)
endif()

# A plain executable with the processor and editor compiled in, for tests and tools.
function(of_add_app_executable TARGET_NAME)
    add_executable(${TARGET_NAME} ${ARGN} ${OF_PROCESSOR_SOURCES} ${OF_SUITE_SOURCES})
    target_include_directories(${TARGET_NAME} PRIVATE Source Tests)
    target_compile_definitions(${TARGET_NAME} PRIVATE ${OF_APP_DEFINITIONS}
        JucePlugin_Name="openFruit"
        JucePlugin_VersionString="${PROJECT_VERSION}"
        JucePlugin_IsSynth=1
        JucePlugin_WantsMidiInput=1
        JucePlugin_ProducesMidiOutput=0
        JucePlugin_IsMidiEffect=0)
    target_link_libraries(${TARGET_NAME} PRIVATE ${OF_APP_LIBRARIES})
endfunction()

if(OF_BUILD_TOOLS)
    of_add_app_executable(render_ui_snapshot tools/render_ui_snapshot.cpp ${OF_EDITOR_SOURCES})
endif()

if(OF_BUILD_TESTS)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../openClapper/build/_deps/catch2-src/CMakeLists.txt")
        FetchContent_Declare(Catch2
            SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../openClapper/build/_deps/catch2-src")
    else()
        FetchContent_Declare(Catch2
            GIT_REPOSITORY https://github.com/catchorg/Catch2.git
            GIT_TAG v3.9.1
            GIT_SHALLOW TRUE)
    endif()
    FetchContent_MakeAvailable(Catch2)
    enable_testing()
    include(Catch)

    file(GLOB OF_DSP_TESTS CONFIGURE_DEPENDS Tests/Dsp/*.cpp)
    add_executable(openfruit_dsp_tests ${OF_DSP_TESTS})
    target_include_directories(openfruit_dsp_tests PRIVATE Tests Source/Engine/Dsp)
    target_link_libraries(openfruit_dsp_tests PRIVATE openfruit_dsp Catch2::Catch2WithMain)
    catch_discover_tests(openfruit_dsp_tests)

    file(GLOB OF_MEDIA_TESTS CONFIGURE_DEPENDS Tests/Media/*.cpp)
    add_executable(openfruit_media_tests ${OF_MEDIA_TESTS})
    target_include_directories(openfruit_media_tests PRIVATE Tests Source/Engine/Media)
    target_link_libraries(openfruit_media_tests PRIVATE openfruit_media Catch2::Catch2WithMain)
    catch_discover_tests(openfruit_media_tests)

    # The processor tests run without the real editor (Tests/Support/NoEditor.cpp).
    file(GLOB OF_PROCESSOR_TESTS CONFIGURE_DEPENDS Tests/Processor/*.cpp)
    of_add_app_executable(openfruit_processor_tests ${OF_PROCESSOR_TESTS} Tests/Support/NoEditor.cpp)
    target_link_libraries(openfruit_processor_tests PRIVATE Catch2::Catch2WithMain)
    catch_discover_tests(openfruit_processor_tests)

    file(GLOB OF_EDITOR_TESTS CONFIGURE_DEPENDS Tests/Editor/*.cpp)
    of_add_app_executable(openfruit_editor_tests ${OF_EDITOR_TESTS} ${OF_EDITOR_SOURCES})
    target_link_libraries(openfruit_editor_tests PRIVATE Catch2::Catch2WithMain)
    catch_discover_tests(openfruit_editor_tests)
endif()
