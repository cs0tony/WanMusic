// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.
#pragma once
#include <QVariantMap>

namespace BuiltinLyrics {
inline QVariantMap makeBuiltin(const QString &id, const QString &name, const QString &source)
{
    return {
        {QStringLiteral("id"), QStringLiteral("builtin.") + id},
        {QStringLiteral("name"), name},
        {QStringLiteral("author"), QStringLiteral("WanMusic")},
        {QStringLiteral("version"), QString()},
        {QStringLiteral("description"), QStringLiteral("内置歌词界面")},
        {QStringLiteral("type"), QStringLiteral("lyrics")},
        {QStringLiteral("source"), source},
        {QStringLiteral("preview"), QString()},
        {QStringLiteral("path"), QString()},
        {QStringLiteral("builtin"), true},
    };
}

inline QVariantList entries()
{
    return {
        makeBuiltin(QStringLiteral("default"), QStringLiteral("默认"), QStringLiteral("qrc:/WanMusic/layout/MainLyric.qml")),
        makeBuiltin(QStringLiteral("3d(Beta)"), QStringLiteral("3D(Beta)"), QStringLiteral("qrc:/WanMusic/lyricsui/Lyrics3D.qml")),
    };
}

inline bool contains(const QString &id)
{
    static const auto themes = entries();
    for (const auto &theme : themes)
        if (theme.toMap().value(QStringLiteral("id")).toString() == id)
            return true;
    return false;
}
} // namespace BuiltinLyrics
