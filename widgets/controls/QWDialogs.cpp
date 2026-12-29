// SPDX-License-Identifier: Apache-2.0

#include "QWDialogs.h"
#include "QWIcon.h"

#include "QWElidedLabel.h"
#include "QWOverlayScrollBar.h"
#include "QWPopup.h"
#include "QWTheme.h"
#include "QWWidgets.h"

#include <QApplication>
#include <QCloseEvent>
#include <QEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QScreen>
#include <QScrollArea>
#include <QTimer>

// ------------------------------------------------------------- QWDialog

QWDialog::QWDialog(QWidget *parent)
    : QWidget(QWDialogHost::instance()->owner(parent))
{
    hide();
    auto *stack = QWDialogHost::instance();
    connect(this, &QObject::destroyed, stack, [stack, this] { stack->pop(this); });
    setFixedWidth(480);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(12);

    m_title = new QWElidedLabel(this);
    QFont f = m_title->font();
    f.setPixelSize(15);
    f.setWeight(QFont::DemiBold);
    m_title->setFont(f);

    // 选项弹窗可单独启用右上角关闭按钮。
    auto *titleRow = new QWidget(this);
    auto *titleLayout = new QHBoxLayout(titleRow);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(8);
    titleLayout->addWidget(m_title);
    titleLayout->addStretch(1);
    m_closeBtn = QWButton::icon(QStringLiteral("x"), QStringLiteral("关闭"), titleRow);
    m_closeBtn->setObjectName(QStringLiteral("qwDialogClose"));
    m_closeBtn->setFixedSize(24, 24);
    m_closeBtn->hide();
    connect(m_closeBtn, &QPushButton::clicked, this, [this] { reject(); });
    titleLayout->addWidget(m_closeBtn);

    m_content = new QVBoxLayout();
    m_content->setSpacing(10);

    m_buttonRow = new QWidget(this);
    auto *rowLayout = new QHBoxLayout(m_buttonRow);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    m_cancel = QWButton::ghost(QStringLiteral("取消"), m_buttonRow);
    m_confirm = new QWButton(QWButton::Variant::Primary, QStringLiteral("确定"),
                             m_buttonRow);
    rowLayout->addStretch(1);
    rowLayout->addWidget(m_cancel);
    rowLayout->addWidget(m_confirm);

    layout->addWidget(titleRow);
    layout->addLayout(m_content);
    layout->addWidget(m_buttonRow);

    connect(m_confirm, &QPushButton::clicked, this, [this] {
        emit accepted();
        close();
    });
    connect(m_cancel, &QPushButton::clicked, this, &QWDialog::reject);
}

void QWDialog::setLightDismiss(bool on)
{
    if (m_lightDismiss == on)
        return;
    m_lightDismiss = on;
    if (on)
        qApp->installEventFilter(this);
    else
        qApp->removeEventFilter(this);
}

void QWDialog::setToggleAnchor(QWidget *anchor)
{
    m_toggleAnchor = anchor;
}

void QWDialog::setCloseButtonVisible(bool on)
{
    if (m_closeBtn)
        m_closeBtn->setVisible(on);
}

bool QWDialog::closeButtonVisible() const
{
    return m_closeBtn && m_closeBtn->isVisible();
}

bool QWDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (m_scroll && !m_closing && !isHidden()) {
        if (watched == m_layer && event->type() == QEvent::MouseButtonPress
            && QWDialogHost::instance()->top() == this
            && !geometry().contains(static_cast<QMouseEvent *>(event)->position().toPoint())) {
            reject();
            return true;
        }
        if (watched == window() && (event->type() == QEvent::Move
                                    || event->type() == QEvent::Resize
                                    || event->type() == QEvent::ScreenChangeInternal))
            placeInWindow();
        if (watched == m_scroll->widget() && event->type() == QEvent::LayoutRequest && isVisible())
            placeInWindow();
        if (watched == m_ownerPage && watched != window() && event->type() == QEvent::Hide
            && !m_ownerPage->isVisibleTo(window()) && isVisible())
            reject();
    }
    // 外部按压关闭对话框并继续投递。锚点自行切换开关，避免一次点击关闭后又打开。
    // 下拉菜单是独立窗口，点击其中的选项也属于对话框内操作。
    if (m_lightDismiss && isVisible() && QWDialogHost::instance()->top() == this
        && (event->type() == QEvent::MouseButtonPress
            || event->type() == QEvent::MouseButtonRelease)) {
        auto *me = static_cast<QMouseEvent *>(event);
        const QPoint g = me->globalPosition().toPoint();
        const bool inside = rect().contains(mapFromGlobal(g));
        const bool onAnchor = m_toggleAnchor && m_toggleAnchor->rect().contains(
            m_toggleAnchor->mapFromGlobal(g));
        if (!inside && !onAnchor && !QWPopup::landsOnAnyOpenPopup(g))
            reject();
    }
    return QWidget::eventFilter(watched, event);
}

void QWDialog::setTitle(const QString &title)
{
    m_title->setText(title);
}

void QWDialog::setButtons(const QString &confirm, const QString &cancel, bool dangerConfirm)
{
    m_confirm->setText(confirm);
    m_cancel->setText(cancel);
    m_confirm->setVariant(dangerConfirm ? QWButton::Variant::Ghost
                                        : QWButton::Variant::Primary);
    m_confirm->setDanger(dangerConfirm);
    m_buttonRow->setVisible(true);
}

void QWDialog::setConfirmEnabled(bool enabled)
{
    m_confirm->setEnabled(enabled);
}

void QWDialog::setConfirmOnly(const QString &text)
{
    setButtons(text, text);
    m_confirm->show();
    m_cancel->hide();
}

void QWDialog::setCancelOnly(const QString &text)
{
    setButtons(text, text);
    m_cancel->show();
    m_confirm->hide();
}

void QWDialog::hideButtons()
{
    m_buttonRow->setVisible(false);
}

void QWDialog::openInWindow(bool dismissOutside)
{
    if (m_closing || isVisible())
        return;
    if (!parentWidget()) {
        if (auto *owner = QWDialogHost::instance()->owner(nullptr))
            setParent(owner);
        else {
            reject();
            return;
        }
    }
    auto *host = window();
    m_previousFocus = host->focusWidget();
    if (m_scroll) {
        // 常驻的歌词样式与主题面板重用表单和焦点链。
        if (m_layer) {
            m_layer->show();
            m_layer->raise();
        }
        placeInWindow();
        QWDialogHost::instance()->push(this);
        focusNextPrevChild(true);
        return;
    }
    m_ownerPage = parentWidget();
    m_preferredWidth = width();
    if (!m_lightDismiss) {
        m_layer = new QWidget(host);
        m_layer->setObjectName(QStringLiteral("qwDialogLayer"));
        m_layer->setAttribute(Qt::WA_NoMousePropagation);
        m_layer->setAutoFillBackground(true);
        QPalette colors = m_layer->palette();
        QColor veil = QWTheme::instance()->color(QWTheme::Role::CardShadow);
        veil.setAlpha(0x50);
        colors.setColor(QPalette::Window, veil);
        m_layer->setPalette(colors);
        setParent(m_layer);
        if (dismissOutside)
            m_layer->installEventFilter(this);
    } else {
        setParent(host);
    }
    if (m_title->text().isEmpty() && m_closeBtn->isHidden())
        m_title->parentWidget()->hide();

    auto *root = static_cast<QVBoxLayout *>(layout());
    root->removeItem(m_content);
    auto *form = new QWidget(this);
    m_content->setContentsMargins(0, 0, QWOverlayScrollBar::kThickness, 0);
    form->setLayout(m_content);
    m_scroll = new QScrollArea(this);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setWidget(form);
    QWOverlayScrollBar::attach(m_scroll);
    root->insertWidget(1, m_scroll);

    ensurePolished();
    host->installEventFilter(this);
    form->installEventFilter(this);
    if (m_ownerPage != host) {
        m_ownerPage->installEventFilter(this);
        connect(m_ownerPage, &QObject::destroyed, this, [this] {
            if (!m_closing && isVisible())
                reject();
        });
    }
    for (auto *screen : QGuiApplication::screens())
        connect(screen, &QScreen::availableGeometryChanged, this, &QWDialog::placeInWindow);
    placeInWindow();
    if (m_layer) {
        m_layer->show();
        m_layer->raise();
    }
    QWDialogHost::instance()->push(this);
    focusNextPrevChild(true);
}

void QWDialog::placeInWindow()
{
    auto *host = window();
    const QPoint origin = host->mapToGlobal(QPoint());
    QRect bounds = host->rect();
    if (auto *bar = host->findChild<QWidget *>(QStringLiteral("titleBar"));
        bar && bar->property("qwDragChrome").toBool() && bar->isVisible())
        bounds.setTop(bar->mapTo(host, QPoint(0, bar->height())).y());
    if (m_layer)
        m_layer->setGeometry(bounds);

    // 使用主窗所在屏的逻辑坐标，副屏原点可为负；越界时只沿受限方向平移。
    const QRect available = host->screen()->availableGeometry().translated(-origin);
    const QRect visible = bounds.intersected(available).adjusted(8, 8, -8, -8);
    if (visible.isEmpty())
        return;
    setFixedWidth(qMin(m_preferredWidth, visible.width()));
    const int formWidth = width() - layout()->contentsMargins().left()
                          - layout()->contentsMargins().right();
    const int formHeight = m_content->hasHeightForWidth()
        ? m_content->heightForWidth(formWidth) : m_content->sizeHint().height();
    const int chrome = layout()->sizeHint().height() - layout()->itemAt(1)->sizeHint().height();
    m_scroll->setFixedHeight(qMin(formHeight, qMax(0, visible.height() - chrome)));
    resize(width(), layout()->sizeHint().height());
    const QPoint center = host->rect().center() - rect().center();
    const int x = qBound(visible.left(), center.x(), visible.right() + 1 - width());
    const int y = qBound(visible.top(), center.y(),
                         qMax(visible.top(), visible.bottom() + 1 - height()));
    move(QPoint(x, y) - (m_layer ? bounds.topLeft() : QPoint()));
}

bool QWDialog::focusNextPrevChild(bool next)
{
    if (!m_scroll)
        return QWidget::focusNextPrevChild(next);
    // 子控件没有独立的顶层焦点链，Tab/Shift+Tab 只在表单和按钮间循环。
    QWidget *start = focusWidget() ? focusWidget() : m_scroll;
    QWidget *w = start;
    do {
        w = next ? w->nextInFocusChain() : w->previousInFocusChain();
        if (isAncestorOf(w) && w->isVisible() && w->isEnabled()
            && (w->focusPolicy() & Qt::TabFocus)) {
            w->setFocus(next ? Qt::TabFocusReason : Qt::BacktabFocusReason);
            break;
        }
    } while (w != start);
    return true;
}

void QWDialog::reject()
{
    if (!m_closing) {
        emit rejected();
        close();
    }
}

void QWDialog::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const QWTheme *theme = QWTheme::instance();
    QWTheme::drawRoundedFrame(&p, QRectF(rect()), 14,
                              theme->color(QWTheme::Role::WindowBg),
                              theme->color(QWTheme::Role::Line), 1.0);
}

void QWDialog::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        reject();
        return;
    }
    QWidget::keyPressEvent(event);
}

void QWDialog::closeEvent(QCloseEvent *event)
{
    auto *stack = QWDialogHost::instance();
    const bool top = stack->top() == this;
    stack->pop(this);
    event->accept();
    if (m_layer)
        m_layer->hide();
    if (top && m_previousFocus && m_previousFocus->isVisible())
        m_previousFocus->setFocus();
    if (property("qwPersistent").toBool())
        return;
    m_closing = true;
    if (m_layer)
        m_layer->deleteLater();
    else
        deleteLater();
}

void QWDialog::info(const QString &title, const QString &text)
{
    auto *d = new QWDialog(QApplication::activeWindow());
    d->setTitle(title);
    auto *label = new QLabel(text, d);
    label->setWordWrap(true);
    label->setStyleSheet(QStringLiteral("color: %1;")
                             .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink)));
    d->m_content->addWidget(label);
    d->setConfirmOnly(QStringLiteral("知道了"));
    d->openInWindow();
}

void QWDialog::confirm(const QString &title, const QString &text,
                       const std::function<void()> &onAccept, const QString &confirmText,
                       bool danger)
{
    auto *d = new QWDialog(QApplication::activeWindow());
    d->setTitle(title);
    auto *label = new QLabel(text, d);
    label->setWordWrap(true);
    label->setStyleSheet(QStringLiteral("color: %1;")
                             .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink)));
    d->m_content->addWidget(label);
    d->setButtons(confirmText, QStringLiteral("取消"), danger);
    QObject::connect(d, &QWDialog::accepted, onAccept);
    d->openInWindow();
}

// ------------------------------------------------------------- QWDialogHost

QWDialogHost *QWDialogHost::instance()
{
    static QWDialogHost *s = nullptr;
    if (!s)
        s = new QWDialogHost();
    return s;
}

QWDialogHost::QWDialogHost()
    : QObject(QApplication::instance())
{
    // Esc 优先关闭最上层对话框。
    QApplication::instance()->installEventFilter(this);
}

QWidget *QWDialogHost::owner(QWidget *parent) const
{
    // 菜单、工具提示和桌面部件可能短暂成为活动窗口，不能让表单随它们关闭。
    if (m_window && (!parent || parent->window() != m_window))
        return m_window;
    return parent ? parent : QApplication::activeWindow();
}

void QWDialogHost::push(QWDialog *dialog)
{
    if (m_stack.contains(dialog))
        return;
    m_stack.append(dialog);
    dialog->show();
    dialog->raise();
}

void QWDialogHost::pop(QWDialog *dialog)
{
    m_stack.removeAll(dialog);
}

bool QWDialogHost::eventFilter(QObject *watched, QEvent *event)
{
    auto *dialog = top();
    if (!dialog)
        return false;
    const auto type = event->type();
    if (type != QEvent::KeyPress && type != QEvent::MouseButtonPress
        && type != QEvent::MouseButtonRelease && type != QEvent::MouseButtonDblClick)
        return false;
    auto *target = qobject_cast<QWidget *>(watched);
    if (QApplication::activePopupWidget() || !target || target->window() != dialog->window())
        return false;  // Esc 优先交给菜单、下拉和系统选择器。
    if (type == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            dialog->keyPressEvent(key);
            return true;
        }
    }
    // 标题栏仍允许拖动。表单打开时不能通过后方的返回键或设置钮换页。
    return !dialog->lightDismiss() && qobject_cast<QAbstractButton *>(target)
           && !dialog->isAncestorOf(target);
}

// ------------------------------------------------------------- QWTip

QPointer<QWTip> QWTip::s_tip;

void QWTip::bindWindow(QWidget *host)
{
    if (!host || (s_tip && s_tip->parentWidget() == host))
        return;
    if (s_tip)
        s_tip->hide();
    s_tip = host->findChild<QWTip *>(Qt::FindDirectChildrenOnly);
    if (!s_tip)
        s_tip = new QWTip(host);
}

QWTip::QWTip(QWidget *host)
    : QWidget(host)
{
    hide();   // 在主窗第一次 show() 前创建，未收到消息时不随主窗显示
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    QFont f = font();
    f.setPixelSize(13);
    setFont(f);
    host->installEventFilter(this);
    m_hide.setSingleShot(true);
    connect(&m_hide, &QTimer::timeout, this, &QWidget::hide);
}

void QWTip::place()
{
    const QSize bounds = parentWidget()->size();
    const auto text = property("qwText").toString();
    const int natural = fontMetrics().horizontalAdvance(text);
    const int w = qMin(qMin(natural, 540) + 32, qMax(1, bounds.width() - 24));
    const int h = qMin(kHeight, bounds.height());
    setToolTip(natural > w - 32 ? text : QString());
    setGeometry((bounds.width() - w) / 2, qMin(kTop, bounds.height() - h), w, h);
}

bool QWTip::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize && !isHidden())
        place();
    return QWidget::eventFilter(watched, event);
}

void QWTip::show(const QString &text, int type)
{
    showFor(text, type, 3000);
}

void QWTip::showFor(const QString &text, int type, int msecs)
{
    if (!s_tip)
        return;
    s_tip->m_type = type;
    s_tip->setProperty("qwText", text);
    s_tip->place();
    s_tip->update();
    s_tip->QWidget::show();
    s_tip->raise();
    s_tip->m_hide.start(msecs);
}

void QWTip::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const QWTheme *theme = QWTheme::instance();
    QWTheme::drawRoundedFrame(&p, QRectF(rect()), 10,
                              theme->color(QWTheme::Role::BubbleBg),
                              theme->color(QWTheme::Role::BubbleBorder), 1.0);
    const auto role = m_type == 1 ? QWTheme::Role::Warn
                    : m_type == 2 ? QWTheme::Role::Danger : QWTheme::Role::Ink;
    p.setPen(theme->color(role));
    const QString text = fontMetrics().elidedText(property("qwText").toString(),
                                                  Qt::ElideRight, qMax(0, width() - 32));
    p.drawText(rect(), Qt::AlignCenter | Qt::TextSingleLine, text);
}

// ------------------------------------------------------------- QWMenuUtil

void QWMenuUtil::styleTrackMenu(QMenu *menu)
{
    menu->setStyleSheet(QStringLiteral(
        "QMenu { icon-size: 28px; } QMenu::item { padding: 3px 22px 3px 10px; }"));
}

QIcon QWMenuUtil::trackIcon(const QString &name)
{
    // QMenu 将图标列贴在选中底色左缘，固定一圈透明留白让两侧间距对称。
    const auto ink = QWTheme::instance()->color(QWTheme::Role::BubbleInk);
    const auto glyph = QWIcon::glyphIcon(name, ink, 18);
    QIcon icon;
    for (int scale : {1, 2}) {
        QPixmap pm(28 * scale, 28 * scale);
        pm.setDevicePixelRatio(scale);
        pm.fill(Qt::transparent);
        QPainter painter(&pm);
        glyph.paint(&painter, QRect(5, 5, 18, 18));
        painter.end();
        icon.addPixmap(pm);
    }
    return icon;
}

void QWMenuUtil::popupClamped(QMenu *menu, const QPoint &globalPos)
{
    QPoint pos = globalPos;
    if (const QScreen *screen = QGuiApplication::screenAt(globalPos)) {
        const QRect av = screen->availableGeometry();
        const QSize size = menu->sizeHint();
        pos.setX(qBound(av.left() + 4, pos.x(), av.right() - size.width() - 4));
        pos.setY(qBound(av.top() + 4, pos.y(), av.bottom() - size.height() - 4));
    }
    menu->popup(pos);
}

QAction *QWMenuUtil::execClamped(QMenu *menu, const QPoint &globalPos)
{
    QPoint pos = globalPos;
    if (const QScreen *screen = QGuiApplication::screenAt(globalPos)) {
        const QRect av = screen->availableGeometry();
        const QSize size = menu->sizeHint();
        pos.setX(qBound(av.left() + 4, pos.x(), av.right() - size.width() - 4));
        pos.setY(qBound(av.top() + 4, pos.y(), av.bottom() - size.height() - 4));
    }
    return menu->exec(pos);
}
