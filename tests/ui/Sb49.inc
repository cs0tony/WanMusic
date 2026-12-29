// SPDX-License-Identifier: Apache-2.0
#include <QWindow>

// 侧栏：在真实壳层导航中补齐溢出行，测侧栏中的缩略条位置（单看 thumbRect 会漏检）。
static void runSb49Checks(QWNavList *nav, const QString &dir, auto check, auto waitMs)
{
    auto *ov = QWOverlayScrollBar::attachedBar(nav);
    auto *vp = nav->viewport();
    auto *bar = nav->verticalScrollBar();
    check("sidebar-host", ov && nav->isVisible());
    if (!ov)
        return;
    for (int i = 1; i <= 18; ++i)
        nav->addNav(QStringLiteral("歌单 %1").arg(i), QString(), QStringLiteral("music"));
    waitMs(160);
    bar->setValue(0);
    const auto shot = [&](const QString &name) {
        check(name, nav->parentWidget()->grab().save(dir + "/" + name + ".png"));
    };
    const auto enter = [](QWidget *w) {
        const QPoint pos = w->rect().center();
        QEnterEvent e(pos, w->mapTo(w->window(), pos), w->mapToGlobal(pos));
        QApplication::sendEvent(w, &e);
    };
    const auto leave = [](QWidget *w) {
        QEvent e(QEvent::Leave);
        QApplication::sendEvent(w, &e);
    };
    const auto visible = [](QWOverlayScrollBar *o) {
        return o->isVisible() && o->overlayOpacity() == 1.0;
    };
    const auto strip = [&] { return QRect(ov->mapTo(nav, QPoint()), ov->size()); };
    const auto thumb = [&] { return ov->thumbRect().translated(strip().topLeft()); };
    const auto measure = [&] {
        qInfo() << "[sb49] viewport" << vp->size() << "mode" << nav->verticalScrollMode()
                << "value max step" << bar->value() << bar->maximum() << bar->pageStep()
                << "row0" << nav->visualItemRect(nav->item(0))
                << "strip" << ov->geometry() << "thumb" << thumb();
    };

    const auto oldViewport = vp->geometry();
    const auto first = [&] { return nav->visualItemRect(nav->item(0)); };
    const QRect row0 = first();
    const int contentH = nav->visualItemRect(nav->item(nav->count() - 1)).bottom() + 1;
    const int track = vp->height() - 4;
    const int expectedH = qMax(30, track * vp->height() / qMax(1, contentH));
    const auto aligned = [&] {
        const int offset = row0.top() - first().top();
        const int expectedY = 2 + qRound(qreal(track - expectedH) * offset
                                         / qMax(1, contentH - vp->height()));
        const auto r = thumb();
        return visible(ov) && r.right() == nav->parentWidget()->width() - 3 && r.width() == 6
            && nav->x() == 0 && strip().left() > vp->geometry().right()
            && vp->x() == 14 && nav->width() - vp->geometry().right() - 1 == 14
            && r.height() == expectedH && qAbs(r.top() - expectedY) <= 1
            && vp->geometry() == oldViewport && first().left() == row0.left()
            && first().width() == row0.width() && !bar->isVisible();
    };
    enter(nav);
    check("sidebar-enter", aligned() && thumb().top() == 2);
    check("sidebar-pixels", contentH > vp->height() && bar->pageStep() == vp->height()
          && bar->maximum() == contentH - vp->height());
    measure();
    shot("sidebar-enter-grab");
    const auto wheel = [&](QWidget *target, int angle) {
        const QPoint pos = target == ov ? ov->thumbRect().center() : vp->rect().center();
        // 让 Qt 在窗口内做命中和滚轮冒泡；sendEvent 直发子控件不会沿父级分派。
        QWidget *window = target->window();
        QWheelEvent e(target->mapTo(window, pos), target->mapToGlobal(pos), {}, QPoint(0, angle),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(window->windowHandle(), &e);
        QApplication::processEvents();
        measure();
    };
    wheel(vp, -120);
    const int down = thumb().top();
    check("sidebar-down", aligned() && down > 2);
    wheel(vp, -120);
    const int further = thumb().top();
    check("sidebar-further", aligned() && further > down);
    shot("sidebar-down-grab");
    wheel(vp, 120);
    check("sidebar-reverse", aligned() && thumb().top() == down);
    enter(ov);
    wheel(ov, -120);
    check("sidebar-wheel-on-thumb", aligned() && thumb().top() == further);
    bar->setValue(bar->maximum());
    check("sidebar-bottom", aligned() && thumb().bottom() == vp->height() - 3);
    leave(ov);
    constexpr int settle = QWOverlayScrollBar::kFadeDelayMs + QWOverlayScrollBar::kFadeMs + 150;
    waitMs(settle);
    check("sidebar-strip-to-content", aligned());
    leave(nav);
    waitMs(settle);
    check("sidebar-leave", !ov->isVisible() && ov->overlayOpacity() == 0.0);
    shot("sidebar-idle-grab");

    // 内层横向滚动体占外层内容的一块。两方向独立，内容增减时指针不必挪动。
    QScrollArea outer(nav->window());
    outer.setGeometry(250, 150, 420, 240);
    auto *content = new QWidget;
    content->resize(360, 500);
    outer.setWidget(content);
    QWOverlayScrollBar::attach(&outer);
    QScrollArea inner(content);
    inner.setGeometry(20, 30, 300, 150);
    auto *child = new QWidget;
    child->resize(100, 80);
    inner.setWidget(child);
    QWOverlayScrollBar::attach(&inner);
    QWOverlayScrollBar::attach(&inner, Qt::Horizontal);
    auto *v = QWOverlayScrollBar::attachedBar(&outer);
    auto *h = QWOverlayScrollBar::attachedBar(&inner, Qt::Horizontal);
    auto *fit = QWOverlayScrollBar::attachedBar(&inner);
    outer.show();
    waitMs(80);
    enter(outer.viewport());
    enter(inner.viewport());
    check("nested-fit", visible(v) && !h->isVisible() && !fit->isVisible());
    child->resize(650, 80);
    waitMs(80);
    check("nested-grow", visible(v) && visible(h) && !fit->isVisible());
    inner.horizontalScrollBar()->setValue(76);
    const auto hThumb = h->thumbRect().translated(h->pos());
    check("nested-horizontal", visible(h) && hThumb.left() > 2 && hThumb.height() == 6
          && hThumb.bottom() == inner.viewport()->height() - 3 && child->x() == -76);
    leave(inner.viewport());
    waitMs(settle);
    check("nested-leave", visible(v) && !h->isVisible());
    enter(inner.viewport());
    inner.horizontalScrollBar()->setValue(0);
    child->resize(100, 80);
    waitMs(80);
    check("nested-shrink", !h->isVisible() && !fit->isVisible());
    outer.hide();
    outer.show();
    check("nested-hide-reset", !v->isVisible() && !h->isVisible());
}
