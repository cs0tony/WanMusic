// SPDX-License-Identifier: Apache-2.0
//
// 音源目录：与守护进程的音源 RPC（api.source* 契约）对话，向 QML 暴露
// SourceInfo 列表、启用的源名/ID、当前源与登录/安装进度信号。
// 传输走标准请求帧（IpcClient::beginCall + 守护进程
// 标准 sendResponse 应答，业务层 callId 仅作客户端关联键）；sendRpc 是
// 可覆写缝隙，单测用假传输直接 finishRpc。

#ifndef SOURCECATALOG_H
#define SOURCECATALOG_H

#include <QHash>
#include <QJSValue>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

#include <functional>

class QCborMap;
class QQmlEngine;
class QJSEngine;

class SourceCatalog : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(SourceCatalog)
    QML_SINGLETON

    // 目录全量条目（含未启用）；sourceNames/sourceIds 只含 enabled。
    Q_PROPERTY(QVariantList sources READ sources NOTIFY changed FINAL)
    Q_PROPERTY(QStringList sourceNames READ sourceNames NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList sourceIds READ sourceIds NOTIFY changed FINAL)
    Q_PROPERTY(QString currentSourceId READ currentSourceId WRITE setCurrentSourceId
                   NOTIFY currentSourceIdChanged FINAL)
    Q_PROPERTY(QVariant revision READ revision NOTIFY changed FINAL)
    // 最近一次推送的登录提示，含二维码内容和提示文本。
    Q_PROPERTY(QString loginPromptId READ loginPromptId NOTIFY loginPromptChanged FINAL)
    Q_PROPERTY(QString loginPromptQr READ loginPromptQr NOTIFY loginPromptChanged FINAL)
    Q_PROPERTY(QString loginPromptText READ loginPromptText NOTIFY loginPromptChanged FINAL)
    // 登录调用的等待状态（最长 5 分钟），用于显示进度与取消按钮。
    Q_PROPERTY(bool signingIn READ signingIn NOTIFY signingInChanged FINAL)
    Q_PROPERTY(QString signingInId READ signingInId NOTIFY signingInChanged FINAL)
    // 安装状态机：idle → fetching →（带权限）awaitingConfirm → installing → idle。
    Q_PROPERTY(QString installState READ installState NOTIFY installStateChanged FINAL)
    // awaitingConfirm 的镜像：pendingPermissions 有效 → QML 弹确认后 confirmInstall()。
    // 守护侧实际形状是 {network:[主机],process:[程序]} 对象。
    Q_PROPERTY(bool installPending READ installPending NOTIFY installPendingChanged FINAL)
    Q_PROPERTY(QVariant pendingPermissions READ pendingPermissions
                   NOTIFY installPendingChanged FINAL)
    // api.sourceWebSignInAsk 提供登录提示与取消操作所需的 id 和 URL。
    Q_PROPERTY(QString webSignInAskId READ webSignInAskId NOTIFY webSignInAskChanged FINAL)
    Q_PROPERTY(QString webSignInAskUrl READ webSignInAskUrl NOTIFY webSignInAskChanged FINAL)
    // 完整 ask 载荷 {id, requestId, url, cookies, userAgent, until}：
    // 内嵌浏览器登录窗（Widgets 壳）据此构造 WebLoginView 请求。
    Q_PROPERTY(QVariantMap webSignInAsk READ webSignInAsk NOTIFY webSignInAskChanged FINAL)

public:
    struct Reply
    {
        bool ok = false;
        QVariant value;
        QString code;
        QString message;
    };
    using ReplyHandler = std::function<void(const Reply &)>;

    // 不可默认构造：QML_SINGLETON 下"默认构造优先于 create() 工厂"（Qt 文档），
    // 留默认参数会让引擎自建实例——m_engine 永不捕获、QJSValue 回调全灭，且与
    // instance() 分裂成双实例（目录拉取翻倍）。去掉默认参数逼引擎走 create()。
    explicit SourceCatalog(QObject *parent);
    static SourceCatalog *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
    static SourceCatalog *instance();

    QVariantList sources() const { return m_sources; }
    bool ready() const { return m_ready; }
    QStringList sourceNames() const { return m_names; }
    QVariantList sourceIds() const { return m_ids; }
    QString currentSourceId() const { return m_currentId; }
    // 切换侧栏中的活动音源。
    Q_INVOKABLE void setCurrentSourceId(const QString &id);
    QVariant revision() const { return m_revision; }
    QString loginPromptId() const { return m_promptId; }
    QString loginPromptQr() const { return m_promptQr; }
    QString loginPromptText() const { return m_promptText; }
    Q_INVOKABLE void clearLoginPrompt();
    bool signingIn() const { return m_signingIn; }
    QString signingInId() const { return m_signingInId; }
    // 只取消本次登录，立刻清理提示与忙态，不等守护进程回包。
    Q_INVOKABLE void abortSignIn(const QString &id);
    QString installState() const { return m_installState; }
    bool installPending() const { return m_installPending; }
    QVariant pendingPermissions() const { return m_pendingPermissions; }
    QString webSignInAskId() const { return m_webAskId; }
    QString webSignInAskUrl() const { return m_webAskUrl; }
    QVariantMap webSignInAsk() const { return m_webAsk; }
    // 取消网页登录时回传 api.sourceWebSignIn 错误应答，让宿主立即结束等待。
    Q_INVOKABLE void dismissWebSignIn();
    // 内嵌浏览器取得 cookie 后回填。
    // 以当前 webSignInAsk 的 {id, requestId} 回传 api.sourceWebSignIn
    // {cookie}，插件侧 webSignInResult 即刻送达；随即清掉询问态。
    void resolveWebSignInCookie(const QString &cookie);

    Q_INVOKABLE QVariantMap sourceInfo(const QString &id) const;
    Q_INVOKABLE QString sourceName(const QString &id) const;
    Q_INVOKABLE bool isEnabled(const QString &id) const;
    Q_INVOKABLE bool isSignedIn(const QString &id) const;
    // 应用动作名（searchSongs 等）在该源上是否可用（经 MygoConvert 推导）。
    Q_INVOKABLE bool supports(const QString &id, const QString &action) const;
    Q_INVOKABLE QString errorText(const QString &code, const QString &id) const;
    // 契约里的 navigation 条目（[{title,page,builtin,icon}]）直达。
    Q_INVOKABLE QVariantList navigationOf(const QString &id) const;

    Q_INVOKABLE void refresh();
    // 通用源方法调用（api.sourceRequest）；QML 用 QJSValue 回调，C++ 用 ReplyHandler。
    Q_INVOKABLE void request(const QString &id, const QString &method, const QVariantMap &args,
                             int timeoutMs, const QJSValue &callback);
    void request(const QString &id, const QString &method, const QVariantMap &args, int timeoutMs,
                 const ReplyHandler &handler);
    // 平台"喜欢"：把曲目加进/移出音源平台的"我喜欢"（插件 like 能力，
    // api.sourceRequest {method:"like", args:{id, on}}）。乐观置位由 QML 做，
    // 未登录先本地拒绝并请求登录，插件回包 signIn 走同一引导。
    Q_INVOKABLE void like(const QString &sourceId, const QString &trackId, bool favorite,
                          const QJSValue &callback);
    void like(const QString &sourceId, const QString &trackId, bool favorite,
              const ReplyHandler &handler);
    // 懒查询状态（插件 isLiked 能力，契约 {ids:[...]} → {id:bool} 映射；这里
    // 封装单条，QML 取 value[trackId] 即状态）。游客静默返回未喜欢。
    Q_INVOKABLE void isLiked(const QString &sourceId, const QString &trackId,
                             const QJSValue &callback);
    void isLiked(const QString &sourceId, const QString &trackId, const ReplyHandler &handler);
    Q_INVOKABLE void signIn(const QString &id);
    Q_INVOKABLE void signOut(const QString &id);
    Q_INVOKABLE void setSetting(const QString &id, const QString &key, const QVariant &value);
    Q_INVOKABLE void setEnabled(const QString &id, bool enabled);
    Q_INVOKABLE void setGranted(const QString &id, bool granted);
    Q_INVOKABLE void community(const QString &query, int page, const QJSValue &callback);
    void community(const QString &query, int page, const ReplyHandler &handler);
    Q_INVOKABLE void install(const QString &input);
    Q_INVOKABLE void confirmInstall();
    // 放弃安装时通过 api.sourceDiscardInstall 回传句柄，让守护进程清理临时目录。
    Q_INVOKABLE void discardInstall();
    Q_INVOKABLE void checkUpdates(const QJSValue &callback);
    void checkUpdates(const ReplyHandler &handler);
    // checkUpdates 解包（公开供单测）：{ok,updates:[...]} → 行数组，new→newVersion。
    Q_INVOKABLE QVariantList updateRows(const QVariant &value) const;
    Q_INVOKABLE void update(const QString &id);
    Q_INVOKABLE void uninstall(const QString &id);
    Q_INVOKABLE void openDataDir(const QString &id);
    Q_INVOKABLE void setCommunity(const QString &apiBase, const QString &downloadBase,
                                  const QString &token);

signals:
    void changed();
    // 告警通道（安装/社区/设置失败的文案），QML 侧接 QWarn。
    void prompt(const QString &text, int type);
    void signInStateChanged(const QString &id, bool loggedIn, const QString &nickname,
                            const QString &avatar);
    // 推送式登录提示；qr 非空时用 qrcode.js 渲染。
    void signInPrompt(const QString &id, const QString &qr, const QString &text);
    void trackLikedChanged(const QString &sourceId, const QString &trackId, bool liked);
    // 安装/更新下载进度；handle 为安装调用句柄或源 id。
    void progress(const QString &handle, const QString &stage, int done, int total);
    // permissions 原样透传（守护侧为 {network:[],process:[]} 对象，QML 两种形状都渲染）。
    void installFinished(bool ok, const QString &sourceId, const QVariant &permissions,
                         const QString &error);
    // 需要登录（主动操作回包 code=signIn，输入联想除外）；reason 已按源名插值。
    void loginRequested(const QString &id, const QString &reason);
    // 网页登录询问到达（属性先行落地，QML 信号里读属性即可弹提示）。
    void webSignInAsked(const QString &id, const QString &url);
    void currentSourceIdChanged();
    void loginPromptChanged();
    void signingInChanged();
    void installStateChanged();
    void installPendingChanged();
    void webSignInAskChanged();

protected:
    // 传输缝隙：默认经 IpcClient::beginCall 发标准请求帧，由守护进程 sendResponse 应答，测试覆写为假传输。
    virtual void sendRpc(const QString &method, const QVariantMap &params);
    // 传输回包入口（默认由 onCallFinished 调；测试传输直接调用）。
    void finishRpc(const QString &callId, bool ok, const QVariant &value, const QString &code,
                   const QString &message);
    // beginCall 回包（callFinished 信号）：按传输 id 找回 callId 后走 finishRpc。
    void onCallFinished(qint64 requestId, bool ok, const QCborMap &payload, const QString &error);
    // 事件分发（测试注入守护进程事件用）。
    void onIpcEvent(const QString &event, const QCborMap &payload);

private:
    struct Pending
    {
        QString method;
        QString loginSourceId; // 允许提示登录的源，后台联想和无源请求留空
        ReplyHandler handler;
    };

    static SourceCatalog *s_instance;

    void sendCall(const QString &method, const QVariantMap &params, int timeoutMs,
                  const ReplyHandler &handler);
    // QML 回调用：Qt 6.12 的 QJSValue 没有 fromVariant，得经引擎转脚本值。
    void callJs(const QJSValue &callback, const QVariantMap &result) const;
    void applyCatalog(const QVariant &value);
    void rebuildIndex();
    void emitPrompt(const QString &code, const QString &message, const QString &id);
    void setSigningIn(const QString &id);
    void clearSigningIn();
    // 状态机唯一入口；installPending 是 awaitingConfirm 的镜像，一并播报。
    void setInstallState(const QString &state);
    void clearWebSignInAsk();
    // 安装和需要确认的插件更新都必须带守护进程签发的句柄及权限对象。
    bool enterInstallConfirm(const QVariantMap &value);
    void resetPendingInstall(); // 清句柄/输入/权限，回 idle
    // api.sourceChanged 一律重拉（守护侧 setSetting 不变 revision，按摘要防重会
    // 漏掉设置回写），0ms 定时器合并守护进程的连发广播。
    void queueRefresh();

    QJSEngine *m_engine = nullptr; // create() 时捕获，供 QJSValue 回调转值

    QVariantList m_sources;
    bool m_ready = false;          // 已收到完整目录，空目录与尚未收到目录分开处理
    QHash<QString, int> m_index;   // id → m_sources 行号
    QStringList m_names;           // 仅 enabled
    QVariantList m_ids;            // 仅 enabled
    QString m_currentId;
    QVariant m_revision;           // sources.json 内容摘要，api.sourceChanged 里带回
    QString m_promptId;            // 最近登录提示（推送式 qr/text）
    QString m_promptQr;
    QString m_promptText;
    bool m_signingIn = false;      // api.sourceSignIn 长调用进行中
    QString m_signingInId;
    QString m_signInCall;          // 登录调用句柄，abortSignIn 据此丢回包
    QString m_installState = QStringLiteral("idle");
    bool m_installPending = false; // 装到一半等权限确认
    QVariant m_pendingPermissions; // 守护侧终值的 permissions 原样（{network,process} 对象）
    QString m_installCall;         // 待确认安装的调用句柄
    QString m_installInput;
    int m_installHandle = 0;       // install/update 终值带的 handle，确认/放弃按它寻址
    bool m_refreshQueued = false;  // sourceChanged 重拉去重（0ms 定时器窗口）
    QVariantMap m_webAsk;   // 完整 ask 载荷（内嵌登录窗消费）
    QString m_webAskId;            // 最近一次网页登录询问（取消据此回传）
    QString m_webAskRequest;       // 宿主侧等待句柄 requestId
    QString m_webAskUrl;
    QHash<QString, quint64> m_likeGeneration; // 切换账号后丢弃旧账号的喜欢回包
    QHash<QString, Pending> m_pending;
    QHash<qint64, QString> m_transportIds; // IpcClient 传输 id → 业务 callId
};

#endif // SOURCECATALOG_H
