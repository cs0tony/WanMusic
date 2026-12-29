// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
// UI / 控制侧本地 IPC 客户端：基于 QLocalSocket，支持单向 notify、同步 call 与异步事件分发。
#pragma once

#include "IpcProtocol.h"

#include <QByteArray>
#include <QCborMap>
#include <QHash>
#include <QLatin1StringView>
#include <QObject>
#include <QPointer>
#include <QString>
#include <memory>

class QEventLoop;
class QLocalSocket;

class IpcClient : public QObject
{
    Q_OBJECT
public:
    struct CallResult
    {
        bool ok = false;
        QCborMap payload;
        QString error;
    };

    explicit IpcClient(QObject *parent = nullptr);
    ~IpcClient() override;

    static IpcClient *instance();

    bool connectToServer(const QString &serverName = ipcServerName(), int timeoutMs = 1000);
    void disconnectFromServer();
    bool isConnected() const;
    QString serverName() const { return m_serverName; }

    void notify(const QString &method, const QCborMap &params = {});
    CallResult call(const QString &method, const QCborMap &params = {}, int timeoutMs = 3000);
    // 异步请求：发标准请求帧后立即返回传输 id（0 = 未连接/发送失败），回包不占
    // 事件循环，经 callFinished 信号送达。SourceCatalog 的 api.source* 长调用
    // （signIn 5 分钟、安装分钟级）走它，避免 call() 的嵌套事件循环阻塞 QML。
    qint64 beginCall(const QString &method, const QCborMap &params = {});

    inline void notify(QLatin1StringView method, const QCborMap &params = {})
    {
        notify(QString(method), params);
    }

    inline CallResult call(QLatin1StringView method, const QCborMap &params = {}, int timeoutMs = 3000)
    {
        return call(QString(method), params, timeoutMs);
    }

signals:
    void connected();
    void disconnected();
    void eventReceived(const QString &event, const QCborMap &payload);
    // beginCall 的回包（队列化投递）；error 为信封 err 字符串（respondError 路径）。
    void callFinished(qint64 id, bool ok, const QCborMap &payload, const QString &error);

private:
    struct PendingCall
    {
        bool finished = false;
        CallResult result;
        QPointer<QEventLoop> loop;
    };

    void onSocketConnected();
    void onSocketDisconnected();
    void onReadyRead();
    void failAllPendingCalls(const QString &reason);
    // beginCall 回包/失败的统一出口：队列化投递，避免在读循环或断连清理中重入。
    void emitAsyncCallFinished(qint64 id, const CallResult &result);

    QLocalSocket *m_socket = nullptr;
    QString m_serverName;
    QByteArray m_readBuffer;
    qint64 m_nextId = 0;
    bool m_isConnected = false;
    QHash<qint64, std::shared_ptr<PendingCall>> m_pendingCalls;
};
