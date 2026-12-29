// SPDX-License-Identifier: Apache-2.0

#include "NavHistory.h"

NavHistory::NavHistory(QObject *parent)
    : QObject(parent)
{
}

void NavHistory::push(const QVariantMap &entry)
{
    if (entry.isEmpty())
        return;
    // 连续相同快照去重：导航没有实际改变状态时不留重复历史条目
    if (!m_history.isEmpty() && m_history.last().toMap() == entry)
        return;
    m_history.append(entry);
    m_forward.clear();
    emit changed();
}

QVariantMap NavHistory::back(const QVariantMap &current)
{
    if (m_history.isEmpty())
        return {};
    m_forward.append(current);
    QVariantMap entry = m_history.last().toMap();
    m_history.removeLast();
    emit changed();
    return entry;
}

QVariantMap NavHistory::forward(const QVariantMap &current)
{
    if (m_forward.isEmpty())
        return {};
    m_history.append(current);
    QVariantMap entry = m_forward.last().toMap();
    m_forward.removeLast();
    emit changed();
    return entry;
}

void NavHistory::clear()
{
    if (m_history.isEmpty() && m_forward.isEmpty())
        return;
    m_history.clear();
    m_forward.clear();
    emit changed();
}
