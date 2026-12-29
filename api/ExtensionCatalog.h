// SPDX-License-Identifier: Apache-2.0
//
// 歌词界面目录。QML 插件由 UI 加载，安装、选用和市场请求经 IPC 送往守护进程。
// 传输与 SourceCatalog 同款请求帧机制（IpcClient::beginCall + 守护进程
// sendResponse 应答）；sendRpc 是可覆写缝隙，单测用假传输直接 finishRpc。

#ifndef EXTENSIONCATALOG_H
#define EXTENSIONCATALOG_H

#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

#include <functional>

class QCborMap;
class QQmlEngine;
class QJSEngine;

class ExtensionCatalog : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(ExtensionCatalog)
    QML_SINGLETON

    // 歌词插件（首项固定 {id:"builtin.default", builtin:true, installed:false}；
    // enabled 字段 = 是否为当前选中）。
    Q_PROPERTY(QVariantList lyrics READ lyrics NOTIFY changed FINAL)
    // 当前歌词插件 id（"builtin.default" 或已装歌词扩展 id）。
    Q_PROPERTY(QString lyricsId READ lyricsId NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap selectedLyrics READ selectedLyrics NOTIFY changed FINAL)
    Q_PROPERTY(QVariant revision READ revision NOTIFY changed FINAL)
    // 市场服务器（守护侧保存；空串 = 恢复 defaultServer）。
    Q_PROPERTY(QString server READ server NOTIFY changed FINAL)
    Q_PROPERTY(QString defaultServer READ defaultServer NOTIFY changed FINAL)

    // 安装状态机：idle → installing → idle（扩展无权限确认环节，终值即落地）。
    Q_PROPERTY(QString installState READ installState NOTIFY installStateChanged FINAL)
    // 市场列表：marketList() 完成后落地；marketBusy 是拉取进行中的镜像。
    Q_PROPERTY(QVariantList marketItems READ marketItems NOTIFY marketChanged FINAL)
    Q_PROPERTY(bool marketBusy READ marketBusy NOTIFY marketBusyChanged FINAL)
    // 最近一次市场拉取的失败文案（空 = 无错；QML 据此渲染错误态）。
    Q_PROPERTY(QString marketError READ marketError NOTIFY marketChanged FINAL)

public:
    struct Reply
    {
        bool ok = false;
        QVariant value;
        QString code;
        QString message;
    };
    using ReplyHandler = std::function<void(const Reply &)>;

    // Widgets 和 QML 共用同一个目录对象。
    explicit ExtensionCatalog(QObject *parent);
    static ExtensionCatalog *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
    static ExtensionCatalog *instance();

    QVariantList lyrics() const { return m_lyrics; }
    QString lyricsId() const { return m_lyricsId; }
    QVariantMap selectedLyrics() const { return lyricInfo(m_lyricsId); }
    QVariant revision() const { return m_revision; }
    QString server() const { return m_server; }
    QString defaultServer() const { return m_defaultServer; }
    QString installState() const { return m_installState; }
    QVariantList marketItems() const { return m_marketItems; }
    bool marketBusy() const { return m_marketBusy; }
    QString marketError() const { return m_marketError; }

    // 目录反查（invokable 无 NOTIFY，QML 侧用 changed 触发重算，同 SourceCatalog）。
    Q_INVOKABLE QVariantMap lyricInfo(const QString &id) const;
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void selectLyrics(const QString &id);
    Q_INVOKABLE void install(const QString &input);
    Q_INVOKABLE void uninstall(const QString &id);
    void marketList(const ReplyHandler &handler = {});
    Q_INVOKABLE void marketInstall(const QString &id);
    Q_INVOKABLE void setServer(const QString &url);
    Q_INVOKABLE void rescan();

signals:
    void changed();
    // 告警通道（安装、市场和选择失败的文案）。
    void prompt(const QString &text, int type);
    // 市场下载/安装进度；id 为市场项或新装扩展 id。
    void progress(const QString &id, const QString &stage, int done, int total);
    // install / marketInstall 终值。
    void installFinished(bool ok, const QString &extensionId, const QString &error);
    // 市场列表落地（marketItems/marketError 属性先行生效）。
    void marketChanged();
    void marketBusyChanged();
    void installStateChanged();

protected:
    // 传输缝隙：默认经 IpcClient::beginCall 发标准请求帧，测试覆写为假传输。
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
        QString id; // api.extension* 的扩展 id（catalog 等无 id 调用为空）
        ReplyHandler handler;
    };

    static ExtensionCatalog *s_instance;

    // 返回业务 callId（安装类调用按它做"新装取代旧装"判定）。
    QString sendCall(const QString &method, const QVariantMap &params, int timeoutMs,
                     const ReplyHandler &handler);
    void applyCatalog(const QVariant &value);
    void emitPrompt(const QString &code, const QString &message, const QString &id);
    void setInstallState(const QString &state);
    void setMarketBusy(bool busy);
    // api.extensionChanged 0ms 定时器合并守护进程的连发广播。
    void queueRefresh();
    // install/marketInstall 终值统一收口：终值形状 {ok, id?, error?}。
    void finishInstall(const Reply &reply, const QString &fallbackId);

    QVariantList m_lyrics;
    QString m_lyricsId;
    QVariant m_revision;
    QString m_server;
    QString m_defaultServer;
    QString m_installState = QStringLiteral("idle");
    QVariantList m_marketItems;
    bool m_marketBusy = false;
    QString m_marketError;
    QString m_installCall;        // 进行中的安装调用句柄（新安装取代旧的）
    QString m_marketCall;         // 进行中的市场拉取句柄（去重 + 迟到回包作废）
    bool m_refreshQueued = false; // extensionChanged 重拉去重（0ms 定时器窗口）
    QHash<QString, Pending> m_pending;
    QHash<qint64, QString> m_transportIds; // IpcClient 传输 id → 业务 callId
};

#endif // EXTENSIONCATALOG_H
