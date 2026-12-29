// SPDX-License-Identifier: Apache-2.0
// WANMUSIC_B3_DRIVER=local104:<dir> in the isolated local library fixture.
#include "widgets/local/FavoritePickerDialog.h"

namespace {
void checkLocalLikes(LocalLibraryContainer *page, const QString &dir)
{
    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "[local104] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
    };
    const auto settle = [] {
        QEventLoop loop;
        QTimer::singleShot(80, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto press = [](QWidget *w, QPoint pos) {
        QMouseEvent event(QEvent::MouseButtonPress, pos, w->mapToGlobal(pos),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(w, &event);
    };
    auto *library = page->aggregator();
    auto *store = LocalFavoritesStore::instance();
    auto *model = library->allModel();
    TrackTableView *songs = nullptr;
    for (auto *view : page->findChildren<TrackTableView *>())
        if (view->isVisible() && view->model() == model)
            songs = view;
    const auto row = model->trackAt(0);
    check("songs", songs && !row.path.isEmpty());
    if (!songs || row.path.isEmpty())
        return;
    FolderModel *playlists = nullptr;
    for (auto *folders : page->findChildren<FolderModel *>())
        if (folders->filterType() == "my")
            playlists = folders;
    check("empty-playlists", playlists && playlists->rowCount() == 0 && store->folders().size() == 1);
    auto *viewport = songs->viewport();
    const auto first = songs->visualRect(model->index(0));
    const auto heart = TrackTableView::actionRect(1, first).center();
    QMouseEvent move(QEvent::MouseMove, heart, viewport->mapToGlobal(heart),
                     Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &move);
    check("hover", songs->hoverIndex() == 0 && songs->hoverAction() == 1);
    press(viewport, heart);
    const auto raw = QUrl(row.path).toLocalFile();
    check("like-only", store->isLocalLiked(raw) && !store->isLocalFavorite(row.path)
          && library->likedCount() == 1 && library->likedModel()->trackAt(0).path == row.path);
    check("like-persisted", LocalFavoritesStore(nullptr).isLocalLiked(row.path));
    check("hover-shot", songs->grab().save(dir + "/heart.png"));

    const auto selectMenu = [&](const QString &name) {
        bool found = false;
        QObject scope;
        QTimer::singleShot(0, &scope, [&] {
            for (auto *menu : page->findChildren<QMenu *>()) {
                if (!menu->isVisible())
                    continue;
                for (auto *action : menu->actions()) {
                    if (action->text() == name) {
                        found = true;
                        action->trigger();
                        break;
                    }
                }
                menu->close();
            }
        });
        QContextMenuEvent event(QContextMenuEvent::Mouse, first.center(),
                                viewport->mapToGlobal(first.center()));
        QApplication::sendEvent(viewport, &event);
        return found;
    };
    check("menu-remove", selectMenu("从我喜欢的移除") && !store->isLocalLiked(raw)
          && !library->likedCount() && LocalFavoritesStore(nullptr).localLikes().isEmpty());
    check("menu-add", selectMenu("添加到我喜欢的") && store->isLocalLiked(raw)
          && library->likedCount() == 1 && !store->count());

    press(viewport, TrackTableView::actionRect(0, first).center());
    settle();
    auto *picker = qobject_cast<FavoritePickerDialog *>(QWDialogHost::instance()->top());
    check("picker", picker && picker->isVisible() && !picker->isWindow());
    if (!picker)
        return;
    for (auto *label : picker->findChildren<QLabel *>())
        if (label->text() == "新建收藏夹并收藏")
            press(label->parentWidget(), label->parentWidget()->rect().center());
    settle();
    auto *name = picker->findChild<QWLineEdit *>();
    QWButton *ok = nullptr;
    for (auto *button : picker->findChildren<QWButton *>())
        if (button->isVisible() && button->text() == "确定")
            ok = button;
    check("input", name && name->isVisible() && ok && !ok->isEnabled());
    if (!name || !ok)
        return;
    name->setText("  ");
    check("blank-disabled", !ok->isEnabled());
    name->setText("练习曲");
    check("confirm-layout", ok->isEnabled() && ok->parentWidget() == name->parentWidget()
          && ok->x() > name->geometry().right() && picker->grab().save(dir + "/confirm.png"));
    ok->click();
    settle();
    check("created", store->folders().size() == 2 && store->isLocalFavorite(raw)
          && store->folders().last().toMap().value("name") == "练习曲"
          && store->folders().last().toMap().value("count") == 1 && library->likedCount() == 1);
    page->showView(4);
    settle();
    TrackTableView *liked = nullptr;
    for (auto *view : page->findChildren<TrackTableView *>())
        if (view->isVisible() && view->model() == library->likedModel())
            liked = view;
    if (liked) {
        const auto rect = liked->visualRect(library->likedModel()->index(0));
        press(liked->viewport(), TrackTableView::actionRect(1, rect).center());
    }
    check("unlike-keeps-star", liked && !library->likedCount() && !store->isLocalLiked(raw)
          && store->isLocalFavorite(raw));
    page->openGroupDetail("album", row.groupAlbum());
    settle();
    int compact = 0;
    for (auto *button : page->findChildren<QWButton *>())
        if (button->isVisible() && button->isPill() && button->height() == 30
            && button->iconSize() == QSize(16, 16) && button->parentWidget()->layout()
            && qAbs(button->geometry().center().y()
                    - button->parentWidget()->layout()->contentsRect().center().y()) <= 1
            && (button->text() == "播放全部" || button->text() == "加入列表"))
            ++compact;
    check("header-buttons", compact == 2);
}
} // namespace
