// SPDX-License-Identifier: Apache-2.0
// Table checks. Run only against an isolated UI and generated in-memory rows.
#include "widgets/controls/QWToolTip.h"
#include "widgets/pages/StorageList.h"

namespace {
void checkTables(ShellWindow *shell, TrackTableWidget *table, LibraryAggregator *library, const QString &dir)
{
    const auto check = [](QString name, bool ok) {
        qInfo().noquote() << "[tbl81] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
    };
    check("songs-visible", table && table->isVisible());
    if (!table)
        return;
    const auto settle = [] {
        QEventLoop loop;
        QTimer::singleShot(40, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto move = [](QWidget *owner, QPoint pos) {
        QMouseEvent event(QEvent::MouseMove, pos, owner->mapToGlobal(pos),
                          Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(owner, &event);
    };
    const auto tooltip = []() -> QWToolTip * {
        for (auto *w : QApplication::topLevelWidgets()) {
            if (auto *tip = qobject_cast<QWToolTip *>(w); tip && tip->isVisible())
                return tip;
        }
        return nullptr;
    };
    const auto expect = [&](QWidget *owner, QPoint pos, const QString &text) {
        move(owner, pos);
        QHelpEvent event(QEvent::ToolTip, pos, owner->mapToGlobal(pos));
        QApplication::sendEvent(owner, &event);
        settle();
        auto *tip = tooltip();
        return text.isEmpty() ? !tip : tip && tip->accessibleName() == text;
    };

    auto *model = library->allModel();
    const auto title = QStringLiteral("北方的晚风与海岸线 · 未收录现场版 ").repeated(4).trimmed();
    const auto artist = QStringLiteral("测试乐团与特邀演奏家").repeated(4);
    const auto album = QStringLiteral("城市声音采集计划 · 第一辑 ").repeated(4).trimmed();
    QVector<TrackRow> rows = {{"", "", title, artist, album, 382},
                              {"", "", "微光", "星海", "黎明", 74}};
    while (rows.size() < 32)
        rows.append({"", "", QStringLiteral("曲目 %1").arg(rows.size()), "合唱团", "夏日", 200});
    model->setRows(rows);
    emit library->libraryChanged();
    auto *view = table->view();
    auto *vp = view->viewport();
    const auto headers = table->findChildren<QAbstractButton *>("tableHeaderCell");
    auto first = [&] { return view->visualRect(model->index(0, 0)); };
    const auto col = [&](int i) { return TrackTableView::columnRect(i, first()); };
    const auto aligned = [&] {
        if (headers.size() != 4 || !first().isValid())
            return false;
        for (int i = 0; i < 4; ++i) {
            if (headers[i]->mapTo(table, QPoint()).x() != vp->mapTo(table, col(i).topLeft()).x()
                || headers[i]->width() != col(i).width() || !headers[i]->isVisible())
                return false;
        }
        return col(0).x() == 62 && col(0).right() < col(1).left() && col(1).right() < col(2).left()
            && col(2).right() < TrackTableView::actionRect(0, first()).left()
            && col(3).right() == vp->width() - 9;
    };
    shell->resize(1200, 740);
    settle();
    check("aligned-wide", aligned() && model == view->model());
    check("title", expect(vp, col(0).center(), title));
    if (auto *tip = tooltip())
        check("tip-shot", tip->grab().save(dir + "/title.png"));
    move(vp, col(1).center());
    check("leave-cell", !tooltip());
    check("artist", expect(vp, col(1).center(), artist));
    check("album", expect(vp, col(2).center(), album));
    check("wide-shot", shell->grab().save(dir + "/wide.png"));
    view->verticalScrollBar()->setValue(100);
    check("scroll-dismiss", !tooltip());
    view->verticalScrollBar()->setValue(0);
    check("short-title", expect(vp, col(0).center() + QPoint(0, first().height()), {}));
    check("gutter", expect(vp, {col(0).right(), first().center().y()}, {}));
    const QStringList actions = {"收藏到收藏夹", "添加到我喜欢的", "加入播放列表", "打开所在文件夹"};
    for (int i = 0; i < actions.size(); ++i) {
        check(QStringLiteral("action-%1").arg(i),
              expect(vp, TrackTableView::actionRect(i, first()).center(), actions.at(i))
              && view->hoverIndex() == 0 && view->hoverAction() == i);
    }
    check("action-gap", expect(vp, TrackTableView::actionRect(0, first()).center() + QPoint(18, 0), {}));
    shell->resize(760, 640);
    settle();
    qInfo() << "[tbl81] narrow width" << vp->width();
    check("aligned-narrow", aligned());
    check("narrow-album", expect(vp, col(2).center(), album));
    check("narrow-shot", shell->grab().save(dir + "/narrow.png"));
    QWToolTip::hide();
    for (int i = 0; i < headers.size(); ++i) {
        headers[i]->click();
        check(QStringLiteral("ascending-%1").arg(i),
              model->sortColumn() == i && model->sortOrder() == Qt::AscendingOrder
              && !headers[i]->icon().isNull() && aligned());
        headers[i]->click();
        check(QStringLiteral("descending-%1").arg(i),
              model->sortOrder() == Qt::DescendingOrder && aligned());
    }
    settle();
    check("duration-sorted", model->trackAt(0).duration == 382
          && shell->grab().save(dir + "/sorted.png"));

    GroupListModel groups("album");
    groups.setGroups({{album, artist, "", 1234}});
    CardGridView grid(shell);
    grid.setGeometry(16, 40, 620, 260);
    grid.setItemDelegate(makeGroupCardDelegate(false));
    grid.itemDelegate()->setParent(&grid);
    grid.setModel(&groups);
    grid.show();
    settle();
    const auto card = grid.visualRect(groups.index(0, 0));
    check("group-title", expect(grid.viewport(), {card.center().x(), card.bottom() - 26}, album));
    check("group-artist", expect(grid.viewport(), {card.center().x(), card.bottom() - 11},
                                 artist + " · 1234 首"));
    grid.hide();
    Storage::List list(shell, model, [&](const QModelIndex &idx) {
        const auto row = model->trackAt(idx.row());
        return Storage::Row{row.title, row.artist, "music", {Storage::Play}, {Storage::Play}};
    }, [](const QModelIndex &, Storage::Action) {});
    list.setGeometry(16, 40, 670, 160);
    list.show();
    settle();
    check("storage-title", expect(list.viewport(), {130, 28}, title));
    check("storage-detail", expect(list.viewport(), {400, 28}, artist));
    check("storage-action", expect(list.viewport(), {620, 28}, "立即播放"));
    check("storage-short", expect(list.viewport(), {110, 86}, {}));
    list.resize(420, 160);
    settle();
    check("storage-stacked", expect(list.viewport(), {130, 38}, artist));
}
} // namespace
