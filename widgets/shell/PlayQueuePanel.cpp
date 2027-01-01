// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.

#include "PlayQueuePanel.h"
#include "PlayBarWidget.h"
#include "../pages/PageKit.h"
#include "../pages/StorageList.h"
#include "../pages/SourceDownloads.h"
#include "api/MusicApiService.h"

#include "../AppFont.h"
#include "../controls/QWContextMenu.h"
#include "../controls/QWDialogs.h"
#include "../controls/QWIcon.h"
#include "../controls/QWListItem.h"
#include "../controls/QWOverlayScrollBar.h"
#include "../controls/QWTheme.h"
#include "../controls/QWWidgets.h"
#include "../local/FavoritePickerDialog.h"
#include "../local/LocalDialogs.h"
#include "api/LocalFavoritesStore.h"
#include "api/SourceCatalog.h"
#include "cpp/MediaIdentity.h"
#include "cpp/QueueModel.h"
#include "cpp/playback/Playback.h"

#include <QApplication>
#include <QCloseEvent>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPropertyAnimation>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>

namespace {

constexpr int kPanelW = 360;        // width: 360（主列表列宽）
constexpr int kEditW = 300;
constexpr int kHeaderH = 60;        // 头部高（列表 y:60 起）
constexpr int kRowH = 60;           // 主列表行高（delegate height:60）
constexpr int kSavedRowH = 56;      // 已存列表行高（savedListRow height:56）
constexpr int kMinPanelH = 320;
// 操作按钮固定为 32px。最后一个按钮右缘与信息栏对齐。
constexpr int kActionZoneW = 144;
constexpr int kActionZoneH = 40;
// 三个保存列表操作钮之间各留 2px 间距。
constexpr int kSavedActionW = 3 * 32 + 2 * 2;   // 100
constexpr int kTextH2 = 17;      // 标题
constexpr int kTextMain = 13;    // 计数胶囊/已存行名
constexpr int kTextTip = 11;     // 歌手/尾注/计数
constexpr int kLabelRadius = 12;

QString themeColorName(QWTheme::Role role)
{
    return QWTheme::instance()->colorName(role);
}

// 保留末尾的 stretch。取出的布局项必须释放，行本身可能还在发射 clicked。
void clearRows(QVBoxLayout *layout)
{
    for (int i = layout->count() - 1; i >= 0; --i) {
        if (auto *row = layout->itemAt(i)->widget()) {
            delete layout->takeAt(i);
            row->hide();
            row->deleteLater();
        }
    }
}

class QueueChip final : public QWidget
{
    Q_OBJECT
public:
    explicit QueueChip(QWidget *parent)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_Hover, true);
        setCursor(Qt::PointingHandCursor);
        connect(QWTheme::instance(), &QWTheme::changed, this, QOverload<>::of(&QWidget::update));
    }

    void setPreviewMode(bool on)
    {
        if (m_preview == on)
            return;
        m_preview = on;
        setCursor(on ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }

    void setCount(int count) { m_count = count; update(); }

signals:
    void clicked();

protected:
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()))
            emit clicked();
        QWidget::mouseReleaseEvent(e);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QWTheme *theme = QWTheme::instance();
        QColor pad;
        if (!m_preview)
            pad = theme->color(QWTheme::Role::AccentSoft);
        else if (underMouse())
            pad = theme->color(QWTheme::Role::Hover);
        if (pad.isValid()) {
            QPainterPath pill;
            pill.addRoundedRect(QRectF(rect()), kLabelRadius, kLabelRadius);
            p.fillPath(pill, pad);
        }
        const QString glyph = QWIcon::glyph(QStringLiteral("music"));
        if (!glyph.isEmpty() && !QWIcon::fontFamily().isEmpty()) {
            QFont gf = font();
            gf.setFamily(QWIcon::fontFamily());
            gf.setPixelSize(16);
            p.setFont(gf);
            p.setPen(theme->color(m_preview ? QWTheme::Role::Ink2 : QWTheme::Role::Accent));
            p.drawText(QRect(10, 0, 24, height()), Qt::AlignVCenter | Qt::AlignLeft, glyph);
        }
        // 标题（13px Ink）
        QFont tf = font();
        tf.setPixelSize(kTextMain);
        tf.setFamily(AppFont::textFamily());
        p.setFont(tf);
        p.setPen(theme->color(QWTheme::Role::Ink));
        p.drawText(QRect(38, 0, width() - 38 - 60, height()),
                   Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("当前播放列表"));
        // 右端计数（11px Ink2）
        QFont sf = tf;
        sf.setPixelSize(kTextTip);
        p.setFont(sf);
        p.setPen(theme->color(QWTheme::Role::Ink2));
        p.drawText(QRect(width() - 58, 0, 46, height()),
                   Qt::AlignVCenter | Qt::AlignRight,
                   QStringLiteral("%1 首").arg(m_count));
    }

private:
    bool m_preview = false;
    int m_count = 0;
};

} // namespace

// ------------------------------------------------------------- 构造与壳

PlayQueuePanel::PlayQueuePanel(QWidget *anchor, QWidget *parent)
    : QWPopup(ActivateMode::InWindow, anchor ? anchor->window() : parent)
{
    setAnchor(anchor);
    setPreferredEdge(Edge::Above);
    setAnchorAlign(Qt::AlignRight);
    setAnchorGap(8);
    buildUi();
}

Playback *PlayQueuePanel::pb() const
{
    return Playback::create(nullptr, nullptr);
}

QueueModel *PlayQueuePanel::queue() const
{
    return pb()->queue();
}

void PlayQueuePanel::buildUi()
{
    auto *content = new QWidget;
    auto *root = new QHBoxLayout(content);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_editPane = buildEditPane();
    m_editPane->setFixedWidth(0);
    m_editPane->hide();
    m_mainPane = buildMainPane();
    m_mainPane->setFixedWidth(kPanelW);
    root->addWidget(m_editPane);
    root->addWidget(m_mainPane);
    setContent(content);
    // 内容尺寸在定位前同步指定，避免布局延后交付上一轮管理栏宽度。
    layout()->setSizeConstraint(QLayout::SetNoConstraint);

    // 区分内容变化（也包括同首数替换/排序）与单纯切歌。隐藏期间不启动定时器。
    m_rebuildTick = new QTimer(this);
    m_rebuildTick->setSingleShot(true);
    m_rebuildTick->setInterval(0);
    connect(m_rebuildTick, &QTimer::timeout, this, [this] {
        if (isVisible() && !m_exitSlid)
            refreshRows();
    });
    connect(queue(), &QueueModel::contentsChanged, this, [this] {
        if (isPreviewing()) {
            if (isVisible())
                refreshHeader();
            return;
        }
        // 选中项按行号记录，任何插删、重排均不可沿用原选择。
        m_queueDirty = true;
        if (m_batch)
            setBatchMode(false);
        scheduleRefresh();
    });
    connect(queue(), &QueueModel::dataChanged, this, [this](const QModelIndex &idx) {
        if (!isPreviewing() && m_rows.value(idx.row()))
            m_rows[idx.row()]->update();
    });
    connect(queue(), &QueueModel::playListIndexChanged, this, [this] {
        if (isVisible() && !m_exitSlid && !m_queueDirty)
            syncCurrentRow();
    });
    connect(queue()->savedPlaylists(), &QAbstractItemModel::modelReset, this, [this] {
        m_savedDirty = true;
        if (m_edit)
            scheduleRefresh();
    });
    connect(queue()->playlistPreview(), &QAbstractItemModel::modelReset, this, [this] {
        if (isPreviewing()) {
            m_queueDirty = true;
            scheduleRefresh();
        }
    });
    auto *catalog = SourceCatalog::instance();
    connect(catalog, &SourceCatalog::trackLikedChanged, this,
            [this](const QString &id, const QString &path, bool liked) {
        const LikeKey key{id, path};
        auto it = m_hearts.find(key);
        // 未查过的行（包括退出账号后）仍按当前账号懒查，不接收旧账号的迟到通知。
        if (it != m_hearts.end() && (it->known || it->query))
            setRowLike(key, liked);
    });
    connect(catalog, &SourceCatalog::changed, this, &PlayQueuePanel::syncLikeAccounts);
    // 处理保存、加载和修改播放列表的结果。
    connect(queue(), &QueueModel::playlistSaved, this,
            [this](int, const QString &name, int) {
                QWTip::show(QStringLiteral("已保存播放列表「%1」").arg(name), 1);
            });
    connect(queue(), &QueueModel::playlistLoaded, this,
            [this](int, const QString &name, int count) {
                exitPreview();
                pb()->saveQueue();   // 加载后保存当前队列快照
                if (m_pendingPlayIndex >= 0) {
                    const int target = m_pendingPlayIndex;
                    m_pendingPlayIndex = -1;
                    if (target < queue()->count())
                        pb()->playIndex(target);   // 预览点行的"加载并播该位置"
                }
                QWTip::show(QStringLiteral("已加载播放列表「%1」，共 %2 首").arg(name).arg(count), 1);
            });
    connect(queue(), &QueueModel::playlistRenamed, this,
            [this](int listId, const QString &name) {
                if (m_previewId == listId) {
                    m_previewName = name;
                    refreshHeader();
                }
                QWTip::show(QStringLiteral("已重命名播放列表"), 1);
            });
    connect(queue(), &QueueModel::playlistRemoved, this, [this](int listId) {
        if (m_previewId == listId)
            exitPreview();
        QWTip::show(QStringLiteral("已删除播放列表"), 1);
    });
    connect(queue(), &QueueModel::playlistError, this,
            [this](const QString &message) { QWTip::show(message, 2); });

    // 主题切换 → QSS 标签色全量重设（QSS color 是构造期快照；QWListItem/
    // QueueChip 自绘走 token 每帧取色不受影响）
    connect(QWTheme::instance(), &QWTheme::changed, this,
            &PlayQueuePanel::refreshTheme);
}

QWidget *PlayQueuePanel::buildMainPane()
{
    auto *pane = new QWidget;
    auto *col = new QVBoxLayout(pane);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);

    auto *header = new QWidget(pane);
    header->setFixedHeight(kHeaderH);
    auto *hl = new QHBoxLayout(header);
    hl->setContentsMargins(18, 12, 14, 12);
    hl->setSpacing(6);

    m_title = new QLabel(QStringLiteral("播放列表"), header);
    QFont tf = m_title->font();
    tf.setPixelSize(kTextH2);
    tf.setBold(true);
    tf.setFamily(AppFont::textFamily());
    m_title->setFont(tf);
    m_title->setStyleSheet(
        QStringLiteral("color: %1;").arg(themeColorName(QWTheme::Role::Ink)));
    hl->addWidget(m_title);

    m_countPill = new QLabel(header);
    m_countPill->setFixedHeight(24);
    m_countPill->setAlignment(Qt::AlignCenter);
    auto refreshPill = [this] {
        m_countPill->setText(QStringLiteral("%1首").arg(queue()->count()));
        // 强调色背景使用白字，保证浅色主题下的对比度。
        m_countPill->setStyleSheet(QStringLiteral(
            "background: %1; color: #FFFFFF; border-radius: 8px; padding: 0 8px;"
            " font-size: %3px; font-weight: bold;")
            .arg(themeColorName(QWTheme::Role::Accent))
            .arg(kTextMain));
    };
    refreshPill();
    hl->addWidget(m_countPill);
    hl->addStretch(1);

    m_refreshBtn = QWButton::icon(QStringLiteral("rotate-cw"),
                                  QStringLiteral("刷新与定位"), header);
    m_refreshBtn->setFixedSize(36, 36);
    connect(m_refreshBtn, &QWButton::clicked, this, [this] {
        rebuildQueueRows();
        locateCurrent();
    });
    hl->addWidget(m_refreshBtn);

    m_editBtn = QWButton::icon(QStringLiteral("list-music"),
                               QStringLiteral("管理播放列表"), header);
    m_editBtn->setFixedSize(36, 36);
    connect(m_editBtn, &QWButton::clicked, this, [this] { setEdit(!m_edit); });
    hl->addWidget(m_editBtn);

    m_batchBtn = QWButton::icon("circle-check", "批量管理", header);
    m_batchBtn->setFixedSize(36, 36);
    connect(m_batchBtn, &QWButton::clicked, this, [this] { setBatchMode(true); });
    hl->addWidget(m_batchBtn);

    m_selectAllBtn = QWButton::ghost("全选", header);
    m_selectAllBtn->setFixedSize(80, 32);
    m_selectAllBtn->setToolTip("全选或取消全选（保留当前播放歌曲）");
    connect(m_selectAllBtn, &QWButton::clicked, this, [this] {
        const bool select = m_selected.size() < m_rows.size() - int(m_currentRow >= 0);
        m_selected.clear();
        for (int i = 0; i < m_rows.size(); ++i) {
            const bool checked = select && i != m_currentRow;
            m_rows.at(i)->setChecked(checked);
            if (checked)
                m_selected.insert(i);
        }
        updateSelection();
    });
    m_removeBtn = QWButton::ghost("移除", header);
    m_removeBtn->setFixedSize(56, 32);
    m_removeBtn->setToolTip("移除已选歌曲");
    m_removeBtn->setDanger(true);
    connect(m_removeBtn, &QWButton::clicked, this, [this] {
        if (m_selected.isEmpty() || m_queueDirty)
            return;
        const auto selected = m_selected;
        setBatchMode(false);
        queue()->removeSelected(selected);
    });
    m_cancelBtn = QWButton::ghost("取消", header);
    m_cancelBtn->setFixedSize(56, 32);
    m_cancelBtn->setToolTip("退出批量管理");
    connect(m_cancelBtn, &QWButton::clicked, this, [this] { setBatchMode(false); });
    for (auto *button : {m_selectAllBtn, m_removeBtn, m_cancelBtn}) {
        button->hide();
        hl->addWidget(button);
    }

    auto *closeBtn = QWButton::icon(QStringLiteral("x"), tr("关闭播放列表"), header);
    closeBtn->setFixedSize(36, 36);
    connect(closeBtn, &QWButton::clicked, this, [this] { close(); });
    hl->addWidget(closeBtn);
    col->addWidget(header);

    m_queueScroll = new QScrollArea(pane);
    m_queueScroll->setWidgetResizable(true);
    m_queueScroll->setFrameShape(QFrame::NoFrame);
    m_queueScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_queueScroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background: transparent; }"
        " QScrollArea > QWidget > QWidget { background: transparent; }"));
    QWOverlayScrollBar::attach(m_queueScroll);
    m_rowsHost = new QWidget;
    auto *rowsLayout = new QVBoxLayout(m_rowsHost);
    rowsLayout->setContentsMargins(12, 4, 12, 12);
    rowsLayout->setSpacing(0);
    rowsLayout->addStretch(1);
    m_queueScroll->setWidget(m_rowsHost);
    col->addWidget(m_queueScroll, 1);

    return pane;
}

QWidget *PlayQueuePanel::buildEditPane()
{
    m_editPane = new QWidget;
    m_editPane->setObjectName(QStringLiteral("pq7EditPane"));
    m_editInner = new QWidget(m_editPane);
    m_editInner->setGeometry(0, 0, kEditW, kMinPanelH);

    m_editTitle = new QLabel(QStringLiteral("编辑"), m_editInner);
    QLabel *title = m_editTitle;
    title->setGeometry(18, 12, 120, 36);
    QFont tf = title->font();
    tf.setPixelSize(kTextH2);
    tf.setBold(true);
    tf.setFamily(AppFont::textFamily());
    title->setFont(tf);
    title->setStyleSheet(
        QStringLiteral("color: %1;").arg(themeColorName(QWTheme::Role::Ink)));

    // 预览期间点击当前播放列表即可退出预览。
    auto chip = new QueueChip(m_editInner);
    m_curListChip = chip;
    chip->setGeometry(12, 52, kEditW - 24, 46);
    connect(chip, &QueueChip::clicked, this, [this] { exitPreview(); });
    chip->setCount(queue()->count());

    m_savedLabel = new QLabel(QStringLiteral("保存的播放列表"), m_editInner);
    QLabel *savedLabel = m_savedLabel;
    savedLabel->setGeometry(14, 104, kEditW - 28, 22);
    QFont sf = savedLabel->font();
    sf.setPixelSize(kTextTip);
    sf.setFamily(AppFont::textFamily());
    savedLabel->setFont(sf);
    savedLabel->setStyleSheet(
        QStringLiteral("color: %1;").arg(themeColorName(QWTheme::Role::Ink2)));

    m_savedScroll = new QScrollArea(m_editInner);
    m_savedScroll->setWidgetResizable(true);
    m_savedScroll->setFrameShape(QFrame::NoFrame);
    m_savedScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_savedScroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background: transparent; }"
        " QScrollArea > QWidget > QWidget { background: transparent; }"));
    QWOverlayScrollBar::attach(m_savedScroll);
    m_savedHost = new QWidget;
    auto *savedLayout = new QVBoxLayout(m_savedHost);
    savedLayout->setContentsMargins(0, 2, 0, 8);
    savedLayout->setSpacing(2);
    savedLayout->addStretch(1);
    m_savedScroll->setWidget(m_savedHost);

    m_savedEmpty = new QLabel(QStringLiteral("还没有保存的播放列表"), m_editInner);
    m_savedEmpty->setAlignment(Qt::AlignHCenter);
    QFont ef = m_savedEmpty->font();
    ef.setPixelSize(kTextMain - 1);
    ef.setFamily(AppFont::textFamily());
    m_savedEmpty->setFont(ef);
    m_savedEmpty->setStyleSheet(
        QStringLiteral("color: %1;").arg(themeColorName(QWTheme::Role::Ink2)));

    m_saveBtn = QWButton::primary(QStringLiteral("保存当前播放列表"), m_editInner);
    m_saveBtn->setFixedSize(150, 36);
    connect(m_saveBtn, &QWButton::clicked, this, [this] {
        if (m_previewId >= 0) {
            loadSaved(m_previewId);
            return;
        }
        LocalDialogs::inputText(QStringLiteral("保存播放列表"),
            QStringLiteral("给当前播放列表起一个名字："), QString(),
            [this](bool ok, const QString &text) {
                const QString name = text.trimmed();
                if (!ok || name.isEmpty())
                    return;   // 模型通过 playlistError 报告空名称
                queue()->savePlaylist(name);
            });
    });
    m_saveBtn->setParent(m_editInner);
    m_saveBtn->show();

    m_clearBtn = new QWButton(QWButton::Variant::Ghost, QStringLiteral("清空播放列表"),
                              m_editInner);
    m_clearBtn->setFixedSize(114, 36);
    m_clearBtn->setDanger(true);
    connect(m_clearBtn, &QWButton::clicked, this, [this] {
        QWDialog::confirm(QStringLiteral("删除"),
            QStringLiteral("这将移除播放列表其他歌曲，是否继续？"), [this] {
                queue()->clear();
                QWTip::show(QStringLiteral("已清空播放列表"), 1);
            }, QStringLiteral("确定"), true);
    });
    m_clearBtn->show();

    return m_editPane;
}

// ------------------------------------------------------------- 行构建

void PlayQueuePanel::scheduleRefresh()
{
    if (isVisible() && !m_exitSlid)
        m_rebuildTick->start();
}

void PlayQueuePanel::refreshRows()
{
    if (m_queueDirty)
        rebuildQueueRows();
    else
        syncCurrentRow();
    if (m_savedDirty && m_edit)
        rebuildSavedRows();
}

void PlayQueuePanel::syncCurrentRow()
{
    const int current = isPreviewing() ? -1 : queue()->playListIndex();
    if (m_currentRow == current)
        return;
    if (auto *old = m_rows.value(m_currentRow))
        old->setCurrent(false);
    if (auto *next = m_rows.value(current))
        next->setCurrent(true);
    m_currentRow = current;
    if (m_batch) {
        if (m_selected.remove(current))
            m_rows.at(current)->setChecked(false);
        updateSelection();
    }
}

void PlayQueuePanel::rebuildQueueRows()
{
    auto *layout = qobject_cast<QVBoxLayout *>(m_rowsHost->layout());
    Q_ASSERT(layout);
    m_queueDirty = false;
    disconnect(m_hoverLikeConnection);
    clearRows(layout);
    m_rows.clear();
    m_hearts.clear();
    m_likeAccounts.clear();

    const bool previewing = m_previewId >= 0;
    m_currentRow = previewing ? -1 : queue()->playListIndex();

    if (previewing) {
        // 预览使用独立的保存列表模型。
        auto *preview = queue()->playlistPreview();
        const int n = preview->rowCount();
        for (int i = 0; i < n; ++i) {
            const QModelIndex idx = preview->index(i, 0);
            QWListItem *row = new QWListItem(m_rowsHost);
            const int source = idx.data(Qt::UserRole + 4).toInt();
            const QString path = idx.data(Qt::UserRole + 2).toString();
            bindTrack(row, i, {idx.data(PlaylistPreviewModel::NameRole).toString(), path,
                               idx.data(PlaylistPreviewModel::ArtistRole).toString(), source,
                               idx.data(PlaylistPreviewModel::CoverRole).toString()});
            row->setLeadingText(QString::number(i + 1));
            row->setTitle(idx.data(Qt::UserRole + 1).toString());   // NameRole
            row->setSubtitle(idx.data(Qt::UserRole + 3).toString()); // ArtistRole
            row->setInfoText(pb()->sourceText(source));
            row->setDurationText(queueDurationText(source, path));
            row->setFixedHeight(kRowH);
            layout->insertWidget(layout->count() - 1, row);
            row->show();
            m_rows.append(row);
            const int rowNo = i;
            // 预览行不显示操作钮。点击时暂存行号，待列表加载完成再播放。
            connect(row, &QWListItem::clicked, this, [this, rowNo] {
                m_pendingPlayIndex = rowNo;
                loadSaved(m_previewId);
            });
        }
        if (n > 0)
            m_queueScroll->verticalScrollBar()->setValue(0);
        refreshHeader();
        return;
    }

    // —— 常态：数据源 = 队列模型镜像（UiClient = daemon 快照回灌）——
    const QVector<QueueTrack> tracks = queue()->tracks();
    for (int i = 0; i < tracks.size(); ++i) {
        const QueueTrack &t = tracks.at(i);
        QWListItem *row = new QWListItem(m_rowsHost);
        row->setLeadingText(QString::number(i + 1));
        bindTrack(row, i, t);
        row->setTitle(t.name);
        row->setSubtitle(t.artist);
        row->setInfoText(pb()->sourceText(t.source));
        row->setDurationText(queueDurationText(t.source, t.path));
        row->setFixedHeight(kRowH);
        row->setCurrent(i == m_currentRow);
        layout->insertWidget(layout->count() - 1, row);
        m_rows.append(row);

        // 悬停时以操作按钮替换来源和时长。
        auto *zone = new QWidget;
        zone->setFixedSize(kActionZoneW, kActionZoneH);

        auto *nextBtn = QWButton::icon(QStringLiteral("skip-forward"),
                                       QStringLiteral("下一首播放"), zone);
        nextBtn->setGeometry(36, 2, 36, 36);
        connect(nextBtn, &QWButton::clicked, this, [this, i] { playRowNext(i); });

        // 平台喜欢操作按需查询，先更新界面再等待音源确认。
        const QString id = platformLikeSource(t.source);
        if (t.source < 0)
            addLocalHeart(row, zone, i);
        else if (!id.isEmpty()) {
            const LikeKey key{id, t.path};
            auto *heart = QWButton::icon(QStringLiteral("heart"), QStringLiteral("加入平台我喜欢"), zone);
            heart->setCheckable(true);
            heart->setGeometry(0, 2, 36, 36);
            m_hearts.insert(key, RowHeart{heart});
            m_likeAccounts.tryEmplace(id);
            connect(heart, &QWButton::clicked, this, [this, key](bool checked) {
                toggleRowLike(key, checked);
            });
            connect(row, &QWListItem::hoveredChanged, this, [this, key](bool hovered) {
                if (hovered)
                    askRowLike(key);
            });
        }

        auto *starBtn = QWButton::icon(QStringLiteral("star"),
                                       QStringLiteral("收藏到收藏夹"), zone);
        starBtn->setGeometry(74, 2, 36, 36);
        connect(starBtn, &QWButton::clicked, this, [this, i] { favoriteRow(queue()->trackAt(i)); });

        auto *delBtn = QWButton::icon(QStringLiteral("trash"), QStringLiteral("移除"), zone);
        delBtn->setGeometry(112, 2, 36, 36);
        connect(delBtn, &QWButton::clicked, this, [this, i] { removeRow(i); });

        const QString path = t.path;
        const int source = t.source;
        row->setActionWidget(zone);

        // 按路径重新查询下标，避免队列变化后跳到其他曲目。
        connect(row, &QWListItem::clicked, this,
                [this, i, path, source] {
            if (m_batch) {
                if (i == m_currentRow || m_queueDirty)
                    return;
                if (!m_selected.remove(i))
                    m_selected.insert(i);
                m_rows.at(i)->setChecked(m_selected.contains(i));
                updateSelection();
            } else {
                onRowClicked(i, path, source);
            }
        });
        // 先挂好悬停按钮和爱心监听，show 会立即给静止指针下的新行派发 Enter。
        // 保留显式 show，使 locateCurrent 能同步量到已布局的行几何。
        row->show();
    }

    syncLikeAccounts();
    refreshHeader();
    // 删除会替换整批行。布局完成后光标可能从未移动，Qt 不保证补发 Enter。
    if (isVisible())
        QTimer::singleShot(0, this, &PlayQueuePanel::restoreRowHover);
}

void PlayQueuePanel::restoreRowHover()
{
    if (!isVisible() || m_exitSlid || m_queueDirty || isPreviewing())
        return;
    auto *viewport = m_queueScroll->viewport();
    const auto pos = QCursor::pos();
    if (!viewport->rect().contains(viewport->mapFromGlobal(pos)))
        return;
    // 0ms 定时器可先于 LayoutRequest 交付，命中前同步行几何。
    m_rowsHost->layout()->activate();
    auto *hit = window()->childAt(window()->mapFromGlobal(pos));
    if (!hit || !m_rowsHost->isAncestorOf(hit))
        return;
    while (hit->parentWidget() != m_rowsHost)
        hit = hit->parentWidget();
    if (auto *row = qobject_cast<QWListItem *>(hit))
        row->setHovered(true);
}

void PlayQueuePanel::addLocalHeart(QWListItem *row, QWidget *zone, int index)
{
    auto *heart = QWButton::icon("heart", "添加到我喜欢的", zone);
    heart->setCheckable(true);
    heart->setGeometry(0, 2, 36, 36);
    auto *store = LocalFavoritesStore::instance();
    const auto sync = [this, store, index, heart] {
        const bool liked = store->isLocalLiked(queue()->trackAt(index).path);
        heart->setChecked(liked);
        heart->setToolTip(liked ? "从我喜欢的移除" : "添加到我喜欢的");
    };
    // 只在悬停时监听本地库，避免一次喜欢操作触发整张队列的路径查询。
    connect(row, &QWListItem::hoveredChanged, heart, [this, heart, store, sync](bool on) {
        disconnect(m_hoverLikeConnection);
        if (!on)
            return;
        sync();
        m_hoverLikeConnection = connect(store, &LocalFavoritesStore::localLikesChanged, heart, sync);
    });
    connect(heart, &QWButton::clicked, this, [this, index, store, sync] {
        const auto t = queue()->trackAt(index);
        if (!m_queueDirty && t.source < 0)
            store->toggleLocalLike(t.path, {{"title", t.name}, {"artist", t.artist}, {"cover", t.cover}});
        sync(); // 写盘失败也要撤销按钮自行切换的勾选态
    });
}

void PlayQueuePanel::rebuildSavedRows()
{
    if (!m_savedHost)
        return;
    auto *layout = qobject_cast<QVBoxLayout *>(m_savedHost->layout());
    if (!layout)
        return;
    m_savedDirty = false;
    clearRows(layout);
    m_savedRows.clear();

    auto *model = queue()->savedPlaylists();
    const int n = model->rowCount();
    for (int i = 0; i < n; ++i) {
        const QModelIndex idx = model->index(i, 0);
        const int playlistId = idx.data(Qt::UserRole + 1).toInt();    // PlaylistIdRole
        const QString name = idx.data(Qt::UserRole + 2).toString();   // NameRole
        const int songCount = idx.data(Qt::UserRole + 3).toInt();     // SongCountRole

        QWListItem *row = new QWListItem(m_savedHost);
        row->setLeadingText(QString::number(i));
        row->setTitle(name);
        row->setSubtitle(QStringLiteral("%1 首").arg(songCount));
        row->setFixedHeight(kSavedRowH);
        row->setCurrent(m_previewId == playlistId);
        layout->insertWidget(layout->count() - 1, row);
        m_savedRows.append(row);

        auto *zone = new QWidget;
        zone->setFixedSize(kSavedActionW, 32);
        auto *loadBtn = QWButton::icon(QStringLiteral("arrow-right"),
                                       QStringLiteral("加载"), zone);
        loadBtn->setGeometry(0, 0, 32, 32);
        connect(loadBtn, &QWButton::clicked, this, [this, playlistId] { loadSaved(playlistId); });
        auto *renameBtn = QWButton::icon(QStringLiteral("pencil"),
                                         QStringLiteral("重命名"), zone);
        renameBtn->setGeometry(34, 0, 32, 32);
        connect(renameBtn, &QWButton::clicked, this, [this, playlistId, name] {
            LocalDialogs::inputText(QStringLiteral("重命名播放列表"),
                QStringLiteral("输入新的名称："), name,
                [this, playlistId](bool ok, const QString &text) {
                    const QString newName = text.trimmed();
                    if (!ok || newName.isEmpty())
                        return;
                    queue()->renamePlaylist(playlistId, newName);
                });
        });
        auto *delBtn = QWButton::icon(QStringLiteral("trash"),
                                      QStringLiteral("删除"), zone);
        delBtn->setGeometry(68, 0, 32, 32);
        connect(delBtn, &QWButton::clicked, this, [this, playlistId, name] {
            QWDialog::confirm(QStringLiteral("删除播放列表"),
                QStringLiteral("将删除「%1」，是否继续？").arg(name),
                [this, playlistId] { queue()->deletePlaylist(playlistId); },
                QStringLiteral("确定"), true);
        });

        // 点击已保存的列表进入预览。
        connect(row, &QWListItem::clicked, this,
                [this, playlistId, name] { enterPreview(playlistId, name); });
        // 悬停换钮（无信息链非交换态，直接钮区显隐；setActionWidget 后再隐）
        row->setActionWidget(zone);
        connect(row, &QWListItem::hoveredChanged, zone, &QWidget::setVisible);
        zone->hide();
    }
    if (m_savedEmpty)
        m_savedEmpty->setVisible(n == 0);
}

// ------------------------------------------------------------- 头部/定位/编辑态

void PlayQueuePanel::refreshHeader()
{
    const bool previewing = m_previewId >= 0;
    m_title->setText(previewing ? QStringLiteral("预览：%1").arg(m_previewName)
                                : QStringLiteral("播放列表"));
    m_title->setStyleSheet(
        QStringLiteral("color: %1;").arg(themeColorName(QWTheme::Role::Ink)));
    m_countPill->setText(QStringLiteral("%1首").arg(queue()->count()));
    m_countPill->setVisible(!previewing && !m_batch);
    m_countPill->setStyleSheet(QStringLiteral(
        "background: %1; color: #FFFFFF; border-radius: 8px; padding: 0 8px;"
        " font-size: %3px; font-weight: bold;")
        .arg(themeColorName(QWTheme::Role::Accent))
        .arg(kTextMain));
    m_refreshBtn->setVisible(!previewing && !m_batch);
    m_editBtn->setVisible(!m_batch);
    m_batchBtn->setVisible(!previewing && !m_batch);
    m_batchBtn->setEnabled(queue()->count() > 0);
    if (m_batch)
        updateSelection();
    if (auto *chip = qobject_cast<QueueChip *>(m_curListChip)) {
        chip->setPreviewMode(previewing);
        chip->setCount(queue()->count());
    }
    // 根据预览状态和队列是否为空更新按钮。
    if (m_saveBtn) {
        m_saveBtn->setText(previewing ? QStringLiteral("加载该保存的列表")
                                      : QStringLiteral("保存当前播放列表"));
        const bool enabled = previewing ? m_previewId >= 0 : queue()->count() > 0;
        m_saveBtn->setEnabled(enabled);
    }
}

void PlayQueuePanel::refreshTheme()
{
    // QSS 标签色是构造期快照：主题切换全量重设（自绘件走 token 无需处理）
    if (m_editTitle)
        m_editTitle->setStyleSheet(
            QStringLiteral("color: %1;").arg(themeColorName(QWTheme::Role::Ink)));
    if (m_savedLabel)
        m_savedLabel->setStyleSheet(
            QStringLiteral("color: %1;").arg(themeColorName(QWTheme::Role::Ink2)));
    if (m_savedEmpty)
        m_savedEmpty->setStyleSheet(
            QStringLiteral("color: %1;").arg(themeColorName(QWTheme::Role::Ink2)));
    Q_UNUSED(m_clearBtn)
    if (m_editInner)
        m_editInner->update();   // QueueChip 自绘重取 token
    refreshHeader();
}

void PlayQueuePanel::locateCurrent()
{
    if (m_previewId >= 0)
        return;
    const int i = queue()->playListIndex();
    if (i < 0 || i >= m_rows.size())
        return;
    // 重建后 QLayout 可能尚未激活，各行的坐标仍为零。
    // 必须先完成布局，再计算让当前曲目居中的滚动位置。
    if (QLayout *lay = m_rowsHost->layout())
        lay->activate();
    m_rowsHost->adjustSize();
    QWListItem *row = m_rows.at(i);
    const QPoint rowPos = row->mapTo(m_rowsHost, QPoint(0, 0));
    const int target = rowPos.y() + row->height() / 2
                       - m_queueScroll->viewport()->height() / 2;
    m_queueScroll->verticalScrollBar()->setValue(qMax(0, target));   // Center 同义
}

void PlayQueuePanel::setBatchMode(bool on)
{
    if (m_batch == on || (on && (isPreviewing() || m_exitSlid || m_queueDirty)))
        return;
    if (on && m_edit)
        setEdit(false);
    m_batch = on;
    m_selected.clear();
    for (auto *row : std::as_const(m_rows)) {
        row->setChecked(false);
        row->setCheckable(on);
    }
    for (auto *button : {m_selectAllBtn, m_removeBtn, m_cancelBtn})
        button->setVisible(on);
    refreshHeader();
}

void PlayQueuePanel::updateSelection()
{
    const auto available = m_rows.size() - int(m_currentRow >= 0);
    m_title->setText(QStringLiteral("已选 %1 首").arg(m_selected.size()));
    m_selectAllBtn->setText(available && m_selected.size() == available ? "取消全选" : "全选");
    m_selectAllBtn->setEnabled(available > 0);
    m_removeBtn->setEnabled(!m_selected.isEmpty());
}

void PlayQueuePanel::setEdit(bool on)
{
    if (m_edit == on || m_exitSlid)
        return;
    m_edit = on;
    // 入场中打开管理栏时先停靠到锚点。
    if (m_slide)
        m_slide->stop();
    m_slideProgress = 0;
    reposition();
    if (m_editSlide)
        m_editSlide->stop();   // 反向点击从当前宽度续接，旧的收起回调不能再隐藏编辑列
    if (on) {
        refreshRows();
        m_editPane->show();
    }
    m_editSlide = new QVariantAnimation(this);
    m_editSlide->setDuration(460);
    m_editSlide->setEasingCurve(QEasingCurve::OutExpo);
    m_editSlide->setStartValue(m_editPane->width());
    m_editSlide->setEndValue(on ? kEditW : 0);
    connect(m_editSlide, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &v) {
                m_editPane->setFixedWidth(v.toInt());
                reposition();
            });
    if (!on)
        connect(m_editSlide, &QVariantAnimation::finished, m_editPane, &QWidget::hide);
    m_editSlide->start(QAbstractAnimation::DeleteWhenStopped);

    if (on) {
        auto *effect = new QGraphicsOpacityEffect(m_editInner);
        effect->setOpacity(0.0);
        m_editInner->setGraphicsEffect(effect);
        auto *fade = new QPropertyAnimation(effect, "opacity", m_editInner);
        fade->setDuration(360);
        fade->setEasingCurve(QEasingCurve::OutCubic);
        fade->setStartValue(0.0);
        fade->setEndValue(1.0);
        fade->start(QAbstractAnimation::DeleteWhenStopped);
    } else {
        m_editInner->setGraphicsEffect(nullptr);
    }
}

void PlayQueuePanel::enterPreview(int playlistId, const QString &name)
{
    m_previewId = playlistId;
    m_previewName = name;
    queue()->previewPlaylist(playlistId);   // IPC queue.previewPlaylist → 事件回灌
    m_queueDirty = m_savedDirty = true;
    scheduleRefresh();
    refreshHeader();
    m_queueScroll->verticalScrollBar()->setValue(0);
}

void PlayQueuePanel::exitPreview()
{
    if (m_previewId < 0)
        return;
    m_previewId = -1;
    m_previewName.clear();
    queue()->playlistPreview()->clear();
    m_queueDirty = m_savedDirty = true;
    scheduleRefresh();
    m_queueScroll->verticalScrollBar()->setValue(0);
}

void PlayQueuePanel::loadSaved(int playlistId)
{
    if (playlistId >= 0)
        queue()->loadPlaylist(playlistId);   // IPC queue.loadPlaylist；结果走
                                             // playlistLoaded 事件分支（补播/提示）
}

// ------------------------------------------------------------- 行操作

void PlayQueuePanel::bindTrack(QWListItem *row, int index, const QueueTrack &track)
{
    const int preview = m_previewId;
    row->setCoverProvider([this, row, index, preview, hint = track.cover] {
        const QString url = preview >= 0 ? hint : queue()->trackAt(index).cover;
        return CoverLoader::instance()->forPaint(url, {CoverSize::Row, 44}, row);
    }, true);
    row->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(row, &QWidget::customContextMenuRequested, this, [this, row, index, preview, track](QPoint pos) {
        if (m_batch)
            return;
        auto *menu = new QWContextMenu(this);
        // 菜单打开期间队列可能切歌、重排或重建。不能按旧下标操作别的歌。
        const auto item = [this, menu, index, preview, track, guard = QPointer(row)]
                          (const QString &icon, const QString &text, auto action) {
            return menu->addItem(icon, text, [this, guard, index, preview, track, action] {
                if (!guard || m_previewId != preview || m_rows.value(index) != guard)
                    return;
                const auto current = preview >= 0 ? track : queue()->trackAt(index);
                if (current.path == track.path && current.source == track.source)
                    action(current);
            });
        };
        item("play", tr("播放"), [this, index](const QueueTrack &song) {
            onRowClicked(index, song.path, song.source);
        });
        auto *next = item("skip-forward", tr("下一首播放"), [this, preview, index](const QueueTrack &song) {
            if (preview >= 0)
                pb()->playNext(song.name, song.path, song.artist, song.source, song.cover);
            else
                playRowNext(index);
        });
        item("star", tr("收藏到收藏夹"), [this](const QueueTrack &song) { favoriteRow(song); });
        if (track.source == 0 || MusicApiService::instance()->canDownload(track.source)) {
            const auto download = [this](const QueueTrack &song, bool saveAs) {
                if (song.source == 0)
                    Storage::downloadTrack(song.source, song.path, song.name, song.artist, {}, saveAs);
                else
                    SourceDownloads::enqueue(this, {QVariantMap{{"source", song.source}, {"hash", song.path},
                        {"title", song.name}, {"artist", song.artist}, {"cover", song.cover}}}, saveAs);
            };
            item("download", tr("下载到本地"), [download](const QueueTrack &song) { download(song, false); });
            item("folder", tr("另存为…"), [download](const QueueTrack &song) { download(song, true); });
        }
        if (preview < 0) {
            auto *remove = item("trash", tr("从播放列表移除"), [this, index](const QueueTrack &) {
                removeRow(index);
            });
            if (queue()->playListIndex() == index) {
                remove->setEnabled(false);
                next->setEnabled(false);
            }
        }
        menu->popupAt(row->mapToGlobal(pos));
    });
}

void PlayQueuePanel::onRowClicked(int row, const QString &path, int source)
{
    if (m_previewId >= 0) {
        m_pendingPlayIndex = row;
        loadSaved(m_previewId);
        return;
    }
    // 按路径重新定位，避免使用过期行号。
    const auto candidate = queue()->trackAt(row);
    const int target = candidate.path == path && candidate.source == source
        ? row : queue()->indexOfPath(path, source);
    if (target < 0)
        return;
    queue()->setPlayListIndex(target);   // IPC queue.setPlayListIndex（乐观本地）
    pb()->playIndex(target);             // IPC playback.playIndex → daemon 起播
}

void PlayQueuePanel::playRowNext(int row)
{
    const int cur = queue()->playListIndex();
    if (row == cur)
        return;
    queue()->moveTo(row, cur + 1);   // moveTo 收紧越界下标并带着当前播放行一起挪
    QWTip::show(QStringLiteral("已设为下一首"), 1);
}

void PlayQueuePanel::removeRow(int row)
{
    if (queue()->playListIndex() != row)
        queue()->remove(row, 1);   // 当前播放行不可移除
}

void PlayQueuePanel::favoriteRow(const QueueTrack &track)
{
    const auto &[name, path, artist, source, cover] = track;
    if (path.isEmpty())
        return;
    const QString sourceId = source < 0 ? QStringLiteral("local") : pluginIdOfSource(source);
    if (sourceId.isEmpty() || path.isEmpty()) {
        QWTip::show(QStringLiteral("无法识别曲目来源，收藏未记录"), 0);
        return;
    }
    QVariantMap song;
    song.insert(QStringLiteral("sourceId"), sourceId);
    song.insert(QStringLiteral("trackId"), source < 0
                                              ? LocalFavoritesStore::instance()->trackIdForPath(path)
                                              : path);
    if (source < 0)
        song.insert(QStringLiteral("path"), path);
    song.insert(QStringLiteral("title"), name);
    song.insert(QStringLiteral("artist"), artist);
    song.insert(QStringLiteral("cover"), cover);
    song.insert(QStringLiteral("duration"), 0);
    FavoritePickerDialog::pick(song);
}

// 队列快照没有时长。本地曲目按路径、在线曲目按音源和曲目 ID 查询收藏快照，
// 没有记录时保持空白。
QString PlayQueuePanel::queueDurationText(int source, const QString &path) const
{
    if (path.isEmpty())
        return {};
    const QString sourceId =
        source < 0 ? QStringLiteral("local") : pluginIdOfSource(source);
    if (sourceId.isEmpty())
        return {};
    const QVariantList items = LocalFavoritesStore::instance()->items();
    for (const QVariant &entry : items) {
        const QVariantMap it = entry.toMap();
        const bool isLocal = it.value(QStringLiteral("isLocal")).toBool();
        bool match = false;
        if (source < 0 && isLocal)
            match = it.value(QStringLiteral("path")).toString() == path;
        else if (source >= 0 && !isLocal)
            match = it.value(QStringLiteral("sourceId")).toString() == sourceId
                && it.value(QStringLiteral("trackId")).toString() == path;
        if (!match)
            continue;
        const qint64 ms = it.value(QStringLiteral("duration")).toLongLong();
        if (ms > 0)
            return pb()->fmt(ms);
        return {};
    }
    return {};
}

QString PlayQueuePanel::pluginIdOfSource(int source) const
{
    // 队列使用 MediaIdentity 数字句柄，SourceCatalog 的 id 已是插件字符串。
    const QString id = MediaIdentity::providerId(source);
    return source > 0 && !SourceCatalog::instance()->isEnabled(id) ? QString() : id;
}

QString PlayQueuePanel::platformLikeSource(int source) const
{
    const QString id = pluginIdOfSource(source);
    if (id.isEmpty() || id == QLatin1String("local") || id == QLatin1String("webdav"))
        return QString();
    const QVariantMap info = SourceCatalog::instance()->sourceInfo(id);
    const QVariant exported = info.value(QStringLiteral("exports"));
    // 仅在 exports 明确不包含 like 时提前拒绝，缺省时由调用结果判断支持情况。
    if (!exported.isValid())
        return id;
    return exported.toStringList().contains(QLatin1String("like")) ? id : QString();
}

void PlayQueuePanel::syncLikeAccounts()
{
    for (auto it = m_likeAccounts.begin(); it != m_likeAccounts.end(); ++it) {
        const auto info = SourceCatalog::instance()->sourceInfo(it.key());
        const QVariantList identity{info.value("enabled"), info.value("loggedIn").toBool(),
                                    info.value("nickname"), info.value("version"), info.value("settings")};
        if (it.value() == identity)
            continue;
        const bool initial = it.value().isEmpty();
        it.value() = identity;
        if (initial)
            continue;
        for (auto h = m_hearts.begin(); h != m_hearts.end(); ++h) {
            if (h.key().first != it.key())
                continue;
            setRowLike(h.key(), false);
            h->known = false;
            h->button->setVisible(info.value("enabled").toBool());
        }
    }
}

void PlayQueuePanel::setRowLike(const LikeKey &key, bool liked)
{
    auto it = m_hearts.find(key);
    if (it == m_hearts.end())
        return;
    it->query = 0; // 成功变更、新操作和换账号均使在途查询失效
    it->known = true;
    it->button->setChecked(liked);
    it->button->setEnabled(true);
    it->button->setToolTip(liked ? QStringLiteral("移出平台我喜欢") : QStringLiteral("加入平台我喜欢"));
}

void PlayQueuePanel::askRowLike(const LikeKey &key)
{
    auto it = m_hearts.find(key);
    if (it == m_hearts.end() || it->known || it->query)
        return;
    const quint64 serial = it->query = ++m_likeSerial;
    SourceCatalog::instance()->isLiked(key.first, key.second,
        [self = QPointer(this), key, serial](const SourceCatalog::Reply &result) {
            if (!self || self->m_hearts.value(key).query != serial)
                return;
            self->setRowLike(key, result.ok && result.value.toMap().value(key.second).toBool());
        });
}

void PlayQueuePanel::toggleRowLike(const LikeKey &key, bool next)
{
    auto it = m_hearts.find(key);
    if (it == m_hearts.end())
        return;
    setRowLike(key, next);
    const quint64 serial = it->query = ++m_likeSerial;
    it->button->setEnabled(false);
    SourceCatalog::instance()->like(key.first, key.second, next,
        [this, self = QPointer(this), key, next, serial](const SourceCatalog::Reply &result) {
            // 成功时 SourceCatalog 紧接着广播 trackLikedChanged，统一从那里同步。
            if (!self || result.ok || m_hearts.value(key).query != serial)
                return;
            setRowLike(key, !next);
            const QString &id = key.first;
            const QString code = result.code;
            if (code == QLatin1String("unsupported")) {
                if (!m_likeUnsupportedTold.value(id, false)) {
                    m_likeUnsupportedTold.insert(id, true);
                    const QString name = SourceCatalog::instance()->sourceName(id);
                    QWTip::show(QStringLiteral("%1 暂不支持“我喜欢”，爱心不可用")
                                    .arg(name.isEmpty() ? id : name), 0);
                }
                return;
            }
            if (code == QLatin1String("signIn"))
                PageKit::promptSignIn(id);
            else
                QWTip::show(result.message.isEmpty() ? QStringLiteral("操作失败")
                                                     : result.message, 0);
        });
}

// ------------------------------------------------------------- 尺寸/开合动画

void PlayQueuePanel::refreshPaneHeights()
{
    int hostH = 0;
    if (QWidget *host = anchor() ? anchor()->window() : nullptr)
        hostH = host->height();
    const int h = qBound(kMinPanelH, hostH > 0 ? hostH - 180 : 720, 1400);
    content()->setFixedSize(kPanelW + m_editPane->width(), h);
    const int pad = 2 * contentMargin();
    resize(content()->size() + QSize(pad, pad));
    const int H = h;
    m_editInner->setGeometry(0, 0, kEditW, H);
    if (m_savedScroll)
        m_savedScroll->setGeometry(12, 128, kEditW - 24, qMax(80, H - 188));
    if (m_savedEmpty)
        m_savedEmpty->setGeometry(12, 180, kEditW - 24, 22);
    if (m_saveBtn)
        m_saveBtn->setGeometry(12, H - 48, 150, 36);
    if (m_clearBtn)
        m_clearBtn->setGeometry(174, H - 48, 114, 36);
}

void PlayQueuePanel::reposition()
{
    if (!anchor())
        return;
    refreshPaneHeights();
    if (auto *bar = qobject_cast<PlayBarWidget *>(anchor()->parentWidget()))
        setAnchorGap(8 + anchor()->mapTo(bar, QPoint()).y());
    const QPoint target = anchoredPosition();
    // 每一帧使用当前主窗坐标重新计算，避免上次管理栏宽度、拉伸前锚点回写。
    move(target.x() + qRound((parentWidget()->width() - target.x()) * m_slideProgress),
         target.y());
}

void PlayQueuePanel::slide(bool out)
{
    if (m_slide)
        m_slide->stop();
    auto *animation = new QVariantAnimation(this);
    m_slide = animation;
    animation->setDuration(out ? 240 : 450);
    animation->setEasingCurve(out ? QEasingCurve::OutCubic : QEasingCurve::OutExpo);
    animation->setStartValue(m_slideProgress);
    animation->setEndValue(out ? 1.0 : 0.0);
    connect(animation, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_slideProgress = v.toReal();
        reposition();
    });
    if (out)
        connect(animation, &QVariantAnimation::finished, this, &QWidget::close);
    animation->start(QAbstractAnimation::DeleteWhenStopped);
}

void PlayQueuePanel::popup()
{
    if (isVisible()) {
        reposition();
        return;
    }
    refreshRows();
    m_slideProgress = 1.0;
    QWPopup::popup();
    slide(false);
}

void PlayQueuePanel::closeEvent(QCloseEvent *event)
{
    m_rebuildTick->stop();
    if (m_editSlide)
        m_editSlide->stop();
    if (isVisible() && anchor() && anchor()->isVisible() && parentWidget()->isVisible()) {
        if (!m_exitSlid) {
            m_exitSlid = true;
            event->ignore();
            slide(true);
            return;
        }
        if (m_slide && m_slide->state() == QAbstractAnimation::Running) {
            event->ignore();
            return;
        }
    }
    if (m_slide)
        m_slide->stop();
    m_exitSlid = true;
    // 关闭时重置编辑动画和预览状态。
    m_edit = false;
    setBatchMode(false);
    m_editPane->hide();
    m_editPane->setFixedWidth(0);
    m_editInner->setGraphicsEffect(nullptr);
    m_pendingPlayIndex = -1;
    exitPreview();
    m_exitSlid = false;
    QWPopup::closeEvent(event);
}

#include "PlayQueuePanel.moc"
