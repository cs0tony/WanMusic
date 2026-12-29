// SPDX-License-Identifier: Apache-2.0
//
// 主内容区的导航历史使用两个栈。push 保存离开前的快照并清空前进栈。
// back 和 forward 将当前快照移入另一栈，返回目标快照供调用方恢复页面。
// QVariantMap 可保存页面、搜索、标签、音源、浏览路由与页内视图，栈不解析内容。

#ifndef NAVHISTORY_H
#define NAVHISTORY_H

#include <QObject>
#include <QVariantList>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

class NavHistory : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(NavHistory)

    // 历史栈和前进栈各自决定对应的导航操作是否可用。
    Q_PROPERTY(bool canBack READ canBack NOTIFY changed FINAL)
    Q_PROPERTY(bool canForward READ canForward NOTIFY changed FINAL)
    Q_PROPERTY(int backCount READ backCount NOTIFY changed FINAL)
    Q_PROPERTY(int forwardCount READ forwardCount NOTIFY changed FINAL)

public:
    explicit NavHistory(QObject *parent = nullptr);

    bool canBack() const { return !m_history.isEmpty(); }
    bool canForward() const { return !m_forward.isEmpty(); }
    int backCount() const { return m_history.size(); }
    int forwardCount() const { return m_forward.size(); }

    // 保存导航前的快照。忽略空快照和与栈顶相同的快照，仅在入栈后清空前进栈。
    Q_INVOKABLE void push(const QVariantMap &entry);
    // 后退：current（当前状态快照）压入前进栈，弹出历史栈顶并返回；空栈返回空表。
    Q_INVOKABLE QVariantMap back(const QVariantMap &current);
    // 前进：current 压入历史栈，弹出前进栈顶并返回；空栈返回空表。
    Q_INVOKABLE QVariantMap forward(const QVariantMap &current);
    Q_INVOKABLE void clear();

signals:
    void changed();

private:
    QVariantList m_history;
    QVariantList m_forward;
};

#endif // NAVHISTORY_H
