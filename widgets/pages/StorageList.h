// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "QWLists.h"
#include <QPersistentModelIndex>
#include <QSet>
#include <functional>

class QWChipButton;
class QHBoxLayout;

namespace Storage {
enum Action { NoAction, Open, Test, Edit, DeleteServer, Play, Next, Enqueue, Download,
              Retry, Cancel, Forget, DeleteAudio, SaveAs, More };

struct Row {
    QString title;
    QString detail;
    QString icon;
    QList<Action> buttons;
    QList<Action> menu;
    QString cover;
    QString path;
    qreal progress = -1;
    bool failed = false;
};

// WebDAV 与下载页共用一个虚拟化文件列表，目录/任务直接绑定业务模型。
class List final : public QWListView
{
public:
    using Reader = std::function<Row(const QModelIndex &)>;
    using Handler = std::function<void(const QModelIndex &, Action)>;
    List(QWidget *parent, QAbstractItemModel *model, Reader reader, Handler handler);
    void setEmpty(const QString &icon, const QString &title, const QString &hint);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    bool viewportEvent(QEvent *event) override;

private:
    class Delegate;
    Action hit(const QModelIndex &index, const QPoint &point) const;
    void menu(const QModelIndex &index, const QPoint &point);
    Reader m_reader;
    Handler m_handler;
    QPersistentModelIndex m_pressed;
    Action m_action = NoAction;
    QWEmptyState *m_state;
};

QWChipButton *button(QHBoxLayout *bar, const QString &name, const QString &icon,
                     const QString &text);
void play(Action action, const Row &item, const QString &artist, int source);
void downloadTrack(int source, const QString &path, const QString &title,
                   const QString &artist, const QString &serverId = {}, bool saveAs = false);
}

QWidget *makeWebDavPage(QWidget *parent);
QWidget *makeDownloadsPage(QWidget *parent);
