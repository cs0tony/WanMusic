# 独立测试直接链接元数据、数据库和本地收藏实现及 TagLib。
#   1. ID3 编码矩阵（UTF-16 / Latin1 槽装 GBK / UTF-8 / 无标签）的
#      标题/歌手/专辑/时长断言
#   2. LocalFavoritesStore addLocal/addLocalToFolder 快照字段完整性
#   3. 路径归一身份（file:// 与本地路径同键）
cmake_minimum_required(VERSION 3.22)
project(wan_test_localmeta LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Concurrent Core5Compat Gui Qml Sql Test)

get_filename_component(_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
include("${_root}/cmake/external/taglib.cmake")

qt_add_executable(wan_test_localmeta
    tst_localmetadata.cpp
    "${_root}/cpp/module/CoverHelper.cpp"
    "${_root}/cpp/DbService.cpp"
    "${_root}/api/LocalFavoritesStore.cpp"
)
target_include_directories(wan_test_localmeta PRIVATE
    "${_root}"
    "${_root}/cpp"
    "${_root}/api"
)
target_link_libraries(wan_test_localmeta PRIVATE
    Qt6::Core Qt6::Core5Compat Qt6::Concurrent Qt6::Gui Qt6::Qml Qt6::Sql Qt6::Test wanmusic::taglib)

enable_testing()
add_test(NAME localmeta COMMAND wan_test_localmeta)
