// SPDX-License-Identifier: Apache-2.0

#include "LyricDialogs.h"

#include "../controls/QWElidedLabel.h"
#include "../controls/QWIcon.h"
#include "../controls/QWOverlayScrollBar.h"
#include "../controls/QWTheme.h"
#include "api/ExtensionCatalog.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QKeyEvent>
#include <QUrl>
#include <QPixmap>
#include <QScrollArea>
#include <QVBoxLayout>

namespace {
constexpr int kRowHeight = 64;
constexpr int kIconSide = 48;
constexpr int kTextX = 68;
constexpr int kCheckGap = 16;
} // namespace

namespace {
class ThemeRow final : public QWidget
{
    Q_OBJECT
public:
    ThemeRow(const QVariantMap &info, QWidget *parent)
        : QWidget(parent)
        , m_id(info.value(QStringLiteral("id")).toString())
    {
        setFixedHeight(kRowHeight);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_LayoutUsesWidgetRect);

        setFocusPolicy(Qt::StrongFocus);
        m_icon = new QLabel(this);
        m_icon->setGeometry(8, 8, kIconSide, kIconSide);
        m_icon->setAlignment(Qt::AlignCenter);
        const QUrl preview(info.value("preview").toString());
        QPixmap pm;
        if (preview.isLocalFile())
            pm.load(preview.toLocalFile());
        if (pm.isNull())
            pm.load(QStringLiteral(":/WanMusic/resources/app/rainbowMusicIcon.jpg"));
        if (!pm.isNull())
            m_icon->setPixmap(pm.scaled(kIconSide, kIconSide,
                                        Qt::KeepAspectRatioByExpanding,
                                        Qt::SmoothTransformation));

        auto *textCol = new QVBoxLayout(this);
        textCol->setContentsMargins(kTextX, 8, 110, 8);
        textCol->setSpacing(2);
        m_name = new QWElidedLabel(this);
        m_sub = new QWElidedLabel(this);
        textCol->addWidget(m_name);
        textCol->addWidget(m_sub);

        m_check = new QLabel(this);
        m_check->setFixedSize(16, 16);
        m_check->setPixmap(QWIcon::glyphIcon(QStringLiteral("check"), Qt::white, 16)
                               .pixmap(16, 16));

        // 缺少名称时显示 ID，缺少发布者时显示作者。
        const QString name = info.value(QStringLiteral("name")).toString().isEmpty()
            ? info.value(QStringLiteral("id")).toString()
            : info.value(QStringLiteral("name")).toString();
        const QString author =
            info.value(QStringLiteral("publisher")).toString().isEmpty()
                ? info.value(QStringLiteral("author")).toString()
                : info.value(QStringLiteral("publisher")).toString();
        const QString version = info.value(QStringLiteral("version")).toString();
        QString sub;
        if (!author.isEmpty())
            sub += author + QStringLiteral(" · ");
        sub += info.value("builtin").toBool() ? QStringLiteral("内置")
              : QStringLiteral("QML 界面");
        if (!version.isEmpty())
            sub += QStringLiteral(" · v") + version;
        setAccessibleName(name);
        setAccessibleDescription(sub);
        m_name->setText(name);
        m_sub->setText(sub);
    }

    const QString &id() const { return m_id; }

    void setSelected(bool selected)
    {
        m_selected = selected;
        m_check->setVisible(selected);
        // 深色 Accent 上半透明白的署名对比度仅 2.70，选中时两行共用高亮文字色。
        const QString highlight = palette().color(QPalette::HighlightedText).name();
        const auto *theme = QWTheme::instance();
        m_name->setStyleSheet(QStringLiteral(
            "background: transparent; font-size: 13px; font-weight: %1; color: %2;")
            .arg(selected ? QStringLiteral("600") : QStringLiteral("400"),
                 selected ? highlight : theme->colorName(QWTheme::Role::Ink)));
        m_sub->setStyleSheet(QStringLiteral(
            "background: transparent; font-size: 11px; color: %1;")
            .arg(selected ? highlight : theme->colorName(QWTheme::Role::Ink2)));
        update();
    }

signals:
    void clicked(const QString &id);

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        m_check->move(width() - kCheckGap - 16, (kRowHeight - 16) / 2);
    }
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor bg = Qt::transparent;
        if (m_selected)
            bg = QWTheme::instance()->color(QWTheme::Role::Accent);
        else if (m_hovered || hasFocus())
            bg = QWTheme::instance()->color(QWTheme::Role::Hover);
        if (bg.isValid() && bg.alpha() > 0) {
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(rect(), 12, 12);
        }
    }
    void enterEvent(QEnterEvent *event) override
    {
        m_hovered = true;
        update();
        QWidget::enterEvent(event);
    }
    void leaveEvent(QEvent *event) override
    {
        m_hovered = false;
        update();
        QWidget::leaveEvent(event);
    }
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter
            || event->key() == Qt::Key_Space) {
            emit clicked(m_id);
            return;
        }
        QWidget::keyPressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos()))
            emit clicked(m_id);
        QWidget::mouseReleaseEvent(event);
    }

private:
    QString m_id;
    bool m_selected = false;
    bool m_hovered = false;
    QLabel *m_icon = nullptr;
    QLabel *m_name = nullptr;
    QLabel *m_sub = nullptr;
    QLabel *m_check = nullptr;
};
} // namespace

// ─────────────────────────── LyricThemeDialog ───────────────────────────

LyricThemeDialog::LyricThemeDialog(QWidget *parent)
    : QWDialog(parent)
{
    // 对话框由宿主长期持有，关闭时不可自动删除。
    setProperty("qwPersistent", true);
    setLightDismiss(true);
    setCloseButtonVisible(true);

    setFixedWidth(460);
    setTitle(QStringLiteral("歌词界面"));
    hideButtons();   // 选中即生效，无需确认

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWOverlayScrollBar::attach(scroll);
    auto *wrap = new QWidget(scroll);
    m_rowsLayout = new QVBoxLayout(wrap);
    m_rowsLayout->setContentsMargins(0, 0, 0, 0);
    m_rowsLayout->setSpacing(6);
    scroll->setWidget(wrap);
    contentLayout()->addWidget(scroll);
    const auto fitRows = [scroll] {
        const int count = qBound(1, int(ExtensionCatalog::instance()->lyrics().size()), 5);
        scroll->setFixedHeight(count * kRowHeight + (count - 1) * 6);
    };
    fitRows();
    connect(ExtensionCatalog::instance(), &ExtensionCatalog::changed, scroll, fitRows);

    connect(QWTheme::instance(), &QWTheme::changed, this, &LyricThemeDialog::refreshSelection);

    // 目录变化时重建行并更新选中状态。
    connect(ExtensionCatalog::instance(), &ExtensionCatalog::changed, this, [this] {
        if (isVisible())
            refreshRows();
        else
            refreshSelection();
    });
}

QWidget *LyricThemeDialog::buildRow(const QVariantMap &info)
{
    auto *row = new ThemeRow(info, this);
    connect(row, &ThemeRow::clicked, this, [this](const QString &id) {
        // 真实选择链（守护侧持久化 + 目录广播回贴）
        ExtensionCatalog::instance()->selectLyrics(id);
        refreshSelection();
    });
    return row;
}

void LyricThemeDialog::refreshRows()
{
    // 真数据源：守护侧目录（内置界面 + 已装歌词插件）
    const QVariantList rows = ExtensionCatalog::instance()->lyrics();
    for (QWidget *row : m_rowWidgets) {
        m_rowsLayout->removeWidget(row);
        row->hide();
        row->deleteLater();
    }
    m_rowWidgets.clear();
    for (const QVariant &entry : rows) {
        QWidget *row = buildRow(entry.toMap());
        m_rowWidgets.append(row);
        m_rowsLayout->addWidget(row);
    }
    refreshSelection();
}

void LyricThemeDialog::refreshSelection()
{
    // 行未装载（对话框未开过）不动——行装载在打开前 refreshRows 统一做
    if (m_rowWidgets.isEmpty())
        return;
    const QString selectedId = ExtensionCatalog::instance()->lyricsId();
    for (QWidget *row : m_rowWidgets) {
        if (auto *themeRow = qobject_cast<ThemeRow *>(row))
            themeRow->setSelected(themeRow->id() == selectedId);
    }
}

#include "LyricDialogs.moc"
