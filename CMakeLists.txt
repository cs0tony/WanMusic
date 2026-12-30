# Modified for WanMusic.
cmake_minimum_required(VERSION 3.22)

project(WanMusic VERSION 0.1.0 LANGUAGES C CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOMOC_PATH_PREFIX ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 构建开关
option(WANMUSIC_ENABLE_UI_TESTS "在桌面程序中启用验收驱动和进程自检，仅供独立测试构建" OFF)
option(WANMUSIC_ENABLE_LTO "Release 构建启用 LTO/IPO" ON)
option(WANMUSIC_QML_LINT "构建时对 QML 执行 qmllint" ON)
option(WANMUSIC_STRIP_SYMBOLS "Release 剥离可执行文件符号表" ON)
option(WANMUSIC_SLIM_RUNTIME "部署时精简 Qt 运行时" ON)

# 统一输出目录：可执行文件与动态库放 bin/，静态库放 lib/
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# 最低 Qt 6.11（音频输出使用 QAudioSink::start(Callback) 实时回调，6.11+ 公开 API）；
# 桌面打包使用 Qt 6.12.1。Core5Compat 提供 GB18030 解码器，
# 用于从 ID3 Latin1 字段读取以 GBK 编码的元数据。
find_package(Qt6 6.11 REQUIRED COMPONENTS Core Core5Compat Gui Qml Quick QuickWidgets Network Multimedia Concurrent Sql ShaderTools Widgets)

if(COMMAND qt_policy)
    qt_policy(SET QTP0001 OLD)
endif()

# 第三方依赖（QWindowKit、TagLib、zlib）与部署辅助函数
add_subdirectory(cmake)
find_package(OpenSSL 1.1.1 REQUIRED COMPONENTS Crypto)

# 歌词 PV 的 C++ 计算内核（独立 QML 模块 LyricPvCore，可被其它 PV 效果复用）
add_subdirectory(cpp/lyricpvcore)

set(CMAKE_BUILD_RPATH_USE_ORIGIN TRUE)

# Windows 资源文件由模板生成，版本号单一来源是 project(VERSION)；
# 无条件生成（macOS/Linux 也产出，便于本地核对），仅 Windows 把它编进目标
configure_file(icon.rc.in "${CMAKE_CURRENT_BINARY_DIR}/icon.rc" @ONLY)

qt_add_executable(${PROJECT_NAME}
    main.cpp
    # Widgets 主窗口及 QQuickWidget 歌词页宿主
    widgets/shell/ShellWindow.h
    widgets/shell/ShellWindow.cpp
    widgets/shell/ShellShortcuts.cpp
    widgets/AppShortcuts.h
    widgets/shell/SearchNavigation.cpp
    widgets/shell/SearchSuggestions.h
    widgets/shell/SearchSuggestions.cpp
    widgets/shell/ScrollEdges.h
    widgets/shell/ScrollEdges.cpp
    widgets/shell/TitleBarWidget.h
    widgets/shell/TitleBarWidget.cpp
    widgets/shell/LyricPageHost.h
    widgets/shell/LyricPageHost.cpp
    # 歌词覆盖层、播放条和歌词设置
    widgets/shell/LyricOverlayWidget.h
    widgets/shell/LyricOverlayWidget.cpp
    widgets/shell/LyricDialogs.h
    widgets/shell/LyricDialogs.cpp
    # 播放条
    widgets/shell/PlayBarWidget.h
    widgets/shell/PlayBarWidget.cpp
    # 非激活式播放器选项弹层
    widgets/shell/PlayerOptionsPopup.h
    widgets/shell/PlayerOptionsPopup.cpp
    # 播放队列通过 UiClient 调用 queue.* 接口
    widgets/shell/PlayQueuePanel.h
    widgets/shell/PlayQueuePanel.cpp
    # 主题与通用控件
    widgets/controls/QWTheme.h
    widgets/controls/QWIcon.h
    widgets/controls/QWIcon.cpp
    widgets/controls/QWTheme.cpp
    widgets/controls/QWWidgets.h
    widgets/controls/QWWidgets.cpp
    widgets/controls/QWPage.h
    widgets/controls/QWLists.h
    widgets/controls/QWLists.cpp
    # 滚动条浮于内容上方，显隐不改变视口宽度
    widgets/controls/QWOverlayScrollBar.h
    widgets/controls/QWOverlayScrollBar.cpp
    widgets/controls/QWEmptyState.h
    widgets/controls/QWEmptyState.cpp
    widgets/controls/QWSliders.h
    widgets/controls/QWSliders.cpp
    # 弹层、菜单与列表项
    widgets/controls/QWPopup.h
    widgets/controls/QWPopup.cpp
    widgets/controls/QWMenu.h
    widgets/controls/QWMenu.cpp
    widgets/controls/QWListItem.h
    widgets/controls/QWListItem.cpp
    widgets/controls/QWSpinBox.h
    widgets/controls/QWSpinBox.cpp
    widgets/controls/QWElidedLabel.h
    widgets/controls/QWElidedLabel.cpp
    widgets/controls/QWToolTip.h
    widgets/controls/QWToolTip.cpp
    widgets/controls/QWDialogs.h
    widgets/controls/QWDialogs.cpp
    widgets/controls/QWQrCode.h
    widgets/controls/QWQrCode.cpp
    # 加载动画与圆角封面
    widgets/controls/QWLoadingOverlay.h
    widgets/controls/QWLoadingOverlay.cpp
    widgets/controls/CoverLoader.h
    widgets/controls/CoverLoader.cpp
    widgets/controls/QWCoverBox.h
    widgets/controls/QWCoverBox.cpp
    # 在线音源、账户、歌单与搜索
    widgets/pages/PageKit.h
    widgets/pages/PageKit.cpp
    widgets/pages/DailyFeatureCard.cpp
    widgets/pages/StorageList.h
    widgets/pages/StorageList.cpp
    widgets/pages/WebDavPage.cpp
    widgets/pages/SourceDownloads.cpp
    widgets/pages/DownloadsPage.cpp
    widgets/pages/SongListView.h
    widgets/pages/SongListView.cpp
    widgets/pages/CachedPage.h
    widgets/pages/CachedPage.cpp
    widgets/pages/Browse.h
    widgets/pages/Browse.cpp
    widgets/pages/BrowsePage.h
    widgets/pages/BrowsePage.cpp
    widgets/pages/RadioCard.h
    widgets/pages/RadioCard.cpp
    widgets/pages/RadioSession.h
    widgets/pages/RadioSession.cpp
    widgets/pages/SourceHomePage.h
    widgets/pages/SourceHomePage.cpp
    widgets/pages/PlaylistDetailPage.h
    widgets/pages/PlaylistDetailPage.cpp
    widgets/pages/LikedPage.h
    widgets/pages/LikedPage.cpp
    widgets/pages/AccountPage.h
    widgets/pages/AccountPage.cpp
    widgets/pages/SearchPage.h
    widgets/pages/SearchPage.cpp
    widgets/pages/MusicInfoDialog.h
    widgets/pages/MusicInfoDialog.cpp
    widgets/pages/CloudPlaylists.h
    widgets/pages/CloudPlaylists.cpp
    # 本地音乐库与收藏
    widgets/local/LocalLibraryModel.h
    widgets/local/LocalLibraryModel.cpp
    widgets/local/TrackViews.h
    widgets/local/TrackViews.cpp
    widgets/local/LocalLibraryPages.h
    widgets/local/LocalLibraryPages.cpp
    widgets/local/LocalSearchPage.cpp
    widgets/local/LocalDialogs.h
    widgets/local/LocalDialogs.cpp
    widgets/local/FavoritePickerDialog.h
    widgets/local/FavoritePickerDialog.cpp
    widgets/local/FavoritesPage.h
    widgets/local/FavoritesPage.cpp
    # 设置、快捷键与插件中心
    widgets/pages/settings/SettingsUi.h
    widgets/pages/settings/SettingsUi.cpp
    widgets/pages/settings/SettingsPage.h
    widgets/pages/settings/SettingsPage.cpp
    widgets/pages/settings/ShortcutPage.h
    widgets/pages/settings/ShortcutPage.cpp
    widgets/pages/settings/PluginCard.h
    widgets/pages/settings/PluginCard.cpp
    widgets/pages/settings/LyricPluginsPane.h
    widgets/pages/settings/LyricPluginsPane.cpp
    widgets/pages/settings/PluginCenterPage.h
    widgets/pages/settings/PluginCenterPage.cpp
    # 登录窗口，macOS 使用下方的 WKWebView 实现
    widgets/shell/login/SourceLoginPrompt.h
    widgets/shell/login/SourceLoginPrompt.cpp
    widgets/shell/login/WebLoginDialog.h
    widgets/shell/login/WebLoginDialog.cpp
    widgets/shell/login/WebLoginView.h
    $<$<NOT:$<PLATFORM_ID:Darwin>>:widgets/shell/login/WebLoginViewStub.cpp>
    $<$<PLATFORM_ID:Windows>:${CMAKE_CURRENT_BINARY_DIR}/icon.rc>
)

# 独立于第三方库及插件宿主的 BUILD_TESTING，发布构建不链接驱动。
if(WANMUSIC_ENABLE_UI_TESTS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE WANMUSIC_ENABLE_UI_TESTS=1)
    target_sources(${PROJECT_NAME} PRIVATE
        widgets/shell/ShellDriver.h
        widgets/shell/ShellDriver.cpp
        tests/ui/shell/BlurChecks.cpp
        tests/ui/shell/ChromeChecks.cpp
        tests/ui/shell/ComboChecks.cpp
        tests/ui/shell/ContrastChecks.cpp
        tests/ui/shell/DriverRegistry.cpp
        tests/ui/shell/FavoriteChecks.cpp
        tests/ui/shell/FloatingWindowChecks.cpp
        tests/ui/shell/LocalPlaybackChecks.cpp
        tests/ui/shell/NavigationChecks.cpp
        tests/ui/shell/PlayQueueChecks.cpp
        tests/ui/shell/PlayerOptionsChecks.cpp
        tests/ui/shell/PopupChecks.cpp
        tests/ui/shell/ScrollChecks.cpp
        tests/ui/shell/SettingsChecks.cpp
        tests/ui/shell/SidebarChecks.cpp
        tests/ui/shell/SliderChecks.cpp
        tests/ui/shell/SongRowChecks.cpp
        tests/ui/shell/StageChecks.cpp
        widgets/shell/ElidedLabelDriver.cpp
        widgets/shell/SourceSettingsDriver.cpp
        widgets/shell/PluginCenterDriver.cpp
        widgets/shell/LyricPluginsDriver.cpp
        widgets/shell/login/SourceLoginDriver.cpp
        api/SelfCheck.cpp
        api/SelfCheck.h
    )
endif()

# 应用内关于页版本号单一来源：由 CMake 注入，避免手写版本号漂移
target_compile_definitions(${PROJECT_NAME} PRIVATE WANMUSIC_VERSION="${PROJECT_VERSION}")

target_include_directories(${PROJECT_NAME} PRIVATE
    # 生成的 icon.rc 在二进制目录，其 ICON 行仍按相对路径引用源目录的 resources/icon.ico，
    # 把源目录加进搜索路径让 RC 编译器（rc.exe / windres）能找到
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/platform
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/desktopwidgets
    ${CMAKE_CURRENT_SOURCE_DIR}/widgets
    ${CMAKE_CURRENT_SOURCE_DIR}/widgets/controls
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/playback
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/webdav
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/module
    ${CMAKE_CURRENT_SOURCE_DIR}/api
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/taglib/taglib
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/taglib/taglib/toolkit
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/taglib/taglib/mpeg
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/taglib/taglib/mpeg/id3v2
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/taglib/taglib/mpeg/id3v2/frames
)

# 预编译 Qt 主头文件，降低全量编译时间
target_precompile_headers(${PROJECT_NAME} PRIVATE
    <QtCore/QtCore>
    <QtGui/QtGui>
    <QtQml/QtQml>
    <QtQuick/QtQuick>
    <QtNetwork/QtNetwork>
    <QtMultimedia/QtMultimedia>
)

# 函数/数据分节 + 链接期垃圾回收（剥离未引用代码）
if(NOT MSVC AND NOT APPLE AND NOT CMAKE_BUILD_TYPE MATCHES "^[Dd]ebug$")
    target_compile_options(${PROJECT_NAME} PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(${PROJECT_NAME} PRIVATE -Wl,--gc-sections)
endif()

# 剥离符号表（MinGW Release 默认带完整 COFF 符号表，约占 exe 37%）
if(WANMUSIC_STRIP_SYMBOLS AND NOT MSVC AND NOT APPLE)
    target_link_options(${PROJECT_NAME} PRIVATE
        "$<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-Wl,-s>")
endif()

# LTO：合并本工程各翻译单元（Qt 动态库不参与）
if(WANMUSIC_ENABLE_LTO AND NOT CMAKE_BUILD_TYPE MATCHES "^[Dd]ebug$")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT WANMUSIC_IPO_SUPPORTED OUTPUT WANMUSIC_IPO_ERROR LANGUAGES CXX)
    if(WANMUSIC_IPO_SUPPORTED)
        set_property(TARGET ${PROJECT_NAME} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        set_property(TARGET ${PROJECT_NAME} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
        message(STATUS "WanMusic: LTO 已启用")
    else()
        message(WARNING "WanMusic: 当前工具链不支持 LTO，已跳过（${WANMUSIC_IPO_ERROR}）")
    endif()
endif()

# 按平台设置应用类型：Windows 用 GUI 子系统，macOS 生成 .app bundle
if(WIN32)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        WIN32_EXECUTABLE TRUE
    )
elseif(APPLE)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "WanMusic"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.wanmusicproject.wanmusic"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/Info.plist.in"
    )
    # icon.icns 已入库（modern 全出血样式，macOS 26+ 系统自动裁 squircle；
    # 生成方式见 packaging/make-icons.py）。注意：CMake 的 Ninja/Makefile
    # 生成器不拷贝 RESOURCE 目标属性，要用源文件级 MACOSX_PACKAGE_LOCATION。
    set(WANMUSIC_BUNDLE_ICNS "${CMAKE_CURRENT_SOURCE_DIR}/resources/app/icon.icns")
    if(EXISTS "${WANMUSIC_BUNDLE_ICNS}")
        set_target_properties(${PROJECT_NAME} PROPERTIES
            MACOSX_BUNDLE_ICON_FILE "icon.icns"
        )
        set_source_files_properties("${WANMUSIC_BUNDLE_ICNS}" PROPERTIES
            MACOSX_PACKAGE_LOCATION Resources
        )
        target_sources(${PROJECT_NAME} PRIVATE "${WANMUSIC_BUNDLE_ICNS}")
    else()
        message(WARNING "WanMusic: 缺少 resources/app/icon.icns，bundle 将没有图标；"
            "在 macOS 上运行 python3 packaging/make-icons.py icns 生成")
    endif()
endif()

set_source_files_properties(
    components/Theme.qml
    components/Options.qml
    components/Fonts.qml
    lyricsui/DefaultLyricConfig.qml
    lyricsui/Lyrics3DConfig.qml
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

# QML 按目录递归收集：新增文件不必再改本文件
file(GLOB_RECURSE QML_COMPONENTS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS "components/*.qml")
file(GLOB_RECURSE LYRICS_UI_QML RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS "lyricsui/*.qml")


# 系统媒体集成（SMTC / MPRIS2 / Now Playing）：一个模块，按平台选后端
set(WAN_MUSIC_MEDIA_SOURCES
    cpp/platform/media/MediaSession.h
    cpp/platform/media/MediaSession.cpp
    cpp/platform/media/MediaSessionBackend.h
)
if(WIN32)
    list(APPEND WAN_MUSIC_MEDIA_SOURCES
        cpp/platform/media/WindowsSmtcManager.h
        cpp/platform/media/WindowsSmtcManager.cpp
        cpp/platform/media/SmtcMediaSessionBackend.h
        cpp/platform/media/SmtcMediaSessionBackend.cpp)
elseif(UNIX AND NOT APPLE)
    # MPRIS2 依赖 QtDBus；没有该模块时退化为“无系统媒体控制”
    find_package(Qt6 QUIET COMPONENTS DBus)
    if(TARGET Qt6::DBus)
        list(APPEND WAN_MUSIC_MEDIA_SOURCES
            cpp/platform/media/MprisMediaSessionBackend.h
            cpp/platform/media/MprisMediaSessionBackend.cpp)
    endif()
endif()

# 系统全局快捷键（RegisterHotKey / Carbon / X11 GrabKey）：一个模块，按平台选后端
set(WAN_MUSIC_HOTKEY_SOURCES
    cpp/platform/hotkeys/GlobalShortcutManager.h
    cpp/platform/hotkeys/GlobalShortcutManager.cpp
    cpp/platform/hotkeys/GlobalShortcutBackend.h
    cpp/platform/hotkeys/NullHotkeyBackend.h
)
if(WIN32)
    list(APPEND WAN_MUSIC_HOTKEY_SOURCES
        cpp/platform/hotkeys/WindowsHotkeyBackend.h
        cpp/platform/hotkeys/WindowsHotkeyBackend.cpp)
elseif(APPLE)
    # Carbon 后端是 Objective-C++，只把头文件列进主目标（供 IDE），实现随 wanmusic_hotkey_mac 库编译
    list(APPEND WAN_MUSIC_HOTKEY_SOURCES
        cpp/platform/hotkeys/MacHotkeyBackend.h)
elseif(UNIX AND NOT APPLE)
    # X11 GrabKey 需要 X11 开发头文件；Wayland / 无 X11 时退化为不支持（媒体键仍走 MPRIS）
    find_package(X11 QUIET)
    if(X11_FOUND)
        list(APPEND WAN_MUSIC_HOTKEY_SOURCES
            cpp/platform/hotkeys/X11HotkeyBackend.h
            cpp/platform/hotkeys/X11HotkeyBackend.cpp)
    endif()
endif()

set(WAN_MUSIC_QML_MODULE_OPTIONS)
option(WANMUSIC_QML_CACHE "Compile QML to the application cache" ON)
if(NOT WANMUSIC_QML_CACHE)
    list(APPEND WAN_MUSIC_QML_MODULE_OPTIONS NO_CACHEGEN)
endif()
if(NOT WANMUSIC_QML_LINT)
    list(APPEND WAN_MUSIC_QML_MODULE_OPTIONS NO_LINT)
endif()
qt6_add_qml_module(${PROJECT_NAME} # 默认导入项目的
    URI WanMusic
    VERSION 1.0
    ${WAN_MUSIC_QML_MODULE_OPTIONS}
    QML_FILES
        api/qrcode.js
        # Widgets 壳的歌词包装页（装载 layout/MainLyric.qml，注入契约直连 C++ 单例）
        widgets/shell/LyricShellPage.qml
        layout/MainLyric.qml
        ${LYRICS_UI_QML}
        ${QML_COMPONENTS}

    RESOURCES
        resources/window-bar/close.svg resources/window-bar/closed.svg
        resources/window-bar/airplay.svg resources/window-bar/airplayd.svg
        resources/window-bar/maximize.svg resources/window-bar/maximized.svg
        resources/window-bar/minimize.svg resources/window-bar/minimized.svg
        resources/window-bar/restore.svg resources/window-bar/restored.svg
        resources/window-bar/return.svg resources/window-bar/returnd.svg
        resources/window-bar/setting.svg resources/window-bar/settingd.svg
        resources/icon.ico
        resources/icon.png
        resources/app/icon-macos-canvas-modern.png
        resources/app/icon-macos-canvas-legacy.png
        resources/tray-icon.png
        resources/tray-icon@2x.png
        resources/pic/back1.jpg
        resources/pic/back2.jpg
        resources/pic/back3.jpg
        resources/pic/cloudRainbow.png
        resources/app/header.png
        resources/app/rainbowMusicIcon.jpg
        resources/fonts/lucide.ttf
        resources/fonts/Figtree.otf
        resources/app/cd.png
        resources/app/cdpoint.png
        resources/app/icons/qticon.png
        resources/app/icons/qwk.png
    SOURCES
        shaders/MeshGradientItem.cpp
        shaders/MeshGradientItem.h
        shaders/LyricsStage.cpp
        shaders/LyricsStage.h
        cpp/AppModels.h
        cpp/MediaTypes.h
        cpp/MediaIdentity.cpp
        cpp/MediaIdentity.h
        cpp/DbService.cpp
        cpp/DbService.h
        cpp/module/CoverHelper.cpp
        cpp/module/CoverHelper.h
        cpp/module/LocalTrackReader.cpp
        cpp/module/LocalTrackReader.h
        cpp/module/ColorExtractor.cpp
        cpp/module/ColorExtractor.h
        cpp/module/GetWave.cpp
        cpp/module/GetWave.h
        cpp/module/StreamCacheManager.cpp
        cpp/module/StreamCacheManager.h
        cpp/FolderModel.cpp
        cpp/FolderModel.h
        cpp/DownloadManager.cpp
        cpp/DownloadManager.h
        cpp/SourceDownloadJob.cpp
        cpp/SourceDownloadJob.h
        cpp/DownloadedMusicModel.cpp
        cpp/DownloadedMusicModel.h
        cpp/DownloadFiles.cpp
        cpp/DownloadFiles.h
        cpp/Favorites.cpp
        cpp/Favorites.h
        widgets/AppSettings.cpp
        widgets/AppSettings.h
        widgets/Config.cpp
        widgets/Config.h
        widgets/AppFont.cpp
        widgets/AppFont.h
        widgets/Style.cpp
        widgets/Style.h
        cpp/LocalLyricsReader.cpp
        cpp/LocalLyricsReader.h
        cpp/module/SpringAnimator.cpp
        cpp/module/SpringAnimator.h
        cpp/module/CustomFlow.cpp
        cpp/module/CustomFlow.h
        cpp/QueueModel.cpp
        cpp/QueueModel.h
        cpp/playback/Playback.cpp
        cpp/playback/Playback.h
        cpp/playback/PlaybackCursor.h
        cpp/playback/PlaybackHistory.cpp
        cpp/playback/PlaybackHistory.h
        cpp/LocalMusicScanner.cpp
        cpp/LocalMusicScanner.h
        cpp/webdav/WebDavCache.cpp
        cpp/webdav/WebDavCache.h
        cpp/webdav/WebDavClient.cpp
        cpp/webdav/WebDavClient.h
        cpp/webdav/WebDavModel.cpp
        cpp/webdav/WebDavModel.h
        cpp/webdav/WebDavStore.cpp
        cpp/webdav/WebDavStore.h
        cpp/SearchResultModel.cpp
        cpp/SearchResultModel.h
        cpp/LogManager.cpp
        cpp/LogManager.h
        cpp/daemon/ProcessMode.h
        cpp/daemon/DaemonHost.cpp
        cpp/daemon/DaemonHost.h
        cpp/daemon/PlaybackRpcHandler.cpp
        cpp/daemon/PlaybackRpcHandler.h
        cpp/daemon/ApiRpcHandler.cpp
        cpp/daemon/ApiRpcHandler.h
        cpp/sources/SourceError.cpp
        cpp/sources/SourceError.h
        cpp/sources/SourceFile.cpp
        cpp/sources/SourceFile.h
        cpp/sources/SourceArchive.cpp
        cpp/sources/SourceArchive.h
        cpp/sources/SourceManifest.cpp
        cpp/sources/SourceManifest.h
        cpp/sources/SourceGitHub.cpp
        cpp/sources/SourceGitHub.h
        cpp/sources/SourceStore.cpp
        cpp/sources/SourceStore.h
        cpp/sources/SourceInstaller.cpp
        cpp/sources/SourceInstaller.h
        cpp/sources/SourceSession.cpp
        cpp/sources/SourceSession.h
        cpp/sources/SourceSessionManager.cpp
        cpp/sources/SourceSessionManager.h
        cpp/sources/SourceStream.cpp
        cpp/sources/SourceStream.h
        cpp/sources/SourceRemote.cpp
        cpp/sources/SourceRemote.h
        cpp/extensions/ExtensionInfo.cpp
        cpp/extensions/ExtensionInfo.h
        cpp/extensions/ExtensionStore.cpp
        cpp/extensions/ExtensionStore.h
        cpp/extensions/ExtensionInstaller.cpp
        cpp/extensions/ExtensionInstaller.h
        cpp/extensions/ExtensionMarket.cpp
        cpp/extensions/ExtensionMarket.h
        cpp/extensions/LyricPluginManager.cpp
        cpp/extensions/LyricPluginManager.h
        cpp/desktopwidgets/DesktopWidgetTheme.cpp
        cpp/desktopwidgets/DesktopWidgetTheme.h
        cpp/desktopwidgets/DesktopLyricsWindow.cpp
        cpp/desktopwidgets/DesktopLyricsWindow.h
        cpp/desktopwidgets/DesktopMiniPlayerWindow.cpp
        cpp/desktopwidgets/DesktopMiniPlayerWindow.h
        cpp/desktopwidgets/DesktopWidgetsController.cpp
        cpp/desktopwidgets/DesktopWidgetsController.h
        cpp/ipc/IpcProtocol.cpp
        cpp/ipc/IpcProtocol.h
        cpp/ipc/IpcServer.cpp
        cpp/ipc/IpcServer.h
        cpp/ipc/IpcClient.cpp
        cpp/ipc/IpcClient.h
        cpp/ipc/SpectrumShm.cpp
        cpp/ipc/SpectrumShm.h
        cpp/proxy/AudioEngineRemote.cpp
        cpp/proxy/AudioEngineRemote.h
        cpp/proxy/PlaybackRemote.cpp
        cpp/proxy/PlaybackRemote.h
        cpp/proxy/QueueModelRemote.cpp
        cpp/proxy/QueueModelRemote.h
        cpp/proxy/DownloadManagerRemote.cpp
        cpp/proxy/DownloadManagerRemote.h
        widgets/App.cpp
        widgets/App.h
        ${WAN_MUSIC_MEDIA_SOURCES}
        ${WAN_MUSIC_HOTKEY_SOURCES}
        widgets/SystemTrayManager.cpp
        widgets/SystemTrayManager.h
        cpp/platform/WindowsAppIdentity.cpp
        cpp/platform/WindowsAppIdentity.h
        cpp/platform/WindowsForeground.cpp
        cpp/platform/WindowsForeground.h
        cpp/platform/RecordingKeyCapture.cpp
        cpp/platform/RecordingKeyCapture.h
        cpp/audio/AudioEngine.cpp
        cpp/audio/AudioEngine.h
        cpp/audio/AudioDsp.cpp
        cpp/audio/AudioDsp.h
        cpp/audio/AudioRing.h
        cpp/audio/AudioSpectrumSink.h
        cpp/audio/FfmpegDecoder.cpp
        cpp/audio/FfmpegDecoder.h
        cpp/audio/PitchShifter.cpp
        cpp/audio/PitchShifter.h
        cpp/audio/TimeStretch.cpp
        cpp/audio/TimeStretch.h
        api/ApiActions.h
        api/ApiCommon.h
        api/ApiResultRouter.cpp
        api/ApiResultRouter.h
        api/ExtensionCatalog.cpp
        api/ExtensionCatalog.h
        api/LocalFavoritesStore.cpp
        api/LocalFavoritesStore.h
        api/LocalMedia.cpp
        api/LocalMedia.h
        api/LyricTimeline.h
        api/NavHistory.cpp
        api/NavHistory.h
        api/MusicApiService.cpp
        api/MusicApiService.h
        api/MygoConvert.cpp
        api/MygoConvert.h
        api/OnlineListModel.cpp
        api/OnlineListModel.h
        api/PlaybackCoordinator.cpp
        api/PlaybackCoordinator.h
        api/RemotePlaybackBinding.cpp
        api/RemotePlaybackBinding.h
        api/SourceCatalog.cpp
        api/SourceCatalog.h
)

qt6_add_shaders(${PROJECT_NAME} "effectshaders"
    PREFIX
        "/shaders"
    BATCHABLE
    FILES
        shaders/lyricfade.frag
        shaders/cardblur.frag
        shaders/cardblur_hq.frag
        shaders/bg_cubes.frag
        shaders/bg_stars.frag
        shaders/bg_stage.frag
        shaders/bg_void.frag
        shaders/lyricplane.frag
        shaders/lyricFill.frag
)

qt6_add_shaders(${PROJECT_NAME} "bgshaders"
    PREFIX
        "/"
    BATCHABLE
    FILES
        shaders/background.vert
        shaders/fluid.frag
        shaders/classic.frag
        shaders/stage.vert
        shaders/stage.frag
)

target_link_libraries(${PROJECT_NAME}
    PRIVATE
        Qt6::Core
        Qt6::Core5Compat
        Qt6::Sql
        Qt6::Gui
        Qt6::Widgets
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickWidgets
        Qt6::Network
        Qt6::Multimedia
        Qt6::Concurrent
        wanmusic::taglib
        wanmusic::zlib
        wanmusic::ffmpeg
        LyricPvCore
        LyricPvCoreplugin
        # 无边框窗口与自绘标题栏
        QWindowKit::Widgets
)

    # 系统媒体集成：按平台编译后端

if(WIN32)
    target_compile_definitions(${PROJECT_NAME} PRIVATE WANMUSIC_HAS_SMTC)
elseif(APPLE)
    # Now Playing 后端是 Objective-C++（OBJCXX 已在文件顶部启用），单独成库，避免影响主目标的 PCH
    add_library(wanmusic_media_mac STATIC
        cpp/platform/media/MacMediaSessionBackend.h
        cpp/platform/media/MacMediaSessionBackend.mm
        cpp/platform/mac/MacPlaybackActivity.h
        cpp/platform/mac/MacPlaybackActivity.mm)
    target_include_directories(wanmusic_media_mac PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/cpp/platform/media)
    target_compile_options(wanmusic_media_mac PRIVATE "-fobjc-arc")
    target_link_libraries(wanmusic_media_mac PUBLIC Qt6::Core
        "-framework MediaPlayer" "-framework AppKit")
    target_link_libraries(${PROJECT_NAME} PRIVATE wanmusic_media_mac)

    # macOS 应用生命周期（Dock 图标重开 / Cmd+Q 优雅退出）：同样是 Objective-C++，单独成库
    add_library(wanmusic_app_mac STATIC
        cpp/platform/mac/MacAppLifecycle.h
        cpp/platform/mac/MacAppLifecycle.mm)
    target_compile_options(wanmusic_app_mac PRIVATE "-fobjc-arc")
    target_link_libraries(wanmusic_app_mac PRIVATE Qt6::Gui PUBLIC "-framework AppKit")
    target_link_libraries(${PROJECT_NAME} PRIVATE wanmusic_app_mac)

    # macOS 托盘原生菜单（左键行为可配置后菜单只在弹出瞬间临时挂载）：同上单独成库
    add_library(wanmusic_tray_mac STATIC
        cpp/platform/mac/MacTrayMenu.h
        cpp/platform/mac/MacTrayMenu.mm)
    target_compile_options(wanmusic_tray_mac PRIVATE "-fobjc-arc")
    target_link_libraries(wanmusic_tray_mac PUBLIC Qt6::Widgets "-framework AppKit")
    target_link_libraries(${PROJECT_NAME} PRIVATE wanmusic_tray_mac)

    # WKWebView 使用临时会话，Objective-C++ 独立编译以隔离预编译头。
    add_library(wanmusic_login_mac STATIC
        widgets/shell/login/WebLoginView.h
        widgets/shell/login/WebLoginViewMac.mm)
    target_compile_options(wanmusic_login_mac PRIVATE "-fobjc-arc")
    target_include_directories(wanmusic_login_mac PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/widgets/controls)
    target_link_libraries(wanmusic_login_mac PUBLIC Qt6::Widgets Qt6::Gui
        "-framework WebKit" "-framework AppKit")
    target_link_libraries(${PROJECT_NAME} PRIVATE wanmusic_login_mac)

    # 侧栏材质与原生按钮布局始终可用，几何探针只供回归测试。
    add_library(wanmusic_shell_probe_mac STATIC
        widgets/shell/ShellChromeProbe.h
        widgets/shell/ShellChromeProbe.mm)
    if(WANMUSIC_ENABLE_UI_TESTS)
        target_compile_definitions(wanmusic_shell_probe_mac PRIVATE WANMUSIC_ENABLE_UI_TESTS=1)
    endif()
    target_compile_options(wanmusic_shell_probe_mac PRIVATE "-fobjc-arc")
    target_link_libraries(wanmusic_shell_probe_mac PUBLIC Qt6::Core
        "-framework AppKit")
    target_link_libraries(${PROJECT_NAME} PRIVATE wanmusic_shell_probe_mac)

    # Qt 的 transient parent 不会在 Cocoa 上建立 NSWindow 子窗口关系。
    # 通过 addChildWindow 保持下拉菜单位于宿主弹层之上。
    add_library(wanmusic_popup_mac STATIC
        widgets/controls/QWPopupMacWindow.h
        widgets/controls/QWPopupMacWindow.mm)
    target_compile_options(wanmusic_popup_mac PRIVATE "-fobjc-arc")
    target_link_libraries(wanmusic_popup_mac PUBLIC Qt6::Core
        "-framework AppKit")
    target_link_libraries(${PROJECT_NAME} PRIVATE wanmusic_popup_mac)
elseif(TARGET Qt6::DBus)
    target_compile_definitions(${PROJECT_NAME} PRIVATE WANMUSIC_HAS_MPRIS)
    target_link_libraries(${PROJECT_NAME} PRIVATE Qt6::DBus)
endif()

# 系统全局快捷键：按平台编译后端（facade 已随主目标编译，见 WAN_MUSIC_HOTKEY_SOURCES）
if(WIN32)
    # RegisterHotKey / UnregisterHotKey 在 user32，Qt 已链接，无需额外库
elseif(APPLE)
    # Carbon 热键后端是 Objective-C++，单独成库，避免影响主目标的 PCH
    add_library(wanmusic_hotkey_mac STATIC
        cpp/platform/hotkeys/MacHotkeyBackend.h
        cpp/platform/hotkeys/MacHotkeyBackend.mm)
    target_include_directories(wanmusic_hotkey_mac PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/cpp/platform/hotkeys)
    target_compile_options(wanmusic_hotkey_mac PRIVATE "-fobjc-arc")
    target_link_libraries(wanmusic_hotkey_mac PUBLIC Qt6::Gui "-framework Carbon")
    target_link_libraries(${PROJECT_NAME} PRIVATE wanmusic_hotkey_mac)
elseif(UNIX AND X11_FOUND)
    target_compile_definitions(${PROJECT_NAME} PRIVATE WANMUSIC_HAS_X11)
    target_link_libraries(${PROJECT_NAME} PRIVATE X11::X11)
endif()

# Windows：SMTC 互操作（runtimeobject）与应用身份注册（COM / 注册表）
if(WIN32)
    # crypt32：WebDAV 密码用 DPAPI 加密存盘
    target_link_libraries(${PROJECT_NAME} PRIVATE runtimeobject ole32 shell32 advapi32 crypt32
        Qt6::CorePrivate)

    # （静态库已链进 exe，无需拷贝，见上方 WANMUSIC_QWK_RUNTIME_COPY）
    if(WANMUSIC_QWK_RUNTIME_COPY)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:QWindowKit::Core>
                    $<TARGET_FILE:QWindowKit::Widgets>
                    $<TARGET_FILE_DIR:${PROJECT_NAME}>
            COMMENT "Copying QWindowKit runtime libraries next to the executable...")
    endif()

    # 从 Qt 目录复制 FFmpeg 动态库，Debug 构建也需要这些文件。
    file(GLOB _qm_ffmpeg_runtime
        "${QT6_INSTALL_PREFIX}/bin/avcodec-*.dll"
        "${QT6_INSTALL_PREFIX}/bin/avformat-*.dll"
        "${QT6_INSTALL_PREFIX}/bin/avutil-*.dll"
        "${QT6_INSTALL_PREFIX}/bin/swresample-*.dll")
    if(_qm_ffmpeg_runtime)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_qm_ffmpeg_runtime}
                    $<TARGET_FILE_DIR:${PROJECT_NAME}>
            COMMENT "Copying FFmpeg runtime libraries from Qt...")
    endif()
endif()

# macOS 由 macdeployqt 部署；Debug 不部署 Qt 运行时
if(NOT APPLE AND NOT CMAKE_BUILD_TYPE MATCHES "^[Dd]ebug$")
    qt_deploy_runtime(${PROJECT_NAME})

    # 托盘由 Qt Widgets 实现，无需部署 Qt.labs.platform。
    if(WIN32)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -rf
                    "$<TARGET_FILE_DIR:${PROJECT_NAME}>/qml/Qt/labs/platform"
            COMMAND ${CMAKE_COMMAND} -E rm -f
                    "$<TARGET_FILE_DIR:${PROJECT_NAME}>/Qt6LabsPlatform.dll"
            COMMENT "Removing unused Qt LabsPlatform plugin...")
    endif()
endif()

# 主程序、音乐源宿主、许可文本及桌面集成文件。QML 资源已编入 qrc。
include(GNUInstallDirs)
include(cmake/InstallLicenses.cmake)
if(APPLE)
    wanmusic_install_licenses(WanMusic.app/Contents/Resources/licenses)
elseif(WIN32)
    wanmusic_install_licenses("${CMAKE_INSTALL_BINDIR}/licenses")
else()
    wanmusic_install_licenses("${CMAKE_INSTALL_DATADIR}/licenses/wanmusic")
endif()

install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    BUNDLE DESTINATION .
)

if(UNIX AND NOT APPLE)
    set(WAN_MUSIC_APP_ID "io.github.WanMusicProject.WanMusic")
    install(FILES packaging/linux/${WAN_MUSIC_APP_ID}.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES packaging/linux/${WAN_MUSIC_APP_ID}.metainfo.xml
            DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
    # freedesktop 图标：16→512 整套，由 packaging/make-icons.py linux 从设计稿生成。
    # 只装一个尺寸时，启动器/任务栏在其它 DPI 下只能放大或缩小，容易糊。
    foreach(_icon_size IN ITEMS 16 24 32 48 64 128 256 512)
        install(FILES resources/icons/${_icon_size}.png
                DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_icon_size}x${_icon_size}/apps
                RENAME ${WAN_MUSIC_APP_ID}.png)
    endforeach()
endif()


add_subdirectory(plugin-host)
if(APPLE)
    set_target_properties(WanMusicPluginHost PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:WanMusic>")
else()
    install(TARGETS WanMusicPluginHost RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
add_dependencies(WanMusic WanMusicPluginHost)
