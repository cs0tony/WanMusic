// SPDX-License-Identifier: Apache-2.0

// QQuickWidget 承载歌词场景。滑出后卸载内容，延迟销毁引擎。
// 等待期间重新打开可取消销毁并复用宿主。
#ifndef WANMUSIC_SHELL_LYRICPAGEHOST_H
#define WANMUSIC_SHELL_LYRICPAGEHOST_H

#include <QPointer>
#include <QVariantMap>
#include <QWidget>

class QQuickWidget;
class QTimer;

class LyricPageHost final : public QWidget
{
    Q_OBJECT

public:
    explicit LyricPageHost(QWidget *parent = nullptr);

    bool styleActive() const;
    void setStyleOpen(bool open);
    void openLyrics(const QVariantMap &initialProperties);
    void closeLyrics();   // 滑出结束后卸载场景，60 秒后销毁引擎
    void destroyLyricNow();   // fp/回归驱动用：立即销毁
    QString lyricSource() const;   // 驱动自检：当前装载的页面
    bool isOpen() const { return m_open; }
    bool viewAlive() const { return !m_view.isNull(); }
    int secondsUntilDestroy() const;
    QObject *stageRootItem() const;

signals:
    void styleActiveChanged();

private:
    void createLyricView();
    void destroyNow();

    QPointer<QQuickWidget> m_view;
    QTimer *m_destroyTimer = nullptr;
    bool m_open = false;
};

#endif // WANMUSIC_SHELL_LYRICPAGEHOST_H
