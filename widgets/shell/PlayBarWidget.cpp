// SPDX-License-Identifier: Apache-2.0

#include "PlayBarWidget.h"
#include "QWStageColors.h"

#include "QWCoverBox.h"
#include "../pages/PageKit.h"
#include "../pages/MusicInfoDialog.h"
#include "../pages/StorageList.h"
#include "../pages/SourceDownloads.h"
#include "api/MusicApiService.h"
#include <QWheelEvent>
#include "QWDialogs.h"
#include "QWIcon.h"
#include "QWListItem.h"
#include "QWMenu.h"
#include "QWPopup.h"

#include "AppFont.h"
#include "../local/FavoritePickerDialog.h"
#include "PlayerOptionsPopup.h"
#include "PlayQueuePanel.h"
#include "QWSliders.h"
#include "QWTheme.h"
#include "widgets/Config.h"
#include "QWWidgets.h"
#include "api/LocalFavoritesStore.h"
#include "api/SourceCatalog.h"
#include "cpp/MediaIdentity.h"
#include "cpp/audio/AudioEngine.h"
#include "cpp/playback/Playback.h"

#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <cmath>

namespace {
// 播放条图标通过 QWIcon 按需加载。
constexpr const char *kIconHeart = "heart";
constexpr const char *kIconPrev = "skip-back";
constexpr const char *kIconNext = "skip-forward";
constexpr const char *kIconPlay = "play";
constexpr const char *kIconPause = "pause";
constexpr const char *kIconVolume = "volume-2";
constexpr const char *kIconVolumeMuted = "volume-x";
constexpr const char *kIconQueue = "list-music";
constexpr const char *kIconDetail = "info";
constexpr const char *kIconCover = "music";
// 封面悬停图标表示展开或收起歌词页。
constexpr const char *kIconLyricExpand = "maximize-2";
constexpr const char *kIconLyricCollapse = "minimize-2";
constexpr const char *kIconOptions = "sliders-horizontal";
constexpr const char *kIconDesktop = "app-window";
// 两翼各 180：封面 40 + 间距 5 + 文案 135 = 右侧五个 32 按钮 + 四个 5 间距。
constexpr int kMetaWidth = 135;
// 循环模式图标按 Playback::cycleIndex 排列。
QString cycleIconName(int cycle)
{
    switch (qBound(0, cycle, 3)) {
    case 0: return QStringLiteral("repeat");       // 列表循环
    case 1: return QStringLiteral("repeat-1");     // 单曲循环
    case 2: return QStringLiteral("shuffle");      // 随机播放
    default: return QStringLiteral("square");      // 暂停操作
    }
}

// 点击歌名或歌手可切换歌词页，右键打开搜索菜单。
class ClickableLabel final : public QLabel
{
public:
    using QLabel::QLabel;
    std::function<void()> onClick;
    std::function<void(const QPoint &)> onContext;

    void setFullText(const QString &text)
    {
        m_fullText = text;
        elide();
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        elide();
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && onClick)
            onClick();
        QLabel::mousePressEvent(e);
    }
    void contextMenuEvent(QContextMenuEvent *e) override
    {
        if (onContext)
            onContext(e->globalPos());
    }

private:
    void elide()
    {
        const auto displayed = fontMetrics().elidedText(m_fullText, Qt::ElideRight, width());
        setText(displayed);
        setToolTip(displayed == m_fullText ? QString() : m_fullText);
    }

    QString m_fullText;
};

} // namespace

PlayBarWidget::PlayBarWidget(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("playBar"));
    setFixedHeight(78);
    m_pb = Playback::create(nullptr, nullptr);
    buildUi();
    bindPlayback();
}

void PlayBarWidget::buildUi()
{
    auto *rootLayout = new QHBoxLayout(this);
    // 中间两行总高 62px，上下各留 8px。窄窗只压缩两边留白和按钮间距，保留点击区域。
    rootLayout->setContentsMargins(6, 8, 6, 4);
    rootLayout->setSpacing(5);
    rootLayout->addSpacerItem(new QSpacerItem(10, 0, QSizePolicy::Maximum));

    m_cover = new QWCoverBox(this);
    m_cover->setFixedSize(40, 40);
    m_cover->setCornerRadius(8);
    m_cover->setSurfaceRole(QWTheme::Role::Raised);
    m_cover->setPlaceholder(QStringLiteral("music"));
    m_cover->setGlyphPixelSize(16);
    m_cover->setCursor(Qt::PointingHandCursor);
    connect(m_cover, &QWCoverBox::clicked, this, &PlayBarWidget::toggleLyricsRequested);
    m_cover->setHoverToggleEnabled(true);
    m_cover->setHoverIconName(QLatin1String(kIconLyricExpand));

    auto *meta = new QWidget(this);
    auto *metaLayout = new QVBoxLayout(meta);
    metaLayout->setContentsMargins(0, 0, 0, 0);
    metaLayout->setSpacing(1);
    m_title = new ClickableLabel(QString(), meta);
    m_title->setObjectName(QStringLiteral("nowPlaying"));
    m_artist = new ClickableLabel(QString(), meta);
    m_artist->setObjectName(QStringLiteral("nowPlayingSub"));
    const auto onMetaClick = [this] { emit toggleLyricsRequested(); };
    const auto onMetaContext = [this](const QPoint &gp) { metaContextMenu(gp); };
    for (auto *area : {meta, static_cast<QWidget *>(m_cover)}) {
        area->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(area, &QWidget::customContextMenuRequested, this,
                [this, area](QPoint pos) { metaContextMenu(area->mapToGlobal(pos)); });
    }
    static_cast<ClickableLabel *>(m_title)->onClick = onMetaClick;
    static_cast<ClickableLabel *>(m_title)->onContext = onMetaContext;
    static_cast<ClickableLabel *>(m_artist)->onClick = onMetaClick;
    static_cast<ClickableLabel *>(m_artist)->onContext = onMetaContext;
    m_title->setCursor(Qt::PointingHandCursor);
    m_artist->setCursor(Qt::PointingHandCursor);
    m_title->setFixedSize(kMetaWidth, 16);
    m_artist->setFixedSize(kMetaWidth, 14);
    metaLayout->addWidget(m_title);
    metaLayout->addWidget(m_artist);
    rootLayout->addWidget(m_cover, 0, Qt::AlignVCenter);
    rootLayout->addWidget(meta, 0, Qt::AlignVCenter);

    // 由收藏夹选择器决定目标目录。
    const auto iconCircle = [](const QString &lucide, const QString &tip, QWidget *parent) {
        auto *b = QWButton::icon(lucide, tip, parent);
        b->setProperty("iconCircle", true);
        // 属性选择器规则重读（applyVariant 同契约：动态属性变更后须
        // unpolish/polish 让 QSS 规则缓存重算，否则 [iconCircle] 永不命中）
        b->style()->unpolish(b);
        b->style()->polish(b);
        return b;
    };

    // —— 中列：上=运输行（水平居中），下=进度行（时间随进度条两端）——
    auto *center = new QWidget(this);
    // 竖直 Expanding 是中列双行整体居中的关键：QHBox 交叉轴只按「最大 item
    // hint」高度从顶部排布、不做逐 item 居中——非 Expanding 的中列会以
    // hint=66 顶在 y=4，底部整块留白；Expanding 让中列吃满 70 高单元，内部
    // 双 stretch 才各分到 2px，运输行/进度行对称落在 y=6..72，不贴上/下沿。
    center->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto *centerLayout = new QVBoxLayout(center);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(0);

    auto *controls = new QHBoxLayout();
    controls->setSpacing(1);
    m_desktopBtn = iconCircle(kIconDesktop, tr("桌面部件"), center);
    connect(m_desktopBtn, &QWButton::clicked, this, &PlayBarWidget::showDesktopWidgetsMenu);
    m_volumeBtn = iconCircle(kIconVolume, tr("音量"), center);
    m_cycle = iconCircle(cycleIconName(0), QStringLiteral("播放循环"), center);
    m_prev = iconCircle(kIconPrev, QStringLiteral("上一首"), center);
    m_playToggle = new QWButton(QWButton::Variant::Primary, QString(), center);
    // objectName 供 QSS 覆写：primary 默认 padding 7x18 在 36px 定宽钮上把
    // 内容区吃成 0 宽，字形被裁没。
    m_playToggle->setObjectName(QStringLiteral("playToggle"));
    m_playToggle->setCursor(Qt::PointingHandCursor);
    m_playToggle->setFixedSize(36, 36);
    m_playToggle->setIconSize({20, 20});
    m_next = iconCircle(kIconNext, QStringLiteral("下一首"), center);
    for (auto *button : {m_prev, m_playToggle, m_next})
        button->setSolidPlaybackGlyph(true);
    m_optionsBtn = iconCircle(kIconOptions, QStringLiteral("播放器控制"), center);
    connect(m_prev, &QWButton::clicked, m_pb, &Playback::previous);
    connect(m_playToggle, &QPushButton::clicked, m_pb, &Playback::togglePlay);
    connect(m_next, &QWButton::clicked, m_pb, [this] { m_pb->next(false); });
    connect(m_cycle, &QWButton::clicked, this, [this] {
        m_pb->setCycleIndex(m_pb->cycleIndex() < 3 ? m_pb->cycleIndex() + 1 : 0);
    });
    connect(m_optionsBtn, &QWButton::clicked, this, [this] {
        // 锚点按钮负责开关。弹窗的外部点击过滤会忽略该按钮。
        if (!m_optionsPopup)
            m_optionsPopup = new PlayerOptionsPopup(m_optionsBtn, this);
        if (m_optionsPopup->isVisible())
            m_optionsPopup->close();
        else
            m_optionsPopup->popup();
    });
    controls->addStretch(1);
    controls->addWidget(m_desktopBtn);
    for (auto *button : {m_cycle, m_prev, m_playToggle, m_next, m_optionsBtn, m_volumeBtn}) {
        controls->addSpacerItem(new QSpacerItem(4, 0, QSizePolicy::Maximum));
        controls->addWidget(button);
    }
    controls->addStretch(1);

    // 进度行：时间标签随进度条两端；滑块 rect 26px 承载悬停气泡(26)/手柄(12)。
    // 两端文字向进度条对齐。长音频预留宽度，避免进度变化挤压滑块。
    auto *progressRow = new QHBoxLayout();
    progressRow->setSpacing(6);
    m_timeElapsed = new QLabel(QStringLiteral("00:00"), this);
    m_timeElapsed->setObjectName(QStringLiteral("nowPlayingSub"));
    m_progress = new QWProgressSlider(this);
    m_progress->setFormatter([this](qint64 ms) { return m_pb->fmt(ms); });
    m_progress->setFixedHeight(26);
    m_timeTotal = new QLabel(QStringLiteral("00:00"), this);
    m_timeTotal->setObjectName(QStringLiteral("nowPlayingSub"));
    // 时间宽度必须用文字字体测量，图标字体的数字字宽可能不正确。
    QFont timeFont = m_timeElapsed->font();
    timeFont.setFamily(AppFont::textFamily());
    timeFont.setPixelSize(11);   // QSS #nowPlayingSub font-size 同值
    const QFontMetrics fm(timeFont);
    const auto setTimeWidth = [this, shortW = fm.horizontalAdvance("88:88") + 4,
                                longW = fm.horizontalAdvance("88:88:88") + 4] {
        const int width = m_pb->player()->duration() >= 3600000 ? longW : shortW;
        m_timeElapsed->setFixedWidth(width);
        m_timeTotal->setFixedWidth(width);
    };
    setTimeWidth();
    connect(m_pb->player(), &AudioEngine::durationChanged, this, setTimeWidth);
    m_timeElapsed->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_timeTotal->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    progressRow->addWidget(m_timeElapsed);
    progressRow->addWidget(m_progress, 1);
    progressRow->addWidget(m_timeTotal);

    // 中列双行：hint = 36(运输行) + 26(进度行) = 62，恰好充满 (8,70) 可用盒
    // （行间不设 spacing——墨迹间距由按钮 36 vs 行底 44 与 groove@57 之间
    // 天然留白承担），上下 stretch 在盒有富余时均衡分配。
    centerLayout->addStretch(1);
    centerLayout->addLayout(controls);
    centerLayout->addLayout(progressRow);
    centerLayout->addStretch(1);

    rootLayout->addWidget(center, 1);

    // 音量弹层留在播放栏内，跟随中间一排的按钮。
    m_volumeSlider = new QWVolumeSlider(this);
    m_volumePopup = new QWVolumePopup(m_volumeBtn, this);
    m_volumePopup->setSlider(m_volumeSlider);

    // —— 右区：喜欢、更多、评论、详情和队列 ——
    m_heart = iconCircle(kIconHeart, QStringLiteral("平台喜欢"), this);
    m_heart->setCheckable(true);
    m_heart->installEventFilter(this);
    connect(m_heart, &QWButton::clicked, this, &PlayBarWidget::toggleLike);

    m_moreBtn = iconCircle("ellipsis", tr("更多"), this);
    connect(m_moreBtn, &QWButton::clicked, this, [this] {
        metaContextMenu(m_moreBtn->mapToGlobal(QPoint()));
    });
    m_commentBtn = iconCircle("message-circle", tr("评论"), this);
    connect(m_commentBtn, &QWButton::clicked, this, [this] {
        MusicInfoDialog::openComments(window());
    });
    m_detailBtn = iconCircle(kIconDetail, QStringLiteral("歌曲详情"), this);
    m_queueBtn = iconCircle(kIconQueue, QStringLiteral("播放列表"), this);

    for (auto *button : {m_heart, m_moreBtn, m_commentBtn, m_detailBtn, m_queueBtn})
        rootLayout->addWidget(button, 0, Qt::AlignVCenter);
    rootLayout->addSpacerItem(new QSpacerItem(10, 0, QSizePolicy::Maximum));

    // 悬停延迟 320ms 打开，点击保持打开，离开时延迟关闭。
    m_volumeBtn->installEventFilter(this);
    connect(m_volumeBtn, &QWButton::clicked, this, [this] {
        m_volumePopup->anchorClicked();
        refreshVolumeUi();
    });
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(int(m_pb->volume() * 100));
    // 浮窗和主面板共用 Playback 的音量与静音状态。
    m_volumePopup->setMuteHandlers(
        [this] { return m_pb->muted() || m_pb->volume() <= 0.001; },
        [this] { m_pb->toggleMute(); });
    connect(m_volumeSlider, &QSlider::sliderMoved, this, [this](int v) {
        m_pb->setVolume(v / 100.0);
    });
    connect(m_volumeSlider, &QSlider::sliderReleased, this, [this] {
        m_pb->setVolume(m_volumeSlider->value() / 100.0);
    });
    connect(m_queueBtn, &QWButton::clicked, this, [this] {
        if (!m_queuePanel)
            m_queuePanel = new PlayQueuePanel(m_queueBtn, this);
        if (m_queuePanel->isVisible())
            m_queuePanel->close();
        else
            m_queuePanel->popup();
    });
    connect(m_detailBtn, &QWButton::clicked, this, &PlayBarWidget::openDetailRequested);
}

void PlayBarWidget::bindPlayback()
{
    connect(SourceCatalog::instance(), &SourceCatalog::signInStateChanged, this,
            [this](const QString &source) {
        if (m_pb->musicSource() > 0 && source == MediaIdentity::providerId(m_pb->musicSource()))
            resetHeart();
    });
    connect(SourceCatalog::instance(), &SourceCatalog::trackLikedChanged, this,
            [this](const QString &source, const QString &id, bool liked) {
        if (id != m_pb->musicHash() || source != MediaIdentity::providerId(m_pb->musicSource()))
            return;
        m_pendingLike = false;
        ++m_heartGen; // 旧查询不能覆盖从电台等处成功提交的操作。
        m_heartBusy = false;
        m_heartQueried = true;
        m_heartOn = liked;
        m_heart->setChecked(liked);
    });
    connect(m_pb, &Playback::inplayChanged, this, [this] {
        m_playToggle->setIconName(m_pb->inplay() ? kIconPause : kIconPlay);
    });
    m_playToggle->setIconName(m_pb->inplay() ? kIconPause : kIconPlay);

    // 曲目切换后重新读取喜欢状态和封面。
    const auto trackChanged = [this] { onTrackChanged(); };
    connect(SourceCatalog::instance(), &SourceCatalog::changed, this, trackChanged);
    connect(m_pb, &Playback::musicTitleChanged, this, trackChanged);
    connect(m_pb, &Playback::musicArtistChanged, this, trackChanged);
    connect(m_pb, &Playback::musicHashChanged, this, trackChanged);
    connect(m_pb, &Playback::musicSourceChanged, this, trackChanged);
    // 加载动画只重绘封面，不改变播放条布局。
    connect(m_pb, &Playback::isLoadedChanged, this, [this] {
        m_cover->setLoading(m_pb->isLoading());
    });

    // 时长与位置（AudioEngine 直连；remote 活动时 seek 走 remoteSeek）
    AudioEngine *engine = m_pb->player();
    connect(engine, &AudioEngine::urlStrChanged, this, &PlayBarWidget::refreshCover);
    connect(m_pb->queue(), &QueueModel::playListIndexChanged, this, &PlayBarWidget::refreshCover);
    connect(m_pb->queue(), &QueueModel::contentsChanged, this, &PlayBarWidget::refreshCover);
    connect(m_pb->queue(), &QueueModel::dataChanged, this, &PlayBarWidget::refreshCover);
    // 代理在定位时同步更新锚点，进度条和时间必须在同一次通知中更新。
    // 拖动中滑块自己保留预览位置，松开时无需等待下一次播放时钟。
    const auto syncPosition = [this, engine] {
        const qint64 ms = engine->position();
        m_progress->setPositionMs(ms);
        m_timeElapsed->setText(m_pb->fmt(ms));
    };
    const auto syncDuration = [this, engine, syncPosition] {
        m_progress->setDurationMs(engine->duration());
        m_timeTotal->setText(m_pb->fmt(engine->duration()));
        syncPosition();
    };
    connect(engine, &AudioEngine::durationChanged, this, syncDuration);
    connect(engine, &AudioEngine::positionChanged, this, syncPosition);
    syncDuration(); // 主窗绑定时 daemon 可能已在播放

    connect(m_pb, &Playback::volumeChanged, this, &PlayBarWidget::refreshVolumeUi);
    connect(m_pb, &Playback::mutedChanged, this, &PlayBarWidget::refreshVolumeUi);
    refreshVolumeUi();
    // 循环
    connect(m_pb, &Playback::cycleIndexChanged, this, &PlayBarWidget::refreshCycle);
    refreshCycle();
    connect(LocalFavoritesStore::instance(), &LocalFavoritesStore::localLikesChanged,
            this, &PlayBarWidget::refreshLocalHeart);
    // 进度条：松手才 seek（含键盘步进即时）；详见 QWProgressSlider
    connect(m_progress, &QWProgressSlider::seekRequested, this, &PlayBarWidget::applySeek);
    onTrackChanged();
}

void PlayBarWidget::onTrackChanged()
{
    const int source = m_pb->musicSource();
    const bool valid = !m_pb->musicHash().isEmpty();
    m_commentBtn->setEnabled(valid && source > 0);
    m_moreBtn->setEnabled(valid);
    m_heart->setToolTip(valid && source < 0 ? tr("我喜欢") : tr("平台喜欢"));
    m_heart->setEnabled(valid && source != 0);
    // 空闲时由封面占位图表示状态，歌名与歌手保持为空。
    static_cast<ClickableLabel *>(m_title)->setFullText(m_pb->musicTitle());
    static_cast<ClickableLabel *>(m_artist)->setFullText(m_pb->musicArtist());

    resetHeart();
    m_cover->setLoading(m_pb->isLoading());
    refreshCover();
}

void PlayBarWidget::resetHeart()
{
    ++m_heartGen;
    m_heartQueried = false;
    m_heartOn = false;
    m_heartBusy = false;
    m_heart->setChecked(false);

    m_pendingLike = false;
    refreshLocalHeart();
}

void PlayBarWidget::refreshCover()
{
    auto *queue = m_pb->queue();
    const auto track = queue->trackAt(queue->playListIndex());
    const bool current = track.source == m_pb->musicSource() && track.path == m_pb->musicHash();
    QString url = current ? track.cover : QString();
    const auto engineCover = m_pb->player()->urlStr();
    if (!m_pb->musicHash().isEmpty() && !engineCover.isEmpty()
        && !engineCover.endsWith("/rainbowMusicIcon.jpg")
        && (url.isEmpty() || m_pb->musicSource() < 0))
        url = engineCover;
    if (m_coverUrl == url)
        return;
    m_coverUrl = url;
    m_cover->setCoverPixmap({});
    if (url.isEmpty())
        return;
    CoverLoader::instance()->fetch(url, 64, [self = QPointer<PlayBarWidget>(this), url](const QPixmap &pm) {
        if (self && self->m_coverUrl == url)
            self->m_cover->setCoverPixmap(pm);
    });
}

void PlayBarWidget::applySeek(qint64 ms)
{
    // remote 活动行：命令直达会话（不经引擎），否则走引擎定位
    if (m_pb->remoteActive())
        m_pb->remoteSeek(ms);
    else
        m_pb->player()->setPosition(ms);
}

void PlayBarWidget::refreshCycle()
{
    m_cycle->setIconName(cycleIconName(m_pb->cycleIndex()));
    m_cycle->setToolTip(m_pb->cycleTip());
}

void PlayBarWidget::setLyricPageOpen(bool open)
{
    // 自绘 QWidget 需显式启用样式背景，浅色封面上也有暗色衬底。
    setAttribute(Qt::WA_StyledBackground, open);
    for (auto *button : {m_moreBtn, m_heart, m_commentBtn, m_cycle, m_prev, m_playToggle, m_next,
                         m_optionsBtn, m_desktopBtn, m_volumeBtn, m_queueBtn, m_detailBtn})
        QWStageColors::apply(button, open);
    QWStageColors::apply(m_progress, open);
    const auto labelStyle = open ? QStringLiteral("color: %1;").arg(QWStageColors::ink.name())
                                 : QString();
    for (QLabel *label : {m_title, m_artist, m_timeElapsed, m_timeTotal})
        label->setStyleSheet(labelStyle);

    m_cover->setHoverIconName(open ? QLatin1String(kIconLyricCollapse)
                                   : QLatin1String(kIconLyricExpand));
}

void PlayBarWidget::refreshVolumeUi()
{
    const bool muted = m_pb->muted() || m_pb->volume() <= 0.001;
    m_volumeBtn->setIconName(muted ? kIconVolumeMuted : kIconVolume);
    m_volumePopup->refreshMuteIcon();
    if (!m_volumeSlider->isSliderDown())
        m_volumeSlider->setValue(int(qRound(m_pb->volume() * 100)));
}

void PlayBarWidget::showDesktopWidgetsMenu()
{
    // 桌面歌词和迷你播放器可同时开启。菜单分别绑定两个配置项，
    // 由 DesktopWidgetsController 更新窗口。菜单不抢焦点，允许拖动主窗。
    Config *cfg = Config::instance();
    if (!cfg)
        return;
    if (!m_desktopPopup) {
        m_desktopPopup = new QWPopup(QWPopup::ActivateMode::NonActivating, this);
        m_desktopMenu = new QWMenu;
        m_desktopPopup->setContent(m_desktopMenu);
        m_desktopPopup->setPreferredEdge(QWPopup::Edge::Below);
        m_desktopPopup->setAnchorAlign(Qt::AlignLeft);
        m_desktopPopup->setAnchorGap(4);
        m_desktopLyricsRow = m_desktopMenu->addItem(QStringLiteral("桌面歌词"));
        m_desktopLyricsRow->setCheckable(true);
        m_desktopMiniRow = m_desktopMenu->addItem(QStringLiteral("迷你播放器"));
        m_desktopMiniRow->setCheckable(true);
        connect(m_desktopMenu, &QWMenu::rowSelected, this, [this](int row) {
            Config *c = Config::instance();
            if (!c)
                return;
            if (row == 0)
                c->set_desktopLyricsOn(!c->desktopLyricsOn());
            else if (row == 1)
                c->set_desktopMiniPlayerOn(!c->desktopMiniPlayerOn());
            m_desktopPopup->close();
        });
    }
    // 开菜单前同步两行勾选态（Config 即时事实源）
    m_desktopLyricsRow->setChecked(cfg->desktopLyricsOn());
    m_desktopMiniRow->setChecked(cfg->desktopMiniPlayerOn());
    m_desktopPopup->setAnchor(m_desktopBtn);
    m_desktopPopup->popup();
}

void PlayBarWidget::refreshLocalHeart()
{
    if (m_pb->musicSource() >= 0) return;
    m_heartOn = LocalFavoritesStore::instance()->isLocalLiked(m_pb->musicHash());
    m_heart->setChecked(m_heartOn);
}

QVariantMap PlayBarWidget::trackMetadata() const
{
    const auto track = m_pb->queue()->trackAt(m_pb->queue()->playListIndex());
    const bool current = track.source == m_pb->musicSource() && track.path == m_pb->musicHash();
    return {{"title", m_pb->musicTitle()}, {"artist", m_pb->musicArtist()},
            {"cover", current && !track.cover.isEmpty() ? track.cover : m_coverUrl},
            {"duration", m_pb->player()->duration()}};
}

void PlayBarWidget::openFavoritePicker()
{
    const QString hash = m_pb->musicHash();
    if (hash.isEmpty()) return;
    auto song = trackMetadata();
    if (m_pb->musicSource() < 0) {
        song.insert(QStringLiteral("sourceId"), QStringLiteral("local"));
        song.insert(QStringLiteral("trackId"),
                    LocalFavoritesStore::instance()->trackIdForPath(hash));
        song.insert(QStringLiteral("path"), hash);
    } else {
        const QString sourceId = MediaIdentity::providerId(m_pb->musicSource());
        if (sourceId.isEmpty()) {
            QWTip::show(QStringLiteral("无法识别曲目来源，收藏未记录"), 0);
            return;
        }
        song.insert(QStringLiteral("sourceId"), sourceId);
        song.insert(QStringLiteral("trackId"), hash);
    }
    FavoritePickerDialog::pick(song);
}

void PlayBarWidget::toggleLike()
{
    // 按需查询平台喜欢状态，失败时回滚本地显示。
    const QString hash = m_pb->musicHash();
    const QString sourceId = m_pb->musicSource() > 0 ? MediaIdentity::providerId(m_pb->musicSource())
                                                     : QString();
    if (m_pb->musicSource() < 0 && !hash.isEmpty()) {
        m_heartOn = LocalFavoritesStore::instance()->toggleLocalLike(hash, trackMetadata());
        m_heart->setChecked(m_heartOn);
        return;
    }
    if (hash.isEmpty() || sourceId.isEmpty() || (m_heartBusy && m_heartQueried)) {
        m_heart->setChecked(m_heartOn);
        return;
    }
    if (!m_heartQueried) {
        m_pendingLike = true;
        m_heart->setChecked(m_heartOn);
        lazyQueryPlatformLike();
        return;
    }
    const bool want = !m_heartOn;
    m_heartOn = want;   // 乐观
    m_heart->setChecked(want);
    m_heartBusy = true;
    const int gen = m_heartGen;
    SourceCatalog::instance()->like(sourceId, hash, want,
        [this, guard = QPointer(this), gen, want, sourceId](const SourceCatalog::Reply &reply) {
            if (!guard || gen != m_heartGen)
                return;   // 切歌作废迟到回包
            m_heartBusy = false;
            if (reply.ok) {
                if (want)
                    QWTip::show(QStringLiteral("已加入平台喜欢"), 0);
                return;
            }
            m_heartOn = !want;   // 失败回退
            m_heart->setChecked(!want);
            if (reply.code == QLatin1String("unsupported")) {
                // unsupported 每源提示一次
                if (m_heartUnsupportedTipSource != sourceId) {
                    m_heartUnsupportedTipSource = sourceId;
                    QWTip::show(QStringLiteral("当前音源不支持平台喜欢"), 1);
                }
            } else if (reply.code == QLatin1String("signIn")) {
                PageKit::promptSignIn(sourceId);
            } else {
                QWTip::show(reply.message.isEmpty() ? QStringLiteral("操作失败")
                                                    : reply.message, 2);
            }
        });
}

void PlayBarWidget::lazyQueryPlatformLike()
{
    // 懒查询（打开菜单/悬停/首次点击才查；占位防重）
    const QString hash = m_pb->musicHash();
    const QString sourceId = m_pb->musicSource() > 0 ? MediaIdentity::providerId(m_pb->musicSource())
                                                     : QString();
    if (hash.isEmpty() || sourceId.isEmpty() || m_heartBusy || m_heartQueried)
        return;
    m_heartBusy = true;
    const int gen = m_heartGen;
    SourceCatalog::instance()->isLiked(sourceId, hash,
        [this, guard = QPointer(this), gen](const SourceCatalog::Reply &reply) {
            if (!guard || gen != m_heartGen)
                return;
            m_heartQueried = true;
            m_heartBusy = false;
            if (reply.ok) {
                m_heartOn = reply.value.toMap().value(m_pb->musicHash()).toBool();
                m_heart->setChecked(m_heartOn);
            }
            if (m_pendingLike) {
                m_pendingLike = false;
                if (reply.ok) toggleLike();
                else QWTip::show(tr("无法获取喜欢状态"), 1);
            }
        });
}

void PlayBarWidget::metaContextMenu(const QPoint &globalPos)
{
    const auto hash = m_pb->musicHash();
    if (hash.isEmpty()) return;
    const int source = m_pb->musicSource();
    const auto title = m_pb->musicTitle(), artist = m_pb->musicArtist();
    const auto *store = LocalFavoritesStore::instance();
    const bool saved = source < 0 ? store->isLocalFavorite(hash)
                                  : store->isFavorite(MediaIdentity::providerId(source), hash);
    QMenu menu(this);
    QWMenuUtil::styleTrackMenu(&menu);
    auto item = [&](const QString &icon, const QString &label) {
        return menu.addAction(QWMenuUtil::trackIcon(icon), label);
    };
    auto *searchTitle = title.isEmpty() ? nullptr : item("search", tr("搜索「%1」").arg(title));
    auto *searchArtist = artist.isEmpty() ? nullptr : item("search", tr("搜索「%1」").arg(artist));
    if (searchTitle || searchArtist) menu.addSeparator();
    auto *detail = item("info", tr("歌曲详情"));
    auto *fav = item("star", tr("收藏到收藏夹"));
    fav->setCheckable(true);
    fav->setChecked(saved);
    QAction *like = nullptr;
    if (source != 0) {
        lazyQueryPlatformLike();
        const auto label = [this, source] {
            if (source < 0) return m_heartOn ? tr("移出我喜欢的音乐") : tr("添加到我喜欢的音乐");
            return m_heartOn ? tr("取消平台喜欢") : tr("加入平台喜欢");
        };
        like = item("heart", label());
        connect(m_heart, &QAbstractButton::toggled, like, [like, label] { like->setText(label()); });
    }
    QAction *download = nullptr, *saveAs = nullptr;
    if (source == 0 || MusicApiService::instance()->canDownload(source)) {
        menu.addSeparator();
        download = item("download", tr("下载到本地"));
        saveAs = item("folder", tr("另存为…"));
    }
    auto *picked = QWMenuUtil::execClamped(&menu, globalPos);
    if (!picked || source != m_pb->musicSource() || hash != m_pb->musicHash()) return;
    if (picked == searchTitle) emit searchRequested(title);
    else if (picked == searchArtist) emit searchRequested(artist);
    else if (picked == detail) emit openDetailRequested();
    else if (picked == fav) openFavoritePicker();
    else if (picked == like) toggleLike();
    else if (picked == download || picked == saveAs) {
        if (source == 0)
            return Storage::downloadTrack(0, hash, title, artist, {}, picked == saveAs);
        auto song = trackMetadata();
        song.insert("source", source);
        song.insert("hash", hash);
        SourceDownloads::enqueue(this, {song}, picked == saveAs);
    }
}

bool PlayBarWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_volumeBtn) {
        switch (event->type()) {
        case QEvent::Enter:
            m_volumePopup->anchorHovered();
            return false;
        case QEvent::Wheel: {
            auto *wheel = static_cast<QWheelEvent *>(event);
            const auto angle = wheel->angleDelta();
            const auto pixels = wheel->pixelDelta();
            const bool touch = !pixels.isNull();
            const QPoint delta = touch ? pixels : angle;
            if (wheel->phase() == Qt::ScrollBegin)
                m_volumeWheelRemainder = 0;
            if (delta.y() && qAbs(delta.y()) >= qAbs(delta.x())) {
                const int threshold = touch ? 40 : 120;
                m_volumeWheelRemainder += delta.y();
                const int steps = m_volumeWheelRemainder / threshold;
                m_volumeWheelRemainder %= threshold;
                if (steps)
                    m_pb->stepVolume(steps * m_pb->volumeStep());
            }
            if (wheel->phase() == Qt::ScrollEnd)
                m_volumeWheelRemainder = 0;
            wheel->accept();
            return true;
        }
        case QEvent::Leave:
            m_volumeWheelRemainder = 0;
            m_volumePopup->anchorLeft();
            return false;
        default:
            return false;
        }
    }
    // 悬停在爱心上时才查询当前曲目的喜欢状态。
    if (watched == m_heart && event->type() == QEvent::Enter) {
        lazyQueryPlatformLike();
        return false;
    }
    return QWidget::eventFilter(watched, event);
}

void PlayBarWidget::paintEvent(QPaintEvent *)
{
    // 歌词页的半透明衬底独立于滚动页，仍由 lyricOverlay 样式绘制。
    if (property("lyricOverlay").toBool())
        return;
    QPainter p(this);
    auto *theme = QWTheme::instance();
    if (m_scrollEdge.isNull()) {
        p.fillRect(rect(), theme->color(QWTheme::Role::WindowBg));
    } else {
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(rect(), m_scrollEdge);
    }
    p.fillRect(0, 0, width(), 1, theme->color(QWTheme::Role::Line));
}
