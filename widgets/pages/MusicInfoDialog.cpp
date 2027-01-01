// SPDX-License-Identifier: Apache-2.0

#include "MusicInfoDialog.h"
#include "SongInfoText.h"

#include "PageKit.h"
#include "RowText.h"

#include "api/MusicApiService.h"
#include "api/MygoConvert.h"
#include "api/SourceCatalog.h"
#include "cpp/MediaIdentity.h"
#include "cpp/playback/Playback.h"
#include "widgets/controls/QWContextMenu.h"
#include "widgets/controls/QWElidedLabel.h"
#include "widgets/controls/QWCoverBox.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWToolTip.h"

#include <QAbstractListModel>
#include <QBoxLayout>
#include <QCursor>
#include <QDateTime>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPointer>
#include <QSet>
#include <QStackedWidget>
#include <QTabBar>
#include <QTextLayout>

// 评论行模型（本地）：读链路回包拷贝 + 发送插队（prepend）+ 点赞乐观置位。
struct CommentRow
{
    QString id;
    QString user;
    QString avatar;
    QString content;
    qint64 time = 0;
    int likes = 0;
    bool likedByMe = false;
    bool mine = false;

    static CommentRow fromPlugin(const QVariantMap &raw)
    {
        const auto m = MygoConvert::comment(raw);
        return {m.value("id").toString(), m.value("user").toString(),
                m.value("avatar").toString(), m.value("content").toString(),
                m.value("time").toLongLong(), m.value("liked").toInt(),
                m.value("likedByMe").toBool()};
    }
};

class CommentModel final : public QAbstractListModel
{
    Q_OBJECT
public:
    explicit CommentModel(QObject *parent = nullptr)
        : QAbstractListModel(parent)
    {
    }

    enum Role { IdRole = Qt::UserRole + 1, UserRole2, AvatarRole, ContentRole, TimeRole,
                LikesRole, LikedRole, MineRole };

    int rowCount(const QModelIndex &parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : m_rows.size();
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() >= m_rows.size())
            return {};
        const CommentRow &r = m_rows.at(index.row());
        switch (role) {
        case IdRole: return r.id;
        case UserRole2: return r.user;
        case AvatarRole: return r.avatar;
        case ContentRole: return r.content;
        case TimeRole: return r.time;
        case LikesRole: return r.likes;
        case LikedRole: return r.likedByMe;
        case MineRole: return r.mine;
        default: return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return { { IdRole, "cid" }, { UserRole2, "user" }, { AvatarRole, "avatar" },
                 { ContentRole, "content" }, { TimeRole, "ctime" }, { LikesRole, "likes" },
                 { LikedRole, "likedByMe" }, { MineRole, "mine" } };
    }

    // 新评论可能把上一页的尾行挤到下页。按 ID 去重，保留已加载行的滚动位置。
    bool appendPage(const QVariantList &items, const QString &myName)
    {
        QList<CommentRow> rows;
        rows.reserve(items.size());
        for (const auto &item : items) {
            auto row = CommentRow::fromPlugin(item.toMap());
            if (!row.id.isEmpty() && m_ids.contains(row.id))
                continue;
            if (!row.id.isEmpty())
                m_ids.insert(row.id);
            row.mine = !myName.isEmpty() && row.user == myName;
            rows.append(row);
        }
        if (rows.isEmpty())
            return false;
        beginInsertRows({}, m_rows.size(), m_rows.size() + rows.size() - 1);
        m_rows.append(rows);
        endInsertRows();
        return true;
    }

    bool prependRow(const CommentRow &row)
    {
        if (!row.id.isEmpty()) {
            if (m_ids.contains(row.id))
                return false;
            m_ids.insert(row.id);
        }
        beginInsertRows({}, 0, 0);
        m_rows.prepend(row);
        endInsertRows();
        return true;
    }

    void removeRow(int row)
    {
        if (row < 0 || row >= m_rows.size())
            return;
        beginRemoveRows({}, row, row);
        m_ids.remove(m_rows.at(row).id);
        m_rows.removeAt(row);
        endRemoveRows();
    }

    bool flipLike(int row)   // 乐观置位；返回新状态
    {
        if (row < 0 || row >= m_rows.size())
            return false;
        m_rows[row].likedByMe = !m_rows[row].likedByMe;
        m_rows[row].likes += m_rows[row].likedByMe ? 1 : -1;
        if (m_rows[row].likes < 0)
            m_rows[row].likes = 0;
        const QModelIndex idx = index(row);
        emit dataChanged(idx, idx, { LikesRole, LikedRole });
        return m_rows[row].likedByMe;
    }

    void setLiked(int row, bool liked)   // 回滚用
    {
        if (row < 0 || row >= m_rows.size())
            return;
        m_rows[row].likes += liked ? 1 : -1;
        m_rows[row].likedByMe = liked;
        if (m_rows[row].likes < 0)
            m_rows[row].likes = 0;
        const QModelIndex idx = index(row);
        emit dataChanged(idx, idx, { LikesRole, LikedRole });
    }

private:
    QList<CommentRow> m_rows;
    QSet<QString> m_ids;
};

// 评论行委托：头像 + 作者 + 时间 + 内容 + 点赞（行内交互经视图命中转发）。
class CommentDelegate final : public QAbstractItemDelegate
{
public:
    using QAbstractItemDelegate::QAbstractItemDelegate;

    static constexpr int bodyTop = 40;
    static constexpr int bodyLeft = 54;
    static constexpr int bodyRight = 14;

    static QRect likeRect(const QRect &row)
    {
        return {row.right() - 82, row.y() + 6, 82, 32};
    }

    static PageKit::RowText authorField(const QStyleOptionViewItem &opt, const QModelIndex &idx)
    {
        QFont font = opt.font;
        font.setPixelSize(12);
        font.setWeight(QFont::DemiBold);
        return {{opt.rect.x() + bodyLeft, opt.rect.y() + 10, opt.rect.width() - 140, 16},
                font, idx.data(CommentModel::UserRole2).toString(), false};
    }

    // 同一份断行规则负责测高和绘制。每行以正文基准字体的固定步长排版，
    // emoji 回退字体只影响本行字形，不改变下一行的位置。保留用户手动换行。
    static int layoutBody(const QModelIndex &idx, QFont font, int width,
                          QPainter *p = nullptr, const QPoint &origin = {})
    {
        font.setPixelSize(13);
        font.setWeight(QFont::Normal);
        const int step = qMax(QFontMetrics(font).height(), qRound(font.pixelSize() * 1.55));
        QString text = idx.data(CommentModel::ContentRole).toString();
        text.replace("\r\n", "\n").replace('\r', QChar::LineSeparator).replace('\n', QChar::LineSeparator);
        QTextLayout layout(text, font);
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(option);
        layout.beginLayout();
        int height = 0;
        while (true) {
            auto line = layout.createLine();
            if (!line.isValid())
                break;
            line.setLineWidth(qMax(1, width - bodyLeft - bodyRight));
            line.setPosition(QPointF(0, height + (step - line.height()) / 2));
            height += step;
        }
        layout.endLayout();
        if (p)
            layout.draw(p, origin + QPoint(bodyLeft, bodyTop));
        return height;
    }

    bool helpEvent(QHelpEvent *event, QAbstractItemView *view, const QStyleOptionViewItem &opt,
                   const QModelIndex &idx) override
    {
        const QRect box = likeRect(opt.rect);
        if (event->type() == QEvent::ToolTip && idx.isValid() && box.contains(event->pos())) {
            const bool liked = idx.data(CommentModel::LikedRole).toBool();
            QWToolTip::showForRect(view->viewport(), box, liked ? tr("取消点赞") : tr("点赞"),
                                   event->globalPos());
            return true;
        }
        return authorField(opt, idx).help(event, view)
               || QAbstractItemDelegate::helpEvent(event, view, opt, idx);
    }

    void paint(QPainter *p, const QStyleOptionViewItem &opt,
               const QModelIndex &idx) const override
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        QWTheme *t = QWTheme::instance();
        const QRect rc = opt.rect;
        const bool hovered = opt.state & QStyle::State_MouseOver;
        if (hovered)
            p->fillRect(rc, t->color(QWTheme::Role::Hover));

        const auto author = authorField(opt, idx);
        const qint64 ts = idx.data(CommentModel::TimeRole).toLongLong();
        const int likes = idx.data(CommentModel::LikesRole).toInt();
        const bool liked = idx.data(CommentModel::LikedRole).toBool();

        // 使用列表共享封面缓存，缺图和加载时回退首字符。
        const QRect av(rc.x() + 12, rc.y() + 10, 32, 32);
        QPainterPath ap;
        ap.addEllipse(av);
        p->fillPath(ap, t->color(QWTheme::Role::Raised));
        p->setPen(t->color(QWTheme::Role::Line));
        p->drawPath(ap);
        QFont f = p->font();
        f.setPixelSize(14);
        p->setFont(f);
        p->setPen(t->color(QWTheme::Role::Ink2));
        const auto avatar = CoverLoader::instance()->forPaint(
            idx.data(CommentModel::AvatarRole).toString(), {av.width() * 3, av.width()}, opt.widget, idx);
        if (avatar.isNull()) {
            p->drawText(av, Qt::AlignCenter, author.text.left(1).toUpper());
        } else {
            p->save();
            p->setClipPath(ap, Qt::IntersectClip);
            p->setRenderHint(QPainter::SmoothPixmapTransform);
            p->drawPixmap(av, avatar);
            p->restore();
        }

        author.draw(p, t->color(QWTheme::Role::Ink));
        // 时间
        f.setPixelSize(11);
        p->setFont(f);
        p->setPen(t->color(QWTheme::Role::Ink2));
        const QString when = ts > 0
            ? QDateTime::fromMSecsSinceEpoch(ts).toString(QStringLiteral("yyyy-MM-dd"))
            : QString();
        p->drawText(QRect(rc.x() + 54, rc.y() + 24, rc.width() - 140, 14), Qt::AlignVCenter, when);
        p->setPen(t->color(QWTheme::Role::Ink));
        layoutBody(idx, opt.font, rc.width(), p, rc.topLeft());

        QFont hf = f;
        hf.setFamily(QWIcon::fontFamily());
        hf.setPixelSize(13);
        p->setFont(hf);
        p->setPen(t->color(liked ? QWTheme::Role::Accent : QWTheme::Role::Ink2));
        const QString heart = QWIcon::glyph(QStringLiteral("heart"));
        const QString count = likes > 0 ? QString::number(likes) : QString();
        p->drawText(QRect(rc.right() - 74, rc.y() + 12, 22, 20), Qt::AlignCenter, heart);
        if (liked)   // 实心近似
            p->drawText(QRect(rc.right() - 73, rc.y() + 13, 20, 18), Qt::AlignCenter, heart);
        p->setFont(f);
        p->drawText(QRect(rc.right() - 50, rc.y() + 12, 40, 20), Qt::AlignVCenter, count);

        p->setPen(t->color(QWTheme::Role::Line));
        p->drawLine(rc.x(), rc.bottom(), rc.x() + rc.width(), rc.bottom());
        p->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &idx) const override
    {
        const auto *view = qobject_cast<const QAbstractItemView *>(opt.widget);
        const int width = view ? view->viewport()->width() : opt.rect.width();
        return {width, bodyTop + layoutBody(idx, opt.font, width) + 10};
    }
};

// 只增加评论页的期望高度；外层 QWDialog 仍按可见工作区收缩，列表内部滚动。
class MusicInfoPages final : public QStackedWidget
{
public:
    using QStackedWidget::QStackedWidget;

    QSize sizeHint() const override
    {
        auto hint = QStackedWidget::sizeHint();
        if (currentIndex() == 1)
            hint.setHeight(qMax(hint.height(), 560));
        return hint;
    }

    QSize minimumSizeHint() const override
    {
        // 小屏下只让评论列表滚动，避免隐藏的信息页撑大表单形成两层滚动。
        auto hint = QStackedWidget::minimumSizeHint();
        if (currentIndex() == 1)
            hint.setHeight(currentWidget()->minimumSizeHint().height());
        return hint;
    }

    int heightForWidth(int width) const override
    {
        const int natural = QStackedWidget::heightForWidth(width);
        return currentIndex() == 1 ? qMax(natural, sizeHint().height()) : natural;
    }
};

MusicInfoDialog::MusicInfoDialog(QWidget *parent)
    : QWDialog(parent)
{
    m_tabs = new QWTabBar(this);
    m_tabs->addTab_(tr("歌曲信息"));
    m_tabs->addTab_(tr("评论"));
    m_pages = new MusicInfoPages(this);
    buildInfoTab();
    buildCommentsTab();
    contentLayout()->addWidget(m_tabs);
    contentLayout()->addWidget(m_pages, 1);
    contentLayout()->setSpacing(8);
    connect(m_tabs, &QTabBar::currentChanged, this, &MusicInfoDialog::onTabChanged);
    setConfirmOnly(QStringLiteral("关闭"));
}

void MusicInfoDialog::open(QWidget *parent)
{
    openAt(parent, false);
}

void MusicInfoDialog::openComments(QWidget *parent)
{
    openAt(parent, true);
}

void MusicInfoDialog::openAt(QWidget *parent, bool comments)
{
    Playback *pb = Playback::create(nullptr, nullptr);
    const QString hash = pb->musicHash();
    if (hash.isEmpty()) {
        QWTip::show(QStringLiteral("没有正在播放的歌曲"), 1);
        return;
    }
    auto *d = new MusicInfoDialog(parent);
    d->m_hash = hash;
    const int source = pb->musicSource();
    if (source > 0)
        d->m_sourceId = MediaIdentity::providerId(source);
    d->m_title->setText(pb->musicTitle());
    d->m_artist->setText(pb->musicArtist());
    d->m_hashLabel->setText(pb->musicHash());

    if (d->m_sourceId.isEmpty()) {
        d->m_tabs->removeTab(1);
    } else {
        d->updateCommentActions();
        connect(SourceCatalog::instance(), &SourceCatalog::changed, d,
                &MusicInfoDialog::updateCommentActions);
    }

    // 队列镜像可能比正在播放的曲目先切换。只使用同源且完整 ID 一致的队列封面。
    QVariantMap cur = pb->queue()->get(pb->queue()->playListIndex());
    if (cur.value("source").toInt() != source || cur.value("path").toString() != hash)
        cur.clear();
    AudioEngine *eng = pb->player();
    QString album = cur.value(QStringLiteral("album")).toString();
    if (album.isEmpty() && eng)
        album = eng->album();
    d->m_album->setText(album);
    if (eng) {
        const qint64 durMs = eng->duration();
        d->m_durationLabel->setText(durMs > 0 ? PageKit::fmtDuration(durMs) : QString());
        QString fmt = eng->mediaType();
        if (fmt.isEmpty())
            fmt = eng->codecName();
        d->m_formatLabel->setText(fmt);
        const int kbps = eng->bitRate();
        d->m_bitrateLabel->setText(kbps > 0 ? QStringLiteral("%1 kbps").arg(kbps) : QString());
    }
    d->m_sourceLabel->setText(
        MusicApiService::instance()->sourceNameOf(source));
    const int q = MusicApiService::instance()->soundQuality();
    d->m_qualityLabel->setText(q <= 0 ? QStringLiteral("标准")
        : q == 1 ? QStringLiteral("高") : QStringLiteral("无损/超高"));
    QString cover = cur.value(QStringLiteral("cover")).toString();
    if (cover.isEmpty() && eng)
        cover = eng->urlStr();
    if (cover == QLatin1String("qrc:/WanMusic/resources/app/rainbowMusicIcon.jpg"))
        cover.clear();
    d->m_cover->setCoverSource(cover, CoverSize::Compact);

    // 首次布局前选中目标页，避免快速回包时沿用信息页的高度。
    // 对话框挂入窗口后才请求，确保同步报错也能显示重试入口。
    if (comments && d->m_tabs->count() > 1)
        d->m_tabs->setCurrentIndex(1);
    d->openInWindow(true);
    if (d->isVisible() && d->m_tabs->currentIndex() == 1)
        d->loadCommentsPage();
}

void MusicInfoDialog::buildInfoTab()
{
    auto *info = new QWidget(this);
    auto *vl = new QVBoxLayout(info);
    vl->setContentsMargins(0, 8, 0, 0);
    vl->setSpacing(14);

    auto *head = new QWidget(info);
    auto *hl = new QHBoxLayout(head);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->setSpacing(16);
    m_cover = new QWCoverBox(head);
    m_cover->setFixedSize(96, 96);
    m_cover->setCornerRadius(10);
    m_cover->setSurfaceRole(QWTheme::Role::ChipBg);
    m_cover->setPlaceholder(QStringLiteral("disc"));
    m_cover->setGlyphPixelSize(30);

    m_title = songInfoText(head);
    QFont tf = m_title->font();
    tf.setPixelSize(16);
    tf.setWeight(QFont::DemiBold);
    m_title->setFont(tf);
    m_artist = songInfoText(head);
    m_artist->setStyleSheet(QStringLiteral("color: %1;")
                                .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
    auto *headCol = new QVBoxLayout;
    headCol->setContentsMargins(0, 0, 0, 0);
    headCol->setSpacing(6);
    headCol->addWidget(m_title);
    headCol->addWidget(m_artist);
    headCol->addStretch(1);
    hl->addWidget(m_cover);
    hl->addLayout(headCol, 1);
    vl->addWidget(head);

    // 信息行：label（次级墨）左 + 值（可选中复制）右，同一行垂直居中
    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);
    int r = 0;
    const auto addRow = [this, grid, &r](const QString &k, QLabel *v) {
        auto *key = new QLabel(k, this);
        key->setStyleSheet(QStringLiteral("color: %1;")
                               .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
        grid->addWidget(key, r, 0, Qt::AlignLeft | Qt::AlignVCenter);
        v->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(v, r, 1);
        ++r;
    };
    m_album = songInfoValue(info);
    m_durationLabel = new QLabel(info);
    m_formatLabel = new QWElidedLabel(info);
    m_bitrateLabel = new QLabel(info);
    m_hashLabel = songInfoValue(info);
    m_qualityLabel = new QLabel(info);
    m_sourceLabel = new QWElidedLabel(info);
    addRow(tr("专辑"), m_album);
    addRow(tr("时长"), m_durationLabel);
    addRow(tr("格式"), m_formatLabel);
    addRow(tr("码率"), m_bitrateLabel);
    addRow(tr("音质"), m_qualityLabel);
    addRow(tr("音源"), m_sourceLabel);
    addRow(tr("哈希"), m_hashLabel);
    vl->addLayout(grid);
    vl->addStretch(1);   // 富余高度沉底：行高恒内容高
    m_pages->addWidget(info);
}

void MusicInfoDialog::buildCommentsTab()
{
    auto *box = new QWidget(this);
    auto *vl = new QVBoxLayout(box);
    vl->setContentsMargins(0, 8, 0, 0);
    vl->setSpacing(8);

    auto *top = new QWidget(box);
    auto *tl = new QHBoxLayout(top);
    tl->setContentsMargins(0, 0, 0, 0);
    m_countLabel = new QLabel(tr("评论"), top);
    m_countLabel->setObjectName(QStringLiteral("pageHint"));
    tl->addWidget(m_countLabel);
    tl->addStretch(1);
    m_moreBtn = QWButton::ghost(tr("加载更多"), top);
    m_moreBtn->hide();
    tl->addWidget(m_moreBtn);
    connect(m_moreBtn, &QWButton::clicked, this, &MusicInfoDialog::loadCommentsPage);
    vl->addWidget(top);

    m_commentModel = new CommentModel(this);
    m_commentView = new QWListView(box);
    m_commentView->setUniformItemSizes(false);
    m_commentView->setResizeMode(QListView::Adjust);
    m_commentView->setModel(m_commentModel);
    m_commentView->setItemDelegate(new CommentDelegate(m_commentView));
    vl->addWidget(m_commentView, 1);

    m_inputRow = new QWidget(box);
    auto *il = new QHBoxLayout(m_inputRow);
    il->setContentsMargins(0, 0, 0, 0);
    il->setSpacing(8);
    m_input = new QLineEdit(m_inputRow);
    QWContextMenu::installOn(m_input);
    m_sendBtn = QWButton::primary(QStringLiteral("发送"), m_inputRow);
    m_sendBtn->setIcon(QWIcon::iconPixmap(QStringLiteral("share"), Qt::white, 14));
    il->addWidget(m_input, 1);
    il->addWidget(m_sendBtn);
    vl->addWidget(m_inputRow);

    m_commentEmpty = new QLabel(box);
    m_commentEmpty->setObjectName(QStringLiteral("pageHint"));
    m_commentEmpty->setAlignment(Qt::AlignCenter);
    m_commentEmpty->setTextFormat(Qt::PlainText);
    // 空态都是单行短提示。启用自动换行会令整个堆栈改走内容高度，
    // 在收到空结果或不支持的回包时丢掉评论列表预留的高度。
    m_commentEmpty->hide();
    vl->addWidget(m_commentEmpty);

    m_pages->addWidget(box);

    connect(m_commentView, &QWListView::atEndChanged, this, [this](bool atEnd) {
        if (atEnd && m_more)
            loadCommentsPage();
    });
    connect(m_sendBtn, &QAbstractButton::clicked, this, &MusicInfoDialog::sendComment);
    connect(m_input, &QLineEdit::returnPressed, this, &MusicInfoDialog::sendComment);
    connect(m_commentView, &QAbstractItemView::clicked, this, [this](const QModelIndex &idx) {
        // 右侧点赞热区命中才触发
        const QPoint pos = m_commentView->viewport()->mapFromGlobal(QCursor::pos());
        const QRect row = m_commentView->visualRect(idx);
        if (CommentDelegate::likeRect(row).contains(pos))
            toggleCommentLike(idx.row());
    });
    // 右键：自己的评论可删除（痕迹清理路径）
    m_commentView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_commentView, &QWidget::customContextMenuRequested, this,
            [this](const QPoint &pos) {
                const QModelIndex idx = m_commentView->indexAt(pos);
                if (!idx.isValid() || !idx.data(CommentModel::MineRole).toBool()
                    || !exports("deleteComment"))
                    return;
                auto *menu = new QWContextMenu(m_commentView);
                menu->addItem("trash", tr("删除这条评论"), [this, item = QPersistentModelIndex(idx)] {
                    if (item.isValid())
                        deleteComment(item.row());
                });
                menu->popupAt(m_commentView->viewport()->mapToGlobal(pos));
            });
}

void MusicInfoDialog::onTabChanged(int index)
{
    m_pages->setCurrentIndex(index);
    m_pages->updateGeometry();
    contentLayout()->invalidate();
    if (index == 1 && isVisible() && !m_loaded)
        loadCommentsPage();
}

bool MusicInfoDialog::exports(const QString &method) const
{
    const auto info = SourceCatalog::instance()->sourceInfo(m_sourceId);
    return info.value("enabled").toBool() && info.value("exports").toStringList().contains(method);
}

void MusicInfoDialog::updateCommentActions()
{
    m_inputRow->setVisible(exports("postComment"));
    m_input->setPlaceholderText(!exports("signIn") || SourceCatalog::instance()->isSignedIn(m_sourceId)
        ? tr("说点什么…") : tr("说点什么…（登录后发送）"));
}

bool MusicInfoDialog::ensureSignedIn()
{
    if (!exports("signIn") || SourceCatalog::instance()->isSignedIn(m_sourceId))
        return true;
    PageKit::promptSignIn(m_sourceId);
    return false;
}

void MusicInfoDialog::updateCommentCount()
{
    m_total = qMax(m_total, m_commentModel->rowCount());
    m_countLabel->setText(tr("评论 · %1").arg(m_total));
    m_commentEmpty->setText(tr("还没有评论，抢个沙发"));
    m_commentEmpty->setVisible(m_commentModel->rowCount() == 0);
}

void MusicInfoDialog::loadCommentsPage()
{
    if (m_loading || m_hash.isEmpty() || m_sourceId.isEmpty())
        return;
    m_loading = true;
    m_moreBtn->setEnabled(false);
    m_commentEmpty->hide();
    if (!m_loaded)
        m_countLabel->setText(tr("正在加载评论…"));

    // 按对话框快照读取。只消费本次回包，不与其他窗口或 QML 共享分页模型。
    auto *catalog = SourceCatalog::instance();
    const int offset = m_commentModel->rowCount();
    catalog->request(m_sourceId, "comments", {{"trackId", m_hash}, {"offset", offset}}, 20000,
        [self = QPointer<MusicInfoDialog>(this), catalog](const SourceCatalog::Reply &reply) {
            if (!self || self->isHidden())
                return;
            self->m_moreBtn->setEnabled(true);
            const auto value = reply.value.toMap();
            const auto items = MygoConvert::pickList(reply.value, {"comments", "list", "info"});
            const bool page = reply.value.typeId() == QMetaType::QVariantMap
                || reply.value.typeId() == QMetaType::QVariantList;
            const bool missingRows = items.isEmpty() && value.value("total").toInt() > 0
                && self->m_commentModel->rowCount() == 0;
            if (!reply.ok || !page || missingRows) {
                const bool unsupported = reply.code == "unsupported";
                if (!self->m_loaded)
                    self->m_countLabel->setText(tr("评论"));
                self->m_commentEmpty->setText(unsupported ? tr("该音源不支持此曲目的评论")
                    : reply.code == "signIn" ? tr("登录后可查看评论") : tr("评论加载失败，请重试"));
                self->m_commentEmpty->show();
                self->m_moreBtn->setText(tr("重试"));
                self->m_moreBtn->setVisible(!unsupported);
                self->m_more = false;
                self->m_loading = false;
                return;
            }
            const auto info = catalog->sourceInfo(self->m_sourceId);
            if (!info.contains("exports"))
                catalog->refresh();
            const bool appended = self->m_commentModel->appendPage(items, info.value("nickname").toString());
            self->m_loaded = true;
            self->m_more = appended && value.value("more").toBool();
            self->m_moreBtn->setText(tr("加载更多"));
            self->m_moreBtn->setVisible(self->m_more);
            self->m_total = value.value("total", self->m_total).toInt();
            self->updateCommentCount();
            self->m_loading = false;
        });
}

void MusicInfoDialog::sendComment()
{
    const QString text = m_input->text().trimmed();
    if (text.isEmpty() || !m_sendBtn->isEnabled() || !exports("postComment"))
        return;
    if (!ensureSignedIn())
        return;
    m_sendBtn->setEnabled(false);
    QPointer<MusicInfoDialog> self(this);
    SourceCatalog::instance()->request(
        m_sourceId, QStringLiteral("postComment"),
        {{QStringLiteral("trackId"), m_hash}, {QStringLiteral("text"), text}}, 20000,
        [self, text](const SourceCatalog::Reply &r) {
            if (!self)
                return;
            self->m_sendBtn->setEnabled(true);
            if (!r.ok) {
                if (r.code != QLatin1String("signIn"))
                    QWTip::show(r.message.isEmpty() ? QStringLiteral("发送失败，请稍后重试")
                                                    : r.message, 2);
                return;
            }
            // 提交成功后将评论插入列表头部并更新计数。
            CommentRow row = CommentRow::fromPlugin(r.value.toMap());
            if (row.content.isEmpty())
                row.content = text;
            if (row.time <= 0)
                row.time = QDateTime::currentMSecsSinceEpoch();
            row.mine = true;
            if (self->m_commentModel->prependRow(row))
                ++self->m_total;
            self->updateCommentCount();
            if (self->m_input->text().trimmed() == text)
                self->m_input->clear();
            QWTip::show(QStringLiteral("评论已发布"), 0);
        });
}

void MusicInfoDialog::toggleCommentLike(int row)
{
    if (!exports("likeComment") || !ensureSignedIn())
        return;
    const QPersistentModelIndex item = m_commentModel->index(row);
    const QString commentId = item.data(CommentModel::IdRole).toString();
    if (commentId.isEmpty())
        return;
    // 先更新界面，失败时回滚。
    const bool target = m_commentModel->flipLike(row);
    QPointer<MusicInfoDialog> self(this);
    SourceCatalog::instance()->request(
        m_sourceId, QStringLiteral("likeComment"),
        {{QStringLiteral("trackId"), m_hash}, {QStringLiteral("commentId"), commentId},
         {QStringLiteral("on"), target}}, 15000,
        [self, item, target](const SourceCatalog::Reply &r) {
            if (!self || !item.isValid() || r.ok || item.data(CommentModel::LikedRole).toBool() != target)
                return;
            self->m_commentModel->setLiked(item.row(), !target);
            if (r.code != QLatin1String("signIn"))
                QWTip::show(r.message.isEmpty()
                                ? QStringLiteral("点赞失败，已回退")
                                : r.message, 2);
        });
}

void MusicInfoDialog::deleteComment(int row)
{
    const QPersistentModelIndex item = m_commentModel->index(row);
    const QString commentId = item.data(CommentModel::IdRole).toString();
    if (commentId.isEmpty()) {
        QWTip::show(QStringLiteral("该评论缺少 id，无法删除"), 1);
        return;
    }
    QPointer<MusicInfoDialog> self(this);
    QWDialog::confirm(tr("删除评论"), QStringLiteral("确定删除这条评论？"), [self, item, commentId] {
        if (!self || !item.isValid())
            return;
        SourceCatalog::instance()->request(
            self->m_sourceId, QStringLiteral("deleteComment"),
            {{QStringLiteral("trackId"), self->m_hash},
             {QStringLiteral("commentId"), commentId}}, 15000,
            [self, item, commentId](const SourceCatalog::Reply &r) {
                if (!self || !item.isValid())
                    return;
                if (r.ok) {
                    self->m_commentModel->removeRow(item.row());
                    --self->m_total;
                    self->updateCommentCount();
                    QWTip::show(QStringLiteral("评论已删除（%1）").arg(commentId), 0);
                } else if (r.code != QLatin1String("signIn")) {
                    QWTip::show(r.message.isEmpty() ? QStringLiteral("删除失败") : r.message, 2);
                }
            });
    }, QStringLiteral("删除"), true);
}

#include "MusicInfoDialog.moc"
