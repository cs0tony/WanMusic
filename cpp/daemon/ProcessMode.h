// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.

#pragma once

#include <QString>
#include <QtGlobal>

enum class ProcessMode {
    Daemon,
    UiClient,
};

inline ProcessMode &processModeRef()
{
    static ProcessMode s_mode = ProcessMode::Daemon;
    return s_mode;
}

inline ProcessMode processMode()
{
    return processModeRef();
}

inline void setProcessMode(ProcessMode mode)
{
    processModeRef() = mode;
}

inline bool isDaemon()
{
    return processMode() == ProcessMode::Daemon;
}

inline bool isUiClient()
{
    return processMode() == ProcessMode::UiClient;
}

struct LaunchOptions
{
#ifdef WANMUSIC_ENABLE_UI_TESTS
    bool selfCheck = false;
    bool ipcSelfTest = false;
#endif
    bool daemon = false;
    bool ui = false;
    // 预热替补模式（轻量程度=高的换血路径）：完成 IPC 握手与快照水合后不建主窗口，
    // 撤 Dock 图标待命（App::startUi），被唤起走 AppRaise → showMainWindow。
    bool uiPrewarm = false;
    QString startupFile;
};

inline LaunchOptions parseLaunchOptions(int argc, char *argv[])
{
    LaunchOptions opts;
    if (!argv)
        return opts;

    for (int i = 1; i < argc; ++i) {
        if (!argv[i])
            continue;
#ifdef WANMUSIC_ENABLE_UI_TESTS
        if (qstrcmp(argv[i], "--self-check") == 0) {
            opts.selfCheck = true;
            continue;
        }
        if (qstrcmp(argv[i], "--ipc-self-test") == 0) {
            opts.ipcSelfTest = true;
            continue;
        }
#endif
        if (qstrcmp(argv[i], "--daemon") == 0) {
            opts.daemon = true;
        } else if (qstrcmp(argv[i], "--ui") == 0) {
            opts.ui = true;
        } else if (qstrcmp(argv[i], "--ui-prewarm") == 0) {
            opts.uiPrewarm = true;
        } else {
            const QString arg = QString::fromLocal8Bit(argv[i]).trimmed();
            if (!arg.isEmpty() && !arg.startsWith(QLatin1Char('-')) && opts.startupFile.isEmpty())
                opts.startupFile = arg;
        }
    }
    return opts;
}
