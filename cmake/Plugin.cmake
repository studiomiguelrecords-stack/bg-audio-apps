# The VST3 plugin and the standalone app.
#
# PLUGIN_MANUFACTURER_CODE, PLUGIN_CODE and BUNDLE_ID identify the plugin inside
# every saved project. Never change them after the first release.
juce_add_plugin(BGVocalLab
    PRODUCT_NAME             "BG Vocal Lab"
    COMPANY_NAME             "BG Vocal Lab"
    DESCRIPTION              "Vocal chain"
    BUNDLE_ID                com.bgvocallab.plugin
    PLUGIN_MANUFACTURER_CODE BgVL
    PLUGIN_CODE              Bgv1
    FORMATS                  VST3 Standalone
    VST3_CATEGORIES          Fx Dynamics EQ
    IS_SYNTH                 FALSE
    NEEDS_MIDI_INPUT         FALSE
    NEEDS_MIDI_OUTPUT        FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "BG Vocal Lab processes your voice."
    COPY_PLUGIN_AFTER_BUILD  FALSE)

target_sources(BGVocalLab PRIVATE
    Source/Link/Link.cpp
    Source/Master/KeyFinder.cpp
    Source/Master/SongFile.cpp
    Source/Plugin/BeatKey.cpp
    Source/Plugin/History.cpp
    Source/Plugin/HostedPlugin.cpp
    Source/Plugin/HostTracks.cpp
    Source/Plugin/MixAll.cpp
    Source/Plugin/PluginProcessor.cpp
    Source/Plugin/Presets.cpp
    Source/Plugin/Session.cpp
    Source/Plugin/SlotParameter.cpp
    Source/Plugin/StemExport.cpp
    Source/Plugin/VocalSync.cpp
    Source/Plugin/VoiceCheck.cpp
    Source/UI/ChainStrip.cpp
    Source/UI/Controls.cpp
    Source/UI/Editor.cpp
    Source/UI/EqPanel.cpp
    Source/UI/ExportView.cpp
    Source/UI/GraphPanels.cpp
    Source/UI/ModulePanel.cpp
    Source/UI/PluginPicker.cpp
    Source/UI/PresetMenu.cpp
    Source/UI/SimpleView.cpp
    Source/UI/SyncView.cpp
    Source/UI/Theme.cpp
    Source/UI/TracksView.cpp
    Source/UI/VoiceCard.cpp)

target_compile_definitions(BGVocalLab PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_STRICT_REFCOUNTEDPOINTER=1
    $<$<CONFIG:Debug>:JUCE_LOG_ASSERTIONS=1>) # The tests turn failed assertions into failures.

target_link_libraries(BGVocalLab
    PRIVATE
        bgvl_engine
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags)

# Strict warnings for our files only; JUCE has its own policy.
get_target_property(bgvl_sources BGVocalLab SOURCES)
foreach(source IN LISTS bgvl_sources)
    if(source MATCHES "^Source/.*\\.cpp$" AND MSVC)
        set_source_files_properties(${source} PROPERTIES COMPILE_OPTIONS "/W4;/utf-8;/permissive-")
    endif()
endforeach()
