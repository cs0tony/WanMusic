// SPDX-License-Identifier: Apache-2.0

#include "SourceCatalog.h"

#include "MygoConvert.h"
#include "daemon/ProcessMode.h"
#include "ipc/IpcClient.h"

#include <QCborArray>
#include <QCborMap>
#include <QCoreApplication>
#include <QJSEngine>
#include <QJSValueList>
#include <QPointer>
#include <QQmlEngine>
#include <QTimer>
#include <QUuid>

namespace {
// 请求超时：signIn 是 5 分钟长调用，安装/更新是分钟级流式过程。
constexpr int kCatalogTimeoutMs = 8000;
constexpr int kDefaultRequestMs = 20000;
constexpr int kSignInTimeoutMs = 300000;
constexpr int kInstallTimeoutMs = 600000;
constexpr int kSimpleTimeoutMs = 10000;
constexpr int kCommunityTimeoutMs = 15000;
constexpr int kCheckUpdatesTimeoutMs = 30000;
// like/isLiked 与登录、安装等长任务使用不同的超时。
constexpr int kLikeTimeoutMs = 10000;
} // namespace

SourceCatalog *SourceCatalog::s_instance = nullptr;

SourceCatalog *SourceCatalog::instance()
{
    if (!s_instance)
        s_instance = new SourceCatalog(QCoreApplication::instance());
    return s_instance;
}

SourceCatalog *SourceCatalog::create(QQmlEngine *qmlEngine, QJSEngine *jsEngine)
{
    Q_UNUSED(qmlEngine)
    auto *catalog = instance();
    catalog->m_engine = jsEngine;
    QQmlEngine::setObjectOwnership(catalog, QQmlEngine::CppOwnership);
    return catalog;
}

void SourceCatalog::callJs(const QJSValue &callback, const QVariantMap &result) const
{
    // 静默失败会变成"界面毫无反应"，守卫必须留痕。
    // （m_engine 由 create() 捕获；构造函数已不可默认构造，引擎必走 create()。）
    if (!callback.isCallable()) {
        qWarning().noquote() << QStringLiteral("[source-catalog] 回调不可调用，结果丢弃 ok=%1")
                                    .arg(result.value(QStringLiteral("ok")).toBool()
                                             ? QStringLiteral("true")
                                             : QStringLiteral("false"));
        return;
    }
    if (!m_engine) {
        qWarning().noquote()
            << QStringLiteral("[source-catalog] QJSEngine 未捕获，结果丢弃 ok=%1")
                   .arg(result.value(QStringLiteral("ok")).toBool() ? QStringLiteral("true")
                                                                    : QStringLiteral("false"));
        return;
    }
    QJSValueList argv;
    argv.append(m_engine->toScriptValue(result));
    const QJSValue answer = callback.call(argv);
    if (answer.isError())
        qWarning().noquote() << QStringLiteral("[source-catalog] 回调抛错：%1")
                                    .arg(answer.toString());
}

SourceCatalog::SourceCatalog(QObject *parent)
    : QObject(parent)
{
    if (isUiClient()) {
        connect(IpcClient::instance(), &IpcClient::eventReceived, this,
                &SourceCatalog::onIpcEvent);
        // beginCall 回包：请求帧应答经传输 id 关联回业务 callId。
        connect(IpcClient::instance(), &IpcClient::callFinished, this,
                &SourceCatalog::onCallFinished);
        // IPC 就绪时立即拉取音源目录，首次连接和断线重连时都要刷新。
        if (IpcClient::instance()->isConnected())
            queueRefresh();
        connect(IpcClient::instance(), &IpcClient::connected, this,
                &SourceCatalog::queueRefresh);
    }
}

void SourceCatalog::setCurrentSourceId(const QString &id)
{
    if (m_currentId == id)
        return;
    m_currentId = id;
    emit currentSourceIdChanged();
}

void SourceCatalog::clearLoginPrompt()
{
    if (m_promptId.isEmpty() && m_promptQr.isEmpty() && m_promptText.isEmpty())
        return;
    m_promptId.clear();
    m_promptQr.clear();
    m_promptText.clear();
    emit loginPromptChanged();
}

void SourceCatalog::setSigningIn(const QString &id)
{
    if (m_signingIn && m_signingInId == id)
        return;
    m_signingIn = true;
    m_signingInId = id;
    emit signingInChanged();
}

void SourceCatalog::clearSigningIn()
{
    if (!m_signingIn && m_signingInId.isEmpty())
        return;
    m_signingIn = false;
    m_signingInId.clear();
    emit signingInChanged();
}

void SourceCatalog::abortSignIn(const QString &id)
{
    if (!m_signingIn || m_signingInId != id)
        return;
    const QString call = m_signInCall;
    m_signInCall.clear();
    m_pending.remove(call);
    m_transportIds.removeIf([&call](auto it) { return it.value() == call; });
    // 先发取消，再释放 UI：即使在 signingInChanged 里立即重试也不会误伤新请求。
    if (!call.isEmpty())
        sendCall(QStringLiteral("api.sourceAbortSignIn"), {{"id", id}, {"signInCall", call}},
                 kSimpleTimeoutMs, {});
    clearLoginPrompt();
    clearSigningIn();
}

void SourceCatalog::setInstallState(const QString &state)
{
    const bool pending = state == QLatin1String("awaitingConfirm");
    if (m_installState != state) {
        m_installState = state;
        emit installStateChanged();
    }
    if (m_installPending != pending) {
        m_installPending = pending;
        if (!pending)
            m_pendingPermissions = {}; // 离开确认态时清单随之失效
        emit installPendingChanged();
    }
}

void SourceCatalog::clearWebSignInAsk()
{
    const bool had = !m_webAskId.isEmpty() || !m_webAskUrl.isEmpty();
    m_webAskId.clear();
    m_webAskRequest.clear();
    m_webAskUrl.clear();
    m_webAsk.clear();
    if (had)
        emit webSignInAskChanged();
}

void SourceCatalog::dismissWebSignIn()
{
    if (m_webAskRequest.isEmpty())
        return;
    // 通过 api.sourceWebSignIn 回传 cancelled，结束插件等待。
    sendCall(QStringLiteral("api.sourceWebSignIn"),
             {{QStringLiteral("id"), m_webAskId},
              {QStringLiteral("requestId"), m_webAskRequest},
              {QStringLiteral("error"), QStringLiteral("cancelled")}},
             kSimpleTimeoutMs, {});
    clearWebSignInAsk();
}

void SourceCatalog::resolveWebSignInCookie(const QString &cookie)
{
    if (m_webAskRequest.isEmpty() || cookie.isEmpty())
        return;
    // 契约 api.sourceWebSignIn {id, requestId, cookie}：与 dismissWebSignIn
    // 同一应答通道，cookie 非空 = 代答成功路径。
    sendCall(QStringLiteral("api.sourceWebSignIn"),
             {{QStringLiteral("id"), m_webAskId},
              {QStringLiteral("requestId"), m_webAskRequest},
              {QStringLiteral("cookie"), cookie}},
             kSimpleTimeoutMs, {});
    clearWebSignInAsk();
}

QVariantMap SourceCatalog::sourceInfo(const QString &id) const
{
    const int row = m_index.value(id, -1);
    return row >= 0 ? m_sources.at(row).toMap() : QVariantMap{};
}

QString SourceCatalog::sourceName(const QString &id) const
{
    return sourceInfo(id).value(QStringLiteral("name")).toString();
}

bool SourceCatalog::isEnabled(const QString &id) const
{
    return sourceInfo(id).value(QStringLiteral("enabled")).toBool();
}

bool SourceCatalog::isSignedIn(const QString &id) const
{
    return sourceInfo(id).value(QStringLiteral("loggedIn")).toBool();
}

bool SourceCatalog::supports(const QString &id, const QString &action) const
{
    const QVariantMap info = sourceInfo(id);
    if (info.isEmpty() || !info.value(QStringLiteral("enabled")).toBool())
        return false;
    return MygoConvert::supportsAction(info, action);
}

QString SourceCatalog::errorText(const QString &code, const QString &id) const
{
    return MygoConvert::errorText(code, sourceName(id));
}

QVariantList SourceCatalog::navigationOf(const QString &id) const
{
    return sourceInfo(id).value(QStringLiteral("navigation")).toList();
}

void SourceCatalog::refresh()
{
    sendCall(QStringLiteral("api.sourceCatalog"), {}, kCatalogTimeoutMs,
             [this](const Reply &reply) {
                 if (reply.ok)
                     applyCatalog(reply.value);
                 else
                     emitPrompt(reply.code, reply.message, {});
             });
}

void SourceCatalog::queueRefresh()
{
    // 一律重拉：守护侧 setSetting 不改 revision（摘要只含 sources.json 装载态），
    // 只按摘要防重会漏掉设置回写；0ms 单发定时器把连发的同帧广播并成一次拉取。
    if (m_refreshQueued)
        return;
    m_refreshQueued = true;
    QTimer::singleShot(0, this, [this] {
        m_refreshQueued = false;
        refresh();
    });
}

void SourceCatalog::request(const QString &id, const QString &method, const QVariantMap &args,
                            int timeoutMs, const QJSValue &callback)
{
    request(id, method, args, timeoutMs, [this, callback](const Reply &reply) {
        callJs(callback, {{QStringLiteral("ok"), reply.ok},
                          {QStringLiteral("value"), reply.value},
                          {QStringLiteral("error"),
                           QVariantMap{{QStringLiteral("code"), reply.code},
                                       {QStringLiteral("message"), reply.message}}}});
    });
}

void SourceCatalog::request(const QString &id, const QString &method, const QVariantMap &args,
                            int timeoutMs, const ReplyHandler &handler)
{
    const QVariantMap params{{QStringLiteral("id"), id},
                             {QStringLiteral("method"), method},
                             {QStringLiteral("args"), args}};
    const int timeout = timeoutMs > 0 ? timeoutMs : kDefaultRequestMs;
    const bool query = method == QLatin1String("isLiked");
    if (!query && method != QLatin1String("like")) {
        sendCall(QStringLiteral("api.sourceRequest"), params, timeout, handler);
        return;
    }

    // 悬停、打开菜单和主动点击共用此入口。没有登录功能的音源仍可自行维护喜欢。
    const auto info = sourceInfo(id);
    const auto exports = info.value("exports").toStringList();
    QString error;
    if (!info.value("enabled").toBool() || info.value("exportsPending").toBool())
        error = QStringLiteral("unavailable");
    else if (!exports.contains(method))
        error = QStringLiteral("unsupported");
    else if (exports.contains("signIn") && !isSignedIn(id))
        error = QStringLiteral("signIn");

    if (!error.isEmpty()) {
        if (query && error == QLatin1String("signIn")) {
            QVariantMap off;
            const auto ids = args.value("ids").toList();
            for (const auto &track : ids)
                off.insert(track.toString(), false);
            if (handler)
                handler({true, off, {}, {}});
            return;
        }
        const auto reason = errorText(error, id);
        if (handler)
            handler({false, {}, error, reason});
        if (!query && error == QLatin1String("signIn"))
            emit loginRequested(id, reason);
        return;
    }

    const auto generation = m_likeGeneration.value(id);
    sendCall(QStringLiteral("api.sourceRequest"), params, timeout,
             [this, id, generation, handler](const Reply &reply) {
                 if (handler && generation == m_likeGeneration.value(id))
                     handler(reply);
             });
}

void SourceCatalog::like(const QString &sourceId, const QString &trackId, bool favorite,
                         const QJSValue &callback)
{
    like(sourceId, trackId, favorite, [this, callback](const Reply &reply) {
        callJs(callback, {{QStringLiteral("ok"), reply.ok},
                          {QStringLiteral("value"), reply.value},
                          {QStringLiteral("error"),
                           QVariantMap{{QStringLiteral("code"), reply.code},
                                       {QStringLiteral("message"), reply.message}}}});
    });
}

void SourceCatalog::like(const QString &sourceId, const QString &trackId, bool favorite,
                         const ReplyHandler &handler)
{
    // 插件契约：like({id, on})。unsupported（源没导出 like）与 signIn（未登录）
    // 都原样回给 QML，由调用方决定提示/登录引导。
    request(sourceId, QStringLiteral("like"),
            {{QStringLiteral("id"), trackId}, {QStringLiteral("on"), favorite}},
            kLikeTimeoutMs, [this, sourceId, trackId, favorite, handler](const Reply &r) {
                if (handler)
                    handler(r);
                if (r.ok)
                    emit trackLikedChanged(sourceId, trackId, favorite);
            });
}

void SourceCatalog::isLiked(const QString &sourceId, const QString &trackId,
                            const QJSValue &callback)
{
    isLiked(sourceId, trackId, [this, callback](const Reply &reply) {
        callJs(callback, {{QStringLiteral("ok"), reply.ok},
                          {QStringLiteral("value"), reply.value},
                          {QStringLiteral("error"),
                           QVariantMap{{QStringLiteral("code"), reply.code},
                                       {QStringLiteral("message"), reply.message}}}});
    });
}

void SourceCatalog::isLiked(const QString &sourceId, const QString &trackId,
                            const ReplyHandler &handler)
{
    // 插件契约：isLiked({ids}) → {id:bool}；封装单条查询（懒查询一次一行）。
    request(sourceId, QStringLiteral("isLiked"),
            {{QStringLiteral("ids"), QVariantList{trackId}}}, kLikeTimeoutMs, handler);
}

void SourceCatalog::signIn(const QString &id)
{
    // 长调用；完成前的推送提示走 api.sourceSignInPrompt 事件 → signInPrompt 信号。
    if (id.isEmpty() || m_signingIn)
        return;
    setSigningIn(id);
    if (m_signingInId != id)
        return;
    sendCall(QStringLiteral("api.sourceSignIn"), {{QStringLiteral("id"), id}}, kSignInTimeoutMs,
             [this, id](const Reply &reply) {
                 if (id != m_signingInId || m_signInCall.isEmpty())
                     return; // 已被 abortSignIn 或新的登录取代
                 m_signInCall.clear();
                 clearLoginPrompt();
                 clearSigningIn();
                 if (reply.ok)
                     refresh();
                 else if (reply.code != QLatin1String("cancel"))
                     emitPrompt(reply.code, reply.message, id);
             });
}

void SourceCatalog::signOut(const QString &id)
{
    sendCall(QStringLiteral("api.sourceSignOut"), {{QStringLiteral("id"), id}}, kSimpleTimeoutMs,
             [this, id](const Reply &reply) {
                 if (reply.ok)
                     refresh();
                 else
                     emitPrompt(reply.code, reply.message, id);
             });
}

void SourceCatalog::setSetting(const QString &id, const QString &key, const QVariant &value)
{
    sendCall(QStringLiteral("api.sourceSetSetting"),
             {{QStringLiteral("id"), id}, {QStringLiteral("key"), key}, {QStringLiteral("value"), value}},
             kSimpleTimeoutMs, [this, id](const Reply &reply) {
                 if (!reply.ok)
                     emitPrompt(reply.code, reply.message, id);
                 refresh();
             });
}

void SourceCatalog::setEnabled(const QString &id, bool enabled)
{
    sendCall(QStringLiteral("api.sourceSetEnabled"),
             {{QStringLiteral("id"), id}, {QStringLiteral("enabled"), enabled}}, kSimpleTimeoutMs,
             [this, id](const Reply &reply) {
                 if (!reply.ok)
                     emitPrompt(reply.code, reply.message, id);
                 refresh();
             });
}

void SourceCatalog::setGranted(const QString &id, bool granted)
{
    sendCall(QStringLiteral("api.sourceSetGranted"),
             {{QStringLiteral("id"), id}, {QStringLiteral("granted"), granted}}, kSimpleTimeoutMs,
             [this, id](const Reply &reply) {
                 if (!reply.ok)
                     emitPrompt(reply.code, reply.message, id);
                 refresh();
             });
}

void SourceCatalog::community(const QString &query, int page, const QJSValue &callback)
{
    community(query, page, [this, callback](const Reply &reply) {
        callJs(callback, {{QStringLiteral("ok"), reply.ok},
                          {QStringLiteral("listings"),
                           reply.value.toMap().value(QStringLiteral("listings")).toList()},
                          {QStringLiteral("more"),
                           reply.value.toMap().value(QStringLiteral("more")).toBool()},
                          {QStringLiteral("error"),
                           QVariantMap{{QStringLiteral("code"), reply.code},
                                       {QStringLiteral("message"), reply.message}}}});
    });
}

void SourceCatalog::community(const QString &query, int page, const ReplyHandler &handler)
{
    sendCall(QStringLiteral("api.sourceCommunity"),
             {{QStringLiteral("query"), query}, {QStringLiteral("page"), page}},
             kCommunityTimeoutMs, handler);
}

void SourceCatalog::install(const QString &input)
{
    m_installInput = input;
    setInstallState(QStringLiteral("fetching"));
    // 终值 {ok, id, handle, permissions:{network:[],process:[]}} 或 {ok:false,error}；
    // 期间进度走 api.sourceInstallProgress 事件。带 handle 的终值不落地安装：
    // 停在 awaitingConfirm 等 QML 确认后 confirmInstall({handle})。
    sendCall(QStringLiteral("api.sourceInstall"), {{QStringLiteral("input"), input}},
             kInstallTimeoutMs, [this, input](const Reply &reply) {
                 if (input != m_installInput || m_installCall.isEmpty())
                     return; // 已被新安装或 discardInstall 取代
                 const QVariantMap value = reply.value.toMap();
                 const QString sourceId = value.value(QStringLiteral("id")).toString();
                 if (reply.ok && enterInstallConfirm(value)) {
                     emit installFinished(true, sourceId, m_pendingPermissions, QString());
                     return;
                 }
                 resetPendingInstall();
                 emit installFinished(false, sourceId, {}, reply.ok ? tr("安装确认信息缺失") : reply.message);
             });
}

bool SourceCatalog::enterInstallConfirm(const QVariantMap &value)
{
    const int handle = value.value(QStringLiteral("handle")).toInt();
    const auto permissions = value.value(QStringLiteral("permissions"));
    if (handle <= 0 || permissions.typeId() != QMetaType::QVariantMap)
        return false;
    m_installHandle = handle;
    m_pendingPermissions = permissions;
    setInstallState(QStringLiteral("awaitingConfirm"));
    return true;
}

void SourceCatalog::resetPendingInstall()
{
    m_installCall.clear(); // 迟到的安装终值按句柄判旧作废
    m_installInput.clear();
    m_installHandle = 0;
    m_pendingPermissions = {};
    setInstallState(QStringLiteral("idle"));
}

void SourceCatalog::confirmInstall()
{
    if (!m_installPending || m_installHandle <= 0)
        return; // 只在 awaitingConfirm 有意义，防 QML 误触重发确认
    // 守护侧读 int handle（SourceInstaller::confirm），安装终值的句柄原样带回。
    setInstallState(QStringLiteral("installing"));
    sendCall(QStringLiteral("api.sourceConfirmInstall"),
             {{QStringLiteral("handle"), m_installHandle}}, kInstallTimeoutMs,
             [this](const Reply &reply) {
                 // 已被 discardInstall/新安装取代（状态离开 installing）时作废迟到回包
                 if (m_installState != QLatin1String("installing"))
                     return;
                 const QVariantMap value = reply.value.toMap();
                 resetPendingInstall();
                 emit installFinished(reply.ok, value.value(QStringLiteral("id")).toString(),
                                      value.value(QStringLiteral("permissions")),
                                      reply.ok ? QString() : reply.message);
                 if (reply.ok)
                     refresh();
                 else
                     emitPrompt(reply.code, reply.message, {});
             });
}

void SourceCatalog::discardInstall()
{
    if (m_installState == QLatin1String("idle"))
        return;
    // 守护侧有真实现（api.sourceDiscardInstall {handle} → SourceInstaller::discard）：
    // 放弃时把句柄回传，让守护侧立即清掉待确认的临时目录；无句柄则仅客户端放弃。
    if (m_installHandle > 0) {
        sendCall(QStringLiteral("api.sourceDiscardInstall"),
                 {{QStringLiteral("handle"), m_installHandle}}, kSimpleTimeoutMs, {});
    }
    resetPendingInstall();
}

void SourceCatalog::checkUpdates(const QJSValue &callback)
{
    checkUpdates([this, callback](const Reply &reply) {
        callJs(callback, {{QStringLiteral("ok"), reply.ok},
                          {QStringLiteral("updates"), updateRows(reply.value)},
                          {QStringLiteral("error"),
                           QVariantMap{{QStringLiteral("code"), reply.code},
                                       {QStringLiteral("message"), reply.message}}}});
    });
}

void SourceCatalog::checkUpdates(const ReplyHandler &handler)
{
    sendCall(QStringLiteral("api.sourceCheckUpdates"), {}, kCheckUpdatesTimeoutMs, handler);
}

QVariantList SourceCatalog::updateRows(const QVariant &value) const
{
    // 守护侧返回 {ok, updates:[...]}（不是裸数组）；行 = {id,name,version,repo}
    // + {new} 或 {error,message}。展示时将 new 改名为 newVersion，错误行优先显示 message。
    QVariantList rows = value.toMap().value(QStringLiteral("updates")).toList();
    for (int i = 0; i < rows.size(); ++i) {
        QVariantMap row = rows.at(i).toMap();
        if (row.contains(QStringLiteral("new")))
            row.insert(QStringLiteral("newVersion"), row.value(QStringLiteral("new")));
        const QString message = row.value(QStringLiteral("message")).toString();
        if (!message.isEmpty())
            row.insert(QStringLiteral("error"), message);
        rows[i] = row;
    }
    return rows;
}

void SourceCatalog::update(const QString &id)
{
    sendCall(QStringLiteral("api.sourceUpdate"), {{QStringLiteral("id"), id}}, kInstallTimeoutMs,
             [this, id](const Reply &reply) {
                 if (!reply.ok) {
                     emitPrompt(reply.code, reply.message, id);
                     refresh();
                     return;
                 }
                 const QVariantMap value = reply.value.toMap();
                 // 需确认的更新：终值 {ok, id, permissions, handle, needsConfirm:true}
                 // → 复用安装确认弹窗（确认走 confirmInstall({handle})）。
                 if (enterInstallConfirm(value)) {
                     emit installFinished(true, id, m_pendingPermissions, QString());
                     return;
                 }
                 refresh(); // 直接装好：目录刷新收尾（页面按 changed 清"更新中"）
             });
}

void SourceCatalog::uninstall(const QString &id)
{
    sendCall(QStringLiteral("api.sourceUninstall"), {{QStringLiteral("id"), id}}, kSimpleTimeoutMs,
             [this, id](const Reply &reply) {
                 if (!reply.ok)
                     emitPrompt(reply.code, reply.message, id);
                 refresh();
             });
}

void SourceCatalog::openDataDir(const QString &id)
{
    sendCall(QStringLiteral("api.sourceOpenDataDir"), {{QStringLiteral("id"), id}},
             kSimpleTimeoutMs, [this, id](const Reply &reply) {
                 if (!reply.ok)
                     emitPrompt(reply.code, reply.message, id);
             });
}

void SourceCatalog::setCommunity(const QString &apiBase, const QString &downloadBase,
                                 const QString &token)
{
    sendCall(QStringLiteral("api.sourceSetCommunity"),
             {{QStringLiteral("apiBase"), apiBase},
              {QStringLiteral("downloadBase"), downloadBase},
              {QStringLiteral("token"), token}},
             kSimpleTimeoutMs, [this](const Reply &reply) {
                 if (!reply.ok)
                     emitPrompt(reply.code, reply.message, {});
             });
}

void SourceCatalog::sendCall(const QString &method, const QVariantMap &params, int timeoutMs,
                             const ReplyHandler &handler)
{
    // callId 是业务层关联键（客户端生成，守护进程原样忽略）：假传输单测与
    // 超时作废按它寻址；真传输的回包按 IpcClient 传输 id 关联（onCallFinished）。
    const QString callId = QUuid::createUuid().toString(QUuid::Id128);
    QVariantMap frame = params;
    frame.insert(QStringLiteral("call"), callId);
    // 联想只随输入触发。限制插件端等待时间，避免在打字时弹出登录流程。
    const bool suggest = method == QLatin1String("api.sourceRequest")
                         && frame.value(QStringLiteral("method")).toString() == QLatin1String("suggest");
    if (suggest)
        frame.insert(QStringLiteral("timeoutMs"), timeoutMs);
    const bool passive = suggest || frame.value(QStringLiteral("method")).toString() == QLatin1String("isLiked");
    const auto loginSourceId = passive ? QString() : frame.value(QStringLiteral("id")).toString();
    m_pending.insert(callId, Pending{method, loginSourceId, handler});
    if (method == QLatin1String("api.sourceInstall"))
        m_installCall = callId;
    else if (method == QLatin1String("api.sourceSignIn"))
        m_signInCall = callId;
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
}

void SourceCatalog::sendRpc(const QString &method, const QVariantMap &params)
{
    // api.source* 使用 beginCall 请求帧，便于通过传输 id 关联应答。notify 的应答 id 为 0。
    const QString callId = params.value(QStringLiteral("call")).toString();
    const qint64 requestId = IpcClient::instance()->beginCall(method,
                                                              QCborMap::fromVariantMap(params));
    if (requestId > 0) {
        if (!callId.isEmpty())
            m_transportIds.insert(requestId, callId);
        qInfo().noquote() << QStringLiteral("[source-catalog] sendRpc %1 requestId=%2 call=%3")
                                 .arg(method, QString::number(requestId), callId);
        return;
    }
    // 发送失败（未连接/编码失败）：不等超时，按 engine 错误立即收口。
    qWarning().noquote() << QStringLiteral("[source-catalog] sendRpc %1 失败（发送层）call=%2")
                                .arg(method, callId);
    if (!callId.isEmpty()) {
        finishRpc(callId, false, QVariant{}, QStringLiteral("engine"),
                  IpcClient::instance()->isConnected() ? QStringLiteral("IPC 请求发送失败")
                                                       : QStringLiteral("IPC 未连接"));
    }
}

void SourceCatalog::onCallFinished(qint64 requestId, bool ok, const QCborMap &payload,
                                   const QString &error)
{
    const QString callId = m_transportIds.take(requestId);
    if (callId.isEmpty())
        return; // 超时作废/未知传输 id 的迟到应答
    const Pending arriving = m_pending.value(callId);
    qInfo().noquote() << QStringLiteral("[source-catalog] reply %1 call=%2 ok=%3 err=%4")
                             .arg(arriving.method, callId, ok ? QStringLiteral("true")
                                                              : QStringLiteral("false"),
                                  error);

    // 守护侧应答两种形状：
    // - 异步方法（sourceRequest/signIn/install/community/checkUpdates/update/
    //   uninstall/confirmInstall）：sendResponse(id, result.ok, result)，
    //   payload = {ok, value?/error?{code,message}, source, method}；
    // - 同步方法（catalog/setEnabled/setSetting 等）：respondOk 的 payload 即
    //   结果本体（catalog = {sources, revision}），失败走 respondError（err 字符串）。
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
        const QVariantMap errorMap = errField.toMap();
        if (!errorMap.isEmpty()) {
            code = errorMap.value(QStringLiteral("code")).toString();
            message = errorMap.value(QStringLiteral("message")).toString();
        } else {
            code = errField.toString();
        }
        replyOk = false;
    } else if (!ok && !error.isEmpty()) {
        message = error; // respondError：信封 err 字符串
    }
    finishRpc(callId, replyOk, value, code, message);
}

void SourceCatalog::finishRpc(const QString &callId, bool ok, const QVariant &value,
                              const QString &code, const QString &message)
{
    const Pending pending = m_pending.take(callId);
    if (!pending.handler)
        return;
    Reply reply;
    reply.ok = ok;
    reply.value = value;
    reply.code = code;
    reply.message = message;
    pending.handler(reply);
    // 契约错误映射：主动请求回包 code=signIn → UI 打开登录流程；
    // reason 按源名插值，可直接用作登录提示标题。
    if (!ok && reply.code == QLatin1String("signIn") && !pending.loginSourceId.isEmpty())
        emit loginRequested(pending.loginSourceId,
                            MygoConvert::errorText(QStringLiteral("signIn"), sourceName(pending.loginSourceId)));
}

void SourceCatalog::onIpcEvent(const QString &event, const QCborMap &payload)
{
    const QVariantMap data = payload.toVariantMap();

    // RPC 终值只经 onCallFinished 按传输 id 路由。事件流仅处理推送。
    if (event == QLatin1String("api.sourceChanged")) {
        queueRefresh();
    } else if (event == QLatin1String("api.sourceSignInPrompt")) {
        const QString id = data.value(QStringLiteral("id")).toString();
        const QVariantMap prompt = data.value(QStringLiteral("prompt")).toMap();
        const QString call = prompt.value(QStringLiteral("call")).toString();
        if (call.isEmpty() || call != m_signInCall || id != m_signingInId)
            return; // 旧调用已取消、重试或由其他客户端发起
        m_promptId = id;
        m_promptQr = prompt.value(QStringLiteral("qr")).toString();
        m_promptText = prompt.value(QStringLiteral("text")).toString();
        emit loginPromptChanged(); // 属性先行落地，QML 信号收到即可渲染
        emit signInPrompt(id, m_promptQr, m_promptText);
    } else if (event == QLatin1String("api.sourceStateChanged")) {
        const QString id = data.value(QStringLiteral("id")).toString();
        const int row = m_index.value(id, -1);
        if (row >= 0) {
            QVariantMap info = m_sources.at(row).toMap();
            info.insert(QStringLiteral("loggedIn"), data.value(QStringLiteral("loggedIn")).toBool());
            info.insert(QStringLiteral("nickname"), data.value(QStringLiteral("nickname")));
            info.insert(QStringLiteral("avatar"), data.value(QStringLiteral("avatar")));
            m_sources[row] = info;
        }
        ++m_likeGeneration[id];
        emit signInStateChanged(id, data.value(QStringLiteral("loggedIn")).toBool(),
                                data.value(QStringLiteral("nickname")).toString(),
                                data.value(QStringLiteral("avatar")).toString());
        emit changed();
    } else if (event == QLatin1String("api.sourceWebSignInAsk")) {
        // 保留完整的网页登录请求，供内嵌浏览器回填 cookie 或通过 dismissWebSignIn 取消。
        const QString id = data.value(QStringLiteral("id")).toString();
        const QString request = data.value(QStringLiteral("requestId")).toString();
        if (request.isEmpty() || (id == m_webAskId && request == m_webAskRequest))
            return;
        m_webAskId = id;
        m_webAskRequest = request;
        m_webAskUrl = data.value(QStringLiteral("url")).toString();
        m_webAsk = data;   // 完整载荷留内嵌登录窗（userAgent/until/cookiesOf）
        emit webSignInAskChanged(); // 属性先行落地，QML 信号收到即可弹提示
        emit webSignInAsked(id, m_webAskUrl);
    } else if (event == QLatin1String("api.sourceInstallProgress")
               || event == QLatin1String("api.sourceProgress")) {
        QString handle = data.value(QStringLiteral("handle")).toString();
        if (handle.isEmpty())
            handle = data.value(QStringLiteral("id")).toString();
        if (handle.isEmpty())
            handle = m_installCall;
        emit progress(handle, data.value(QStringLiteral("stage")).toString(),
                      int(data.value(QStringLiteral("done")).toLongLong()),
                      int(data.value(QStringLiteral("total")).toLongLong()));
    }
}

void SourceCatalog::applyCatalog(const QVariant &value)
{
    const QVariantMap catalog = value.toMap();
    const auto rows = catalog.value(QStringLiteral("sources"));
    if (rows.typeId() != QMetaType::QVariantList)
        return;
    const QVariantList sources = rows.toList();
    m_revision = catalog.value(QStringLiteral("revision"));
    m_sources = sources;
    rebuildIndex();

    // 当前源被卸载/停用后回退到第一个启用源。
    if (!m_currentId.isEmpty() && !m_index.contains(m_currentId)) {
        m_currentId = m_ids.isEmpty() ? QString() : m_ids.first().toString();
        emit currentSourceIdChanged();
    }
    emit changed();
}

void SourceCatalog::rebuildIndex()
{
    m_index.clear();
    m_names.clear();
    m_ids.clear();
    for (int row = 0; row < m_sources.size(); ++row) {
        const QVariantMap info = m_sources.at(row).toMap();
        const QString id = info.value(QStringLiteral("id")).toString();
        if (!id.isEmpty())
            m_index.insert(id, row);
        if (info.value(QStringLiteral("enabled")).toBool()) {
            m_names.append(info.value(QStringLiteral("name")).toString());
            m_ids.append(id);
        }
    }
}

void SourceCatalog::emitPrompt(const QString &code, const QString &message, const QString &id)
{
    QString text = message;
    if (text.isEmpty())
        text = MygoConvert::errorText(code, sourceName(id));
    if (!text.isEmpty())
        emit prompt(text, 2);
}
