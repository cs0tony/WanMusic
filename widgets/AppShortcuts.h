// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QString>

namespace AppShortcuts {

// AppSettings 的 ShortCuts 组键名和默认值由录制页与主窗分发共用。
enum class Action {
    Play, Back, Forward, Playlist, Lyrics, VolumeUp, VolumeDown,
    SeekBack, SeekForward, Mute, AbLoop, Favorite, PlayerOptions
};

struct ActionDef {
    const char *id;
    const char *desc;
    const char *def;
    Action action;
};

inline constexpr ActionDef kAppActions[] = {
    { "play",          "播放/暂停",         "Space",      Action::Play },
    { "back",          "上一首",            "Left",       Action::Back },
    { "forward",       "下一首",            "Right",      Action::Forward },
    { "playList",      "打开/关闭播放列表", "Alt",        Action::Playlist },
    { "musicControl",  "音乐控制面板",      "Up",         Action::Lyrics },
    { "volumeUp",      "音量增大",          "Ctrl+Up",    Action::VolumeUp },
    { "volumeDown",    "音量减小",          "Ctrl+Down",  Action::VolumeDown },
    { "seekBack",      "快退",              "Ctrl+Left",  Action::SeekBack },
    { "seekForward",   "快进",              "Ctrl+Right", Action::SeekForward },
    { "mute",          "静音切换",          "Ctrl+M",     Action::Mute },
    { "abLoop",        "A-B 片段循环",      "Ctrl+B",     Action::AbLoop },
    { "favorite",      "收藏当前曲目",      "Ctrl+D",     Action::Favorite },
    { "playerOptions", "播放器选项",        "Ctrl+T",     Action::PlayerOptions },
};

inline QString enableFlag(const QString &id)
{
    return QStringLiteral("globalShortcut") + id.at(0).toUpper() + id.mid(1);
}

} // namespace AppShortcuts
