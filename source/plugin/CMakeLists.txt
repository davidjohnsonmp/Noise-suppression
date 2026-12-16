include(FetchContent)

# NS_JUCE_PATH points at an existing JUCE checkout, which saves the download.
set(NS_JUCE_PATH "" CACHE PATH "Use this JUCE checkout instead of downloading")
if(NS_JUCE_PATH)
    add_subdirectory("${NS_JUCE_PATH}" "${CMAKE_BINARY_DIR}/JUCE" EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 9.0.4
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

if(APPLE)
    set(NS_FORMATS AU VST3)
else()
    set(NS_FORMATS VST3)   # only to test on
endif()

juce_add_plugin(NoiseSuppression
    PRODUCT_NAME "Noise Suppression"
    COMPANY_NAME "Hiccup Audio"
    BUNDLE_ID com.hiccupaudio.noisesuppression
    PLUGIN_MANUFACTURER_CODE Hicc
    PLUGIN_CODE NSup
    FORMATS ${NS_FORMATS}
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL FALSE
    VST3_CATEGORIES Fx Restoration
    AU_MAIN_TYPE kAudioUnitType_Effect)

juce_add_binary_data(NsAssets
    NAMESPACE NsData
    SOURCES assets/Face-Regular.ttf assets/Face-Bold.ttf)

target_sources(NoiseSuppression PRIVATE PluginProcessor.cpp PluginEditor.cpp)

target_compile_definitions(NoiseSuppression PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_REPORT_APP_USAGE=0)

if(UNIX AND NOT APPLE)
    target_compile_definitions(NoiseSuppression PUBLIC
        JUCE_USE_XRANDR=0 JUCE_USE_XINERAMA=0 JUCE_USE_XCURSOR=0 JUCE_USE_XINPUT=0 JUCE_USE_XRENDER=0 JUCE_JACK=0 JUCE_ALSA=0)
endif()

target_link_libraries(NoiseSuppression
    PRIVATE
        ns_engine
        NsAssets
        juce::juce_audio_processors
        juce::juce_gui_basics
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# The tests link the plug-in's own objects, so what ships is what is tested.
add_executable(ns_plugin_tests ${CMAKE_SOURCE_DIR}/tests/plugin_tests.cpp)
target_include_directories(ns_plugin_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} $<TARGET_PROPERTY:NoiseSuppression,INCLUDE_DIRECTORIES>)
target_compile_definitions(ns_plugin_tests PRIVATE $<TARGET_PROPERTY:NoiseSuppression,COMPILE_DEFINITIONS>)
target_link_libraries(ns_plugin_tests PRIVATE NoiseSuppression ns_engine NsAssets)
add_test(NAME plugin COMMAND ns_plugin_tests)
