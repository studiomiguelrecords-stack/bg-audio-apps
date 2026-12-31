# The mastering plugin and its standalone app.
#
# PLUGIN_MANUFACTURER_CODE, PLUGIN_CODE and BUNDLE_ID identify the plugin inside
# every saved project. Never change them after the first release.
juce_add_plugin(BGMasterLab
    PRODUCT_NAME             "BG Master Lab"
    COMPANY_NAME             "BG Vocal Lab"
    DESCRIPTION              "Mastering"
    BUNDLE_ID                com.bgvocallab.master
    PLUGIN_MANUFACTURER_CODE BgVL
    PLUGIN_CODE              Bgm1
    FORMATS                  VST3 Standalone
    VST3_CATEGORIES          Fx Mastering
    IS_SYNTH                 FALSE
    NEEDS_MIDI_INPUT         FALSE
    NEEDS_MIDI_OUTPUT        FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD  FALSE)

target_sources(BGMasterLab PRIVATE
    Source/Link/Link.cpp
    Source/Master/MasterEditor.cpp
    Source/Master/MasterPresets.cpp
    Source/Master/MasterProcessor.cpp
    Source/Master/SongFile.cpp
    Source/Plugin/SlotParameter.cpp
    Source/UI/Controls.cpp
    Source/UI/Theme.cpp)

target_compile_definitions(BGMasterLab PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_USE_WINDOWS_MEDIA_FORMAT=1
    JUCE_STRICT_REFCOUNTEDPOINTER=1
    $<$<CONFIG:Debug>:JUCE_LOG_ASSERTIONS=1>) # The tests turn failed assertions into failures.

target_link_libraries(BGMasterLab
    PRIVATE
        bgvl_master_engine
        juce::juce_audio_processors
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags)

if(MSVC)
    set_source_files_properties(
        Source/Link/Link.cpp Source/Master/MasterEditor.cpp Source/Master/MasterPresets.cpp Source/Master/MasterProcessor.cpp
        PROPERTIES COMPILE_OPTIONS "/W4;/utf-8;/permissive-")
endif()
