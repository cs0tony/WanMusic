// SPDX-License-Identifier: Apache-2.0
#include "widgets/pages/SongListView.h"
#include <algorithm>

// Deliver to the window handle so Qt does real viewport/overlay hit testing.
static void runScroll112Checks(QWidget *shell, const auto &check, const auto &waitMs)
{
    const auto wheel = [shell](QWidget *target, QPoint angle, QPoint pixels = {},
                               Qt::ScrollPhase phase = Qt::NoScrollPhase) {
        auto *overlay = qobject_cast<QWOverlayScrollBar *>(target);
        const QPoint p = overlay ? overlay->thumbRect().center() : target->rect().center();
        QWheelEvent e(target->mapTo(shell, p), target->mapToGlobal(p), pixels, angle,
                      Qt::NoButton, Qt::NoModifier, phase, false);
        QApplication::sendEvent(shell->windowHandle(), &e);
    };
    QStandardItemModel model(300, 1);
    const QRect bounds(32, 56, 820, 400);
    const auto probe = [&](QString name, QWidget *host, QAbstractItemView *list) {
        host->setGeometry(bounds);
        host->show();
        host->raise();
        waitMs(80);
        auto *viewport = list->viewport();
        auto *bar = list->verticalScrollBar();
        auto *overlay = QWOverlayScrollBar::attachedBar(list);
        check(name + "-hit", overlay && bar->maximum() > 1500
              && shell->childAt(viewport->mapTo(shell, viewport->rect().center())) == viewport);
        if (!overlay)
            return;
        const QPoint origin = viewport->mapTo(shell, QPoint());
        const QRect strip = overlay->geometry();
        QVector<int> changes;
        auto tap = QObject::connect(bar, &QScrollBar::valueChanged, list,
                                    [&](int v) { changes.append(v); });
        for (int i = 0; i < 8; ++i)
            wheel(viewport, {0, -120});
        waitMs(240); // past the former 160 ms timer
        QObject::disconnect(tap);
        const int down = bar->value();
        qInfo() << "[scroll112]" << name << "burst" << changes << "step" << bar->singleStep();
        check(name + "-burst", down >= viewport->height() && changes.size() >= 8
              && std::is_sorted(changes.cbegin(), changes.cend()));
        check(name + "-anchor", overlay->geometry() == strip && overlay->thumbRect().top() > 2
              && origin == viewport->mapTo(shell, QPoint()));
        check(name + "-hit-thumb", shell->childAt(overlay->mapTo(shell, overlay->thumbRect().center())) == overlay);
        wheel(overlay, {0, 120});
        waitMs(210);
        check(name + "-reverse-thumb", bar->value() > 0 && bar->value() < down);
        const int oneStep = down - bar->value();
        bar->setValue(0);
        wheel(viewport, {0, -480});
        waitMs(210);
        check(name + "-large-angle", bar->value() >= qMin(oneStep * 4, bar->pageStep()),
              QString::number(bar->value()));
        bar->setValue(650);
        wheel(viewport, {}, {}, Qt::ScrollBegin);
        wheel(viewport, {0, -120}, {0, -382}, Qt::ScrollUpdate);
        wheel(viewport, {}, {0, -119}, Qt::ScrollMomentum);
        wheel(viewport, {}, {0, -2}, Qt::ScrollMomentum);
        wheel(viewport, {}, {}, Qt::ScrollEnd);
        waitMs(210);
        check(name + "-momentum", bar->value() == 1153, QString::number(bar->value()));
        bar->setValue(650);
        wheel(viewport, {-120, 0});
        wheel(viewport, {}, {}, Qt::ScrollBegin);
        wheel(viewport, {}, {}, Qt::ScrollEnd);
        waitMs(210);
        check(name + "-no-y", bar->value() == 650, QString::number(bar->value()));
        wheel(viewport, {0, -120});
        bar->setValue(93); // scrollbar drag or programmatic navigation supersedes the wheel
        waitMs(210);
        check(name + "-override", bar->value() == 93);
        host->hide();
    };
    TrackTableWidget table(shell);
    table.setModel(&model);
    probe("local", &table, table.view());
    SongListView songs(shell);
    songs.setModel(&model);
    songs.setPageMargins();
    probe("online", &songs, &songs);

    CardGridView grid(shell);
    grid.setModel(&model);
    probe("grid", &grid, &grid);
    QWNavList nav(shell, 12);
    for (int i = 0; i < 180; ++i)
        nav.addNav(QString::number(i), i);
    probe("nav", &nav, &nav);

    QScrollArea outer(shell);
    outer.setGeometry(bounds);
    QWOverlayScrollBar::attach(&outer);
    auto *content = new QWidget;
    content->resize(775, 1400);
    auto *nested = new SongListView(content);
    QStandardItemModel preview(3, 1);
    nested->setModel(&preview);
    nested->setGeometry(0, 0, 760, 260);
    outer.setWidget(content);
    outer.show();
    outer.raise();
    waitMs(80);
    auto *bar = outer.verticalScrollBar();
    wheel(nested->viewport(), {0, -120});
    const int before = bar->value();
    check("nested-forward-angle", before > 0 && nested->verticalScrollBar()->value() == 0);
    bar->setValue(0);
    wheel(nested->viewport(), {}, {0, -88}, Qt::ScrollUpdate);
    wheel(nested->viewport(), {}, {}, Qt::ScrollEnd);
    check("nested-forward-pixel", bar->value() == 88, QString::number(bar->value()));
}
