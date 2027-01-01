// SPDX-License-Identifier: Apache-2.0
#include "widgets/pages/AccountPage.h"
#include "widgets/pages/MusicInfoDialog.h"
#include "widgets/pages/settings/PluginCard.h"

static void checkDelegateTips(ShellWindow *shell, const QString &dir)
{
    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "CHECK cells84" << name << (ok ? "= ok" : "= FAIL");
    };
    const QString primary = QStringLiteral("这里有超长的歌单名或评论者").repeated(8);
    const QString secondary = QStringLiteral("副标题及完整评论正文").repeated(14);
    auto info = std::make_unique<MusicInfoDialog>(shell);
    auto *comments = info->findChild<QWListView *>();
    auto *account = shell->findChild<AccountPage *>();
    QWListView *playlists = nullptr;
    if (account) {
        for (auto *list : account->findChildren<QWListView *>())
            if (list->inherits("SimpleRowList"))
                playlists = list;
    }
    check("delegate-source", comments && playlists);
    if (!comments || !playlists)
        return;
    QPointer<QAbstractItemDelegate> delegate = comments->itemDelegate();
    const auto visibleTip = []() -> QWToolTip * {
        for (auto *w : QApplication::topLevelWidgets())
            if (auto *tip = qobject_cast<QWToolTip *>(w); tip && tip->isVisible())
                return tip;
        return nullptr;
    };
    OnlineListModel songs;
    songs.append(QVariantMap{{"title", primary}, {"subtitle", secondary}});
    songs.append(QVariantMap{{"title", "晴日"}, {"subtitle", "3 首"}});
    QStandardItemModel text(2, 1);
    const auto names = comments->model()->roleNames();
    const int user = names.key("user");
    const int body = names.key("content");
    const int liked = names.key("likedByMe");
    check("roles", user && body && liked && user != body);
    text.setData(text.index(0, 0), primary, user);
    text.setData(text.index(0, 0), secondary, body);
    text.setData(text.index(1, 0), "小明", user);
    text.setData(text.index(1, 0), QStringLiteral("两行可完整显示").repeated(5), body);
    for (bool comment : {true, false}) {
        const QString kind = comment ? "comment-" : "playlist-";
        QWListView list(shell);
        list.setGeometry(80, 120, 400, 116);
        list.setUniformItemSizes(!comment);
        list.setModel(comment ? static_cast<QAbstractItemModel *>(&text) : &songs);
        list.setItemDelegate((comment ? comments : playlists)->itemDelegate());
        list.show();
        list.raise();
        QApplication::processEvents();
        auto query = [&list, visibleTip](int x, int y) {
            QWToolTip::hide();
            auto *vp = list.viewport();
            const QPoint pos(x, y);
            QHelpEvent help(QEvent::ToolTip, pos, vp->mapToGlobal(pos));
            QApplication::sendEvent(vp, &help);
            QEventLoop loop;
            QTimer::singleShot(35, &loop, &QEventLoop::quit);
            loop.exec();
            if (auto *tip = visibleTip())
                return tip->accessibleName();
            return QString();
        };
        check(kind + "title", query(96, 16) == primary);
        if (comment) {
            const int heart = list.viewport()->width() - 64;
            check(kind + "like", query(heart, 22) == "点赞");
            text.setData(text.index(0, 0), true, liked);
            check(kind + "unlike", query(heart, 22) == "取消点赞");
            // 评论正文已按内容撑开。作者仍有省略提示，正文不应再叠加冗余浮窗。
            check(kind + "unabridged", list.visualRect(text.index(0, 0)).height() > list.height()
                  && query(88, 62).isEmpty() && query(96, 16) == primary);
        } else {
            check(kind + "subtitle", query(88, 46) == secondary);
        }
        auto *tip = visibleTip();
        check(kind + "shot", tip && tip->grab().save(dir + "/" + kind + "tip.png")
              && list.grab().save(dir + "/" + kind + "list.png"));
        auto *bar = list.verticalScrollBar();
        bar->setValue(bar->maximum());
        check(kind + "scroll-dismiss", bar->value() > 0 && !visibleTip());
        if (comment)
            check("wrapped-uncut", query(96, list.visualRect(text.index(1, 0)).top() + 46).isEmpty());
        bar->setValue(0);
        check(kind + "cover", query(26, 22).isEmpty());
        check(kind + "short", query(85, list.visualRect(list.model()->index(1, 0)).y() + 16).isEmpty());
    }
    QWToolTip::hide();
    info.reset();
    check("delegate-released", !delegate);

    // 社区展示名称可能与仓库标识不同。空头像不会请求远端。
    const QString repo = "fixture/preview";
    PluginCard card(PluginCard::Kind::Community,
                    {{"name", primary}, {"owner", secondary}, {"repo", repo}}, shell);
    card.resize(310, 84);
    card.show();
    QApplication::processEvents();
    bool completeLink = false;
    for (auto *label : card.findChildren<QLabel *>()) {
        if (label->accessibleName() == primary)
            completeLink = label->text().contains("…") && label->toolTip().contains(primary)
                           && label->toolTip().contains(repo);
    }
    check("community-link", completeLink);
}
