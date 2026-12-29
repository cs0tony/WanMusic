// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
// 系统级全局快捷键门面：动作表 / 配置读取 / 注册编排 / 动作分发，接一次线按平台选后端。
// 由守护进程注册全局快捷键，UI 进程仅负责录制与设置。键位与开关来自 Config。
#pragma once

#include <QHash>
#include <QKeySequence>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

class GlobalShortcutBackend;
class Playback;

class GlobalShortcutManager final : public QObject
{
    Q_OBJECT

public:
    struct ActionDef
    {
        QString id;
        QString defaultKey;  // PortableText 记法；空串 = 默认不设置，由用户自行录制
    };

    // 动作表（单一事实源）：设置页经 Config::osHotkeyActions() 取同一份数据渲染
    static const QVector<ActionDef> &actions();
    // 平台后端名（不可用平台返回空串），随注册状态同步给设置页
    static QString backendName();

    explicit GlobalShortcutManager(QObject *parent = nullptr);
    ~GlobalShortcutManager() override;

    // 退出路径显式注销（quitAll / ~App），析构时兜底
    void shutdown();

signals:
    // 由主窗弹出收藏夹选择器。
    void favoritePickerRequested();
    // 主窗口显隐切换：窗口真实状态只有 UI 进程知道（daemon 侧经 AppToggleMainWindow
    // 事件转交），隐藏动作在 UI 侧复用 requestClose 关窗逻辑
    void mainWindowToggleRequested();

private:
    void bindPlayback();
    void apply();
    void dispatch(const QString &id);

    GlobalShortcutBackend *m_backend = nullptr;
    QPointer<Playback> m_playback;
};
