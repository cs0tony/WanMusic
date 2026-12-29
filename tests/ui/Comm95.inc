// SPDX-License-Identifier: Apache-2.0
#include "api/SourceCatalog.h"
#include "cpp/MediaIdentity.h"
#include "widgets/controls/QWCoverBox.h"
#include <QScreen>
#include <QScrollArea>

// Inspect read-only comment pages with a delayed fixture. Do not invoke write actions.
static void checkCommentPages(ShellWindow *shell, const QString &dir)
{
    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "[comm95] CHECK" << name << (ok ? "= ok" : "= FAIL");
        return ok;
    };
    const auto pause = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    auto wait = [&](auto predicate) {
        QElapsedTimer elapsed;
        elapsed.start();
        while (!predicate() && elapsed.elapsed() < 4000)
            pause(20);
        return predicate();
    };
    auto *catalog = SourceCatalog::instance();
    const QString source = SourceFixture::id;
    if (!check("catalog", wait([&] { return catalog->isEnabled(source); })))
        return;
    const int handle = MediaIdentity::handle(source);
    auto *pb = Playback::create(nullptr, nullptr);
    const QString image = "data:image/x-portable-pixmap,P3%0A1%201%0A255%0A110%2020%2090%0A";
    auto open = [&](const QString &id, bool direct = false) {
        pb->applyRemoteState(QCborMap::fromVariantMap({{"musicTitle", "离线测试"}, {"musicHash", id},
                                                      {"musicSource", handle}}));
        pb->player()->setUrlStr(image);
        if (direct)
            MusicInfoDialog::openComments(shell);
        else
            MusicInfoDialog::open(shell);
        return qobject_cast<MusicInfoDialog *>(QWDialogHost::instance()->top());
    };
    auto label = [](QWidget *dialog, const QString &text) {
        for (auto *l : dialog->findChildren<QLabel *>())
            if (l->isVisible() && l->text() == text)
                return true;
        return false;
    };
    auto *detail = open("abc_42_9");
    if (!check("detail", detail && detail->findChild<QWTabBar *>()->count() == 2))
        return;
    auto *cover = detail->findChild<QWCoverBox *>();
    check("engine-art", cover && wait([&] { return !cover->coverPixmap().isNull(); }));
    auto *list = detail->findChild<QWListView *>();
    auto *model = list->model();
    auto *tabs = detail->findChild<QWTabBar *>();
    const int infoHeight = detail->height();
    catalog->setCurrentSourceId("other-source");
    tabs->setCurrentIndex(1);
    check("provider", catalog->currentSourceId() != source);
    check("pending", label(detail, "正在加载评论…") && !label(detail, "评论 · 0"));
    tabs->setCurrentIndex(0);
    tabs->setCurrentIndex(1);
    if (!check("read", wait([&] { return model->rowCount() == 7; })))
        return;
    catalog->setCurrentSourceId(source);
    check("total", label(detail, "评论 · 9"));
    check("read-only", !detail->findChild<QLineEdit *>()->isVisible());
    const auto names = model->roleNames();
    const auto role = [=](const char *name) { return model->index(0, 0).data(names.key(name)); };
    check("identity", role("cid") == "reader-0" && role("user") == "听众 0");
    check("text", role("content").toString().startsWith("第 0 条留言"));
    check("time", role("ctime").toLongLong() == 1735689600000LL);
    check("likes", role("likes") == 12 && role("likedByMe").toBool());
    check("avatar", role("avatar").toString().startsWith("data:image/"));
    pause(100);
    const auto row = [=](int i) { return list->visualRect(model->index(i, 0)); };
    // 2× offscreen 的逻辑屏高仅 400，信息页本身已到可见上限。
    auto *layer = detail->parentWidget();
    const QRect bounds(layer->mapToGlobal(QPoint()), layer->size());
    const int limit = bounds.intersected(shell->screen()->availableGeometry()).height() - 16;
    const int commentHeight = detail->height();
    auto *form = detail->findChild<QScrollArea *>();
    qInfo() << "[comm95] info/comment/limit/viewport" << infoHeight << commentHeight << limit
            << list->viewport()->size() << row(0) << row(1) << row(2) << row(3);
    check("expanded", commentHeight >= qMin(limit, infoHeight + 150) && commentHeight <= limit
          && list->viewport()->height() >= qMin(4 * row(0).height(), limit - 180)
          && form && !form->verticalScrollBar()->maximum()
          && shell->rect().contains(QRect(detail->mapTo(shell, QPoint()), detail->size())));
    check("emoji-height", row(0).height() > 0 && row(0).height() == row(1).height());
    check("four-lines", row(2).height() >= row(1).height() + 3 * 19
          && row(3).top() == row(2).bottom() + 1);
    check("auto-wrap", row(3).height() >= row(0).height() + 2 * 19);
    check("shot", shell->grab().save(dir + "/comments.png"));
    auto *bar = list->verticalScrollBar();
    check("can-scroll", bar->maximum() > 0);
    bar->setValue(bar->maximum());
    check("error", wait([&] { return label(detail, "评论加载失败，请重试"); }));
    check("retain", model->rowCount() == 7 && label(detail, "评论 · 9"));
    for (auto *b : detail->findChildren<QWButton *>())
        if (b->isVisible() && b->text() == "重试")
            b->click();
    check("retry", wait([&] { return model->rowCount() == 9; }));
    check("dedupe", model->index(7,0).data(names.key("cid")) == "reader-7"
                    && model->index(8,0).data(names.key("cid")) == "reader-8");
    tabs->setCurrentIndex(0);
    check("compact", wait([&] { return detail->height() == infoHeight; }));
    detail->reject();
    QPointer<MusicInfoDialog> late = open("late");
    late->findChild<QWTabBar *>()->setCurrentIndex(1);
    late->reject();
    // 下方 wait 使用嵌套循环，明确派发本层排队的 deleteLater。
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    check("released", !late);
    auto *empty = open("empty", true);
    check("direct", empty->findChild<QWTabBar *>()->currentIndex() == 1
          && wait([&] { return empty->height() == commentHeight
                                && empty->findChild<QWListView *>()->isVisible(); }));
    check("empty", wait([&] { return label(empty, "评论 · 0") && label(empty, "还没有评论，抢个沙发"); }));
    pause(550);
    check("late-ignored", !late && !empty->findChild<QWListView *>()->model()->rowCount());
    empty->reject();
    auto *unsupported = open("unsupported");
    unsupported->findChild<QWTabBar *>()->setCurrentIndex(1);
    check("unsupported", wait([&] { return label(unsupported, "该音源不支持此曲目的评论"); })
                         && !label(unsupported, "评论 · 0"));
    unsupported->reject();
}
