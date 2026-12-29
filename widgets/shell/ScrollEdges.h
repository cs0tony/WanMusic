// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QPointer>
#include <QTimer>

class QAbstractScrollArea;
class PlayBarWidget;
class TitleBarWidget;

// 与页面共用滚动坐标，仅把被 viewport 上下裁掉的两小段投到栏的背景层。
// 控件、滚动范围、首末行和浮窗锚点保持原位。
class ScrollEdges final : public QObject
{
    Q_OBJECT
public:
    ScrollEdges(QWidget *pages, QWidget *settings, TitleBarWidget *title, PlayBarWidget *player);

signals:
    void sampled(qint64 micros);

private:
    bool eventFilter(QObject *object, QEvent *event) override;
    void schedule();
    void refresh();
    void invalidate();

    QPointer<QWidget> m_pages, m_settings;
    TitleBarWidget *m_title;
    QPointer<PlayBarWidget> m_player;
    QTimer m_timer;
    QList<QPointer<QAbstractScrollArea>> m_areas;
    QPointer<QWidget> m_body;
    QPointer<QObject> m_model;
    QObject *m_binding = nullptr;
};
