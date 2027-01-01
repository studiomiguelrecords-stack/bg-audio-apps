# Every test group is its own CTest entry, so `ctest -j` runs them side by side.
function(bgvl_add_test_groups target)
    foreach(group IN LISTS ARGN)
        add_test(NAME ${target}.${group} COMMAND ${target} ${group})
    endforeach()
endfunction()

function(bgvl_configure_test target)
    target_link_libraries(${target} PRIVATE bgvl_engine)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /fp:precise /wd4459)
    endif()
endfunction()

add_executable(dsp_tests DspTests.cpp TuneTests.cpp ColourTests.cpp SpaceTests.cpp)
bgvl_configure_test(dsp_tests)
bgvl_add_test_groups(dsp_tests eq-shape eq-audio oversampler fet-curve fet-times fet-colour deesser cleanup output reverb tune-pitch tune-voice tune-control smooth saturator air delay doubler)

add_executable(engine_tests EngineTests.cpp)
bgvl_configure_test(engine_tests)
bgvl_add_test_groups(engine_tests bypass latency order reorder switches blocks rates stress threads meters hosted lanes cpu)
set_tests_properties(engine_tests.cpu PROPERTIES RUN_SERIAL TRUE) # Timing needs a quiet machine.

add_executable(track_tests TrackTests.cpp)
bgvl_configure_test(track_tests)
bgvl_add_test_groups(track_tests track-neutral track-controls track-blocks track-global easy-roles easy-staging easy-presets chain-names chain-settings chain-mix track-cpu)
set_tests_properties(track_tests.track-cpu PROPERTIES RUN_SERIAL TRUE)

add_executable(voice_tests VoiceTests.cpp)
bgvl_configure_test(voice_tests)
bgvl_add_test_groups(voice_tests voice-fit voice-smooth voice-analysis voice-recorder compare voice-cpu)
set_tests_properties(voice_tests.voice-cpu PROPERTIES RUN_SERIAL TRUE)

add_executable(sync_tests SyncTests.cpp)
bgvl_configure_test(sync_tests)
bgvl_add_test_groups(sync_tests sync-timing sync-render)

add_executable(master_tests MasterTests.cpp)
bgvl_configure_test(master_tests)
target_link_libraries(master_tests PRIVATE bgvl_master_engine)
bgvl_add_test_groups(master_tests loudness loudness-windows true-peak limiter tools chain path key match mastering mastering-input master-cpu)
set_tests_properties(master_tests.master-cpu PROPERTIES RUN_SERIAL TRUE)

if(TARGET BGVocalLab)
    # Links the plugin's own compiled code, so JUCE is not built a second time.
    add_executable(plugin_tests PluginTests.cpp ReaperTests.cpp LinkTests.cpp VocalSyncTests.cpp VoiceCheckTests.cpp StemExportTests.cpp)
    bgvl_configure_test(plugin_tests)
    target_link_libraries(plugin_tests PRIVATE BGVocalLab)
    target_include_directories(plugin_tests PRIVATE $<TARGET_PROPERTY:BGVocalLab,INCLUDE_DIRECTORIES>
        ${JUCE_SOURCE_DIR}/modules/juce_audio_processors_headless/format_types/VST3_SDK)
    target_compile_definitions(plugin_tests PRIVATE $<TARGET_PROPERTY:BGVocalLab,COMPILE_DEFINITIONS>
        BGVL_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        BGVL_BUILT_VST3="$<GENEX_EVAL:$<TARGET_PROPERTY:BGVocalLab_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>"
        BGVL_BUILT_MASTER_VST3="$<GENEX_EVAL:$<TARGET_PROPERTY:BGMasterLab_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>")
    add_dependencies(plugin_tests BGVocalLab_VST3 BGMasterLab_VST3) # The hosting tests load it.
    bgvl_add_test_groups(plugin_tests parameters session host tracks song-tracks reaper chains easymix presets hosting editor host-threads link master-link sync sync-tracks sync-project sync-threads sync-closing sync-window mix-all side-chain one-plugin beat undo two-sides voice-check comparing beat-key favourites old-version stems)
    set_tests_properties(plugin_tests.easymix PROPERTIES RUN_SERIAL TRUE) # Measures how long a click takes.
endif()

if(TARGET BGMasterLab)
    add_executable(master_plugin_tests MasterPluginTests.cpp)
    bgvl_configure_test(master_plugin_tests)
    target_link_libraries(master_plugin_tests PRIVATE BGMasterLab bgvl_master_engine)
    target_include_directories(master_plugin_tests PRIVATE $<TARGET_PROPERTY:BGMasterLab,INCLUDE_DIRECTORIES>)
    target_compile_definitions(master_plugin_tests PRIVATE $<TARGET_PROPERTY:BGMasterLab,COMPILE_DEFINITIONS>
        BGVL_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    bgvl_add_test_groups(master_plugin_tests m-parameters m-session m-file m-listen m-link m-styles m-editor m-host)
endif()
