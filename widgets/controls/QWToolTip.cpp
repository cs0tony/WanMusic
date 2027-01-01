// SPDX-License-Identifier: Apache-2.0

#include "QWToolTip.h"

#include "QWDialogs.h"
#include "QWElidedLabel.h"
#include "QWTheme.h"

#include <QAbstractButton>
#include <QAbstractScrollArea>
#include <QApplication>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QScrollBar>
#include <QEvent>
#include <QLabel>
#include <QPainter>
#include <QScreen>
#include <QTimer>

QWToolTip::QWToolTip()
    : QFrame(nullptr, Qt::ToolTip | Qt::FramelessWindowHint)
{
    setAttribute(Qt::WA_TranslucentBackground);   // 圆角外四角透明，避免白色方底
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    m_delay.setSingleShot(true);
    m_delay.setInterval(300);
    connect(&m_delay, &QTimer::timeout, this, &QWToolTip::reveal);
    m_hoverDelay.setSingleShot(true);
    m_hoverDelay.setInterval(550);
    connect(&m_hoverDelay, &QTimer::timeout, this, &QWToolTip::refreshElidedTip);
    // app 级事件过滤：QEvent::ToolTip 统一拦截改走自绘气泡（见 ensureInstalled）
    QCoreApplication::instance()->installEventFilter(this);
}

void QWToolTip::ensureInstalled()
{
    [[maybe_unused]] QWToolTip *tip = instance();
#ifdef WANMUSIC_ENABLE_UI_TESTS
    static bool demoDone = false;
    // 截图/自证驱动（WANMUSIC_TIP_DEMO=1，一次性）：3s 后弹一条自绘 tip，widget
    // 自 grab 并程序化断言圆角外透明（角 alpha=0）、气泡本体不透明（中心 alpha=255）
    if (!demoDone && qEnvironmentVariableIsSet("WANMUSIC_TIP_DEMO")) {
        demoDone = true;
        QTimer::singleShot(3000, tip, [tip] {
            tip->setText_(QStringLiteral("本地收藏"));
            tip->place(QPoint(400, 700));
            tip->QWidget::show();
            QTimer::singleShot(400, tip, [tip] {
                const QImage img = tip->grab().toImage();
                const QString path =
                    QStringLiteral("/Users/Shared/wanmusic-tip-demo.png");
                tip->grab().save(path);
                qInfo().noquote() << QStringLiteral(
                    "[tipdemo] size=%1x%2 cornerAlpha=%3 centerAlpha=%4 saved=%5")
                    .arg(QString::number(img.width()), QString::number(img.height()),
                         QString::number(qAlpha(img.pixel(1, 1))),
                         QString::number(qAlpha(img.pixel(img.width() / 2,
                                                          img.height() / 2))),
                         path);
                QWToolTip::hide();
            });
        });
    }
#endif
}

QWToolTip *QWToolTip::instance()
{
    static QWToolTip *s = nullptr;
    if (!s)
        s = new QWToolTip();
    return s;
}

void QWToolTip::setText_(const QString &text)
{
    m_text = text;
    QFont f = font();
    f.setPixelSize(12);
    setFont(f);
    setAccessibleName(text);
    update();
}

void QWToolTip::place(const QPoint &globalPos)
{
    const QScreen *screen = QGuiApplication::screenAt(globalPos);
    const auto available = (screen ? screen : this->screen())->availableGeometry()
                               .adjusted(4, 4, -4, -4);
    // TipElidedText 的气泡上限 320 逻辑像素，连续无空格的长路径也须能换行。
    const int limit = m_hovered || m_owner ? qMin(320, available.width()) : available.width();
    const QFontMetricsF fm(font(), this);
    const int textW = qBound(1, qCeil(fm.horizontalAdvance(m_text)), qMax(1, limit - 20));
    const auto bounds = fm.boundingRect(QRectF(0, 0, textW, 0), Qt::TextWrapAnywhere, m_text);
    setFixedSize(textW + 20, qMax(26, qCeil(bounds.height()) + 10));

    QPoint pos = globalPos + QPoint(8, 14);
    if (m_hovered) {
        pos = globalPos + QPoint((m_hovered->width() - width()) / 2, -height() - 3);
        if (pos.y() < available.top())
            pos.setY(globalPos.y() + m_hovered->height() + 3);
    }
    const auto room = (available.size() - size()).expandedTo(QSize(0, 0));
    pos.setX(qBound(available.left(), pos.x(), available.left() + room.width()));
    pos.setY(qBound(available.top(), pos.y(), available.top() + room.height()));
    move(pos);
}

void QWToolTip::reveal()
{
    QWidget::show();
}

void QWToolTip::show(const QString &text, const QPoint &globalPos, int delayMs)
{
    QWToolTip *tip = instance();
    tip->forgetRegion();
    tip->m_hoverDelay.stop();
    tip->m_hovered.clear();
    tip->setText_(text);
    tip->place(globalPos);
    tip->m_delay.setInterval(delayMs);
    tip->m_delay.start();
}

void QWToolTip::showForRect(QWidget *owner, const QRect &localRect, const QString &text,
                            const QPoint &globalPos, int delayMs)
{
    QWToolTip *tip = instance();
    if (!owner || !owner->isVisible() || text.isEmpty()
        || !localRect.contains(owner->mapFromGlobal(globalPos))) {
        if (tip->m_owner == owner)
            hide();
        return;
    }
    // 同一文字内移动不重复计时、测量或定位，避免气泡跟随鼠标抖动。
    if (tip->m_owner == owner && tip->m_region == localRect && tip->m_text == text)
        return;
    hide();
    tip->m_owner = owner;
    tip->m_region = localRect;
    tip->m_destroyed = connect(owner, &QObject::destroyed, tip, &QWToolTip::hide);
    // 键盘、滚动条拖动或代码滚动都不一定触发 Wheel。
    for (auto *p = owner->parentWidget(); p; p = p->parentWidget()) {
        if (auto *area = qobject_cast<QAbstractScrollArea *>(p)) {
            tip->m_scrolled = connect(area->verticalScrollBar(), &QScrollBar::valueChanged,
                                      tip, &QWToolTip::hide);
            break;
        }
    }
    tip->setText_(text);
    tip->place(globalPos);
    tip->m_delay.start(delayMs);
}

void QWToolTip::forgetRegion()
{
    disconnect(m_destroyed);
    disconnect(m_scrolled);
    m_owner.clear();
}

void QWToolTip::hide()
{
    QWToolTip *tip = instance();
    tip->forgetRegion();
    tip->m_delay.stop();
    tip->m_hoverDelay.stop();
    tip->m_hovered.clear();
    tip->QWidget::hide();
}

void QWToolTip::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const QWTheme *theme = QWTheme::instance();
    QWTheme::drawRoundedFrame(&p, QRectF(rect()), 10,
                              theme->color(QWTheme::Role::BubbleBg),
                              theme->color(QWTheme::Role::BubbleBorder), 1.0);
    p.setPen(theme->color(QWTheme::Role::BubbleInk));
    p.drawText(rect().adjusted(10, 5, -10, -5), int(Qt::AlignCenter) | Qt::TextWrapAnywhere, m_text);
}

void QWToolTip::attachElidedTip(QLabel *label)
{
    // TipElidedText 语义：悬停 550ms 后判定截断，截断才弹全文
    label->setMouseTracking(true);
    label->setProperty("qwElidedTip", true);
    instance();   // 单例已在 app 上过滤；再挂一次会重复接收同一个 Enter
}

void QWToolTip::refreshElidedTip()
{
    auto *label = m_hovered.data();
    if (!label || !label->isVisible())
        return;
    const auto *elided = qobject_cast<QWElidedLabel *>(label);
    const bool truncated = elided ? elided->isElided()
                                  : label->fontMetrics().horizontalAdvance(label->text())
                                        > label->contentsRect().width() - 2 * label->margin();
    if (!truncated || label->text().isEmpty()) {
        QWidget::hide();
        return;
    }
    if (!isVisible() || m_text != label->text()) {
        setText_(label->text());
        place(label->mapToGlobal(QPoint()));
        reveal();
    }
}

bool QWToolTip::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == this)
        return false;
    switch (event->type()) {
    case QEvent::Enter:
        if (watched->property("qwElidedTip").toBool()) {
            hide();
            m_hovered = qobject_cast<QLabel *>(watched);
            m_hoverDelay.start();
        }
        break;
    case QEvent::MouseMove:
        // 移入同一行的子控件时，父控件不一定收到 Leave。
        if (m_owner && !m_region.contains(m_owner->mapFromGlobal(
                static_cast<QMouseEvent *>(event)->globalPosition().toPoint())))
            hide();
        break;
    case QEvent::Wheel:
    case QEvent::Scroll:
        if (m_owner)
            hide();
        break;
    case QEvent::Move:
    case QEvent::Resize:
        if (m_owner) {
            auto *w = qobject_cast<QWidget *>(watched);
            if (w && (m_owner == w || w->isAncestorOf(m_owner)))
                hide();
        }
        if (m_hovered == watched && isVisible())
            place(m_hovered->mapToGlobal(QPoint()));
        break;
    case QEvent::Paint:
        // 通过 QLabel* 更新文本、改变字号或布局后，已显示的气泡也要同步。
        if (m_hovered == watched && !m_hoverDelay.isActive())
            refreshElidedTip();
        break;
    case QEvent::ToolTipChange:
        if (m_owner == watched) {
            // 播放、静音等按钮可能经快捷键切换，悬停中同步提示。
            auto *button = qobject_cast<QAbstractButton *>(watched);
            if (!button || button->toolTip().isEmpty()) {
                hide();
            } else if (m_text != button->toolTip()) {
                setText_(button->toolTip());
                place(button->mapToGlobal(m_region.center()));
            }
        }
        break;
    case QEvent::ToolTip: {
        auto *help = static_cast<QHelpEvent *>(event);
        if (m_owner && !m_region.contains(m_owner->mapFromGlobal(help->globalPos())))
            hide();
        auto *w = qobject_cast<QWidget *>(watched);
        if (!w)
            return false;
        // 消息条鼠标穿透，Help 事件实际投递给下方控件。只接管被截断的文字区。
        auto *toast = w->window()->findChild<QWTip *>(Qt::FindDirectChildrenOnly);
        if (toast && toast->isVisible() && !toast->toolTip().isEmpty()) {
            const int dy = qMax(0, (toast->height() - toast->fontMetrics().height()) / 2);
            const QRect box = toast->rect().adjusted(16, dy, -16, -dy);
            if (box.contains(toast->mapFromGlobal(help->globalPos()))) {
                showForRect(toast, box, toast->toolTip(), help->globalPos());
                return true;
            }
        }
        if (watched == m_hovered)
            return true;
        if (w->toolTip().isEmpty())
            return false;
        showForRect(w, w->rect(), w->toolTip(), help->globalPos());
        return true;   // 吞掉，原生方底窗不再弹
    }
    case QEvent::Leave:
    case QEvent::Hide:
    case QEvent::Close:
        if (m_owner ? m_owner == watched : (!m_hovered || m_hovered == watched))
            hide();
        break;
    case QEvent::MouseButtonPress:
        hide();
        break;
    default:
        break;
    }
    return false;
}
