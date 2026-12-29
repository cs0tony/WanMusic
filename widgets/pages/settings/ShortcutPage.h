// SPDX-License-Identifier: Apache-2.0

// 应用内快捷键保存在 ShortCuts 组，系统快捷键保存在 osHotkeys 中。
// 录制期间临时关闭两套快捷键，退出时恢复各自状态。
#ifndef WANMUSIC_PAGES_SETTINGS_SHORTCUTPAGE_H
#define WANMUSIC_PAGES_SETTINGS_SHORTCUTPAGE_H

#include <QWidget>

#include "SettingsUi.h"

class QLabel;
class QPropertyAnimation;

class ShortcutPage final : public QWidget
{
    Q_OBJECT
public:
    explicit ShortcutPage(QWidget *parent = nullptr);
    ~ShortcutPage() override;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    // —— 录制状态机——
    void startRecording(const QString &action, bool osLevel);
    void stopRecording(bool success, const QString &sequence = QString());
    void saveBinding(const QString &action, bool osLevel, const QString &sequence, bool reset);
    // 录制期间按键处理：Esc 取消 / 有效组合提交 / 无效键等待
    void handleRecordingKey(int key, Qt::KeyboardModifiers modifiers);
    // Qt 键事件与原生键盘捕获共用序列格式。
    QString modifiersAndKeyToSequence(Qt::KeyboardModifiers modifiers, int key) const;
    // 从应用和系统动作表查询显示名。
    QString actionDesc(const QString &id) const;

    // 缺失的系统快捷键使用默认值。
    QVariantMap osBinding(const QString &id) const;
    void writeOsBinding(const QString &id, const QVariantMap &patch);
    QString osDefaultKey(const QString &id) const;
    // OS 级校验：需带 Ctrl/Alt/Meta 修饰（后端支持的 F1–F12 除外）+ 跨动作冲突（返回冲突动作中文名）
    bool isOsSequenceValid(const QString &sequence) const;
    QString bindingConflict(const QString &sequence, const QString &selfId) const;

    // 行回显（osHotkeys/osHotkeyStatus 远端广播后刷新）
    void refreshAppRow(const QString &id);
    void refreshOsRows();

    // 视口顶部的录制横幅。
    void positionBanner();
    QWidget *m_banner = nullptr;
    QLabel *m_bannerLabel = nullptr;
    QPropertyAnimation *m_bannerSlide = nullptr;

    struct AppRow
    {
        QString id;
        QLabel *keyLabel = nullptr;
    };
    QList<AppRow> m_appRows;

    struct OsRow
    {
        QString id;
        QLabel *keyLabel = nullptr;
        QLabel *statusLabel = nullptr;
    };
    QList<OsRow> m_osRows;

    bool m_isRecording = false;
    QString m_recordingAction;
    QString m_pendingAction;
    QString m_pendingKey;
    QString m_recordingLevel;   // "app" / "os"
    bool m_oldShortCut = false;
    bool m_oldOsHotkey = false;
};

#endif // WANMUSIC_PAGES_SETTINGS_SHORTCUTPAGE_H
