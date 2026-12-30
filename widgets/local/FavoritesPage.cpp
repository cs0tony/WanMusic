// SPDX-License-Identifier: Apache-2.0

#include "FavoritesPage.h"

#include "QWPage.h"
#include "LocalDialogs.h"
#include "QWDialogs.h"
#include "QWEmptyState.h"
#include "QWIcon.h"
#include "QWListItem.h"
#include "QWOverlayScrollBar.h"
#include "QWTheme.h"
#include "QWToolTip.h"
#include "QWWidgets.h"
#include "api/LocalFavoritesStore.h"
#include "api/SourceCatalog.h"
#include "cpp/playback/Playback.h"
#include "api/MusicApiService.h"
#include "widgets/pages/PageKit.h"

#include <QContextMenuEvent>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace {
QString favoriteCover(const QVariantMap &row)
{
    QString cover = row.value(QStringLiteral("cover")).toString();
    const QString path = row.value(QStringLiteral("path")).toString();
    if (cover.isEmpty() && !path.isEmpty() && !CoverLoader::instance()->cacheOnly())
        cover = MusicApiService::instance()->readLocalCoverHint(path);
    return cover;
}

constexpr qreal kSwipeThreshold = 0.35;   // 松手时右移超过行宽的 35% 即移出收藏
constexpr qreal kSwipeMax = 0.6;
constexpr int kRowHeight = 56;
// 使用 QStringLiteral 保存多行空态提示，避免运行时重复转换编码。
const QString kEmptyHint = QStringLiteral(
    "在音源浏览、搜索结果或播放列表的曲目上点五角星，选择收藏夹即可加入。"
    "收藏记录只保存在本机，本地歌曲与所有音源都能加入，"
    "与各音乐平台的\"喜欢\"互不影响。");
} // namespace

// ─────────────────────────────── FolderChip ───────────────────────────────

FolderChip::FolderChip(const QVariantMap &folder, QWidget *parent)
    : QWChipButton(QStringLiteral("%1 · %2")
                       .arg(folder.value(QStringLiteral("name")).toString())
                       .arg(folder.value(QStringLiteral("count")).toInt()),
                   parent)
    , m_folder(folder)
{
    setCheckable(true);
    setIconName(QStringLiteral("folder"));
    setToolTip(folder.value(QStringLiteral("builtin")).toBool()
        ? QStringLiteral("默认收藏夹（不可删除/改名）")
        : folder.value(QStringLiteral("name")).toString()
              + QStringLiteral("（右键重命名/删除）"));
}

void FolderChip::contextMenuEvent(QContextMenuEvent *event)
{
    emit manageRequested(m_folder, event->globalPos());
}

bool FolderChip::event(QEvent *ev)
{
    // 默认夹吞掉右键（无管理动作），其余照常
    if (ev->type() == QEvent::ContextMenu && m_folder.value("builtin").toBool()) {
        static_cast<QContextMenuEvent *>(ev)->accept();
        return true;
    }
    return QWChipButton::event(ev);
}

// ─────────────────────────────── SwipeRowWidget ───────────────────────────────

SwipeRowWidget::SwipeRowWidget(const QVariantMap &row, int index, QWidget *parent)
    : QWidget(parent)
    , m_row(row)
{
    setFixedHeight(kRowHeight);
    setMouseTracking(true);
    m_item = new QWListItem(this);
    m_item->setFixedHeight(kRowHeight);
    m_item->setLeadingText(QString::number(index + 1));
    applyRowToItem();
    m_item->installEventFilter(this);
    connect(m_item, &QWListItem::clicked, this, [this] { emit playRequested(m_row); });
    // 四个操作依次为播放、下一首播放、加入播放列表和移出收藏。
    auto *zone = new QWidget;
    zone->setFixedSize(144, 40);
    auto *playBtn = QWButton::icon(QStringLiteral("play"),
                                   QStringLiteral("播放"), zone);
    playBtn->setGeometry(0, 2, 36, 36);
    connect(playBtn, &QWButton::clicked, this, [this] { emit playRequested(m_row); });
    auto *nextBtn = QWButton::icon(QStringLiteral("skip-forward"),
                                   QStringLiteral("下一首播放"), zone);
    nextBtn->setGeometry(37, 2, 36, 36);
    connect(nextBtn, &QWButton::clicked, this, [this] { emit nextRequested(m_row); });
    auto *addBtn = QWButton::icon(QStringLiteral("list-plus"),
                                  QStringLiteral("加入播放列表"), zone);
    addBtn->setGeometry(74, 2, 36, 36);
    connect(addBtn, &QWButton::clicked, this, [this] { emit enqueueRequested(m_row); });
    auto *rmBtn = QWButton::icon(QStringLiteral("folder-minus"),
                                 QStringLiteral("移出收藏"), zone);
    rmBtn->setGeometry(112, 2, 36, 36);
    connect(rmBtn, &QWButton::clicked, this, [this] { emit removeRequested(m_row); });
    m_item->setActionWidget(zone);   // 悬停交换态：信息链 ↔ 钮组（基座管显隐）
}

void SwipeRowWidget::applyRowToItem()
{
    const QString title = m_row.value(QStringLiteral("title")).toString();
    m_item->setTitle(title.isEmpty() ? QStringLiteral("未知曲目") : title);
    m_item->setSubtitle(m_row.value(QStringLiteral("artist")).toString());
    m_item->setCoverProvider([this] {
        return CoverLoader::instance()->forPaint(favoriteCover(m_row), {CoverSize::Row, 44}, m_item);
    });
    m_item->setInfoText(sourceBadge());
    // 时长（快照毫秒）：无真值不占位
    const qint64 durMs = m_row.value(QStringLiteral("duration")).toLongLong();
    m_item->setDurationText(durMs > 0
                                ? Playback::create(nullptr, nullptr)->fmt(durMs)
                                : QString());
}

QString SwipeRowWidget::sourceBadge() const
{
    if (m_row.value(QStringLiteral("isLocal")).toBool())
        return QStringLiteral("本地");
    const QString sourceId =
        m_row.value(QStringLiteral("sourceId")).toString();
    // 源已卸载时退回原始 id，收藏照在
    const QString name = SourceCatalog::instance()->sourceName(sourceId);
    return name.isEmpty() ? (sourceId.isEmpty() ? QStringLiteral("未知音源") : sourceId)
                          : name;
}

void SwipeRowWidget::setDragX(qreal x)
{
    m_dragX = x;
    if (m_item)
        m_item->move(qRound(x), m_item->y());   // 行本体整体右移（揭示层露出）
    update();
}

void SwipeRowWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_item)
        m_item->setGeometry(qRound(m_dragX), 0, width(), height());
}

void SwipeRowWidget::paintEvent(QPaintEvent *)
{
    // 内容随拖动右移，底部移除提示固定在行左侧，随拖动逐渐显露。
    if (m_dragX <= 0)
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal progress = width() > 0
        ? qMin(m_dragX / (width() * kSwipeThreshold), 1.0) : 0.0;
    QColor reveal(QLatin1String("#fa4642"));
    reveal.setAlphaF(0.85 * progress);
    QPainterPath clip;
    clip.addRoundedRect(rect().adjusted(2, 1, -2, -1), 10, 10);
    p.save();
    p.setClipPath(clip);
    p.fillPath(clip, reveal);
    p.setPen(Qt::white);
    QFont f = p.font();
    f.setPixelSize(13);
    f.setBold(true);
    f.setFamily(QWIcon::fontFamily());
    const QString text = QWIcon::glyph(QStringLiteral("folder-minus"))
        + QStringLiteral("  移出收藏");
    p.setFont(f);
    p.drawText(QRect(rect().x() + 16, 0, width(), height()),
               Qt::AlignVCenter, text);
    p.restore();
}

bool SwipeRowWidget::eventFilter(QObject *watched, QEvent *event)
{
    // 右滑手势（经行本体事件过滤拦截；拖动期吞事件，非拖动放行 →
    // 行本体 clicked 照发）
    if (watched == m_item) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *e = static_cast<QMouseEvent *>(event);
            m_pressX = e->x();
            m_dragStart = m_dragX;
            m_moved = false;
            m_dragging = false;
            return false;
        }
        case QEvent::MouseMove: {
            auto *e = static_cast<QMouseEvent *>(event);
            if (!(e->buttons() & Qt::LeftButton))
                return false;
            const int dx = e->x() - m_pressX;
            if (qAbs(dx) > 6)
                m_moved = true;
            if (!m_moved)
                return false;
            if (!m_dragging) {
                m_dragging = true;
                QWToolTip::hide();   // 拖动即撤截断提示
            }
            // 仅允许右滑，最大距离为行宽的 60%。
            setDragX(qMax<qreal>(0, qMin(m_dragStart + dx, width() * kSwipeMax)));
            return true;
        }
        case QEvent::MouseButtonRelease:
            if (m_dragging) {
                m_dragging = false;
                if (m_dragX > width() * kSwipeThreshold) {
                    emit removeRequested(m_row);
                    setDragX(0);
                } else {
                    auto *anim = new QPropertyAnimation(this, "dragX", this);
                    anim->setDuration(180);
                    anim->setEndValue(0.0);
                    anim->start(QAbstractAnimation::DeleteWhenStopped);
                }
                return true;   // 拖收：不落点击
            }
            return false;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void SwipeRowWidget::contextMenuEvent(QContextMenuEvent *event)
{
    // 右键经 QWListItem 未处理冒泡落本壳（行本体无右键语义）
    emit contextRequested(m_row, event->globalPos());
}

// ─────────────────────────────── FavoritesPage ───────────────────────────────

FavoritesPage::FavoritesPage(QWidget *parent)
    : QWidget(parent)
    , m_currentFolderId(LocalFavoritesStore::instance()->defaultFolderId())
{
    setObjectName(QStringLiteral("centralArea"));
    buildUi();
    connect(LocalFavoritesStore::instance(), &LocalFavoritesStore::changed, this,
            [this] {
                // 夹被删回默认夹；chips/行集/头部全量重建
                bool found = false;
                const QVariantList folders = LocalFavoritesStore::instance()->folders();
                for (const QVariant &f : folders) {
                    if (f.toMap().value(QStringLiteral("id")).toString()
                        == m_currentFolderId) {
                        found = true;
                        break;
                    }
                }
                if (!found)
                    m_currentFolderId =
                        LocalFavoritesStore::instance()->defaultFolderId();
                rebuildChips();
                rebuildRows();
                refreshHeader();
                emit folderCountChanged(LocalFavoritesStore::instance()->folders().size(),
                                        LocalFavoritesStore::instance()->countIn(
                                            m_currentFolderId));
            });
    connect(LocalFavoritesStore::instance(), &LocalFavoritesStore::prompt,
            this, [](const QString &text, int type) { QWTip::show(text, type); });
    rebuildChips();
    rebuildRows();
    refreshHeader();
}

void FavoritesPage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    // —— 标题行：收藏 + 夹数/曲数 + 新建夹 + 清空当前夹 ——
    auto *header = new QWidget(this);
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(QWPage::kHeader);
    headerLayout->setSpacing(10);
    auto *title = new QLabel(QStringLiteral("收藏"), header);
    QWPage::setTitleStyle(title);
    m_subTitle = new QLabel(header);
    m_subTitle->setObjectName(QStringLiteral("pageHint"));
    m_newFolderBtn = QWButton::primary(QStringLiteral("新建收藏夹"), header);
    m_newFolderBtn->setIconSize({18, 18});
    m_newFolderBtn->setIcon(QWIcon::glyphIcon(
        QStringLiteral("folder-plus"), Qt::white, 18));
    m_newFolderBtn->setToolTip(QStringLiteral("新建一个收藏夹"));
    m_clearBtn = QWButton::primary(QStringLiteral("清空收藏夹"), header);
    m_clearBtn->setIconSize({18, 18});
    m_clearBtn->setIcon(QWIcon::glyphIcon(
        QStringLiteral("trash-2"), Qt::white, 18));
    m_clearBtn->setToolTip(QStringLiteral("移出当前收藏夹里的全部收藏"));
    headerLayout->addWidget(title);
    headerLayout->addSpacing(6);
    headerLayout->addWidget(m_subTitle);
    headerLayout->addStretch(1);
    headerLayout->addWidget(m_clearBtn);
    headerLayout->addWidget(m_newFolderBtn);
    layout->addWidget(header);

    connect(m_newFolderBtn, &QPushButton::clicked, this, [this] {
        LocalDialogs::inputText(QStringLiteral("新建收藏夹"),
                                QStringLiteral("为收藏夹设定一个名称："), QString(),
                                [this](bool ok, const QString &text) {
                                    if (!ok)
                                        return;
                                    createFolderNamed(text);
                                });
    });
    connect(m_clearBtn, &QPushButton::clicked, this, [this] {
        const int count = LocalFavoritesStore::instance()->countIn(m_currentFolderId);
        if (count <= 0)
            return;
        QWDialog::confirm(QStringLiteral("清空收藏夹"),
            QStringLiteral("将移出收藏夹「%1」里的全部 %2 首收藏（不影响其他收藏夹"
                           "与各平台的\"喜欢\"），是否继续？")
                .arg(currentFolderName(), QString::number(count)),
            [this] {
                LocalFavoritesStore::instance()->clearFolder(m_currentFolderId);
                QWTip::show(QStringLiteral("已清空收藏夹「%1」").arg(currentFolderName()), 1);
            }, QStringLiteral("继续清空"), true);
    });

    // —— 夹选择条（chips）——
    m_chipHost = new QWidget(this);
    auto *chipLayout = new QHBoxLayout(m_chipHost);
    chipLayout->setContentsMargins(QWPage::kContent);
    chipLayout->setSpacing(8);
    chipLayout->setAlignment(Qt::AlignLeft);
    layout->addWidget(m_chipHost);

    // —— 收藏条目流 ——
    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(m_scroll);
    m_rowsHost = new QWidget(m_scroll);
    m_rowsLayout = new QVBoxLayout(m_rowsHost);
    m_rowsLayout->setContentsMargins(QWPage::kContent);
    m_rowsLayout->setSpacing(8);
    m_rowsLayout->setAlignment(Qt::AlignTop);
    m_scroll->setWidget(m_rowsHost);
    layout->addWidget(m_scroll, 1);

    // 默认收藏夹与自建收藏夹使用不同的空态说明。
    m_empty = new QWEmptyState(m_scroll->viewport());
    m_empty->setup(QStringLiteral("star"), QString(),
                   kEmptyHint);
    m_empty->hide();
    m_scroll->viewport()->installEventFilter(this);
}

bool FavoritesPage::eventFilter(QObject *watched, QEvent *event)
{
    // viewport resize → 空态铺满（QWEmptyState 不参与 scroll 内容布局）
    if (watched == m_scroll->viewport() && event->type() == QEvent::Resize) {
        m_empty->setGeometry(m_scroll->viewport()->rect());
        return false;
    }
    return QWidget::eventFilter(watched, event);
}

QString FavoritesPage::currentFolderName() const
{
    const QVariantList folders = LocalFavoritesStore::instance()->folders();
    for (const QVariant &f : folders) {
        const QVariantMap fm = f.toMap();
        if (fm.value(QStringLiteral("id")).toString() == m_currentFolderId)
            return fm.value(QStringLiteral("name")).toString();
    }
    return QStringLiteral("默认收藏夹");   // 刚被删的瞬间的兜底文案
}

void FavoritesPage::refreshHeader()
{
    LocalFavoritesStore *store = LocalFavoritesStore::instance();
    m_subTitle->setText(QStringLiteral("%1 个收藏夹 · 当前 %2 首")
                            .arg(store->folders().size())
                            .arg(store->countIn(m_currentFolderId)));
    m_clearBtn->setVisible(store->countIn(m_currentFolderId) > 0);
    m_empty->setup(QStringLiteral("star"),
                   m_currentFolderId == store->defaultFolderId()
                       ? QStringLiteral("还没有收藏内容")
                       : QStringLiteral("「%1」还是空的").arg(currentFolderName()),
                   kEmptyHint);
    m_empty->setVisible(store->countIn(m_currentFolderId) == 0);
    m_empty->setGeometry(m_scroll->viewport()->rect());
}

void FavoritesPage::rebuildChips()
{
    auto *chipLayout = qobject_cast<QHBoxLayout *>(m_chipHost->layout());
    while (QLayoutItem *item = chipLayout->takeAt(0)) {
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    const QVariantList folders = LocalFavoritesStore::instance()->folders();
    for (const QVariant &entry : folders) {
        const QVariantMap folder = entry.toMap();
        auto *chip = new FolderChip(folder, m_chipHost);
        chip->setChecked(folder.value(QStringLiteral("id")).toString()
                         == m_currentFolderId);
        const QString folderId = folder.value(QStringLiteral("id")).toString();
        connect(chip, &QAbstractButton::clicked, this,
                [this, folderId] { openFolder(folderId); });
        connect(chip, &FolderChip::manageRequested, this,
                [this](const QVariantMap &folder, const QPoint &globalPos) {
                    const QString folderId =
                        folder.value(QStringLiteral("id")).toString();
                    const QString folderName =
                        folder.value(QStringLiteral("name")).toString();
                    QWContextMenu menu(this);
                    QAction *rename = menu.addAction(QStringLiteral("重命名"));
                    QAction *del = menu.addAction(QStringLiteral("删除收藏夹"));
                    QAction *picked = menu.exec(globalPos);
                    if (picked == rename) {
                        LocalDialogs::inputText(QStringLiteral("重命名收藏夹"),
                            QStringLiteral("为收藏夹重新命名："), folderName,
                            [this, folderId](bool ok, const QString &text) {
                                if (!ok)
                                    return;
                                if (LocalFavoritesStore::instance()->renameFolder(
                                        folderId, text))
                                    QWTip::show(QStringLiteral("已重命名为「%1」")
                                                    .arg(text.trimmed()), 1);
                                else
                                    QWTip::show(QStringLiteral("重命名失败：名称无效"
                                                    "或已存在"), 0);
                            });
                    } else if (picked == del) {
                        QWDialog::confirm(QStringLiteral("删除收藏夹"),
                            QStringLiteral("将删除收藏夹「%1」，其中的收藏会移回"
                                           "默认收藏夹，是否继续？").arg(folderName),
                            [this, folderId, folderName] {
                                if (!LocalFavoritesStore::instance()->deleteFolder(
                                        folderId))
                                    return;
                                QWTip::show(QStringLiteral("已删除收藏夹「%1」，收藏已"
                                                "移回默认收藏夹").arg(folderName), 1);
                            }, QStringLiteral("删除"), true);
                    }
                });
        chipLayout->addWidget(chip);
    }
    chipLayout->addStretch(1);
}

void FavoritesPage::rebuildRows()
{
    while (QLayoutItem *item = m_rowsLayout->takeAt(0)) {
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    const QVariantList rows =
        LocalFavoritesStore::instance()->itemsIn(m_currentFolderId);
    int rowIndex = 0;
    for (const QVariant &entry : rows) {
        const QVariantMap row = entry.toMap();
        auto *w = new SwipeRowWidget(row, rowIndex++, m_rowsHost);
        connect(w, &SwipeRowWidget::playRequested, this,
                [this, row] { playRow(row); });
        connect(w, &SwipeRowWidget::nextRequested, this,
                [this, row] { enqueueRow(row, true); });
        connect(w, &SwipeRowWidget::enqueueRequested, this,
                [this, row] { enqueueRow(row, false); });
        connect(w, &SwipeRowWidget::removeRequested, this,
                [this, row] { removeRow(row); });
        connect(w, &SwipeRowWidget::contextRequested, this,
                [this, row](const QVariantMap &r, const QPoint &gp) {
                    QWContextMenu menu(this);
                    QAction *play = menu.addAction(QStringLiteral("立即播放"));
                    QAction *next = menu.addAction(QStringLiteral("下一首播放"));
                    QAction *enqueue = menu.addAction(QStringLiteral("加入播放列表"));
                    menu.addSeparator();
                    QAction *remove = menu.addAction(QStringLiteral("移出收藏"));
                    QAction *picked = QWMenuUtil::execClamped(&menu, gp);
                    if (picked == play)
                        playRow(r);
                    else if (picked == next)
                        enqueueRow(r, true);
                    else if (picked == enqueue)
                        enqueueRow(r, false);
                    else if (picked == remove)
                        removeRow(r);
                });
        m_rowsLayout->addWidget(w);
    }
    refreshHeader();
}

QList<SwipeRowWidget *> FavoritesPage::favoriteRows() const
{
    return m_rowsHost ? m_rowsHost->findChildren<SwipeRowWidget *>()
                      : QList<SwipeRowWidget *>();
}

void FavoritesPage::openFolder(const QString &folderId)
{
    if (m_currentFolderId == folderId)
        return;
    m_currentFolderId = folderId;
    rebuildChips();
    rebuildRows();
}

void FavoritesPage::createFolderNamed(const QString &name)
{
    if (name.trimmed().isEmpty()) {
        QWTip::show(QStringLiteral("请输入名称"), 0);
        return;
    }
    if (LocalFavoritesStore::instance()->createFolder(name).isEmpty()) {
        QWTip::show(QStringLiteral("收藏夹名称已存在"), 0);
        return;
    }
    QWTip::show(QStringLiteral("已新建收藏夹「%1」").arg(name.trimmed()), 1);
}

void FavoritesPage::renameCurrentFolder(const QString &name)
{
    if (LocalFavoritesStore::instance()->renameFolder(m_currentFolderId, name))
        QWTip::show(QStringLiteral("已重命名为「%1」").arg(name.trimmed()), 1);
    else
        QWTip::show(QStringLiteral("重命名失败：名称无效或已存在"), 0);
}

// FavoritesPage 行内小标（playRow/enqueueRow 警示文案用）：本地 / 音源名
QString FavoritesPage::sourceBadge(const QVariantMap &row) const
{
    if (row.value(QStringLiteral("isLocal")).toBool())
        return QStringLiteral("本地");
    const QString sourceId = row.value(QStringLiteral("sourceId")).toString();
    const QString name = SourceCatalog::instance()->sourceName(sourceId);
    return name.isEmpty() ? (sourceId.isEmpty() ? QStringLiteral("未知音源") : sourceId)
                          : name;
}

void FavoritesPage::playRow(const QVariantMap &row)
{
    const QString title = row.value(QStringLiteral("title")).toString();
    const QString artist = row.value(QStringLiteral("artist")).toString();
    Playback *pb = Playback::create(nullptr, nullptr);
    if (row.value(QStringLiteral("isLocal")).toBool()) {
        const QString path = row.value(QStringLiteral("path")).toString();
        if (path.isEmpty()) {
            QWTip::show(QStringLiteral("本地文件路径缺失，无法播放"), 0);
            return;
        }
        pb->playItem(title, path, artist, -1, favoriteCover(row));
        return;
    }
    const QString sourceId = row.value(QStringLiteral("sourceId")).toString();
    const QVariantMap info = SourceCatalog::instance()->sourceInfo(sourceId);
    const int handle = info.value(QStringLiteral("handle")).toInt();
    if (!(handle > 0)) {
        QWTip::show(QStringLiteral("音源「%1」不可用，请检查插件与登录状态")
                        .arg(sourceBadge(row)), 0);
        return;
    }
    pb->playItem(title, row.value(QStringLiteral("trackId")).toString(), artist, handle, favoriteCover(row));
}

void FavoritesPage::enqueueRow(const QVariantMap &row, bool next)
{
    const QString title = row.value(QStringLiteral("title")).toString();
    const QString artist = row.value(QStringLiteral("artist")).toString();
    Playback *pb = Playback::create(nullptr, nullptr);
    if (row.value(QStringLiteral("isLocal")).toBool()) {
        const QString path = row.value(QStringLiteral("path")).toString();
        if (path.isEmpty()) {
            QWTip::show(QStringLiteral("本地文件路径缺失，无法加入"), 0);
            return;
        }
        if (next) {
            pb->playNext(title, path, artist, -1, favoriteCover(row));
            QWTip::show(QStringLiteral("已设为下一首播放"), 1);
        } else {
            QWTip::show(pb->enqueue(title, path, artist, -1, favoriteCover(row))
                ? QStringLiteral("已加入播放列表")
                : QStringLiteral("已在播放列表中"), 1);
        }
        return;
    }
    const QString sourceId = row.value(QStringLiteral("sourceId")).toString();
    const QVariantMap info = SourceCatalog::instance()->sourceInfo(sourceId);
    const int handle = info.value(QStringLiteral("handle")).toInt();
    if (!(handle > 0)) {
        QWTip::show(QStringLiteral("音源「%1」不可用，请检查插件与登录状态")
                        .arg(sourceBadge(row)), 0);
        return;
    }
    const QString trackId = row.value(QStringLiteral("trackId")).toString();
    if (next) {
        pb->playNext(title, trackId, artist, handle, favoriteCover(row));
        QWTip::show(QStringLiteral("已设为下一首播放"), 1);
    } else {
        QWTip::show(pb->enqueue(title, trackId, artist, handle, favoriteCover(row))
            ? QStringLiteral("已加入播放列表")
            : QStringLiteral("已在播放列表中"), 1);
    }
}

void FavoritesPage::removeRow(const QVariantMap &row)
{
    LocalFavoritesStore::instance()->remove(
        row.value(QStringLiteral("sourceId")).toString(),
        row.value(QStringLiteral("trackId")).toString());
    QWTip::show(QStringLiteral("已移出收藏「%1」")
                    .arg(row.value(QStringLiteral("title")).toString()), 1);
}

