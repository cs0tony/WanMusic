# Standalone build of the music-source store: a static library of the non-test
# sources plus a Qt Test binary, so cpp/sources keeps compiling on its own. The
# main app compiles the same .cpp files (except the tst_*.cpp) straight into
# its Core target, linking zlib and Qt6 Network besides Core.
cmake_minimum_required(VERSION 3.22)
project(wan_test_sources LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Test)
find_package(ZLIB REQUIRED)

set(SOURCES_SOURCES
    SourceError.cpp
    SourceFile.cpp
    SourceArchive.cpp
    SourceManifest.cpp
    SourceGitHub.cpp
    SourceStore.cpp
    SourceInstaller.cpp
    SourceSession.cpp
    SourceSessionManager.cpp
    SourceStream.cpp
    SourceRemote.cpp
    ../MediaIdentity.cpp
)

add_library(wansources STATIC ${SOURCES_SOURCES})
target_include_directories(wansources PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(wansources PUBLIC Qt6::Core Qt6::Gui Qt6::Network ZLIB::ZLIB)

qt_add_executable(wan_test_sources tst_sources.cpp)
target_link_libraries(wan_test_sources PRIVATE wansources Qt6::Test)

# The playback-integration pure layer (quality mapping / stream descriptor /
# error mapping / stream gain) plus the DSP gain override it lands in. No host
# process: everything here runs headless.
qt_add_executable(wan_test_playbackstream tst_playbackstream.cpp ../audio/AudioDsp.cpp)
target_link_libraries(wan_test_playbackstream PRIVATE wansources Qt6::Test)
target_include_directories(wan_test_playbackstream PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../audio)

# The session test runs the real host binary. WAN_SOURCES_TEST_HOST points at
# one when there is one; otherwise the host builds from ../../plugin-host.
set(WAN_SOURCES_TEST_HOST "" CACHE FILEPATH
    "Path to a built WanMusicPluginHost for the session tests")
if(WAN_SOURCES_TEST_HOST)
    add_executable(wan_test_sources_session tst_sourcesession.cpp)
    target_link_libraries(wan_test_sources_session PRIVATE wansources Qt6::Test)
    target_compile_definitions(wan_test_sources_session PRIVATE
        WAN_SOURCES_TEST_HOST_PATH="${WAN_SOURCES_TEST_HOST}")
else()
    set(BUILD_TESTING OFF)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../plugin-host plugin-host-build)
    add_executable(wan_test_sources_session tst_sourcesession.cpp)
    target_link_libraries(wan_test_sources_session PRIVATE wansources Qt6::Test)
    add_dependencies(wan_test_sources_session WanMusicPluginHost)
    target_compile_definitions(wan_test_sources_session PRIVATE
        WAN_SOURCES_TEST_HOST_PATH="$<TARGET_FILE:WanMusicPluginHost>")
endif()
# A plain, genex-free path: the moc of this file must resolve it too.
target_compile_definitions(wan_test_sources_session PRIVATE
    WAN_SOURCES_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
add_test(NAME sources_session COMMAND wan_test_sources_session)

enable_testing()
add_test(NAME sources COMMAND wan_test_sources)
add_test(NAME playbackstream COMMAND wan_test_playbackstream)
