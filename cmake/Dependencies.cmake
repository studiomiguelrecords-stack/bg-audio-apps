# JUCE is pinned to an exact commit so that every build uses identical sources.
# To build without downloading, point FETCHCONTENT_SOURCE_DIR_JUCE at a local copy.
include(FetchContent)

FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        ae9ad0d7bc5f7a96d11c69b23c1560132aadb99a # 9.0.7
    GIT_SHALLOW    FALSE)

FetchContent_MakeAvailable(JUCE)
