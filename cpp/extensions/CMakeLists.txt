# Standalone build of the extension store: a static library of the non-test
# sources plus Qt Test binaries, so cpp/extensions keeps compiling on its own.
# The main app compiles the same .cpp files (except the tst_*.cpp) straight
# into its Core target; the file helpers come from cpp/sources, as they do
# there.
cmake_minimum_required(VERSION 3.22)
project(wan_test_extensions LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Network Test)
find_package(ZLIB REQUIRED)

set(EXTENSIONS_SOURCES
    ExtensionInfo.cpp
    ExtensionStore.cpp
    ExtensionInstaller.cpp
    ExtensionMarket.cpp
    LyricPluginManager.cpp
    ../sources/SourceError.cpp
    ../sources/SourceFile.cpp
    ../sources/SourceArchive.cpp
)

add_library(wanextensions STATIC ${EXTENSIONS_SOURCES})
target_include_directories(wanextensions PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(wanextensions PUBLIC Qt6::Core Qt6::Network ZLIB::ZLIB)

qt_add_executable(wan_test_extensions tst_extensions.cpp)
target_link_libraries(wan_test_extensions PRIVATE wanextensions Qt6::Test)
target_compile_definitions(wan_test_extensions PRIVATE
    WAN_EXTENSIONS_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")

enable_testing()
add_test(NAME extensions COMMAND wan_test_extensions)
