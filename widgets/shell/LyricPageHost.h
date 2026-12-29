// SPDX-License-Identifier: Apache-2.0

// QQuickWidget 承载歌词场景。关闭时先卸载内容，延迟销毁引擎。
// 等待期间重新打开可取消销毁并复用宿主。
#ifndef WANMUSIC_SHELL_LYRICPAGEHOST_H
#define WANMUSIC_SHELL_LYRICPAGEHOST_H

#include <QPointer>
#include <QWidget>

class QLabel;
class QQuickWidget;
class QStackedWidget;
class QTimer;

class LyricPageHost final : public QWidget
{
    Q_OBJECT

public:
    explicit LyricPageHost(QWidget *parent = nullptr);

    bool styleActive() const;
    void setStyleOpen(bool open);
    void openLyrics();    // 打开（或取消挂起销毁重新附着）
    void closeLyrics();   // 关闭：立即摘除并卸载内容，60s 后销毁
    void destroyLyricNow();   // fp/回归驱动用：立即销毁
    QString lyricSource() const;   // 驱动自检：当前装载的页面
    bool isOpen() const { return m_open; }
    bool viewAlive() const { return !m_view.isNull(); }
    int secondsUntilDestroy() const;   // 状态栏倒计时显示（挂起销毁时 >0）
    // 由覆盖层传入的舞台状态。
    QObject *stageRootItem() const;

signals:
    void stateChanged();
    void styleActiveChanged();

private:
    void createLyricView();
    void destroyNow();
    void updateStatus();

    QStackedWidget *m_stack = nullptr;   // 关闭占位 / 歌词视图的二选一
    QLabel *m_placeholder = nullptr;
    QPointer<QQuickWidget> m_view;
    QTimer *m_destroyTimer = nullptr;
    QTimer *m_statusTicker = nullptr;
    bool m_open = false;
};

#endif // WANMUSIC_SHELL_LYRICPAGEHOST_H
