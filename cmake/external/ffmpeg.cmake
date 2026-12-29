# Modified for WanMusic.
# FFmpeg —— 音频后端的解码层（libavformat/libavcodec/libavutil/libswresample）
#
# 打包基线为 Qt 6.12.1 自带的 FFmpeg，实际动态库的编译选项与许可须按平台核对。
# 目录约定：<repo>/ffmpeg/{include,lib} 随仓库提供（运行库 dll 取 Qt 自带，构建无需联网下载）。
# 也可用 -DWANMUSIC_FFMPEG_ROOT=<prefix> 指定，或安装系统开发包让 pkg-config 找到。
#
# 对外导出 target：wanmusic::ffmpeg
if(TARGET wanmusic::ffmpeg)
    return()
endif()

set(WANMUSIC_FFMPEG_ROOT "${CMAKE_SOURCE_DIR}/ffmpeg"
    CACHE PATH "FFmpeg 根目录（包含 include 与 lib）")

set(_qm_ffmpeg_modules avcodec avformat avutil swresample)                        # find_library 用（保持不变）
set(_qm_ffmpeg_pc_modules libavcodec libavformat libavutil libswresample)         # pkg-config 用

set(_qm_ffmpeg_default_root "${CMAKE_SOURCE_DIR}/ffmpeg")
if(WANMUSIC_FFMPEG_ROOT STREQUAL "${_qm_ffmpeg_default_root}")
    set(_qm_ffmpeg_root_explicit FALSE)
else()
    set(_qm_ffmpeg_root_explicit TRUE)   # 用户显式传了 -DWANMUSIC_FFMPEG_ROOT=<prefix>
endif()

# 走「指定前缀里的 include/ + lib/」这条路的两种情况：
#   1) Windows：仓库自带的那套 dll + 导入库只在 Windows 上用（其他平台拿 .dll.a 链接必挂）；
#   2) 任何平台显式指定了 WANMUSIC_FFMPEG_ROOT：尊重用户给的 ffmpeg 前缀。
if((WIN32 OR _qm_ffmpeg_root_explicit) AND EXISTS "${WANMUSIC_FFMPEG_ROOT}/include/libavcodec/avcodec.h")
    foreach(_mod IN LISTS _qm_ffmpeg_modules)
        find_library(WANMUSIC_FFMPEG_${_mod}_LIB
            NAMES ${_mod} lib${_mod} ${_mod}.lib lib${_mod}.dll.a ${_mod}.dll.a
            PATHS "${WANMUSIC_FFMPEG_ROOT}/lib"
            NO_DEFAULT_PATH)
        if(NOT WANMUSIC_FFMPEG_${_mod}_LIB)
            message(FATAL_ERROR
                "WanMusic: 在 ${WANMUSIC_FFMPEG_ROOT}/lib 中找不到 ${_mod} 导入库。")
        endif()
        list(APPEND _qm_ffmpeg_libs "${WANMUSIC_FFMPEG_${_mod}_LIB}")
    endforeach()

    add_library(wanmusic::ffmpeg INTERFACE IMPORTED GLOBAL)
    set_target_properties(wanmusic::ffmpeg PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${WANMUSIC_FFMPEG_ROOT}/include"
        INTERFACE_LINK_LIBRARIES "${_qm_ffmpeg_libs}"
    )
    message(STATUS "[WanMusic] Using FFmpeg: ${WANMUSIC_FFMPEG_ROOT}")
    return()
endif()

# Qt 套件可能只附带 FFmpeg 动态库。使用仓库的头文件时须核对 ABI 版本。
# macOS 优先查找 Qt 自带的库。Linux 默认使用 pkg-config，便携包和
# AppImage 构建通过 WANMUSIC_FFMPEG_USE_QT 显式启用 Qt 套件查找。
option(WANMUSIC_FFMPEG_USE_QT "优先用 Qt 自带的 FFmpeg（Linux；macOS 恒为启用）" OFF)

if(NOT WIN32 AND (APPLE OR WANMUSIC_FFMPEG_USE_QT)
        AND EXISTS "${CMAKE_SOURCE_DIR}/ffmpeg/include/libavcodec/avcodec.h")
    get_filename_component(_qm_qt_prefix "${Qt6_DIR}/../../.." ABSOLUTE)   # <Qt>/6.x.y/<arch>

    # 只有 Qt 前缀里确实带 FFmpeg 动态库才走这条路；自制/精简 Qt 可能没有，
    # 那就原样落到下面的 pkg-config 分支（系统 ffmpeg / brew 的 ffmpeg）。
    if(APPLE)
        set(_qm_qt_ffmpeg_marker "${_qm_qt_prefix}/lib/libavcodec.dylib")
    else()
        set(_qm_qt_ffmpeg_marker "${_qm_qt_prefix}/lib/libavcodec.so")
    endif()

    if(EXISTS "${_qm_qt_ffmpeg_marker}")
        set(_qm_ffmpeg_libs "")
        foreach(_mod IN LISTS _qm_ffmpeg_modules)
            find_library(WANMUSIC_FFMPEG_${_mod}_LIB
                NAMES ${_mod} lib${_mod}
                PATHS "${_qm_qt_prefix}/lib"
                NO_DEFAULT_PATH)
            if(NOT WANMUSIC_FFMPEG_${_mod}_LIB)
                message(FATAL_ERROR
                    "WanMusic: 在 ${_qm_qt_prefix}/lib 里找不到 ${_mod} 动态库。\n"
                    "  官方 Qt 包自带整套 FFmpeg 动态库，这里只找到一部分，安装可能不完整。")
            endif()
            list(APPEND _qm_ffmpeg_libs "${WANMUSIC_FFMPEG_${_mod}_LIB}")
        endforeach()

        add_library(wanmusic::ffmpeg INTERFACE IMPORTED GLOBAL)
        set_target_properties(wanmusic::ffmpeg PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/ffmpeg/include"
            INTERFACE_LINK_LIBRARIES "${_qm_ffmpeg_libs}"
        )
        message(STATUS "[WanMusic] Using FFmpeg: Qt 自带（${_qm_qt_prefix}/lib）")
        unset(_qm_qt_prefix)
        unset(_qm_qt_ffmpeg_marker)
        return()
    endif()

    message(STATUS "[WanMusic] Qt 安装里没有自带 libav* 动态库，改走系统 pkg-config")
    unset(_qm_qt_prefix)
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_FFMPEG QUIET IMPORTED_TARGET ${_qm_ffmpeg_pc_modules})
    if(TARGET PkgConfig::PC_FFMPEG)
        add_library(wanmusic::ffmpeg INTERFACE IMPORTED GLOBAL)
        set_target_properties(wanmusic::ffmpeg PROPERTIES
            INTERFACE_LINK_LIBRARIES PkgConfig::PC_FFMPEG
        )
        message(STATUS "[WanMusic] Using FFmpeg via pkg-config")
        return()
    endif()
endif()

message(FATAL_ERROR
    "FFmpeg not found. The audio backend decodes with libavcodec/libavformat/libavutil/libswresample.\n"
    "  Windows: ${WANMUSIC_FFMPEG_ROOT} 应随仓库附带 include/、lib/，请确认该目录完整；\n"
    "           如需重建，运行 cmake/fetch_ffmpeg.ps1（仅维护用，正常构建无需联网）\n"
    "  Linux:   安装 libavcodec-dev libavformat-dev libavutil-dev libswresample-dev\n"
    "  macOS:   官方 Qt 包自带 libav*.dylib，通常无需额外安装；\n"
    "           若用的是自制 Qt，可 brew install ffmpeg 并让 pkg-config 能找到（.pc 在 $(brew --prefix)/lib/pkgconfig）")
