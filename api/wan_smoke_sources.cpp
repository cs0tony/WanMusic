// SPDX-License-Identifier: Apache-2.0
//
// 音源 IPC 全链冒烟：进程外驱动真守护进程（--daemon 模式），
// 逐步验收 api.source*：目录 → 安装（权限确认状态机）→ 会话请求（真实网络
// search 与预期 signIn 失败的 stream）→ 启停/设置往返 → checkUpdates 形状 →
// 卸载，并抽查事件通道（sourceChanged / sourceProgress / sourceStateChanged）。
// 每条请求、应答与事件的 CBOR 解码原文（JSON）追加写入 JSONL 证据日志。
//
// 进程模型：本工具生成随机 WANMUSIC_IPC_NAME，守护进程与客户端共用该插座名，
// 与机器上真实运行的 WanMusic 实例互不干扰。守护进程与插件宿主
// （WanMusicPluginHost）需在同一目录（SourceInstaller::hostProgram 按
// applicationDirPath 寻址）。
//
// 用法：
//   wan_smoke_sources --daemon <WanMusic 可执行路径> --input <插件文件夹或 zip>
//                     [--log <jsonl 路径>] [--source-id <被测音源 ID>]
//                     [--query <曲目检索词>] [--community-query <仓库检索词>]
// 退出码 0 = 全部步骤通过；1 = 有失败（细节见日志与 stderr）。

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRandomGenerator>
#include <QThread>
#include <QTimer>

#include "ipc/IpcClient.h"
#include "ipc/IpcProtocol.h"

namespace {

QJsonObject cborToJson(const QCborMap &map)
{
    return QCborValue(map).toJsonValue().toObject();
}

class Smoke : public QObject
{
public:
    explicit Smoke(const QString &logPath)
        : m_logPath(logPath)
    {
        m_log.setFileName(logPath);
        if (!m_log.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
            qWarning().noquote() << QStringLiteral("证据日志打开失败：%1").arg(logPath);
        // 事件通道：IpcClient 已把事件队列化投递，这里按名字分桶留存，
        // waitEvent 按"该名字第 N 次出现"单调消费。
        connect(IpcClient::instance(), &IpcClient::eventReceived, this,
                [this](const QString &name, const QCborMap &payload) {
                    m_events[name].append(payload.toVariantMap());
                    record("evt", QJsonObject{{"event", name},
                                              {"payload", cborToJson(payload)}});
                });
    }

    QString logPath() const { return m_logPath; }
    int failures = 0;

    void record(const char *dir, const QJsonObject &entry)
    {
        QJsonObject line{{QStringLiteral("t"),
                          QDateTime::currentDateTime().toString(Qt::ISODateWithMs)},
                         {QStringLiteral("dir"), QLatin1String(dir)}};
        for (auto it = entry.begin(); it != entry.end(); ++it)
            line.insert(it.key(), it.value());
        if (m_log.isOpen()) {
            m_log.write(QJsonDocument(line).toJson(QJsonDocument::Compact));
            m_log.write("\n");
            m_log.flush();
        }
    }

    void step(const QString &name)
    {
        qInfo().noquote() << QStringLiteral("[step] %1").arg(name);
        record("step", QJsonObject{{"name", name}});
    }

    bool expect(bool ok, const QString &what)
    {
        if (ok) {
            qInfo().noquote() << QStringLiteral("  ok: %1").arg(what);
        } else {
            ++failures;
            qWarning().noquote() << QStringLiteral("  FAIL: %1").arg(what);
            record("fail", QJsonObject{{"what", what}});
        }
        return ok;
    }

    struct Reply
    {
        bool ok = false;
        bool timedOut = false;
        QCborMap payload;
        QString envelopeError;
        QVariantMap value() const // payload.value 兜底为 payload 本体（同步方法）
        {
            return payload.contains(QLatin1String("value"))
                       ? payload.value(QLatin1String("value")).toVariant().toMap()
                       : payload.toVariantMap();
        }
        QVariantMap error() const
        {
            return payload.contains(QLatin1String("error"))
                       ? payload.value(QLatin1String("error")).toVariant().toMap()
                       : QVariantMap{};
        }
    };

    // 标准请求帧往返（beginCall + callFinished），全程留痕
    Reply request(const QString &method, const QVariantMap &params, int timeoutMs)
    {
        Reply reply;
        QJsonObject sent{{"method", method},
                         {"params", QJsonObject::fromVariantMap(params)}};
        const qint64 id = IpcClient::instance()->beginCall(method,
                                                           QCborMap::fromVariantMap(params));
        if (id <= 0) {
            reply.timedOut = true;
            reply.envelopeError = QStringLiteral("IPC 未连接，发送失败");
            sent.insert("sendError", reply.envelopeError);
            record("req", sent);
            return reply;
        }
        sent.insert("id", double(id));
        record("req", sent);

        QEventLoop loop;
        bool gotReply = false;
        bool timedOut = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
            timedOut = true;
            loop.quit();
        });
        const auto conn = QObject::connect(
            IpcClient::instance(), &IpcClient::callFinished, &loop,
            [&](qint64 rid, bool ok, const QCborMap &payload, const QString &err) {
                if (rid != id)
                    return;
                reply.ok = ok;
                reply.payload = payload;
                reply.envelopeError = err;
                gotReply = true;
                loop.quit();
            });
        timer.start(timeoutMs);
        loop.exec();
        QObject::disconnect(conn);
        reply.timedOut = !gotReply && timedOut;

        QJsonObject res{{"id", double(id)}, {"ok", reply.ok}};
        res.insert("payload", cborToJson(reply.payload));
        if (!reply.envelopeError.isEmpty())
            res.insert("envelopeErr", reply.envelopeError);
        if (reply.timedOut)
            res.insert("timeout", true);
        record("res", res);
        return reply;
    }

    // 等待第 served[name]+1 次出现的指定事件
    bool waitEvent(const QString &name, int timeoutMs, QVariantMap *out = nullptr)
    {
        QElapsedTimer clock;
        clock.start();
        forever {
            const auto seen = m_events.value(name);
            const int served = m_served.value(name, 0);
            if (served < seen.size()) {
                m_served[name] = served + 1;
                if (out)
                    *out = seen.at(served);
                return true;
            }
            if (clock.elapsed() >= timeoutMs)
                return false;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
    }

private:
    QString m_logPath;
    QFile m_log;
    QHash<QString, QList<QVariantMap>> m_events;
    QHash<QString, int> m_served;
};

QVariantMap sourcePayloadFieldMap(const QVariantMap &catalog, const QString &id)
{
    const auto sources = catalog.value(QStringLiteral("sources")).toList();
    for (const auto &entry : sources) {
        const auto m = entry.toMap();
        if (m.value(QStringLiteral("id")).toString() == id)
            return m;
    }
    return {};
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("wan_smoke_sources"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("api.source* 全链 IPC 冒烟"));
    parser.addHelpOption();
    const QCommandLineOption daemonOpt({QStringLiteral("d"), QStringLiteral("daemon")},
                                       QStringLiteral("守护进程可执行路径"), QStringLiteral("path"));
    const QCommandLineOption inputOpt({QStringLiteral("i"), QStringLiteral("input")},
                                      QStringLiteral("安装输入（插件文件夹/zip/仓库链接）"),
                                      QStringLiteral("input"));
    const QCommandLineOption logOpt({QStringLiteral("l"), QStringLiteral("log")},
                                    QStringLiteral("JSONL 证据日志路径"), QStringLiteral("log"));
    const QCommandLineOption idOpt(QStringLiteral("source-id"),
                                   QStringLiteral("被测源 id（默认取安装终值）"),
                                   QStringLiteral("id"));
    const QCommandLineOption queryOpt(QStringLiteral("query"), QStringLiteral("曲目检索词"),
                                      QStringLiteral("text"), QStringLiteral("夜"));
    const QCommandLineOption communityOpt(QStringLiteral("community-query"), QStringLiteral("仓库检索词"),
                                          QStringLiteral("text"), QStringLiteral("music"));
    const QCommandLineOption skipNetOpt(QStringLiteral("skip-net"),
                                        QStringLiteral("跳过真实网络步骤（search/stream）"));
    const QCommandLineOption ipcNameOpt(QStringLiteral("ipc-name"),
                                        QStringLiteral("覆盖随机插座名（多客户端共用守护进程）"),
                                        QStringLiteral("name"));
    const QCommandLineOption attachOpt(QStringLiteral("attach"),
                                       QStringLiteral("不拉起守护进程，直连既有插座"));
    const QCommandLineOption keepOpt(QStringLiteral("keep"),
                                     QStringLiteral("保留已装源且不退出守护进程（供 UI 冒烟共用）"));
    parser.addOption(daemonOpt);
    parser.addOption(inputOpt);
    parser.addOption(logOpt);
    parser.addOption(idOpt);
    parser.addOption(queryOpt);
    parser.addOption(communityOpt);
    parser.addOption(skipNetOpt);
    parser.addOption(ipcNameOpt);
    parser.addOption(attachOpt);
    parser.addOption(keepOpt);
    parser.process(app);

    const QString daemonPath = parser.value(daemonOpt);
    QString installInput = parser.value(inputOpt);
    const QString sourceIdHint = parser.value(idOpt);
    const QString query = parser.value(queryOpt).trimmed();
    const QString communityQuery = parser.value(communityOpt).trimmed();
    const bool skipNet = parser.isSet(skipNetOpt);
    const bool attach = parser.isSet(attachOpt);
    const bool keep = parser.isSet(keepOpt);
    const QString logPath = parser.isSet(logOpt)
        ? parser.value(logOpt)
        : QStringLiteral("/tmp/wanmusic-smoke-%1.jsonl")
              .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));

    Smoke smoke(logPath);
    auto bail = [&](const QString &why) {
        smoke.expect(false, why);
        qWarning().noquote() << QStringLiteral("[smoke] 失败，证据日志：%1").arg(logPath);
        return 1;
    };

    if (!skipNet && (query.isEmpty() || communityQuery.isEmpty()))
        return bail(QStringLiteral("曲目和仓库检索词不能为空"));
    if (!attach && (daemonPath.isEmpty() || !QFileInfo::exists(daemonPath)))
        return bail(QStringLiteral("--daemon 需要指向存在的 WanMusic 可执行文件"));
    if (!installInput.isEmpty() && !QFileInfo::exists(installInput))
        return bail(QStringLiteral("--input 需要指向存在的插件文件夹或 zip"));

    // ---- 步骤 0：插座名 + （默认）拉起真守护进程 + 连接 + 握手 ----
    smoke.step(attach ? QStringLiteral("attach-daemon") : QStringLiteral("launch-daemon"));
    const QString ipcName = parser.isSet(ipcNameOpt)
        ? parser.value(ipcNameOpt)
        : QStringLiteral("wan-smoke-%1-%2")
              .arg(QCoreApplication::applicationPid())
              .arg(QRandomGenerator::global()->generate(), 0, 16);
    qputenv("WANMUSIC_IPC_NAME", ipcName.toUtf8()); // 客户端 ipcServerName() 即刻跟随
    qint64 daemonPid = 0;
    if (!attach) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("WANMUSIC_IPC_NAME"), ipcName);
        QProcess daemonProc;
        daemonProc.setProgram(daemonPath);
        daemonProc.setArguments({QStringLiteral("--daemon")});
        daemonProc.setProcessEnvironment(env);
        daemonProc.setWorkingDirectory(QFileInfo(daemonPath).absolutePath());
        if (!daemonProc.startDetached(&daemonPid) || daemonPid <= 0)
            return bail(QStringLiteral("守护进程拉起失败：") + daemonPath);
        qInfo().noquote() << QStringLiteral("守护进程已拉起 pid=%1 ipc=%2").arg(daemonPid).arg(ipcName);
        smoke.record("info", QJsonObject{{"msg", QStringLiteral("daemon pid %1 ipc %2")
                                                     .arg(daemonPid).arg(ipcName)}});
    } else {
        qInfo().noquote() << QStringLiteral("直连既有守护进程 ipc=%1").arg(ipcName);
    }

    bool connected = false;
    for (int i = 0; i < 150 && !connected; ++i) {
        connected = IpcClient::instance()->connectToServer(ipcServerName(), 200);
        if (!connected)
            QThread::msleep(100);
    }
    if (!connected)
        return bail(QStringLiteral("15 秒内未能连上守护进程插座 %1").arg(ipcName));
    const auto hello = smoke.request(QStringLiteral("app.hello"),
                                     {{QStringLiteral("version"), kProtocolVersion},
                                      {QStringLiteral("pid"), QCoreApplication::applicationPid()}},
                                     5000);
    if (!hello.ok)
        return bail(QStringLiteral("app.hello 握手失败"));
    smoke.record("info", QJsonObject{{"hello", cborToJson(hello.payload)}});
    qInfo().noquote() << QStringLiteral("已连接并握手：payload=%1")
                             .arg(QString::fromUtf8(QJsonDocument(cborToJson(hello.payload)).toJson(QJsonDocument::Compact)));

    QString sourceId = sourceIdHint;
    auto catalogRequest = [&](int timeoutMs = 8000) {
        return smoke.request(QStringLiteral("api.sourceCatalog"), {}, timeoutMs);
    };

    // ---- 步骤 1：初始目录 ----
    smoke.step(QStringLiteral("catalog-before"));
    auto cat = catalogRequest();
    if (!smoke.expect(cat.ok, QStringLiteral("api.sourceCatalog 返回 ok")))
        return bail(QStringLiteral("目录不可得，终止"));
    const auto before = cat.value();
    qInfo().noquote() << QStringLiteral("目录：revision=%1 sources=%2")
                             .arg(before.value(QStringLiteral("revision")).toString(),
                                  QString::number(before.value(QStringLiteral("sources")).toList().size()));
    smoke.record("info", QJsonObject{{"catalog", QJsonObject::fromVariantMap(before)}});

    // ---- 步骤 2：安装（权限确认状态机 + 进度事件）；--attach 且无 --input 时跳过 ----
    int handle = 0;
    if (!installInput.isEmpty()) {
        smoke.step(QStringLiteral("install"));
        const auto inst = smoke.request(QStringLiteral("api.sourceInstall"),
                                        {{QStringLiteral("input"), installInput}}, 120000);
        QVariantMap progress;
        const bool gotProgress = smoke.waitEvent(QStringLiteral("api.sourceProgress"), 15000, &progress);
        smoke.expect(gotProgress, QStringLiteral("api.sourceProgress 事件到达（安装期间）"));
        if (gotProgress)
            smoke.expect(!progress.value(QStringLiteral("stage")).toString().isEmpty(),
                         QStringLiteral("进度事件带 stage=%1")
                             .arg(progress.value(QStringLiteral("stage")).toString()));
        if (!smoke.expect(inst.ok, QStringLiteral("api.sourceInstall 返回 ok")))
            return bail(QStringLiteral("安装 fetch 失败：") + QString::fromUtf8(QJsonDocument(cborToJson(inst.payload)).toJson(QJsonDocument::Compact)));
        const auto instMap = inst.payload.toVariantMap();
        handle = int(instMap.value(QStringLiteral("handle")).toLongLong());
        const auto permissions = instMap.value(QStringLiteral("permissions")).toMap();
        smoke.expect(handle > 0, QStringLiteral("终值带确认句柄 handle=%1").arg(handle));
        smoke.expect(!permissions.value(QStringLiteral("network")).toList().isEmpty(),
                     QStringLiteral("权限清单含 network 域名 %1 个")
                         .arg(permissions.value(QStringLiteral("network")).toList().size()));
        sourceId = instMap.value(QStringLiteral("id")).toString();
        if (!smoke.expect(!sourceId.isEmpty() && (sourceIdHint.isEmpty() || sourceId == sourceIdHint),
                          QStringLiteral("安装终值带匹配的源 id=%1").arg(sourceId))) {
            smoke.request(QStringLiteral("api.sourceDiscardInstall"),
                          {{QStringLiteral("handle"), handle}}, 5000);
            return 1;
        }

        // 只清理显式指定且与安装回执一致的测试源，直连检查时不删除已有源。
        if (!sourceIdHint.isEmpty() && !sourcePayloadFieldMap(before, sourceId).isEmpty()) {
            smoke.step(QStringLiteral("cleanup-leftover"));
            const auto un = smoke.request(QStringLiteral("api.sourceUninstall"),
                                          {{QStringLiteral("id"), sourceId}}, 15000);
            smoke.expect(un.ok, QStringLiteral("残留源 %1 卸载").arg(sourceId));
            smoke.expect(smoke.waitEvent(QStringLiteral("api.sourceChanged"), 10000),
                         QStringLiteral("残留源卸载后 sourceChanged 到达"));
        }

        // ---- 步骤 3：确认安装 + sourceChanged 事件 ----
        // 注：守护侧 SourceSessionManager 只在首个请求时 wake() 会话（懒启动），
        // start 阶段进度事件随首次 sourceRequest 到达，安装确认本身不触发宿主启动。
        smoke.step(QStringLiteral("confirm-install"));
        const auto confirm = smoke.request(QStringLiteral("api.sourceConfirmInstall"),
                                           {{QStringLiteral("handle"), handle}}, 120000);
        if (!smoke.expect(confirm.ok && confirm.value().value(QStringLiteral("ok")).toBool(),
                          QStringLiteral("api.sourceConfirmInstall 返回 ok")))
            return 1;
        QVariantMap changedEvt;
        smoke.expect(smoke.waitEvent(QStringLiteral("api.sourceChanged"), 15000, &changedEvt),
                     QStringLiteral("api.sourceChanged 事件到达"));
        smoke.expect(!changedEvt.value(QStringLiteral("revision")).toString().isEmpty(),
                     QStringLiteral("sourceChanged 带 revision=%1")
                         .arg(changedEvt.value(QStringLiteral("revision")).toString()));
    }

    // ---- 步骤 4：目录出现该源（直连时可显式指定现有测试源）----
    if (!sourceId.isEmpty()) {
        smoke.step(QStringLiteral("catalog-after-install"));
        cat = catalogRequest();
        smoke.expect(cat.ok, QStringLiteral("安装后目录可拉取"));
        const auto info = sourcePayloadFieldMap(cat.value(), sourceId);
        smoke.expect(!info.isEmpty(), QStringLiteral("目录出现源 %1").arg(sourceId));
        smoke.expect(info.value(QStringLiteral("enabled")).toBool(),
                     QStringLiteral("源默认启用"));
        smoke.expect(info.value(QStringLiteral("playback")).toString() == QLatin1String("stream"),
                     QStringLiteral("playback=stream"));
        smoke.expect(!info.value(QStringLiteral("navigation")).toList().isEmpty(),
                     QStringLiteral("navigation 条目 %1 个")
                         .arg(info.value(QStringLiteral("navigation")).toList().size()));
        smoke.expect(!info.value(QStringLiteral("settings")).toList().isEmpty(),
                     QStringLiteral("settings 条目 %1 个")
                         .arg(info.value(QStringLiteral("settings")).toList().size()));
        smoke.record("info", QJsonObject{{"sourceInfo", QJsonObject::fromVariantMap(info)}});
    }

    if (!skipNet && !sourceId.isEmpty()) {
        // ---- 步骤 5：真实网络 search（顺带触发宿主懒启动）----
        smoke.step(QStringLiteral("search"));
        const auto search = smoke.request(
            QStringLiteral("api.sourceRequest"),
            {{QStringLiteral("id"), sourceId},
             {QStringLiteral("method"), QStringLiteral("search")},
             {QStringLiteral("args"),
              QVariantMap{{QStringLiteral("query"), query},
                          {QStringLiteral("kind"), QStringLiteral("tracks")},
                          {QStringLiteral("offset"), 0}}},
             {QStringLiteral("timeoutMs"), 30000}},
            45000);
        smoke.expect(search.ok, QStringLiteral("search 返回 ok（真实网络）"));
        // 宿主 start 阶段进度事件：随首次请求的懒启动到达
        QVariantMap startEvt;
        const bool started = smoke.waitEvent(QStringLiteral("api.sourceProgress"), 60000, &startEvt)
            && startEvt.value(QStringLiteral("stage")).toString() == QLatin1String("start");
        smoke.expect(started, QStringLiteral("宿主 start 阶段进度事件到达（懒启动）"));
        const auto searchVal = search.value();
        const auto tracks = searchVal.value(QStringLiteral("tracks")).toList();
        smoke.expect(!tracks.isEmpty(), QStringLiteral("search 命中曲目 %1 首")
                                            .arg(tracks.size()));
        if (!tracks.isEmpty()) {
            const auto first = tracks.first().toMap();
            smoke.expect(!first.value(QStringLiteral("id")).toString().isEmpty(),
                         QStringLiteral("曲目带 id=%1").arg(first.value(QStringLiteral("id")).toString()));
            smoke.record("info", QJsonObject{{"firstTrack", QJsonObject::fromVariantMap(first)}});

            // ---- 步骤 6：未登录的受限曲目应返回 signIn 或 unavailable ----
            smoke.step(QStringLiteral("stream-signin"));
            const auto stream = smoke.request(
                QStringLiteral("api.sourceRequest"),
                {{QStringLiteral("id"), sourceId},
                 {QStringLiteral("method"), QStringLiteral("stream")},
                 {QStringLiteral("args"),
                  QVariantMap{{QStringLiteral("id"), first.value(QStringLiteral("id"))},
                              {QStringLiteral("quality"), QStringLiteral("standard")}}},
                 {QStringLiteral("timeoutMs"), 30000}},
                45000);
            smoke.expect(!stream.ok, QStringLiteral("未登录 stream 请求失败（预期）"));
            const auto err = stream.error();
            const QString errCode = err.value(QStringLiteral("code")).toString();
            const QString errMsg = err.value(QStringLiteral("message")).toString();
            smoke.expect(errCode == QLatin1String("signIn") || errCode == QLatin1String("unavailable"),
                         QStringLiteral("未登录 stream 错误码 ∈ {signIn, unavailable}（实际 code=%1 message=%2）")
                             .arg(errCode, errMsg));
            if (errCode != QLatin1String("signIn")) {
                smoke.record("info",
                             QJsonObject{{"deviation",
                                          QStringLiteral("%1 未登录 stream 返回 %2，预期 signIn（%3）")
                                              .arg(sourceId, errCode, errMsg)}});
                qInfo().noquote() << QStringLiteral("  [偏差] 未登录 stream：code=%1（契约理想 signIn），message=%2")
                                         .arg(errCode, errMsg);
            }
            smoke.record("info", QJsonObject{{"streamError", QJsonObject::fromVariantMap(err)}});
        }

        // ---- 步骤 6b：signOut 往返触发 api.sourceStateChanged ----
        smoke.step(QStringLiteral("signout-state"));
        const auto signOut = smoke.request(QStringLiteral("api.sourceSignOut"),
                                           {{QStringLiteral("id"), sourceId}}, 30000);
        smoke.expect(signOut.ok, QStringLiteral("api.sourceSignOut 返回 ok"));
        QVariantMap stateEvt;
        smoke.expect(smoke.waitEvent(QStringLiteral("api.sourceStateChanged"), 20000, &stateEvt),
                     QStringLiteral("api.sourceStateChanged 事件到达"));
        smoke.expect(stateEvt.value(QStringLiteral("id")).toString() == sourceId,
                     QStringLiteral("stateChanged 事件带源 id"));

        // ---- 步骤 6c：signIn 推送式登录提示（api.sourceSignInPrompt 事件通道）----
        // 客户端不等登录完成（扫码长调用），守护侧挂起的调用随进程退出收尾。
        smoke.step(QStringLiteral("signin-prompt"));
        smoke.request(QStringLiteral("api.sourceSignIn"), {{QStringLiteral("id"), sourceId}}, 5000);
        QVariantMap promptEvt;
        const bool prompted = smoke.waitEvent(QStringLiteral("api.sourceSignInPrompt"), 45000, &promptEvt);
        smoke.expect(prompted && promptEvt.value(QStringLiteral("id")).toString() == sourceId,
                     QStringLiteral("api.sourceSignInPrompt 事件到达（推送式 qr 提示）"));
        if (prompted) {
            const auto prompt = promptEvt.value(QStringLiteral("prompt")).toMap();
            smoke.expect(prompt.contains(QStringLiteral("qr"))
                             && prompt.value(QStringLiteral("qr")).toString().startsWith(QLatin1String("https://")),
                         QStringLiteral("提示带 qr 链接（text=%1）").arg(prompt.value(QStringLiteral("text")).toString()));
            smoke.record("info", QJsonObject{{"prompt", QJsonObject::fromVariantMap(prompt)}});
        }
    }

    // ---- 步骤 7：启停往返 + sourceChanged（attach 未装源时跳过）----
    if (!sourceId.isEmpty()) {
        smoke.step(QStringLiteral("setenabled-cycle"));
        const auto disable = smoke.request(QStringLiteral("api.sourceSetEnabled"),
                                           {{QStringLiteral("id"), sourceId},
                                            {QStringLiteral("enabled"), false}}, 10000);
        smoke.expect(disable.ok, QStringLiteral("api.sourceSetEnabled(false) ok"));
        smoke.expect(smoke.waitEvent(QStringLiteral("api.sourceChanged"), 15000),
                     QStringLiteral("禁用后 sourceChanged 到达"));
        cat = catalogRequest();
        smoke.expect(cat.ok && !sourcePayloadFieldMap(cat.value(), sourceId).value(QStringLiteral("enabled")).toBool(),
                     QStringLiteral("目录反映 enabled=false"));

        const auto enable = smoke.request(QStringLiteral("api.sourceSetEnabled"),
                                          {{QStringLiteral("id"), sourceId},
                                           {QStringLiteral("enabled"), true}}, 10000);
        smoke.expect(enable.ok, QStringLiteral("api.sourceSetEnabled(true) ok"));
        smoke.expect(smoke.waitEvent(QStringLiteral("api.sourceChanged"), 15000),
                     QStringLiteral("启用后 sourceChanged 到达"));

        // ---- 步骤 8：使用清单中的可选值，回读后恢复原配置 ----
        smoke.step(QStringLiteral("setsetting-cycle"));
        auto readSettings = [&] {
            return sourcePayloadFieldMap(catalogRequest().value(), sourceId)
                .value(QStringLiteral("settings")).toList();
        };
        QString key, original, selected;
        for (const auto &row : readSettings()) {
            const auto setting = row.toMap();
            const QString type = setting.value("type").toString();
            if (setting.value("key").toString().isEmpty())
                continue;
            original = setting.value("value").toString();
            if (type == "boolean") {
                key = setting.value("key").toString();
                selected = original == "true" ? "false" : "true";
                break;
            }
            if (type != "select")
                continue;
            const auto options = setting.value("options").toList();
            for (const auto &option : options) {
                const QString candidate = option.toMap().value("value").toString();
                if (!candidate.isEmpty() && candidate != original) {
                    key = setting.value("key").toString();
                    selected = candidate;
                    break;
                }
            }
            if (!key.isEmpty())
                break;
        }
        auto writeSetting = [&](const QString &value) {
            return smoke.request(QStringLiteral("api.sourceSetSetting"),
                                 {{QStringLiteral("id"), sourceId}, {QStringLiteral("key"), key},
                                  {QStringLiteral("value"), value}}, 10000).ok;
        };
        auto matches = [&](const QString &value) {
            for (const auto &row : readSettings()) {
                const auto setting = row.toMap();
                if (setting.value("key") == key)
                    return setting.contains("value") && setting.value("value").toString() == value;
            }
            return false;
        };
        if (smoke.expect(!key.isEmpty(), QStringLiteral("测试源带可切换的布尔或下拉选项"))) {
            smoke.expect(writeSetting(selected), QStringLiteral("api.sourceSetSetting ok"));
            smoke.expect(matches(selected), QStringLiteral("目录回读 %1=%2").arg(key, selected));
            smoke.expect(writeSetting(original) && matches(original), QStringLiteral("%1 复位").arg(key));
        }
    }

    if (!skipNet) {
        // ---- 步骤 8.5：社区搜索（GitHub topic，独立于已装源；匿名配额 60/h）----
        smoke.step(QStringLiteral("community"));
        const auto community = smoke.request(QStringLiteral("api.sourceCommunity"),
                                             {{QStringLiteral("query"), communityQuery},
                                              {QStringLiteral("page"), 1}},
                                             30000);
        smoke.expect(community.ok,
                     QStringLiteral("api.sourceCommunity 返回 ok（error=%1）")
                         .arg(QString::fromUtf8(QJsonDocument(
                                                    QJsonObject::fromVariantMap(community.error()))
                                                    .toJson(QJsonDocument::Compact))));
        const auto listings = community.value().value(QStringLiteral("listings")).toList();
        smoke.expect(!listings.isEmpty(),
                     QStringLiteral("社区搜索命中仓库 %1 个").arg(listings.size()));
        bool matched = false;
        for (const auto &listing : listings)
            matched |= listing.toMap().value(QStringLiteral("repo")).toString()
                            .contains(communityQuery, Qt::CaseInsensitive);
        smoke.expect(matched, QStringLiteral("仓库名包含检索词 %1").arg(communityQuery));
        smoke.expect(community.value().contains(QStringLiteral("more")),
                     QStringLiteral("载荷带 more 分页标志"));
        if (!listings.isEmpty())
            smoke.record("info", QJsonObject{{"communityFirst",
                                              QJsonObject::fromVariantMap(
                                                  listings.first().toMap())}});
    }

    // ---- 步骤 9：checkUpdates 形状 ----
    smoke.step(QStringLiteral("checkupdates-shape"));
    const auto updates = smoke.request(QStringLiteral("api.sourceCheckUpdates"), {}, 60000);
    smoke.expect(updates.ok, QStringLiteral("api.sourceCheckUpdates 返回 ok"));
    const auto updatesVal = updates.payload.toVariantMap();
    smoke.expect(updatesVal.contains(QStringLiteral("ok"))
                     && updatesVal.value(QStringLiteral("ok")).toBool()
                     && updatesVal.contains(QStringLiteral("updates"))
                     && updatesVal.value(QStringLiteral("updates")).canConvert<QVariantList>(),
                 QStringLiteral("形状 {ok,updates:[...]}（updates %1 行）")
                     .arg(updatesVal.value(QStringLiteral("updates")).toList().size()));
    smoke.record("info", QJsonObject{{"updates", QJsonObject::fromVariantMap(updatesVal)}});

    if (!keep) {
        // ---- 步骤 10：卸载收尾 ----
        if (!installInput.isEmpty() && !sourceId.isEmpty()) {
            smoke.step(QStringLiteral("uninstall"));
            const auto un = smoke.request(QStringLiteral("api.sourceUninstall"),
                                          {{QStringLiteral("id"), sourceId}}, 20000);
            smoke.expect(un.ok, QStringLiteral("api.sourceUninstall ok"));
            smoke.expect(smoke.waitEvent(QStringLiteral("api.sourceChanged"), 15000),
                         QStringLiteral("卸载后 sourceChanged 到达"));
            cat = catalogRequest();
            smoke.expect(cat.ok && sourcePayloadFieldMap(cat.value(), sourceId).isEmpty(),
                         QStringLiteral("卸载后目录不再含 %1").arg(sourceId));
        }

        // ---- 收尾：优雅退出守护进程（--keep 保留现场）----
        smoke.step(QStringLiteral("shutdown-daemon"));
        IpcClient::instance()->notify(QStringLiteral("app.quitAll"));
        for (int i = 0; i < 50; ++i) {
            if (!IpcClient::instance()->isConnected())
                break;
            QThread::msleep(100);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
    }
    IpcClient::instance()->disconnectFromServer();

    qInfo().noquote() << QStringLiteral("[smoke] %1（失败 %2 项）。证据日志：%3")
                             .arg(smoke.failures == 0 ? QStringLiteral("全部通过")
                                                      : QStringLiteral("存在失败"))
                             .arg(smoke.failures)
                             .arg(logPath);
    return smoke.failures == 0 ? 0 : 1;
}
