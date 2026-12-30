// SPDX-License-Identifier: Apache-2.0
// Modified for WanMusic.

#pragma once

#include "AppSettings.h"

#include <QCborMap>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QtQmlIntegration/qqmlintegration.h>
#include <type_traits>

class QQmlEngine;
class QJSEngine;

// 「轻量程度」档位常量：决定关闭主窗口后的驻留方式，从 0 到 3 内存占用递减、重开延迟递增。
// 无=仅隐藏窗口（保留界面对象）；低=销毁窗口进程驻留（重开热重建）；
// 高=UI 进程退出，由 daemon 拉起预热替补；极高=UI 进程退出。
// 延迟变档的 escalationTargetLevel 必须严格大于 lightweightLevel 才有意义（计时器由活着的
// UI 进程持有，且档位只能向更轻的方向升级）。
namespace LightweightLevel
{
constexpr int None = 0;
constexpr int Low = 1;
constexpr int High = 2;
constexpr int Ultra = 3;
}

class Config final : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    static constexpr int CacheMinimumMb = 128;
    static constexpr int CacheMaximumMb = 10 * 1024;
    static constexpr int CacheStepMb = 64;
    static QString defaultDownloadNamePattern() { return QStringLiteral("{artist} - {title}"); }

    static Config *instance();
    static Config *create(QQmlEngine *, QJSEngine *);

    QCborMap buildSnapshot() const;
    bool applyRemoteValue(const QString &key, const QVariant &value);
    void applySnapshot(const QCborMap &snapshot);

// 预处理设置项，让他编译生成设置项内容
// openOsHotkey/osHotkeys（系统全局快捷键）：总开关默认关（避免静默劫持
// 系统按键）；键位为 JSON：{"play":{"key":"Ctrl+Alt+P","enabled":true},...}，动作表单一
// 事实源在 GlobalShortcutManager::actions()，缺省条目回退默认键位且启用
// closeToManage（关闭主窗口后驻留托盘）：默认开——关窗按 lightweightLevel 驻留后台；
// 关闭则关窗退出整个应用（多进程下 daemon + UI 一同退出）。
// lightweightLevel 默认低（销毁窗口、进程驻留）；延迟变档默认关，开启后延迟 5 分钟——
// 关窗驻留后超过延迟时长未重开窗口，自动降到更轻的 escalationTargetLevel（默认极高）。
#define WAN_MUSIC_OPTIONS(set) \
    set(bool, closeToManage, true) \
    set(int, lightweightLevel, LightweightLevel::Low) \
    set(bool, escalationEnabled, false) \
    set(int, escalationDelaySec, 300) \
    set(int, escalationTargetLevel, LightweightLevel::Ultra) \
    set(int, trayLeftClickAction, 1) \
    set(bool, rememberWindow, false) \
    set(int, winX, 0) \
    set(int, winY, 0) \
    set(int, winW, 0) \
    set(int, winH, 0) \
    set(bool, autoUpdate, false) \
    set(QStringList, searchList, QStringList()) \
    set(bool, openShortCut, true) \
    set(bool, openOsHotkey, false) \
    set(QString, osHotkeys, QStringLiteral("{}")) \
    set(bool, picCache, false) \
    set(int, soundQuality, 1) \
    set(bool, autoPlay, true) \
    set(int, playerRateIndex, 2) \
    set(int, volumeStep, 5) \
    set(bool, recursive, true) \
    set(int, seekStep, 5) \
    set(bool, fadeEnabled, true) \
    set(int, fadeMs, 200) \
    set(int, sleepMinutes, 30) \
    set(int, historyLimit, 200) \
    set(int, shuffleAvoid, 2) \
    set(bool, mediaControls, true) \
    set(bool, autoRestoreQueue, true) \
    set(QString, playHistory, QStringLiteral("[]")) \
    set(QString, lastQueue, QStringLiteral("[]")) \
    set(int, lastQueueIndex, -1) \
    set(QString, lastSongName, QString()) \
    set(QString, lastSongArtist, QString()) \
    set(QString, lastSongCover, QString()) \
    set(QString, lastSongHash, QString()) \
    set(int, lastSongSource, -1) \
    set(QString, downloadFolder, QString()) \
    set(int, downloadQuality, 2) \
    set(bool, downloadAskPath, false) \
    set(bool, downloadAllowFallback, true) \
    set(bool, downloadLyrics, true) \
    set(bool, downloadCover, true) \
    set(bool, downloadMetadata, true) \
    set(bool, downloadEmbed, true) \
    set(bool, downloadAutoImport, true) \
    set(QString, downloadNamePattern, defaultDownloadNamePattern()) \
    set(int, downloadConcurrency, 3) \
    set(int, downloadConflict, 0) \
    set(QString, cacheUrl, QString()) \
    set(int, mainMusicSource, -1) \
    /* musicSourceId 为目录中的音源 ID，与 mainMusicSource 句柄互相映射 */ \
    set(QString, musicSourceId, QString()) \
    /* libraryMode 用于启动时恢复侧栏模式，"local" 为本地库，"source" 为音源 */ \
    set(QString, libraryMode, QStringLiteral("local")) \
    set(int, cacheSize, 500) \
    set(bool, noWindowKit, false) \
    set(bool, displayFps, false) \
    set(bool, debug, false) \
    set(bool, timerAnimator, false) \
    set(bool, qmlAnimator, false) \
    set(bool, displayDebugControl, false) \
    set(qreal, musicVolume, 0.6) \
    set(bool, muted, false) \
    set(int, cycleIndex, 0) \
    set(bool, logEnabled, true) \
    set(int, logLevel, 1) \
    set(bool, isFirst, true) \
    set(bool, desktopLyricsOn, false) \
    set(bool, desktopMiniPlayerOn, false)

// 在线音乐缓存（渐进式下载）：与上面通用项同走 optionChanged/IPC 同步，但持久化在独立 StreamCache 分组；
// 因 setter 需要上限收敛与默认目录回退逻辑，Q_PROPERTY 由下方手写而非 WAN_MUSIC_OPTION 宏生成
#define WAN_MUSIC_STREAM_CACHE_OPTIONS(set) \
    set(bool, streamCacheEnabled, true) \
    set(int, streamCacheLimitMb, 512) \
    set(QString, streamCacheDir, QString())

#define WAN_MUSIC_OPTION(TYPE, NAME, DEFAULT) \
    Q_PROPERTY(TYPE NAME READ NAME WRITE set_##NAME NOTIFY NAME##Changed FINAL) \
public: \
    TYPE NAME() const { return m_##NAME; } \
    void set_##NAME(const TYPE &input) \
    { \
        const auto value = normalizedOption(QLatin1StringView(#NAME), input); \
        if (m_##NAME == value) \
            return; \
        m_##NAME = value; \
        const QVariant boxed = QVariant::fromValue(value); \
        persistOrForwardOption(#NAME, boxed); \
        emit NAME##Changed(); \
        emit optionChanged(QStringLiteral(#NAME), boxed); \
    } \
private: \
    TYPE m_##NAME = DEFAULT;

    WAN_MUSIC_OPTIONS(WAN_MUSIC_OPTION)
#undef WAN_MUSIC_OPTION

// 在线音乐缓存三项：setter 实现见 Config.cpp，持久化分组路由见 persistOrForwardOption
public:
    Q_PROPERTY(bool streamCacheEnabled READ streamCacheEnabled WRITE set_streamCacheEnabled NOTIFY streamCacheEnabledChanged FINAL)
    Q_PROPERTY(int streamCacheLimitMb READ streamCacheLimitMb WRITE set_streamCacheLimitMb NOTIFY streamCacheLimitMbChanged FINAL)
    Q_PROPERTY(QString streamCacheDir READ streamCacheDir WRITE set_streamCacheDir NOTIFY streamCacheDirChanged FINAL)
    bool streamCacheEnabled() const { return m_streamCacheEnabled; }
    int streamCacheLimitMb() const { return m_streamCacheLimitMb; }
    // 未自定义时回退 <configDir>/WanMusic/stream_cache（与 cacheUrl 的“系统默认”回退风格一致）
    QString streamCacheDir() const;
    void set_streamCacheEnabled(bool enabled);
    void set_streamCacheLimitMb(int limitMb);
    void set_streamCacheDir(const QString &dir);

    // 「在线音乐缓存」设置页的占用查询/清除：仅 UI 进程有效，daemon 进程内为 no-op；
    // 走阻塞式 IpcClient::call（用法同 main.cpp AppHello），默认 -1 表示未知/查询失败（UI 显示 --）
    Q_PROPERTY(qint64 streamCacheUsageBytes READ streamCacheUsageBytes NOTIFY streamCacheUsageChanged FINAL)
    qint64 streamCacheUsageBytes() const { return m_streamCacheUsageBytes; }
    Q_INVOKABLE void refreshStreamCacheUsage();
    Q_INVOKABLE bool clearStreamCache();

    // 系统全局快捷键注册状态（运行时信息，不落盘）：结构 {"backend": 后端名, "actions":
    // {动作id: registered/failed/off/unset/unsupported}}。宿主进程由 GlobalShortcutManager
    // 写入并经 optionChanged → ConfigChanged 广播到 UI 客户端；UI 进程只读（applyRemoteValue 接收）
    Q_PROPERTY(QVariantMap osHotkeyStatus READ osHotkeyStatus WRITE set_osHotkeyStatus NOTIFY osHotkeyStatusChanged FINAL)
    QVariantMap osHotkeyStatus() const { return m_osHotkeyStatus; }
    void set_osHotkeyStatus(const QVariantMap &status);

    // 全局快捷键动作表（id + 默认键位），供设置页渲染；单一事实源在 GlobalShortcutManager::actions()
    Q_INVOKABLE QVariantList osHotkeyActions() const;

signals:
    void optionChanged(const QString &key, const QVariant &value);
#define WAN_MUSIC_SIGNAL(TYPE, NAME, DEFAULT) void NAME##Changed();
    WAN_MUSIC_OPTIONS(WAN_MUSIC_SIGNAL)
    WAN_MUSIC_STREAM_CACHE_OPTIONS(WAN_MUSIC_SIGNAL)
#undef WAN_MUSIC_SIGNAL
    void streamCacheUsageChanged();
    void osHotkeyStatusChanged();

private:
    // 文件加载和 IPC 写入共用边界，避免无效值进入守护进程的下载队列。
    template<class T>
    static T normalizedOption(QLatin1StringView key, const T &value)
    {
        if constexpr (std::is_same_v<T, int>) {
            if (key == QLatin1StringView("downloadQuality"))
                return qBound(-1, value, 2);
            if (key == QLatin1StringView("downloadConcurrency"))
                return qBound(1, value, 6);
            if (key == QLatin1StringView("downloadConflict"))
                return qBound(0, value, 1);
        } else if constexpr (std::is_same_v<T, QString>) {
            if (key == QLatin1StringView("downloadNamePattern") && value.trimmed().isEmpty())
                return defaultDownloadNamePattern();
        }
        return value;
    }

    explicit Config(QObject *parent = nullptr);
    void persistOrForwardOption(const char *key, const QVariant &value);
    void onIpcEvent(const QString &event, const QCborMap &payload);

    bool m_applyingRemote = false;

    // 在线音乐缓存三项（WAN_MUSIC_STREAM_CACHE_OPTIONS，持久化在 StreamCache 分组）
    bool m_streamCacheEnabled = true;
    int m_streamCacheLimitMb = 512;
    QString m_streamCacheDir;

    // 在线音乐缓存占用字节数（UI 进程专用，不持久化；-1 = 未知/查询失败）
    qint64 m_streamCacheUsageBytes = -1;

    // 系统全局快捷键注册状态（宿主写入 / UI 接收，不持久化）
    QVariantMap m_osHotkeyStatus;
};
