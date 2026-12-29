// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "TitleBarWidget.h"
#include "../controls/QWLists.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPersistentModelIndex>
#include <QWindow>
#include <initializer_list>

// The sidebar background drags the window. Rows should activate on click,
// without changing selection while dragging across them.
class SidebarGestures final : public QObject
{
public:
    SidebarGestures(QWidget *sidebar, TitleBarWidget *title,
                    std::initializer_list<QWidget *> containers = {})
        : QObject(sidebar), m_title(title)
    {
        sidebar->installEventFilter(this);
        for (auto *container : containers)
            container->installEventFilter(this);
        for (auto *nav : sidebar->findChildren<QWNavList *>()) {
            nav->unsetCursor();
            nav->installEventFilter(this); // margins outside the viewport
            nav->viewport()->installEventFilter(this);
        }
    }

private:
    bool eventFilter(QObject *target, QEvent *event) override
    {
        const auto type = event->type();
        if (type == QEvent::UngrabMouse || type == QEvent::Hide || type == QEvent::WindowDeactivate)
            m_action = Idle;
        if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick
            && type != QEvent::MouseMove && type != QEvent::MouseButtonRelease)
            return false;

        auto *widget = static_cast<QWidget *>(target);
        auto *nav = qobject_cast<QWNavList *>(widget->parentWidget());
        auto *mouse = static_cast<QMouseEvent *>(event);
        const QPoint pos = mouse->position().toPoint();
        const auto index = nav ? nav->indexAt(pos) : QModelIndex();
        const QPoint global = mouse->globalPosition().toPoint();
        auto *window = widget->window();

        if (type == QEvent::MouseMove && !(mouse->buttons() & Qt::LeftButton)) {
            const auto cursor = index.isValid() ? Qt::PointingHandCursor : Qt::ArrowCursor;
            if (nav && widget->cursor().shape() != cursor)
                widget->setCursor(cursor);
            return nav && mouse->buttons() != Qt::NoButton;
        }
        if (type != QEvent::MouseMove && mouse->button() != Qt::LeftButton)
            return nav != nullptr;

        if (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick) {
            // Ignore events propagated by controls, including the overlay scrollbar.
            if (widget->childAt(pos))
                return false;
            m_start = global;
            m_index = index;
            if (index.isValid()) {
                m_action = Click;
            } else if (type == QEvent::MouseButtonDblClick) {
                m_action = Idle;
                m_title->toggleMaximizeRestore();
            } else {
                m_action = Move;
                m_offset = global - window->frameGeometry().topLeft();
            }
            return true;
        }

        if (m_action == Click
            && (!index.isValid() || m_index != index
                || (global - m_start).manhattanLength() >= QApplication::startDragDistance()))
            m_action = Idle;
        if (type == QEvent::MouseButtonRelease) {
            const bool clicked = m_action == Click;
            m_action = Idle;
            if (clicked && nav && (index.flags() & Qt::ItemIsEnabled))
                nav->setCurrentIndex(index);
            return true;
        }

        // Match QWK's Cocoa title bar. Waiting for movement preserves double-clicks.
        if (m_action == Move && global != m_start && !window->isFullScreen()) {
            m_action = Idle;
            auto *handle = window->windowHandle();
            if (handle && !handle->startSystemMove() && !window->isMaximized())
                m_action = ManualMove;
        }
        if (m_action == ManualMove)
            window->move(global - m_offset);
        return true;
    }

    enum Action { Idle, Click, Move, ManualMove } m_action = Idle;
    TitleBarWidget *m_title;
    QPersistentModelIndex m_index; // invalidated if the source rebuilds the list
    QPoint m_start, m_offset;
};
