// SPDX-License-Identifier: Apache-2.0
#include "SearchSuggestions.h"

#include "api/SourceCatalog.h"
#include "widgets/Config.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/local/LocalLibraryPages.h"

#include <QApplication>
#include <QFocusEvent>
#include <QGraphicsDropShadowEffect>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>

namespace {
using Role = QWTheme::Role;
constexpr int kHistoryLimit = 20;
constexpr int kSuggestions = 10;
constexpr int kPadding = 5;
constexpr int kRowHeight = 26;

class Option final : public QAbstractButton
{
public:
    explicit Option(QWidget *parent) : QAbstractButton(parent)
    {
        setFocusPolicy(Qt::NoFocus);
        setCheckable(true);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        auto *theme = QWTheme::instance();
        if (isChecked() || isDown())
            QWTheme::drawRoundedFrame(&painter, rect(), 6, theme->color(Role::Press), Qt::transparent, 0);
        painter.setFont(font());
        painter.setPen(theme->color(Role::BubbleInk));
        const QRect box = rect().adjusted(8, 0, -8, 0);
        painter.drawText(box, Qt::AlignVCenter | Qt::AlignLeading | Qt::TextSingleLine,
                         painter.fontMetrics().elidedText(text(), Qt::ElideRight, box.width()));
    }
};

bool isDirectFocus(Qt::FocusReason reason)
{
    return reason == Qt::MouseFocusReason || reason == Qt::TabFocusReason
        || reason == Qt::BacktabFocusReason || reason == Qt::ShortcutFocusReason;
}
} // namespace

SearchSuggestions::SearchSuggestions(QWSearchInput *input, LocalLibraryContainer *library, QWidget *host)
    : QWidget(host), m_input(input), m_library(library), m_scroll(new QScrollArea(this)),
      m_body(new QWidget), m_heading(new QLabel(tr("搜索历史"), m_body)), m_divider(new QWidget(m_body))
{
    setObjectName("searchSuggestions");
    hide();
    setGraphicsEffect(new QGraphicsDropShadowEffect(this));
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setFocusPolicy(Qt::NoFocus);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setWidget(m_body);
    m_body->setAutoFillBackground(false);
    m_scroll->viewport()->setAutoFillBackground(false);
    QWOverlayScrollBar::attach(m_scroll);
    m_heading->setObjectName("searchHistoryTitle");
    auto font = m_heading->font();
    font.setPixelSize(11);
    font.setWeight(QFont::DemiBold);
    m_heading->setFont(font);
    m_divider->setAutoFillBackground(true);
    refreshColors();
    connect(QWTheme::instance(), &QWTheme::changed, this, &SearchSuggestions::refreshColors);

    m_delay.setSingleShot(true);
    m_delay.setInterval(220);
    connect(&m_delay, &QTimer::timeout, this, &SearchSuggestions::fetch);
    connect(SourceCatalog::instance(), &SourceCatalog::changed, this, &SearchSuggestions::updateCapability);
    connect(input, &QLineEdit::textEdited, this, [this] {
        m_searchActive = true;
        open();
    });
    input->installEventFilter(this);
}

void SearchSuggestions::refreshColors()
{
    const auto *theme = QWTheme::instance();
    auto *shadow = static_cast<QGraphicsDropShadowEffect *>(graphicsEffect());
    shadow->setColor(theme->color(Role::CardShadow));
    shadow->setOffset(0, 2);
    shadow->setBlurRadius(14);
    auto pal = palette();
    pal.setColor(QPalette::WindowText, theme->color(Role::Ink2));
    pal.setColor(QPalette::Window, theme->color(Role::BubbleBorder));
    m_heading->setPalette(pal);
    m_divider->setPalette(pal);
    update();
}

void SearchSuggestions::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    auto *theme = QWTheme::instance();
    QWTheme::drawRoundedFrame(&painter, rect(), 12, theme->color(Role::BubbleBg),
                              theme->color(Role::BubbleBorder), 0.5);
}

void SearchSuggestions::sync(bool local, const QString &query)
{
    dismiss();
    m_local = local;
    m_input->setText(query);
    m_input->setHasResults(!query.isEmpty());
}

void SearchSuggestions::remember(const QString &query)
{
    dismiss();
    auto *config = Config::instance();
    auto history = config->searchList();
    history.removeAll(query);
    history.prepend(query);
    config->set_searchList(history.mid(0, kHistoryLimit));
}

void SearchSuggestions::dismiss()
{
    ++m_revision;
    m_delay.stop();
    m_available = false;
    m_query.clear();
    m_current = -1;
    qApp->removeEventFilter(this);
    hide();
}

void SearchSuggestions::endSearch()
{
    m_searchActive = false;
    dismiss();
    if (m_input && m_input->hasFocus())
        m_input->clearFocus();
}

void SearchSuggestions::open()
{
    if (!m_searchActive || !m_input || !m_input->hasFocus() || m_input->composing())
        return;
    const QString query = m_input->text().trimmed();
    if (isVisible() && query == m_query)
        return;
    ++m_revision;
    m_delay.stop();
    m_available = false;
    m_current = -1;
    m_query = query;
    const auto items = query.isEmpty() ? Config::instance()->searchList().mid(0, kHistoryLimit)
                                      : QStringList();
    if (query.isEmpty() && items.isEmpty()) {
        dismiss();
        return;
    }
    populate(items);
    if (!isVisible()) {
        show();
        raise();
        qApp->installEventFilter(this);
    }
    updateCapability();
}

void SearchSuggestions::updateCapability()
{
    if (!isVisible() || m_query.isEmpty())
        return;
    auto *catalog = SourceCatalog::instance();
    const auto info = m_local ? QVariantMap{} : catalog->sourceInfo(catalog->currentSourceId());
    const bool available = m_local || (info.value("enabled").toBool()
        && !info.value("exportsPending").toBool()
        && info.value("exports").toStringList().contains("suggest"));
    if (m_available == available)
        return;
    m_available = available;
    ++m_revision;
    if (available) {
        m_delay.start();
    } else {
        m_delay.stop();
        populate({});
    }
}

void SearchSuggestions::fetch()
{
    if (m_local) {
        populate(m_library->searchSuggestions(m_query));
        return;
    }
    auto *catalog = SourceCatalog::instance();
    const QString source = catalog->currentSourceId();
    catalog->request(source, "suggest", {{"query", m_query}}, 3000,
        [self = QPointer<SearchSuggestions>(this), rev = m_revision, source](const SourceCatalog::Reply &reply) {
            // A second edit can return to the original query; matching just the text is insufficient.
            if (!self || rev != self->m_revision || source != SourceCatalog::instance()->currentSourceId()
                || !reply.ok || !self->isVisible())
                return;
            self->populate(reply.value.toStringList());
        });
}

void SearchSuggestions::populate(const QStringList &items)
{
    const bool history = m_query.isEmpty();
    setAccessibleName(history ? tr("搜索历史") : tr("搜索建议"));
    m_heading->setVisible(history);
    m_values.clear();
    if (!history)
        m_values.append(m_query);
    for (const auto &item : items) {
        const auto text = item.trimmed();
        if (!text.isEmpty())
            m_values.append(text);
        if (!history && m_values.size() > kSuggestions)
            break;
    }
    if (history)
        m_values.append(QString()); // Clear history is a separate command, never a query.
    if (m_current >= m_values.size())
        m_current = -1;

    // Reuse at most twenty history rows and one action as the query changes.
    for (int i = 0; i < m_values.size(); ++i) {
        if (i == m_rows.size()) {
            auto *row = new Option(m_body);
            connect(row, &QAbstractButton::clicked, this, [this, i] { choose(i); });
            m_rows.append(row);
        }
        auto *row = m_rows.at(i);
        const auto &value = m_values.at(i);
        const bool query = !history && !i;
        row->setObjectName(value.isEmpty() ? "searchClearHistory" : history ? "searchHistory"
                                               : query ? "searchQuery" : "searchSuggestion");
        row->setText(value.isEmpty() ? tr("清空搜索历史") : query ? tr("搜索“%1”").arg(value) : value);
        row->setAccessibleName(row->text());
        auto font = row->font();
        font.setPixelSize(13);
        font.setWeight(query ? QFont::Medium : QFont::Normal);
        row->setFont(font);
        row->setChecked(i == m_current);
        row->show();
    }
    for (int i = m_values.size(); i < m_rows.size(); ++i) {
        m_rows.at(i)->hide();
        m_rows.at(i)->setObjectName({});
    }
    place();
    m_scroll->verticalScrollBar()->setValue(0);
}

void SearchSuggestions::place()
{
    const auto *host = parentWidget();
    const auto anchor = m_input->mapTo(host, QPoint(0, m_input->height() + 6));
    int w = m_input->width();
    for (int i = 0; i < m_values.size(); ++i) {
        auto *row = m_rows.at(i);
        w = qMax(w, row->fontMetrics().horizontalAdvance(row->text()) + 16 + 2 * kPadding);
    }
    w = qMin(w, qMin(m_input->parentWidget()->width() + 60, host->width() - anchor.x() - 8));
    const int inner = w - 2 * kPadding;
    int y = 0;
    const bool history = m_query.isEmpty();
    if (history) {
        m_heading->setGeometry(8, 0, inner - 16, 20);
        y = 21;
    }
    const int split = history ? int(m_values.size()) - 1 : 1;
    m_divider->setVisible(m_values.size() > 1);
    for (int i = 0; i < m_values.size(); ++i) {
        if (i == split) {
            m_divider->setGeometry(8, y + 4, inner - 16, 1);
            y += 10;
        }
        auto *row = m_rows.at(i);
        row->setGeometry(0, y, inner, kRowHeight);
        const auto full = row->text();
        const bool elided = row->fontMetrics().elidedText(full, Qt::ElideRight, inner - 16) != full;
        row->setToolTip(elided ? full : QString());
        y += kRowHeight + 1;
    }
    const int height = qMin(y - 1 + 2 * kPadding, host->height() - anchor.y() - 10);
    setGeometry(anchor.x(), anchor.y(), w, height);
    m_scroll->setGeometry(rect().adjusted(kPadding, kPadding, -kPadding, -kPadding));
    m_body->resize(inner, y - 1);
}

void SearchSuggestions::highlight(int index)
{
    if (m_current == index)
        return;
    if (m_current >= 0)
        m_rows.at(m_current)->setChecked(false);
    m_current = index;
    if (index >= 0)
        m_rows.at(index)->setChecked(true);
}

void SearchSuggestions::choose(int index)
{
    const auto value = m_values.value(index);
    dismiss();
    if (value.isEmpty())
        Config::instance()->set_searchList({});
    else
        emit selected(value);
}

bool SearchSuggestions::handleKey(QKeyEvent *key)
{
    if (m_input->composing() || key->modifiers() != Qt::NoModifier)
        return false;
    const auto k = key->key();
    const bool arrow = k == Qt::Key_Up || k == Qt::Key_Down;
    const bool enter = k == Qt::Key_Return || k == Qt::Key_Enter;
    if (!arrow && !(isVisible() && (k == Qt::Key_Escape || enter)))
        return false;
    key->accept();
    if (key->type() == QEvent::ShortcutOverride)
        return true;
    if (arrow) {
        m_searchActive = true;
        open();
        if (isVisible()) {
            const int n = m_values.size();
            highlight(k == Qt::Key_Down ? (m_current + 1) % n : (m_current <= 0 ? n : m_current) - 1);
            m_scroll->ensureWidgetVisible(m_rows.at(m_current), 0, 2);
        }
    } else if (enter) {
        if (m_current >= 0)
            choose(m_current);
        else
            return false; // let returnPressed submit the typed query once
    } else {
        dismiss();
    }
    return true;
}

bool SearchSuggestions::eventFilter(QObject *target, QEvent *event)
{
    if (!m_input)
        return false;
    const auto type = event->type();
    if (target == m_input) {
        if (type == QEvent::KeyPress || type == QEvent::ShortcutOverride)
            return handleKey(static_cast<QKeyEvent *>(event));
        if (type == QEvent::FocusIn) {
            if (isDirectFocus(static_cast<QFocusEvent *>(event)->reason())) {
                m_searchActive = true;
                open();
            } else if (!m_searchActive) {
                QTimer::singleShot(0, this, [this] {
                    if (!m_searchActive && m_input && m_input->hasFocus())
                        m_input->clearFocus();
                });
            }
        } else if (type == QEvent::MouseButtonPress
                   && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
            m_searchActive = true;
            open();
            QTimer::singleShot(0, this, [this] { open(); });
        } else if (type == QEvent::FocusOut || type == QEvent::Hide) {
            m_searchActive = false;
            dismiss();
        } else if (type == QEvent::InputMethod
                   && !static_cast<QInputMethodEvent *>(event)->preeditString().isEmpty()) {
            dismiss();
        }
    }
    if (!isVisible())
        return false;
    if (type == QEvent::MouseMove && target->parent() == m_body) {
        const int index = m_rows.indexOf(qobject_cast<QAbstractButton *>(target));
        if (index >= 0 && index < m_values.size())
            highlight(index);
    } else if (type == QEvent::MouseButtonPress && target->isWidgetType()) {
        auto *w = static_cast<QWidget *>(target);
        if (w != m_input && !m_input->isAncestorOf(w) && w != this && !isAncestorOf(w))
            endSearch();
    } else if (target == window() && type == QEvent::WindowDeactivate) {
        endSearch();
    } else if ((target == parentWidget() || target == m_input || target == m_input->parentWidget())
               && (type == QEvent::Move || type == QEvent::Resize)) {
        place();
    }
    return false;
}
