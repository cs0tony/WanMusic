# Standalone build of the UI-side source integration: a static library of the
# catalog/conversion sources plus a Qt Test binary, so api/ keeps compiling on
# its own (same pattern as cpp/sources/CMakeLists.txt). The main app compiles
# the same .cpp files straight into its QML module target; IpcClient is linked
# here because SourceCatalog's default transport sends through it.
cmake_minimum_required(VERSION 3.22)
project(wan_test_uiapi LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Network Qml Test)

set(UIAPI_SOURCES
    ExtensionCatalog.cpp
    LocalFavoritesStore.cpp
    NavHistory.cpp
    MygoConvert.cpp
    ../cpp/sources/SourceRemote.cpp
    OnlineListModel.cpp
    RemotePlaybackBinding.cpp
    SourceCatalog.cpp
    ../cpp/ipc/IpcClient.cpp
    ../cpp/ipc/IpcProtocol.cpp
    ../cpp/ipc/SpectrumShm.cpp
    ../cpp/ipc/IpcServer.cpp
)

add_library(wanuiapi STATIC ${UIAPI_SOURCES})
target_include_directories(wanuiapi PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../cpp)
target_link_libraries(wanuiapi PUBLIC Qt6::Core Qt6::Network Qt6::Qml)

qt_add_executable(wan_test_uiapi tst_uiapi.cpp)
target_link_libraries(wan_test_uiapi PRIVATE wanuiapi Qt6::Test)

# 音源 IPC 全链冒烟：进程外驱动真守护进程（--daemon + WANMUSIC_IPC_NAME 隔离），
# 逐步验收 api.source* 契约并把请求/应答/事件原文写入 JSONL 证据日志。
qt_add_executable(wan_smoke_sources wan_smoke_sources.cpp)
target_link_libraries(wan_smoke_sources PRIVATE wanuiapi Qt6::Test)

enable_testing()
add_test(NAME uiapi COMMAND wan_test_uiapi)
