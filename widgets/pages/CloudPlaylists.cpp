// SPDX-License-Identifier: Apache-2.0

#include "CloudPlaylists.h"
#include "SongInfoText.h"

#include "CachedPage.h"
#include "api/MusicApiService.h"
#include "api/OnlineListModel.h"
#include "api/SourceCatalog.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWDialogs.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/controls/QWToolTip.h"

#include <QBoxLayout>
#include <QLabel>
#include <QGridLayout>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>

namespace {

void tipFailure(const SourceCatalog::Reply &r)
{
    QWTip::show(r.message.isEmpty() ? QStringLiteral("操作失败，请稍后重试") : r.message, 2);
}

QWLineEdit *makeInput(QWidget *parent, const QString &placeholder, const QString &initial = {})
{
    auto *edit = new QWLineEdit(parent);
    edit->setPlaceholderText(placeholder);
    if (!initial.isEmpty())
        edit->setText(initial);
    edit->setFocus();
    return edit;
}

} // namespace

void CloudPlaylists::pickAndAdd(QWidget *parent, const QStringList &trackIds,
                                const QString &sourceId)
{
    if (trackIds.isEmpty())
        return;
    const QString sid = sourceId.isEmpty() ? SourceCatalog::instance()->currentSourceId()
                                           : sourceId;
    if (sid.isEmpty()) {
        QWTip::show(QStringLiteral("没有可用的音源"), 2);
        return;
    }

    auto *d = new QWDialog(parent ? parent : nullptr);
    d->setTitle(QStringLiteral("加入云歌单"));
    auto *list = new QListWidget(d);
    list->setObjectName(QStringLiteral("navList"));
    list->setFixedSize(320, 300);
    QWOverlayScrollBar::attach(list);
    auto *hint = new QLabel(QStringLiteral("加载歌单…"), d);
    hint->setObjectName(QStringLiteral("pageHint"));
    d->contentLayout()->addWidget(hint);
    d->contentLayout()->addWidget(list);
    d->setConfirmOnly(QStringLiteral("关闭"));
    d->openInWindow();

    const QPointer<QWDialog> guard(d);
    const QPointer<QListWidget> listGuard(list);
    const QPointer<QLabel> hintGuard(hint);
    auto refresh = [guard, listGuard, hintGuard, trackIds, sid] {
        // 通过 playlists 请求用户歌单。
        SourceCatalog::instance()->request(
            sid, QStringLiteral("playlists"), {}, 15000,
            [guard, listGuard, hintGuard](const SourceCatalog::Reply &r) {
                if (!guard)
                    return;
                if (hintGuard)
                    hintGuard->hide();
                if (!listGuard)
                    return;
                listGuard->clear();
                if (!r.ok) {
                    tipFailure(r);
                    return;
                }
                // 插件可直接返回数组，也可将数组放在 playlists、list 或 info 字段中。
                QVariant value = r.value;
                QVariantList rows = value.toList();
                if (rows.isEmpty()) {
                    const QVariantMap m = value.toMap();
                    for (const QString &k : { QStringLiteral("playlists"),
                                              QStringLiteral("list"), QStringLiteral("info") }) {
                        rows = m.value(k).toList();
                        if (!rows.isEmpty())
                            break;
                    }
                }
                // 顶部内建「新建歌单」行（内建夹即收语义的云歌单版）；
                // 图标走 item icon 槽位 glyphIcon 位图（列表文本无 lucide 字体族）
                auto *createRow = new QListWidgetItem(QStringLiteral("新建歌单"), listGuard);
                createRow->setIcon(QWIcon::glyphIcon(
                    QStringLiteral("folder-plus"),
                    QWTheme::instance()->color(QWTheme::Role::Ink2), 16));
                createRow->setData(Qt::UserRole, QStringLiteral("__create__"));
                for (const QVariant &entry : rows) {
                    const QVariantMap pl = entry.toMap();
                    const QString id = pl.value(QStringLiteral("id")).toString();
                    if (id.isEmpty())
                        continue;
                    const QString name = pl.value(QStringLiteral("name")).toString();
                    const int count = pl.value(QStringLiteral("trackCount")).toInt();
                    auto *item = new QListWidgetItem(
                        QStringLiteral("%1  ·  %2 首").arg(name).arg(count), listGuard);
                    item->setData(Qt::UserRole, id);
                }
                if (listGuard->count() == 0) {
                    listGuard->addItem(QStringLiteral("还没有云歌单"));
                    return;
                }
            });
    };
    refresh();

    QObject::connect(list, &QListWidget::itemClicked, d, [guard, list, d, trackIds, sid, refresh](QListWidgetItem *item) {
        if (!guard)
            return;
        const QString id = item->data(Qt::UserRole).toString();
        if (id.isEmpty())
            return;
        if (id == QStringLiteral("__create__")) {
            create(d, sid, [d, trackIds, sid, refresh](const QString &newId) {
                if (newId.isEmpty())
                    return;
                // 建成即加入（弹窗内建夹即收语义）
                SourceCatalog::instance()->request(
                    sid, QStringLiteral("addToPlaylist"),
                    {{QStringLiteral("id"), newId}, {QStringLiteral("trackIds"), trackIds}},
                    15000, [sid](const SourceCatalog::Reply &r) {
                        if (r.ok) {
                            PageCache::instance()->playlistsChanged(sid);
                            QWTip::show(QStringLiteral("已加入新建歌单"), 0);
                        } else if (r.code != QLatin1String("signIn"))
                            tipFailure(r);
                    });
                d->reject();
            });
            return;
        }
        SourceCatalog::instance()->request(
            sid, QStringLiteral("addToPlaylist"),
            {{QStringLiteral("id"), id}, {QStringLiteral("trackIds"), trackIds}},
            15000, [d, sid](const SourceCatalog::Reply &r) {
                if (r.ok) {
                    PageCache::instance()->playlistsChanged(sid);
                    QWTip::show(QStringLiteral("已加入云歌单"), 0);
                    d->reject();
                } else if (r.code != QLatin1String("signIn")) {
                    tipFailure(r);
                }
            });
    });
}

void CloudPlaylists::removeTracks(QWidget *parent, const QString &playlistId,
                                  const QStringList &trackIds, const QString &successText)
{
    if (trackIds.isEmpty() || playlistId.isEmpty())
        return;
    QPointer<QWidget> guard(parent);
    const auto sid = SourceCatalog::instance()->currentSourceId();
    SourceCatalog::instance()->request(
        sid, QStringLiteral("removeFromPlaylist"),
        {{QStringLiteral("id"), playlistId}, {QStringLiteral("trackIds"), trackIds}}, 15000,
        [guard, successText, sid](const SourceCatalog::Reply &r) {
            if (r.ok)
                PageCache::instance()->playlistsChanged(sid);
            if (!guard)
                return;
            if (r.ok)
                QWTip::show(successText.isEmpty() ? QStringLiteral("已移出") : successText, 0);
            else if (r.code != QLatin1String("signIn"))
                tipFailure(r);
        });
}

void CloudPlaylists::moveTrack(QWidget *parent, const QString &playlistId, int from, int to,
                               const std::function<void(bool)> &onDone)
{
    if (playlistId.isEmpty() || from < 0 || to < 0 || from == to) {
        if (onDone)
            onDone(false);
        return;
    }
    Q_UNUSED(parent)
    SourceCatalog::instance()->request(
        SourceCatalog::instance()->currentSourceId(), QStringLiteral("movePlaylistTrack"),
        {{QStringLiteral("id"), playlistId}, {QStringLiteral("from"), from},
         {QStringLiteral("to"), to}}, 15000,
        [onDone](const SourceCatalog::Reply &r) {
            if (onDone)
                onDone(r.ok);
            if (!r.ok && r.code != QLatin1String("signIn"))
                tipFailure(r);
        });
}

void CloudPlaylists::create(QWidget *parent, const QString &sourceId,
                            const std::function<void(const QString &)> &onDone)
{
    auto *d = new QWDialog(parent);
    d->setTitle(QStringLiteral("新建云歌单"));
    auto *edit = makeInput(d, QStringLiteral("歌单名称"));
    d->contentLayout()->addWidget(edit);
    d->setButtons(QStringLiteral("创建"), QStringLiteral("取消"));
    const QPointer<QWDialog> guard(d);
    const QPointer<QWLineEdit> editGuard(edit);
    QObject::connect(d, &QWDialog::accepted, d, [guard, editGuard, sourceId, onDone] {
        if (!guard || !editGuard)
            return;
        const QString name = editGuard->text().trimmed();
        if (name.isEmpty())
            return;
        const QString sid = sourceId.isEmpty()
            ? SourceCatalog::instance()->currentSourceId() : sourceId;
        SourceCatalog::instance()->request(
            sid, QStringLiteral("createPlaylist"), {{QStringLiteral("name"), name}}, 15000,
            [guard, onDone, name, sid](const SourceCatalog::Reply &r) {
                if (r.ok)
                    PageCache::instance()->playlistsChanged(sid);
                if (!guard)
                    return;
                if (!r.ok) {
                    if (r.code != QLatin1String("signIn"))
                        tipFailure(r);
                    if (onDone)
                        onDone(QString());
                    return;
                }
                QWTip::show(QStringLiteral("已创建「%1」").arg(name), 0);
                // 插件回 {id} 或直接 id 字符串
                QString newId;
                const QVariantMap m = r.value.toMap();
                newId = m.value(QStringLiteral("id")).toString();
                if (newId.isEmpty())
                    newId = m.value(QStringLiteral("playlistId")).toString();
                if (newId.isEmpty())
                    newId = r.value.toString();
                if (onDone)
                    onDone(newId);
            });
    });
    d->openInWindow();
}

void CloudPlaylists::rename(QWidget *parent, const QString &sourceId, const QString &playlistId,
                            const QString &oldName, const std::function<void(bool)> &onDone)
{
    auto *d = new QWDialog(parent);
    d->setTitle(QStringLiteral("重命名云歌单"));
    auto *edit = makeInput(d, QStringLiteral("歌单名称"), oldName);
    edit->selectAll();
    d->contentLayout()->addWidget(edit);
    d->setButtons(QStringLiteral("保存"), QStringLiteral("取消"));
    const QPointer<QWDialog> guard(d);
    const QPointer<QWLineEdit> editGuard(edit);
    QObject::connect(d, &QWDialog::accepted, d, [guard, editGuard, sourceId, playlistId, onDone] {
        if (!guard || !editGuard)
            return;
        const QString name = editGuard->text().trimmed();
        if (name.isEmpty())
            return;
        const QString sid = sourceId.isEmpty()
            ? SourceCatalog::instance()->currentSourceId() : sourceId;
        SourceCatalog::instance()->request(
            sid, QStringLiteral("renamePlaylist"),
            {{QStringLiteral("id"), playlistId}, {QStringLiteral("name"), name}}, 15000,
            [guard, onDone, name, sid](const SourceCatalog::Reply &r) {
                if (r.ok)
                    PageCache::instance()->playlistsChanged(sid);
                if (!guard)
                    return;
                if (r.ok) {
                    QWTip::show(QStringLiteral("已重命名为「%1」").arg(name), 0);
                    if (onDone)
                        onDone(true);
                } else {
                    if (r.code != QLatin1String("signIn"))
                        tipFailure(r);
                    if (onDone)
                        onDone(false);
                }
            });
    });
    d->openInWindow();
}

void CloudPlaylists::remove(QWidget *parent, const QString &sourceId, const QString &playlistId,
                            const QString &name, const std::function<void(bool)> &onDone)
{
    QPointer<QWidget> guard(parent);
    QWDialog::confirm(
        QStringLiteral("删除云歌单"),
        QStringLiteral("确定删除云歌单「%1」？该操作不可撤销。").arg(name),
        [guard, sourceId, playlistId, onDone, name] {
            const QString sid = sourceId.isEmpty()
                ? SourceCatalog::instance()->currentSourceId() : sourceId;
            SourceCatalog::instance()->request(
                sid, QStringLiteral("deletePlaylist"), {{QStringLiteral("id"), playlistId}},
                15000, [guard, onDone, name, sid](const SourceCatalog::Reply &r) {
                    if (r.ok)
                        PageCache::instance()->playlistsChanged(sid);
                    if (!guard)
                        return;
                    if (r.ok) {
                        QWTip::show(QStringLiteral("已删除「%1」").arg(name), 0);
                        if (onDone)
                            onDone(true);
                    } else {
                        if (r.code != QLatin1String("signIn"))
                            tipFailure(r);
                        if (onDone)
                            onDone(false);
                    }
                });
        },
        QStringLiteral("删除"), true);
}

void CloudPlaylists::showSongInfo(QWidget *parent, const QVariantMap &row)
{
    auto *d = new QWDialog(parent);
    d->setTitle(QStringLiteral("歌曲信息"));
    auto *vl = d->contentLayout();

    auto *head = new QWidget(d);
    auto *hl = new QHBoxLayout(head);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->setSpacing(14);
    auto *cover = new QWCoverBox(head);
    cover->setFixedSize(72, 72);
    cover->setCornerRadius(14);
    cover->setSurfaceRole(QWTheme::Role::ChipBg);
    cover->setPlaceholder(QStringLiteral("disc"));
    cover->setGlyphPixelSize(24);
    const QString coverUrl = PageKit::resolveCoverUrl(
        row.value(QStringLiteral("cover")).toString(), 160);
    if (!coverUrl.isEmpty()) {
        const QPointer<QWCoverBox> coverGuard(cover);
        cover->setLoading(true);
        CoverLoader::instance()->fetch(coverUrl, 160,
                                       [coverGuard](const QPixmap &pm) {
            if (!coverGuard)
                return;
            coverGuard->setLoading(false);
            if (!pm.isNull())
                coverGuard->setCoverPixmap(pm);
        });
    }
    auto *title = songInfoText(head, row.value(QStringLiteral("title")).toString());
    QFont tf = title->font();
    tf.setPixelSize(16);
    tf.setWeight(QFont::DemiBold);
    title->setFont(tf);
    auto *artist = songInfoText(head, row.value(QStringLiteral("artist")).toString());
    artist->setStyleSheet(QStringLiteral("color: %1;")
                              .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
    auto *headCol = new QVBoxLayout;
    headCol->setContentsMargins(0, 0, 0, 0);
    headCol->setSpacing(6);
    headCol->addWidget(title);
    headCol->addWidget(artist);
    headCol->addStretch(1);
    hl->addWidget(cover);
    hl->addLayout(headCol, 1);
    vl->addWidget(head);

    // 歌曲信息字段包含音源标识，便于区分不同平台的同名曲目。
    const qint64 durSec = row.value(QStringLiteral("duration")).toLongLong();
    const int q = MusicApiService::instance()->soundQuality();
    const QList<QPair<QString, QString>> fields = {
        { QStringLiteral("歌手"), row.value(QStringLiteral("artist")).toString() },
        { QStringLiteral("专辑"), row.value(QStringLiteral("album")).toString() },
        { QStringLiteral("时长"),
          durSec > 0 ? PageKit::fmtDuration(durSec * 1000) : QString() },
        { QStringLiteral("音质"), q <= 0 ? QStringLiteral("标准")
            : q == 1 ? QStringLiteral("高") : QStringLiteral("无损/超高") },
        { QStringLiteral("来源"),
          MusicApiService::instance()->sourceNameOf(
              row.value(QStringLiteral("source")).toInt()) },
        { QStringLiteral("哈希"), row.value(QStringLiteral("hash")).toString() },
    };
    auto grid = new QGridLayout;
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);
    for (int r = 0; r < fields.size(); ++r) {
        auto *k = new QLabel(fields.at(r).first, d);
        k->setStyleSheet(QStringLiteral("color: %1;")
                             .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
        auto *v = songInfoValue(d, fields.at(r).second);
        grid->addWidget(k, r, 0, Qt::AlignLeft | Qt::AlignVCenter);
        v->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(v, r, 1);
    }
    vl->addLayout(grid);
    vl->addStretch(1);   // 富余高度沉底：行高恒内容高
    d->setConfirmOnly(QStringLiteral("关闭"));
    d->openInWindow(true);
}
