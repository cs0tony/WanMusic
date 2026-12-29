// SPDX-License-Identifier: Apache-2.0

#include "ExtensionCatalog.h"

#include "daemon/ProcessMode.h"
#include "ipc/IpcClient.h"

#include <QCborArray>
#include <QCborMap>
#include <QCoreApplication>
#include <QPointer>
#include <QQmlEngine>
#include <QTimer>
#include <QUuid>

namespace {
// 与 SourceCatalog 对齐的超时档位：市场索引是网络拉取（守护侧 64MB 上限），
// 安装/市场安装是分钟级流式过程（进度走 api.extensionProgress 事件）。
constexpr int kCatalogTimeoutMs = 8000;
constexpr int kSimpleTimeoutMs = 10000;
constexpr int kMarketTimeoutMs = 30000;
constexpr int kInstallTimeoutMs = 600000;
} // namespace

ExtensionCatalog *ExtensionCatalog::s_instance = nullptr;

ExtensionCatalog *ExtensionCatalog::instance()
{
    if (!s_instance)
        s_instance = new ExtensionCatalog(QCoreApplication::instance());
    return s_instance;
}

ExtensionCatalog *ExtensionCatalog::create(QQmlEngine *qmlEngine, QJSEngine *jsEngine)
{
    Q_UNUSED(qmlEngine)
    auto *catalog = instance();
    Q_UNUSED(jsEngine)
    QQmlEngine::setObjectOwnership(catalog, QQmlEngine::CppOwnership);
    return catalog;
}

ExtensionCatalog::ExtensionCatalog(QObject *parent)
    : QObject(parent)
{
    if (isUiClient()) {
        connect(IpcClient::instance(), &IpcClient::eventReceived, this,
                &ExtensionCatalog::onIpcEvent);
        // beginCall 回包：请求帧应答经传输 id 关联回业务 callId。
        connect(IpcClient::instance(), &IpcClient::callFinished, this,
                &ExtensionCatalog::onCallFinished);
        // 冷启动和重连都同步当前歌词界面。
        if (IpcClient::instance()->isConnected())
            queueRefresh();
        connect(IpcClient::instance(), &IpcClient::connected, this,
                &ExtensionCatalog::queueRefresh);
    }
}

QVariantMap ExtensionCatalog::lyricInfo(const QString &id) const
{
    for (const auto &entry : std::as_const(m_lyrics)) {
        if (entry.toMap().value(QStringLiteral("id")).toString() == id)
            return entry.toMap();
    }
    return QVariantMap{};
}

void ExtensionCatalog::refresh()
{
    sendCall(QStringLiteral("api.extensionCatalog"), {}, kCatalogTimeoutMs,
             [this](const Reply &reply) {
                 if (reply.ok)
                     applyCatalog(reply.value);
                 else
                     emitPrompt(reply.code, reply.message, {});
             });
}

void ExtensionCatalog::queueRefresh()
{
    // 0ms 单发定时器把守护进程连发的 api.extensionChanged 并成一次拉取
    //（卸载/歌词选择/装好会连发多帧）。
    if (m_refreshQueued)
        return;
    m_refreshQueued = true;
    QTimer::singleShot(0, this, [this] {
        m_refreshQueued = false;
        refresh();
    });
}

void ExtensionCatalog::selectLyrics(const QString &id)
{
    // 单选语义：接受已装歌词扩展或内置主题的 id；守护侧不认识 id 时回
    // "no such lyrics extension"，UI 只提示不回退（当前选择保持原样）。
    sendCall(QStringLiteral("api.extensionSelectLyrics"), {{QStringLiteral("id"), id}},
             kSimpleTimeoutMs, [this, id](const Reply &reply) {
                 if (!reply.ok)
                     emitPrompt(reply.code, reply.message, id);
                 refresh();
             });
}

void ExtensionCatalog::install(const QString &input)
{
    // 终值 {ok, id?, error?}；期间进度走 api.extensionProgress。
    setInstallState(QStringLiteral("installing"));
    sendCall(QStringLiteral("api.extensionInstall"),
             {{"input", input}}, kInstallTimeoutMs, {});
}

void ExtensionCatalog::uninstall(const QString &id)
{
    // 卸载选中的歌词插件时守护侧自动回退 builtin.default。
    sendCall(QStringLiteral("api.extensionUninstall"), {{QStringLiteral("id"), id}},
             kSimpleTimeoutMs, [this, id](const Reply &reply) {
                 if (!reply.ok)
                     emitPrompt(reply.code, reply.message, id);
                 refresh();
             });
}

void ExtensionCatalog::marketList(const ReplyHandler &handler)
{
    // → {ok, items:[索引字段+installed/localVersion/updatable], server,
    //    defaultServer, error?}（索引=<base>/market/index.json，无分页）。
    const QString callId = QUuid::createUuid().toString(QUuid::Id128);
    m_marketCall = callId;
    QVariantMap frame{{QStringLiteral("call"), callId}};
    m_pending.insert(callId, Pending{QStringLiteral("api.extensionMarketList"), QString(),
                                     [this, callId, handler](const Reply &reply) {
                                         if (m_marketCall != callId)
                                             return; // 已被新的市场拉取取代
                                         m_marketCall.clear();
                                         setMarketBusy(false);
                                         const QVariantMap value = reply.value.toMap();
                                         // ok=true 且 error 字段非空 = 守护侧拉索引
                                         // 失败（items 为空），文案进 marketError；
                                         // RPC 层失败走 code/message。
                                         m_marketItems =
                                             value.value(QStringLiteral("items")).toList();
                                         const QString error =
                                             reply.ok
                                                 ? value.value(QStringLiteral("error")).toString()
                                                 : (!reply.message.isEmpty() ? reply.message
                                                                             : reply.code);
                                         m_marketError = error;
                                         emit marketChanged();
                                         if (handler)
                                             handler(reply);
                                     }});
    setMarketBusy(true);
    sendRpc(QStringLiteral("api.extensionMarketList"), frame);
    QTimer::singleShot(kMarketTimeoutMs, this, [this, callId] {
        if (!m_pending.contains(callId))
            return;
        finishRpc(callId, false, QVariant{}, QStringLiteral("timeout"), QString());
    });
}

void ExtensionCatalog::marketInstall(const QString &id)
{
    // → 流式 api.extensionProgress {id,stage,done,total} + 终值 {ok, id?, error?}。
    setInstallState(QStringLiteral("installing"));
    sendCall(QStringLiteral("api.extensionMarketInstall"),
             {{"id", id}}, kInstallTimeoutMs, {});
}

void ExtensionCatalog::setServer(const QString &url)
{
    // 空串 = 恢复默认 http://8.133.18.144/；成功后目录刷新带回新 server。
    sendCall(QStringLiteral("api.extensionSetServer"), {{QStringLiteral("url"), url.trimmed()}},
             kSimpleTimeoutMs, [this](const Reply &reply) {
                 if (!reply.ok)
                     emitPrompt(reply.code, reply.message, {});
                 else
                     emit prompt(QStringLiteral("市场服务器已保存"), 1);
                 refresh();
             });
}

void ExtensionCatalog::rescan()
{
    sendCall(QStringLiteral("api.extensionRescan"), {}, kSimpleTimeoutMs,
             [this](const Reply &reply) {
                 if (!reply.ok)
                     emitPrompt(reply.code, reply.message, {});
                 else
                     emit prompt(QStringLiteral("已重新扫描插件目录"), 1);
                 refresh();
             });
}

void ExtensionCatalog::finishInstall(const Reply &reply, const QString &fallbackId)
{
    setInstallState(QStringLiteral("idle"));
    const QVariantMap value = reply.value.toMap();
    const QString id = value.value(QStringLiteral("id")).toString();
    const QString error = reply.ok ? value.value(QStringLiteral("error")).toString()
                                   : (!reply.message.isEmpty() ? reply.message : reply.code);
    emit installFinished(reply.ok, !id.isEmpty() ? id : fallbackId, error);
    if (reply.ok)
        refresh();
    else if (!error.isEmpty())
        emit prompt(error, 2);
}

void ExtensionCatalog::emitPrompt(const QString &code, const QString &message, const QString &id)
{
    Q_UNUSED(id);
    emit prompt(!message.isEmpty() ? message
                                   : (!code.isEmpty() ? code : QStringLiteral("操作失败")),
                 2);
}

void ExtensionCatalog::setInstallState(const QString &state)
{
    if (m_installState == state)
        return;
    m_installState = state;
    emit installStateChanged();
}

void ExtensionCatalog::setMarketBusy(bool busy)
{
    if (m_marketBusy == busy)
        return;
    m_marketBusy = busy;
    emit marketBusyChanged();
}

void ExtensionCatalog::applyCatalog(const QVariant &value)
{
    const QVariantMap data = value.toMap();
    m_lyrics = data.value(QStringLiteral("lyrics")).toList();
    m_lyricsId = data.value(QStringLiteral("lyricsId")).toString();
    m_revision = data.value(QStringLiteral("revision"));
    m_server = data.value(QStringLiteral("server")).toString();
    m_defaultServer = data.value(QStringLiteral("defaultServer")).toString();
    emit changed();
}

QString ExtensionCatalog::sendCall(const QString &method, const QVariantMap &params,
                                   int timeoutMs, const ReplyHandler &handler)
{
    // callId 是业务层关联键（客户端生成，守护进程原样忽略）；真传输的回包按
    // IpcClient 传输 id 关联（onCallFinished）。返回句柄供安装类调用做
    // "新装取代旧装" 判定。
    const QString callId = QUuid::createUuid().toString(QUuid::Id128);
    QVariantMap frame = params;
    frame.insert(QStringLiteral("call"), callId);
    m_pending.insert(callId, Pending{method, frame.value(QStringLiteral("id")).toString(), handler});
    // A disconnected IPC client can complete synchronously inside sendRpc.
    if (method == "api.extensionInstall" || method == "api.extensionMarketInstall")
        m_installCall = callId;
    sendRpc(method, frame);
    QTimer::singleShot(timeoutMs, this, [this, callId] {
        if (!m_pending.contains(callId))
            return;
        // 超时作废：连带清传输映射，迟到的请求帧应答在 onCallFinished 被丢弃。
        for (auto it = m_transportIds.begin(); it != m_transportIds.end();) {
            it = it.value() == callId ? m_transportIds.erase(it) : std::next(it);
        }
        finishRpc(callId, false, QVariant{}, QStringLiteral("timeout"), QString());
    });
    return callId;
}

void ExtensionCatalog::sendRpc(const QString &method, const QVariantMap &params)
{
    // 传输：api.extension* 与 api.source* 走同款请求帧
    //（IpcClient::beginCall → 守护进程 handleApiRequest → sendResponse）。
    const QString callId = params.value(QStringLiteral("call")).toString();
    const qint64 requestId = IpcClient::instance()->beginCall(method,
                                                              QCborMap::fromVariantMap(params));
    if (requestId > 0) {
        if (!callId.isEmpty())
            m_transportIds.insert(requestId, callId);
        return;
    }
    // 发送失败（未连接/编码失败）：不等超时，按 engine 错误立即收口。
    if (!callId.isEmpty()) {
        finishRpc(callId, false, QVariant{}, QStringLiteral("engine"),
                  IpcClient::instance()->isConnected() ? QStringLiteral("IPC 请求发送失败")
                                                       : QStringLiteral("IPC 未连接"));
    }
}

void ExtensionCatalog::onCallFinished(qint64 requestId, bool ok, const QCborMap &payload,
                                      const QString &error)
{
    const QString callId = m_transportIds.take(requestId);
    if (callId.isEmpty())
        return; // 超时作废/未知传输 id 的迟到应答

    // 守护侧应答两种形状（同 SourceCatalog 的解析）：
    // - 异步方法（install/marketInstall/marketList/uninstall）：
    //   sendResponse(id, result.ok, result)，payload = {ok, value?/error?}；
    // - 同步方法（catalog/selectLyrics/setServer/rescan 等）：
    //   respondOk 的 payload 即结果本体（catalog = {lyrics, ...}），
    //   失败走 respondError（err 字符串）。
    const QVariantMap data = payload.toVariantMap();
    bool replyOk = ok;
    if (data.contains(QStringLiteral("ok")))
        replyOk = replyOk && data.value(QStringLiteral("ok")).toBool();
    QVariant value = data.contains(QStringLiteral("value"))
                         ? data.value(QStringLiteral("value"))
                         : QVariant(data);
    QString code;
    QString message;
    const QVariant errField = data.value(QStringLiteral("error"));
    if (errField.isValid() && !errField.isNull()) {
        // marketList 的业务 error 是字符串文案（ok 仍可为 true），对象形状才是
        // RPC 层错误：{code,message} → ok=false。
        const QVariantMap errorMap = errField.toMap();
        if (!replyOk && errField.typeId() == QMetaType::QString)
            message = errField.toString();
        if (!errorMap.isEmpty()) {
            code = errorMap.value(QStringLiteral("code")).toString();
            message = errorMap.value(QStringLiteral("message")).toString();
            replyOk = false;
        }
    } else if (!ok && !error.isEmpty()) {
        message = error; // respondError：信封 err 字符串
    }
    finishRpc(callId, replyOk, value, code, message);
}

void ExtensionCatalog::finishRpc(const QString &callId, bool ok, const QVariant &value,
                                 const QString &code, const QString &message)
{
    const Pending pending = m_pending.take(callId);
    if (pending.method == QLatin1String("api.extensionInstall")
        || pending.method == QLatin1String("api.extensionMarketInstall")) {
        // 安装终值统一走收口（状态机回 idle + installFinished + 刷新）；
        // 句柄不符 = 已被新安装取代，迟到回包按旧作废。
        if (callId != m_installCall)
            return;
        m_installCall.clear();
        finishInstall({ok, value, code, message}, pending.id);
        return;
    }
    if (pending.handler) {
        Reply reply;
        reply.ok = ok;
        reply.value = value;
        reply.code = code;
        reply.message = message;
        pending.handler(reply);
    }
}

void ExtensionCatalog::onIpcEvent(const QString &event, const QCborMap &payload)
{
    const QVariantMap data = payload.toVariantMap();

    if (event == QLatin1String("api.extensionChanged")) {
        queueRefresh();
    } else if (event == QLatin1String("api.extensionProgress")) {
        const QString id = data.value(QStringLiteral("id")).toString();
        const QString stage = data.value(QStringLiteral("stage")).toString();
        const int done = data.value(QStringLiteral("done")).toInt();
        const int total = data.value(QStringLiteral("total")).toInt();
        emit progress(id, stage, done, total);
    }
}
