// SPDX-License-Identifier: Apache-2.0
//
// 音源目录、OnlineListModel 转换、方法映射与错误文案测试。覆写 sendRpc 模拟传输。

#include "../tests/SourceFixture.h"
#include <QtTest>

#include "MygoConvert.h"
#include "LocalFavoritesStore.h"
#include "NavHistory.h"
#include "OnlineListModel.h"
#include "RemotePlaybackBinding.h"
#include "SourceCatalog.h"
#include "ExtensionCatalog.h"
#include "daemon/ProcessMode.h"
#include "ipc/IpcClient.h"
#include "ipc/IpcServer.h"

#include <QCborMap>
#include <QDir>
#include <QJSEngine>
#include <QHash>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QUrl>

using namespace MygoConvert;

namespace {

QVariantMap makeArtist(const QString &id = QStringLiteral("a1"),
                       const QString &name = QStringLiteral("Singer"),
                       const QString &image = QStringLiteral("https://img/a.png"))
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("name"), name},
            {QStringLiteral("imageUrl"), image}};
}

QVariantMap makeTrack(const QString &id = QStringLiteral("t1"),
                      const QString &name = QStringLiteral("Song 1"))
{
    return {{QStringLiteral("id"), id},
            {QStringLiteral("name"), name},
            {QStringLiteral("artists"), QVariantList{makeArtist()}},
            {QStringLiteral("album"),
             QVariantMap{{QStringLiteral("id"), QStringLiteral("al1")},
                         {QStringLiteral("name"), QStringLiteral("Album")},
                         {QStringLiteral("imageUrl"), QStringLiteral("https://img/al.png")}}},
            {QStringLiteral("duration"), 12000}};
}

QVariantMap makePlaylist(const QString &id = QStringLiteral("p1"),
                         const QString &name = QStringLiteral("Favourites"))
{
    return {{QStringLiteral("id"), id},
            {QStringLiteral("name"), name},
            {QStringLiteral("imageUrl"), QStringLiteral("https://img/p.png")},
            {QStringLiteral("trackCount"), 7},
            {QStringLiteral("mine"), true},
            {QStringLiteral("saved"), false}};
}

// 假传输：只记录发出的 RPC，不联网；测试直接 finishRpc / onIpcEvent 投递回包。
class TestCatalog : public SourceCatalog
{
public:
    struct Sent
    {
        QString method;
        QVariantMap params;
    };
    QVector<Sent> sent;

    // 基类不可默认构造（QML_SINGLETON 必须走 create()），测试桩补一个默认父对象。
    TestCatalog() : SourceCatalog(nullptr) {}
    using SourceCatalog::SourceCatalog;
    using SourceCatalog::finishRpc;
    using SourceCatalog::onIpcEvent;

    QString lastCall() const
    {
        return sent.isEmpty() ? QString() : sent.last().params.value(QStringLiteral("call")).toString();
    }

protected:
    void sendRpc(const QString &method, const QVariantMap &params) override
    {
        sent.append({method, params});
    }
};

// 远程播放绑定的假传输：只记录命令，不发 IPC。
class TestBinding : public RemotePlaybackBinding
{
public:
    struct Cmd
    {
        QString method;
        QCborMap payload;
    };
    QVector<Cmd> commands;

protected:
    void sendCommand(const QString &method, const QCborMap &payload) override
    {
        commands.append({method, payload});
    }
};

// 扩展目录的假传输：同 TestCatalog 缝隙（覆写 sendRpc），测试直接 finishRpc /
// onIpcEvent 投递守护侧形状的回包。
class TestExtensionCatalog : public ExtensionCatalog
{
public:
    struct Sent
    {
        QString method;
        QVariantMap params;
    };
    QVector<Sent> sent;

    TestExtensionCatalog() : ExtensionCatalog(nullptr) {}
    using ExtensionCatalog::ExtensionCatalog;
    using ExtensionCatalog::finishRpc;
    using ExtensionCatalog::onIpcEvent;

    QString lastCall() const
    {
        return sent.isEmpty() ? QString() : sent.last().params.value(QStringLiteral("call")).toString();
    }

protected:
    void sendRpc(const QString &method, const QVariantMap &params) override
    {
        sent.append({method, params});
    }
};

// 歌词界面目录，首项为内置默认界面。
QVariantMap cannedExtensionCatalog()
{
    QVariantMap builtinLyrics{
        {QStringLiteral("id"), QStringLiteral("builtin.default")},
        {QStringLiteral("name"), QStringLiteral("默认")},
        {QStringLiteral("type"), QStringLiteral("lyrics")},
        {QStringLiteral("builtin"), true},
        {QStringLiteral("enabled"), false},
        {QStringLiteral("installed"), false}};
    QVariantMap lyrix{
        {QStringLiteral("id"), QStringLiteral("lyrix")},
        {QStringLiteral("name"), QStringLiteral("Lyrix")},
        {QStringLiteral("version"), QStringLiteral("2.1")},
        {QStringLiteral("type"), QStringLiteral("lyrics")},
        {QStringLiteral("builtin"), false},
        {QStringLiteral("enabled"), true},
        {QStringLiteral("installed"), true},
        {QStringLiteral("entry"), QStringLiteral("plugin.qml")},
        {QStringLiteral("path"), QStringLiteral("/plugins/lyrix")}};
    QVariantMap catalog;
    catalog.insert(QStringLiteral("lyrics"), QVariantList{builtinLyrics, lyrix});
    catalog.insert(QStringLiteral("lyricsId"), QStringLiteral("lyrix"));
    catalog.insert(QStringLiteral("revision"), QStringLiteral("ext-digest-1"));
    catalog.insert(QStringLiteral("server"), QStringLiteral("http://8.133.18.144/"));
    catalog.insert(QStringLiteral("defaultServer"), QStringLiteral("http://8.133.18.144/"));
    return catalog;
}

} // namespace

class TestUiApi : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void mapActionTable();
    void supportsActionMatrix();
    void errorTexts();
    void convertSongs();
    void convertCards();
    void convertShowsStationsComments();
    void lyricsBothShapes();
    void searchReplyKinds();
    void actionReplyShapes();
    void modelRoundTrip();
    void catalogRefresh();
    void catalogRequestRoundTrip();
    void sourceReplyListShapes();
    void suggestionRequest();
    void platformLike();
    void catalogEvents();
    void catalogTimeout();
    void catalogRequiresSelection();
    void transportRequestFrame();
    void signInFlow();
    void webSignInAsk();
    void installStateMachine();
    void checkUpdatesUnpack();
    void updateConfirmFlow();
    void remoteFlagFromCatalog();
    void remoteCommands();
    void remoteSnapshotFlow();
    void extensionCatalogParse();
    void extensionSelectionRejected();
    void extensionLyricsSelection();
    void extensionMarket();
    void extensionInstallFlow();
    void extensionEventsAndMerge();
    // 本地跨源收藏（LocalFavoritesStore，纯 UI 进程 JSON 记账）
    void localFavoritesAddRemoveIdempotent();
    void localFavoritesOrderAndSnapshot();
    void localFavoritesPersistenceReload();
    void localFavoritesLocalPathIdentity();
    void localFavoritesGenericAddCarriesPath();
    void localFavoritesToggleSignalsAndClear();
    void localFavoritesSingletonCreate();

    // 收藏夹维度
    void localFavoritesFolderModel();
    void localFavoritesPickerSemantics();

    // 主内容区导航历史（NavHistory，双栈）
    void navHistoryBackForwardSequence();
    void navHistoryPushDedupAndForwardClear();
    void navHistorySearchRoundTrip();

    // 双模式侧栏——本地库视图条目入栈/回退，快照 mode/lview 跨模式还原
    void navHistoryLibraryModeRoundTrip();

    // 侧栏选中联动——首页每日推荐卡与侧栏共用路由
    // 字段（bpage 形态），后退/前进沿栈原样恢复；底部 tab 切换照常入栈，
    // 后退可达发起切换前的 Browse 路由。
    void navHistoryBrowseSubpageRoundTrip();
    void navHistoryTabSwitchBackReachable();

private:
    static QVariantMap cannedCatalog();
    static QString appDataDir();
};

QVariantMap TestUiApi::cannedCatalog()
{
    return {
        {QStringLiteral("revision"), QStringLiteral("digest-1")},
        {QStringLiteral("sources"),
         QVariantList{
             QVariantMap{{QStringLiteral("id"), SourceFixture::id},
                         {QStringLiteral("name"), QStringLiteral("Aurora Radio")},
                         {QStringLiteral("playback"), QStringLiteral("stream")},
                         {QStringLiteral("enabled"), true},
                         {QStringLiteral("loggedIn"), false},
                         {QStringLiteral("exports"),
                          QStringList{QStringLiteral("search"), QStringLiteral("playlist"),
                                      QStringLiteral("playlists"), QStringLiteral("liked"),
                                      QStringLiteral("lyrics"), QStringLiteral("comments"),
                                      QStringLiteral("recent"), QStringLiteral("stream"),
                                      // 行内歌手/专辑可点击的详情方法
                                      QStringLiteral("artist"), QStringLiteral("album")}},
                         {QStringLiteral("navigation"),
                          QVariantList{QVariantMap{{QStringLiteral("title"), QStringLiteral("发现")},
                                                   {QStringLiteral("page"),
                                                    QStringLiteral("discover")}}}}},
             QVariantMap{{QStringLiteral("id"), QStringLiteral("satellite-remote")},
                         {QStringLiteral("name"), QStringLiteral("Remote")},
                         {QStringLiteral("playback"), QStringLiteral("remote")},
                         {QStringLiteral("enabled"), false}}}}};
}

// 收藏存储落 AppData：测试模式 + 每用例前清目录，用例间互不串数据。
void TestUiApi::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

QString TestUiApi::appDataDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

void TestUiApi::init()
{
    QDir(appDataDir()).removeRecursively();
}

void TestUiApi::mapActionTable()
{
    MygoConvert::SourceCall call;
    QVERIFY(mapAction(QStringLiteral("searchSongs"),
                      {{QStringLiteral("keyword"), QStringLiteral("hello")},
                       {QStringLiteral("kind"), QStringLiteral("tracks")},
                       {QStringLiteral("offset"), 0}},
                      &call));
    QCOMPARE(call.method, QStringLiteral("search"));
    QCOMPARE(call.kind, QStringLiteral("tracks"));
    QCOMPARE(call.args.value(QStringLiteral("query")).toString(), QStringLiteral("hello"));
    QCOMPARE(call.args.value(QStringLiteral("kind")).toString(), QStringLiteral("tracks"));
    QCOMPARE(call.args.value(QStringLiteral("offset")).toLongLong(), qlonglong(0));

    QVERIFY(mapAction(QStringLiteral("searchSongs"),
                      {{QStringLiteral("keyword"), QStringLiteral("x")},
                       {QStringLiteral("kind"), QStringLiteral("playlists")},
                       {QStringLiteral("offset"), 37}},
                      &call));
    QCOMPARE(call.kind, QStringLiteral("playlists"));
    QCOMPARE(call.args.value(QStringLiteral("offset")).toLongLong(), qlonglong(37));

    QVERIFY(mapAction(QStringLiteral("getPlaylistSongs"),
                      {{QStringLiteral("listid"), QStringLiteral("p9")}}, &call));
    QCOMPARE(call.method, QStringLiteral("playlist"));
    QCOMPARE(call.args.value(QStringLiteral("id")).toString(), QStringLiteral("p9"));

    QVERIFY(mapAction(QStringLiteral("getLyricInfo"), {{QStringLiteral("hash"), QStringLiteral("t1")}}, &call));
    QCOMPARE(call.method, QStringLiteral("lyrics"));

    QVERIFY(mapAction(QStringLiteral("getComments"),
                      {{QStringLiteral("hash"), QStringLiteral("t1")},
                       {QStringLiteral("page"), 2},
                       {QStringLiteral("pageSize"), 30}},
                      &call));
    QCOMPARE(call.method, QStringLiteral("comments"));
    QCOMPARE(call.args.value(QStringLiteral("trackId")).toString(), QStringLiteral("t1"));
    QCOMPARE(call.args.value(QStringLiteral("offset")).toLongLong(), qlonglong(30));

    QVERIFY(mapAction(QStringLiteral("getUserPlaylists"), {}, &call));
    QCOMPARE(call.method, QStringLiteral("playlists"));

    QVERIFY(mapAction(QStringLiteral("getUserFavorites"), {{QStringLiteral("page"), 2}}, &call));
    QCOMPARE(call.method, QStringLiteral("liked"));
    QCOMPARE(call.args.value(QStringLiteral("offset")).toLongLong(), qlonglong(20));

    QVERIFY(mapAction(QStringLiteral("getSingerSongs"), {{QStringLiteral("singerid"), QStringLiteral("a1")}}, &call));
    QCOMPARE(call.method, QStringLiteral("artist"));

    QVERIFY(mapAction(QStringLiteral("getRecommendSongs"), {}, &call));
    QCOMPARE(call.method, QStringLiteral("recent"));

    // 老平台专属动作：源模式不支持
    QVERIFY(!mapAction(QStringLiteral("getNewSongs"), {}, &call));
    QVERIFY(!mapAction(QStringLiteral("getHotPlaylists"), {}, &call));
    QVERIFY(!mapAction(QStringLiteral("searchMvs"), {}, &call));
    QVERIFY(!mapAction(QStringLiteral("getAllToplist"), {}, &call));
    QVERIFY(!mapAction(QStringLiteral("getMusicInfo"), {}, &call));
    QVERIFY(!mapAction(QStringLiteral("unknownAction"), {}, &call));
}

void TestUiApi::supportsActionMatrix()
{
    QVariantMap info = cannedCatalog().value(QStringLiteral("sources")).toList().first().toMap();
    QVERIFY(supportsAction(info, QStringLiteral("searchSongs")));
    QVERIFY(supportsAction(info, QStringLiteral("getPlaylistSongs")));
    QVERIFY(supportsAction(info, QStringLiteral("getLyricInfo")));
    QVERIFY(supportsAction(info, QStringLiteral("getComments")));
    QVERIFY(!supportsAction(info, QStringLiteral("getUserPlaylists"))); // 未登录 + 账号动作
    QVERIFY(!supportsAction(info, QStringLiteral("getUserFavorites")));
    QVERIFY(!supportsAction(info, QStringLiteral("getMusicInfo"))); // 取流由 daemon 处理
    QVERIFY(!supportsAction(info, QStringLiteral("getNewSongs")));
    QVERIFY(!supportsAction(info, QStringLiteral("searchMvs")));
    QVERIFY(!supportsAction(info, QStringLiteral("getUserPlaylists"))); // 未登录 + 账号动作

    info[QStringLiteral("loggedIn")] = true;
    QVERIFY(supportsAction(info, QStringLiteral("getUserPlaylists")));

    // 声明为 remote 的源不支持取流
    QVariantMap remote{{QStringLiteral("playback"), QStringLiteral("remote")},
                       {QStringLiteral("loggedIn"), true}};
    QVERIFY(!supportsAction(remote, QStringLiteral("getMusicInfo")));

    // 只有明确标记等待握手的源可以在获得 exports 前发起首个请求。
    QVariantMap bare{{QStringLiteral("playback"), QStringLiteral("stream")},
                     {QStringLiteral("loggedIn"), true}};
    QVERIFY(!supportsAction(bare, QStringLiteral("searchSongs")));
    bare["exportsPending"] = true;
    QVERIFY(supportsAction(bare, QStringLiteral("searchSongs")));
    QVERIFY(!supportsAction(bare, QStringLiteral("getNewSongs")));
}

void TestUiApi::errorTexts()
{
    QVERIFY(errorText(QStringLiteral("signIn"), QStringLiteral("Aurora Radio"))
                .contains(QStringLiteral("请先登录")));
    QVERIFY(errorText(QStringLiteral("setup"), QStringLiteral("Aurora Radio"))
                .contains(QStringLiteral("需要先完成设置")));
    QVERIFY(errorText(QStringLiteral("unavailable"), QStringLiteral("Aurora Radio"))
                .contains(QStringLiteral("暂时无法播放")));
    QVERIFY(errorText(QStringLiteral("unsupported"), QStringLiteral("Aurora Radio"))
                .contains(QStringLiteral("该源不支持此操作")));
    QCOMPARE(errorText(QStringLiteral("timeout"), QStringLiteral("Aurora Radio")),
             errorText(QStringLiteral("engine"), QStringLiteral("Aurora Radio")));
    QVERIFY(errorText(QStringLiteral("timeout"), QString()).contains(QStringLiteral("操作失败")));
    QVERIFY(errorText(QStringLiteral("signIn"), QStringLiteral("Aurora Radio")).startsWith(QStringLiteral("Aurora Radio")));
}

void TestUiApi::convertSongs()
{
    const QVariantMap song = MygoConvert::song(makeTrack());
    QCOMPARE(song.value(QStringLiteral("title")).toString(), QStringLiteral("Song 1"));
    QCOMPARE(song.value(QStringLiteral("artist")).toString(), QStringLiteral("Singer"));
    QCOMPARE(song.value(QStringLiteral("album")).toString(), QStringLiteral("Album"));
    QCOMPARE(song.value(QStringLiteral("cover")).toString(), QStringLiteral("https://img/al.png"));
    QCOMPARE(song.value(QStringLiteral("hash")).toString(), QStringLiteral("t1"));
    QCOMPARE(song.value(QStringLiteral("hashhq")).toString(), QStringLiteral("t1"));
    QCOMPARE(song.value(QStringLiteral("id")).toString(), QStringLiteral("t1"));
    QCOMPARE(song.value(QStringLiteral("duration")).toLongLong(), qlonglong(12000));
    QCOMPARE(song.value(QStringLiteral("paytype")).toInt(), 0);

    // 无专辑封面时回退歌手头像
    QVariantMap bare{{QStringLiteral("id"), QStringLiteral("t2")},
                     {QStringLiteral("name"), QStringLiteral("Song 2")},
                     {QStringLiteral("artists"), QVariantList{makeArtist(QStringLiteral("a1"), QStringLiteral("A"), QStringLiteral("https://img/b.png"))}}};
    QCOMPARE(MygoConvert::song(bare).value(QStringLiteral("cover")).toString(),
             QStringLiteral("https://img/b.png"));

    // 多歌手用 ", " 连接
    QVariantMap duo{{QStringLiteral("id"), QStringLiteral("t3")},
                    {QStringLiteral("name"), QStringLiteral("Duo")},
                    {QStringLiteral("artists"),
                     QVariantList{makeArtist(QStringLiteral("a1"), QStringLiteral("A")),
                                  makeArtist(QStringLiteral("a2"), QStringLiteral("B"))}}};
    QCOMPARE(MygoConvert::song(duo).value(QStringLiteral("artist")).toString(),
             QStringLiteral("A, B"));

    // 行内歌手/专辑可点击字段：artists 压成 [{id,name}]、albumId 直带
    //（QML 据此渲染链接样式；丢弃无名条目，有名但缺 id 时显示纯文本）
    const QVariantMap duoSong = MygoConvert::song(duo);
    const QVariantList duoArtists = duoSong.value(QStringLiteral("artists")).toList();
    QCOMPARE(duoArtists.size(), 2);
    QCOMPARE(duoArtists.at(0).toMap().value(QStringLiteral("id")).toString(),
             QStringLiteral("a1"));
    QCOMPARE(duoArtists.at(0).toMap().value(QStringLiteral("name")).toString(),
             QStringLiteral("A"));
    QCOMPARE(duoArtists.at(1).toMap().value(QStringLiteral("id")).toString(),
             QStringLiteral("a2"));
    QCOMPARE(duoArtists.at(1).toMap().value(QStringLiteral("name")).toString(),
             QStringLiteral("B"));
    QCOMPARE(MygoConvert::song(makeTrack()).value(QStringLiteral("albumId")).toString(),
             QStringLiteral("al1"));
    const QVariantMap noIds{{QStringLiteral("id"), QStringLiteral("t4")},
                            {QStringLiteral("name"), QStringLiteral("Plain")},
                            {QStringLiteral("artists"),
                             QVariantList{QVariantMap{{QStringLiteral("name"),
                                                       QStringLiteral("NoId")}}}},
                            {QStringLiteral("album"),
                             QVariantMap{{QStringLiteral("name"), QStringLiteral("Album")}}}};
    const QVariantList noIdArtists = MygoConvert::song(noIds)
                                             .value(QStringLiteral("artists")).toList();
    QCOMPARE(noIdArtists.size(), 1); // 有名字无 id：保留条目，QML 降级纯文本
    QCOMPARE(noIdArtists.at(0).toMap().value(QStringLiteral("id")).toString(), QString());
    QCOMPARE(MygoConvert::song(noIds).value(QStringLiteral("albumId")).toString(), QString());
    QCOMPARE(songs({makeTrack(), makeTrack(QStringLiteral("t2"))}).size(), 2);
}

void TestUiApi::convertCards()
{
    const QVariantMap card = playlist(makePlaylist());
    QCOMPARE(card.value(QStringLiteral("title")).toString(), QStringLiteral("Favourites"));
    QCOMPARE(card.value(QStringLiteral("cover")).toString(), QStringLiteral("https://img/p.png"));
    QCOMPARE(card.value(QStringLiteral("hash")).toString(), QStringLiteral("p1"));
    QCOMPARE(card.value(QStringLiteral("count")).toInt(), 7);
    QCOMPARE(card.value(QStringLiteral("mine")).toBool(), true);
    QCOMPARE(card.value(QStringLiteral("saved")).toBool(), false);

    const QVariantMap albumCard = album(QVariantMap{
        {QStringLiteral("id"), QStringLiteral("al1")},
        {QStringLiteral("name"), QStringLiteral("First")},
        {QStringLiteral("imageUrl"), QStringLiteral("https://img/al.png")},
        {QStringLiteral("artists"), QVariantList{makeArtist()}},
        {QStringLiteral("released"), QStringLiteral("2026-01-01")}});
    QCOMPARE(albumCard.value(QStringLiteral("title")).toString(), QStringLiteral("First"));
    QCOMPARE(albumCard.value(QStringLiteral("artist")).toString(), QStringLiteral("Singer"));
    QCOMPARE(albumCard.value(QStringLiteral("publishTime")).toString(), QStringLiteral("2026-01-01"));

    const QVariantMap artistCard = artist(makeArtist());
    QCOMPARE(artistCard.value(QStringLiteral("title")).toString(), QStringLiteral("Singer"));
    QCOMPARE(artistCard.value(QStringLiteral("hash")).toString(), QStringLiteral("a1"));
    QCOMPARE(artistCard.value(QStringLiteral("cover")).toString(), QStringLiteral("https://img/a.png"));
}

void TestUiApi::convertShowsStationsComments()
{
    const QVariantMap showCard = show(QVariantMap{
        {QStringLiteral("id"), QStringLiteral("s1")},
        {QStringLiteral("name"), QStringLiteral("The Show")},
        {QStringLiteral("publisher"), QStringLiteral("Host")},
        {QStringLiteral("episodeCount"), 3},
        {QStringLiteral("subscribed"), true}});
    QCOMPARE(showCard.value(QStringLiteral("title")).toString(), QStringLiteral("The Show"));
    QCOMPARE(showCard.value(QStringLiteral("count")).toInt(), 3);
    QCOMPARE(showCard.value(QStringLiteral("publisher")).toString(), QStringLiteral("Host"));
    QCOMPARE(showCard.value(QStringLiteral("subscribed")).toBool(), true);

    const QVariantMap stationCard = station(QVariantMap{
        {QStringLiteral("id"), QStringLiteral("st1")},
        {QStringLiteral("name"), QStringLiteral("Endless")}});
    QCOMPARE(stationCard.value(QStringLiteral("title")).toString(), QStringLiteral("Endless"));
    QCOMPARE(stationCard.value(QStringLiteral("hash")).toString(), QStringLiteral("st1"));

    const QVariantMap c = comment(QVariantMap{
        {QStringLiteral("id"), QStringLiteral("c1")},
        {QStringLiteral("author"), QStringLiteral("A Listener")},
        {QStringLiteral("avatarUrl"), QStringLiteral("profile.png")},
        {QStringLiteral("liked"), true},
        {QStringLiteral("text"), QStringLiteral("Nice.")},
        {QStringLiteral("time"), qlonglong(1767225600000)},
        {QStringLiteral("likes"), 2}});
    QCOMPARE(c.value(QStringLiteral("user")).toString(), QStringLiteral("A Listener"));
    QCOMPARE(c.value(QStringLiteral("content")).toString(), QStringLiteral("Nice."));
    QCOMPARE(c.value(QStringLiteral("avatar")).toString(), QStringLiteral("profile.png"));
    QCOMPARE(c.value(QStringLiteral("likedByMe")).toBool(), true);
    QCOMPARE(c.value(QStringLiteral("liked")).toInt(), 2);
    QCOMPARE(c.value(QStringLiteral("replies")).toInt(), 0);
    QCOMPARE(c.value(QStringLiteral("time")).toLongLong(), qlonglong(1767225600000));
}

void TestUiApi::lyricsBothShapes()
{
    const QVariantMap lrcReply{{QStringLiteral("lrc"), QStringLiteral("[00:01.00]One\n[00:04.00]Two")},
                               {QStringLiteral("translation"), QStringLiteral("[00:01.00]一")}};
    const auto convert = [](const QVariantMap &value) {
        return actionReply(QStringLiteral("getLyricInfo"), value, {});
    };
    const auto lrc = convert(lrcReply);
    const QVariantList rows = lrc.value("info").toList();
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.first().toMap().value(QStringLiteral("time")).toLongLong(), qlonglong(1000));
    QCOMPARE(rows.first().toMap().value(QStringLiteral("text")).toString(), QStringLiteral("One"));
    QCOMPARE(lrc.value("translate").toList(), (QVariantList{QStringLiteral("一"), QString()}));
    auto sparse = lrcReply;
    sparse["translation"] = QStringLiteral("[00:04.00]二");
    QCOMPARE(convert(sparse).value("translate").toList(), (QVariantList{QString(), QStringLiteral("二")}));
    sparse["translation"] = QStringLiteral("[00:12.00]无对应行");
    QVERIFY(convert(sparse).value("translate").toList().isEmpty());

    const QVariantMap linesReply{{QStringLiteral("lines"),
                                  QVariantList{QVariantMap{
                                      {QStringLiteral("start"), 1000},
                                      {QStringLiteral("end"), 3000},
                                      {QStringLiteral("text"), QStringLiteral("Word by word")},
                                      {QStringLiteral("translation"), QStringLiteral("逐字")},
                                      {QStringLiteral("words"),
                                       QVariantList{QVariantMap{{QStringLiteral("start"), 1000},
                                                                {QStringLiteral("end"), 1600},
                                                                {QStringLiteral("text"), QStringLiteral("Word ")}}}}}}}};
    const auto lines = convert(linesReply);
    const QVariantMap row = lines.value("info").toList().first().toMap();
    QCOMPARE(row.value(QStringLiteral("time")).toLongLong(), qlonglong(1000));
    QCOMPARE(row.value(QStringLiteral("info")).toList().first().toMap().value(QStringLiteral("offset")).toLongLong(), qlonglong(0));
    QCOMPARE(lines.value("translate").toList(), QVariantList{QStringLiteral("逐字")});
}

void TestUiApi::searchReplyKinds()
{
    const QVariantMap tracksReply{{QStringLiteral("tracks"), QVariantList{makeTrack()}},
                                  {QStringLiteral("more"), true}};
    QVariantMap reply = searchResult(tracksReply, QStringLiteral("tracks"));
    QCOMPARE(reply.value(QStringLiteral("info")).toList().size(), 1);
    QCOMPARE(reply.value(QStringLiteral("hasMore")).toBool(), true);
    QCOMPARE(reply.value(QStringLiteral("info")).toList().first().toMap()
                 .value(QStringLiteral("hash")).toString(), QStringLiteral("t1"));

    const QVariantMap playlistsReply{{QStringLiteral("playlists"), QVariantList{makePlaylist()}},
                                     {QStringLiteral("more"), false}};
    reply = searchResult(playlistsReply, QStringLiteral("playlists"));
    QCOMPARE(reply.value(QStringLiteral("info")).toList().first().toMap()
                 .value(QStringLiteral("title")).toString(), QStringLiteral("Favourites"));

    const QVariantMap albumsReply{{QStringLiteral("albums"),
                                   QVariantList{QVariantMap{{QStringLiteral("id"), QStringLiteral("al1")},
                                                            {QStringLiteral("name"), QStringLiteral("First")}}}}};
    reply = searchResult(albumsReply, QStringLiteral("albums"));
    QCOMPARE(reply.value(QStringLiteral("info")).toList().first().toMap()
                 .value(QStringLiteral("title")).toString(), QStringLiteral("First"));

    const QVariantMap artistsReply{{QStringLiteral("artists"), QVariantList{makeArtist()}}};
    reply = searchResult(artistsReply, QStringLiteral("artists"));
    QCOMPARE(reply.value(QStringLiteral("info")).toList().size(), 1);

    const QVariantMap showsReply{{QStringLiteral("shows"),
                                  QVariantList{QVariantMap{{QStringLiteral("id"), QStringLiteral("s1")},
                                                           {QStringLiteral("name"), QStringLiteral("Show")}}}}};
    reply = searchResult(showsReply, QStringLiteral("shows"));
    QCOMPARE(reply.value(QStringLiteral("info")).toList().size(), 1);
}

void TestUiApi::actionReplyShapes()
{
    // 歌单详情：{playlist 字段..., tracks:[...]} → info 为歌曲
    const QVariantMap playlistDetail = makePlaylist();
    QVariantMap detail = playlistDetail;
    detail.insert(QStringLiteral("tracks"), QVariantList{makeTrack()});
    QVariantMap reply = actionReply(QStringLiteral("getPlaylistSongs"), detail, {});
    QCOMPARE(reply.value(QStringLiteral("info")).toList().size(), 1);
    QVERIFY(reply.value(QStringLiteral("info")).toList().first().toMap().contains(QStringLiteral("hash")));

    // 歌手详情：{artist, tracks, albums}
    const QVariantMap artistDetail{{QStringLiteral("artist"), makeArtist()},
                                   {QStringLiteral("tracks"), QVariantList{makeTrack()}}};
    reply = actionReply(QStringLiteral("getSingerSongs"), artistDetail, {});
    QCOMPARE(reply.value(QStringLiteral("info")).toList().size(), 1);

    // 评论：{comments, total, more}
    reply = actionReply(QStringLiteral("getComments"),
                        QVariantMap{{QStringLiteral("comments"),
                                     QVariantList{QVariantMap{{QStringLiteral("author"), QStringLiteral("A")},
                                                              {QStringLiteral("text"), QStringLiteral("hi")}}}},
                                    {QStringLiteral("more"), true}}, {});
    QCOMPARE(reply.value(QStringLiteral("info")).toList().size(), 1);
    QCOMPARE(reply.value(QStringLiteral("hasMore")).toBool(), true);

    // liked：数组直返
    reply = actionReply(QStringLiteral("getUserFavorites"), QVariantList{makeTrack()}, {});
    QCOMPARE(reply.value(QStringLiteral("info")).toList().size(), 1);

    // 歌词：info/translate
    reply = actionReply(QStringLiteral("getLyricInfo"),
                        QVariantMap{{QStringLiteral("lrc"), QStringLiteral("[00:01.00]One")}}, {});
    QCOMPARE(reply.value(QStringLiteral("info")).toList().size(), 1);
    QCOMPARE(reply.value(QStringLiteral("translate")).toList().size(), 0);
}

void TestUiApi::modelRoundTrip()
{
    OnlineListModel songsModel;
    songsModel.append(songs(QVariantList{makeTrack(), makeTrack(QStringLiteral("t2"), QStringLiteral("Song 2"))}));
    QCOMPARE(songsModel.rowCount(), 2);
    QVariantMap row = songsModel.get(0);
    QCOMPARE(row.value(QStringLiteral("title")).toString(), QStringLiteral("Song 1"));
    QCOMPARE(row.value(QStringLiteral("artist")).toString(), QStringLiteral("Singer"));
    QCOMPARE(row.value(QStringLiteral("cover")).toString(), QStringLiteral("https://img/al.png"));
    QCOMPARE(row.value(QStringLiteral("hash")).toString(), QStringLiteral("t1"));
    QCOMPARE(row.value(QStringLiteral("duration")).toLongLong(), qlonglong(12000));
    row = songsModel.get(1);
    QCOMPARE(row.value(QStringLiteral("title")).toString(), QStringLiteral("Song 2"));

    OnlineListModel cardModel;
    cardModel.append(playlists(QVariantList{makePlaylist()}));
    QCOMPARE(cardModel.rowCount(), 1);
    row = cardModel.get(0);
    QCOMPARE(row.value(QStringLiteral("title")).toString(), QStringLiteral("Favourites"));
    QCOMPARE(row.value(QStringLiteral("count")).toInt(), 7);

    OnlineListModel commentModel;
    commentModel.append(comments(QVariantList{QVariantMap{{QStringLiteral("author"), QStringLiteral("A")},
                                                          {QStringLiteral("text"), QStringLiteral("hi")},
                                                          {QStringLiteral("likes"), 1}}}));
    QCOMPARE(commentModel.get(0).value(QStringLiteral("content")).toString(), QStringLiteral("hi"));
}

void TestUiApi::catalogRefresh()
{
    TestCatalog catalog;
    catalog.refresh();
    QCOMPARE(catalog.sent.size(), 1);
    QCOMPARE(catalog.sent.first().method, QStringLiteral("api.sourceCatalog"));
    catalog.finishRpc(catalog.lastCall(), true, cannedCatalog(), QString(), QString());

    QCOMPARE(catalog.sources().size(), 2);
    QCOMPARE(catalog.sourceNames(), QStringList{QStringLiteral("Aurora Radio")});
    QCOMPARE(catalog.sourceIds(), QVariantList{QVariant(SourceFixture::id)});
    QCOMPARE(catalog.revision().toString(), QStringLiteral("digest-1"));
    QVERIFY(catalog.isEnabled(SourceFixture::id));
    QVERIFY(!catalog.isEnabled(QStringLiteral("satellite-remote")));
    QVERIFY(catalog.isSignedIn(SourceFixture::id) == false);
    QCOMPARE(catalog.sourceName(SourceFixture::id), QStringLiteral("Aurora Radio"));
    QCOMPARE(catalog.sourceInfo(QStringLiteral("satellite-remote")).value(QStringLiteral("playback")).toString(),
             QStringLiteral("remote"));
    QCOMPARE(catalog.navigationOf(SourceFixture::id).first().toMap()
                 .value(QStringLiteral("page")).toString(), QStringLiteral("discover"));

    QVERIFY(catalog.supports(SourceFixture::id, QStringLiteral("searchSongs")));
    QVERIFY(!catalog.supports(SourceFixture::id, QStringLiteral("getNewSongs")));
    QVERIFY(!catalog.supports(QStringLiteral("satellite-remote"), QStringLiteral("searchSongs"))); // 未启用
    // 歌手和专辑详情由 sourceInfo().exports 中的 artist/album 决定。
    // supports() 只检查应用动作名，不能用于判断详情能力。
    QVERIFY(catalog.sourceInfo(SourceFixture::id)
                .value(QStringLiteral("exports")).toStringList()
                .contains(QStringLiteral("artist")));
    QVERIFY(catalog.sourceInfo(SourceFixture::id)
                .value(QStringLiteral("exports")).toStringList()
                .contains(QStringLiteral("album")));
    QVERIFY(catalog.errorText(QStringLiteral("signIn"), SourceFixture::id)
                .contains(QStringLiteral("Aurora Radio")));
}

void TestUiApi::catalogRequestRoundTrip()
{
    TestCatalog catalog;
    QVariantMap args{{QStringLiteral("query"), QStringLiteral("hello")}};

    bool called = false;
    QString gotHash;
    catalog.request(SourceFixture::id, QStringLiteral("search"), args, 5000,
                    [&](const SourceCatalog::Reply &reply) {
                        called = true;
                        QVERIFY(reply.ok);
                        gotHash = reply.value.toMap().value(QStringLiteral("tracks"))
                                      .toList().first().toMap().value(QStringLiteral("id")).toString();
                    });
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceRequest"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("id")).toString(), SourceFixture::id);
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("method")).toString(), QStringLiteral("search"));
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("tracks"), QVariantList{makeTrack()}},
                                  {QStringLiteral("more"), false}},
                      QString(), QString());
    QVERIFY(called);
    QCOMPARE(gotHash, QStringLiteral("t1"));

    // 失败回包：code/message 透传
    bool failed = false;
    catalog.request(SourceFixture::id, QStringLiteral("search"), args, 5000,
                    [&](const SourceCatalog::Reply &reply) {
                        failed = !reply.ok && reply.code == QStringLiteral("signIn");
                    });
    catalog.finishRpc(catalog.lastCall(), false, QVariant{}, QStringLiteral("signIn"),
                      QStringLiteral("need login"));
    QVERIFY(failed);
}

void TestUiApi::suggestionRequest()
{
    TestCatalog catalog;
    QSignalSpy login(&catalog, &SourceCatalog::loginRequested);
    QString error;
    catalog.request(QStringLiteral("source"), QStringLiteral("suggest"),
                    {{QStringLiteral("query"), QStringLiteral("keyword")}}, 3000,
                    [&](const SourceCatalog::Reply &reply) { error = reply.code; });
    const auto params = catalog.sent.last().params;
    QCOMPARE(params.value(QStringLiteral("id")).toString(), QStringLiteral("source"));
    QCOMPARE(params.value(QStringLiteral("timeoutMs")).toInt(), 3000);
    catalog.finishRpc(catalog.lastCall(), false, QVariant{}, QStringLiteral("signIn"), {});
    QCOMPARE(error, QStringLiteral("signIn"));
    QVERIFY(login.isEmpty());
}

// 平台"喜欢"：like/isLiked 走 api.sourceRequest 透传（{method:"like",
// args:{id,on}} / {method:"isLiked", args:{ids}}），unsupported/signIn 错误
// 原样回给 QML；signIn 另经 finishRpc 契约映射自动发 loginRequested（登录引导）。
void TestUiApi::platformLike()
{
    TestCatalog catalog;

    const QString source = SourceFixture::id;
    const QString track = QStringLiteral("t1");
    const auto load = [&](const QStringList &exports, bool pending = false) {
        catalog.refresh();
        const QVariantMap info{{"id", source}, {"enabled", true}, {"exports", exports},
                               {"exportsPending", pending}, {"loggedIn", false}};
        catalog.finishRpc(catalog.lastCall(), true, QVariantMap{{"sources", QVariantList{info}}}, {}, {});
        catalog.sent.clear();
    };
    const auto account = [&](bool loggedIn) {
        catalog.onIpcEvent("api.sourceStateChanged",
                           QCborMap::fromVariantMap({{"id", source}, {"loggedIn", loggedIn}}));
    };
    QSignalSpy prompts(&catalog, &SourceCatalog::loginRequested);
    QSignalSpy changes(&catalog, &SourceCatalog::trackLikedChanged);
    SourceCatalog::Reply answer;
    const auto receive = [&](const SourceCatalog::Reply &r) { answer = r; };
    catalog.like(source, track, true, receive);
    QCOMPARE(answer.code, QStringLiteral("unavailable"));
    load({}, true);
    catalog.like(source, track, false, receive);
    QCOMPARE(answer.code, QStringLiteral("unavailable"));
    QVERIFY(catalog.sent.isEmpty());
    load({"signIn", "isLiked"});
    catalog.like(source, track, true, receive);
    QCOMPARE(answer.code, QStringLiteral("unsupported"));
    QVERIFY(catalog.sent.isEmpty());
    load({"like", "isLiked"}); // 未提供登录的音源可以自行管理喜欢。
    catalog.like(source, track, true, receive);
    QCOMPARE(catalog.sent.size(), 1);
    catalog.finishRpc(catalog.lastCall(), false, {}, "unsupported", {});
    load({"signIn", "account", "like", "isLiked"});
    catalog.isLiked(source, track, receive);
    QVERIFY(answer.ok && answer.value.toMap().contains(track) && !answer.value.toMap().value(track).toBool());
    QVERIFY(prompts.isEmpty());
    for (bool want : {true, false}) {
        catalog.like(source, track, want, receive);
        QVERIFY(!answer.ok);
        QCOMPARE(answer.code, QStringLiteral("signIn"));
    }
    QCOMPARE(prompts.size(), 2);
    QVERIFY(catalog.sent.isEmpty() && changes.isEmpty());
    account(true);
    catalog.isLiked(source, track, receive);
    QCOMPARE(catalog.sent.size(), 1);
    catalog.finishRpc(catalog.lastCall(), false, {}, "signIn", {});
    QCOMPARE(prompts.size(), 2); // 失效凭据的悬停回包也不弹登录。
    catalog.like(source, track, true, receive);
    QCOMPARE(catalog.sent.size(), 2);
    account(false);
    account(true);
    catalog.finishRpc(catalog.lastCall(), true, {}, {}, {});
    QVERIFY(changes.isEmpty()); // 旧账号的回包不能改变当前账号的爱心。

    // like(true) → 请求帧形状
    catalog.like(SourceFixture::id, QStringLiteral("t1"), true,
                 [](const SourceCatalog::Reply &) {});
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceRequest"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("id")).toString(),
             SourceFixture::id);
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("method")).toString(),
             QStringLiteral("like"));
    QVariantMap likeArgs = catalog.sent.last().params.value(QStringLiteral("args")).toMap();
    QCOMPARE(likeArgs.value(QStringLiteral("id")).toString(), QStringLiteral("t1"));
    QCOMPARE(likeArgs.value(QStringLiteral("on")).toBool(), true);

    // 成功回包 → ok
    bool addedOk = false;
    catalog.like(SourceFixture::id, QStringLiteral("t1"), false,
                 [&](const SourceCatalog::Reply &reply) { addedOk = reply.ok; });
    likeArgs = catalog.sent.last().params.value(QStringLiteral("args")).toMap();
    QCOMPARE(likeArgs.value(QStringLiteral("on")).toBool(), false); // on 翻转透传
    catalog.finishRpc(catalog.lastCall(), true, QVariantMap{}, QString(), QString());
    QVERIFY(addedOk);

    // 插件不支持 → unsupported 原样透传（QML 据此做每源一次性提示）
    bool unsupportedSeen = false;
    catalog.like(SourceFixture::id, QStringLiteral("t1"), true,
                 [&](const SourceCatalog::Reply &reply) {
                     unsupportedSeen = !reply.ok && reply.code == QStringLiteral("unsupported");
                 });
    catalog.finishRpc(catalog.lastCall(), false, QVariant{}, QStringLiteral("unsupported"),
                      QStringLiteral("the plugin has no like"));
    QVERIFY(unsupportedSeen);

    // isLiked → args {ids:[t1]}；回包 {id:bool} 映射可查单条状态
    bool askedOk = false;
    QVariant askedValue;
    catalog.isLiked(SourceFixture::id, QStringLiteral("t1"),
                    [&](const SourceCatalog::Reply &reply) {
                        askedOk = reply.ok;
                        askedValue = reply.value;
                    });
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceRequest"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("method")).toString(),
             QStringLiteral("isLiked"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("args")).toMap()
                 .value(QStringLiteral("ids")).toList().first().toString(),
             QStringLiteral("t1"));
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("t1"), true}}, QString(), QString());
    QVERIFY(askedOk);
    QCOMPARE(askedValue.toMap().value(QStringLiteral("t1")).toBool(), true);

    // 未登录 → code=signIn 经既有契约映射自动发 loginRequested（登录引导路径）
    QString loginId;
    connect(&catalog, &SourceCatalog::loginRequested, this,
            [&](const QString &id, const QString &) { loginId = id; });
    catalog.like(SourceFixture::id, QStringLiteral("t1"), true,
                 [](const SourceCatalog::Reply &) {});
    catalog.finishRpc(catalog.lastCall(), false, QVariant{}, QStringLiteral("signIn"),
                      QStringLiteral("need login"));
    QCOMPARE(loginId, SourceFixture::id);
}

// 首页内容假传输形状用例：home 回包（{title, sections:[{title,tracks,
// morePage}|{playlists}|{links}]}）经假传输 finishRpc 后形状完好上浮；
// SourceCatalog::callJs 经 toScriptValue 得到的 V4Sequence 支持 length 和下标，
// 但 Array.isArray 返回 false，调用 sections.map 前须先转换为数组。
void TestUiApi::sourceReplyListShapes()
{
    TestCatalog catalog;

    // (1) 假传输回包：home 三区块（tracks/playlists/links）完整上浮
    QVariant replyValue;
    catalog.request(SourceFixture::id, QStringLiteral("home"), {}, 5000,
                    [&](const SourceCatalog::Reply &r) { replyValue = r.value; });
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceRequest"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("method")).toString(),
             QStringLiteral("home"));
    const QVariantMap home{
        {QStringLiteral("title"), QStringLiteral("Aurora Sessions")},
        {QStringLiteral("sections"), QVariantList{
            QVariantMap{{QStringLiteral("title"), QStringLiteral("Daily picks")},
                        {QStringLiteral("morePage"), QStringLiteral("daily")},
                        {QStringLiteral("tracks"), QVariantList{makeTrack(QStringLiteral("t1")),
                                                                makeTrack(QStringLiteral("t2"))}}},
            QVariantMap{{QStringLiteral("title"), QStringLiteral("Playlists")},
                        {QStringLiteral("playlists"), QVariantList{makePlaylist()}}},
            QVariantMap{{QStringLiteral("title"), QStringLiteral("Explore")},
                        {QStringLiteral("links"), QVariantList{
                            QVariantMap{{QStringLiteral("title"), QStringLiteral("Charts")},
                                        {QStringLiteral("page"), QStringLiteral("charts")}}}}}}}};
    catalog.finishRpc(catalog.lastCall(), true, home, QString(), QString());
    const QVariantMap got = replyValue.toMap();
    QCOMPARE(got.value(QStringLiteral("title")).toString(), QStringLiteral("Aurora Sessions"));
    const QVariantList sections = got.value(QStringLiteral("sections")).toList();
    QCOMPARE(sections.size(), 3);
    QCOMPARE(sections.first().toMap().value(QStringLiteral("tracks")).toList().size(), 2);
    QCOMPARE(sections.first().toMap().value(QStringLiteral("morePage")).toString(),
             QStringLiteral("daily"));

    // (2) QML 视角哨兵：toScriptValue 后的 sections 是序列形状而非真数组
    // （若按 Array.isArray 门控会整包塌成单一空区块，页面只剩标题）。
    QJSEngine engine;
    const QJSValue jsSections = engine.toScriptValue(home).property(QStringLiteral("sections"));
    QCOMPARE(jsSections.property(QStringLiteral("length")).toInt(), 3);
    QCOMPARE(jsSections.property(0).property(QStringLiteral("title")).toString(),
             QStringLiteral("Daily picks"));
    if (!jsSections.isArray()) {
        // V4Sequence 形状：length/下标可用但 isArray 为 false
        QVERIFY(!jsSections.isArray());
    } else {
        QWARN("toScriptValue produced a real Array on this engine; "
              "the V4Sequence sentinel no longer applies");
    }

    // (3) 归一器入口的 asList 同款 coercion：压成真数组后 length/下标/.map
    // 可用——首页 sections>=1 且首区块条目数>0 断言的前提。
    const QJSValue asList = engine.evaluate(
        QStringLiteral("(v) => Array.isArray(v) ? v"
                       " : (v && typeof v === 'object' && typeof v.length === 'number'"
                       "     ? Array.from(v) : [])"));
    QVERIFY(asList.isCallable());
    const QJSValue coerced = asList.call(QJSValueList() << jsSections);
    QVERIFY(coerced.isArray());
    QCOMPARE(coerced.property(QStringLiteral("length")).toInt(), 3);
    QCOMPARE(coerced.property(0).property(QStringLiteral("tracks"))
                 .property(QStringLiteral("length")).toInt(), 2);

    // 裸数组（daily 等 tracks 顶层数组形状）与纯 map 的归类
    const QJSValue bare = engine.toScriptValue(QVariantList{makeTrack(QStringLiteral("t9"))});
    const QJSValue bareList = asList.call(QJSValueList() << bare);
    QVERIFY(bareList.isArray());
    QCOMPARE(bareList.property(QStringLiteral("length")).toInt(), 1);
    const QJSValue plainMap = engine.toScriptValue(
        QVariantMap{{QStringLiteral("title"), QStringLiteral("x")}});
    QCOMPARE(asList.call(QJSValueList() << plainMap).property(QStringLiteral("length")).toInt(), 0);

    // 行内歌手可点击：sourceRequest 回包透传不改写，曲目里嵌套的
    // artists[{id,name}] 序列在 QML asList 后逐项可读（id 供歌手链接用）
    const QJSValue bareArtists =
            asList.call(QJSValueList() << bareList.property(0)
                                                       .property(QStringLiteral("artists")));
    QVERIFY(bareArtists.isArray());
    QCOMPARE(bareArtists.property(QStringLiteral("length")).toInt(), 1);
    QCOMPARE(bareArtists.property(0).property(QStringLiteral("id")).toString(),
             QStringLiteral("a1"));
    QCOMPARE(bareArtists.property(0).property(QStringLiteral("name")).toString(),
             QStringLiteral("Singer"));
}

void TestUiApi::catalogEvents()
{
    TestCatalog catalog;
    catalog.refresh();
    catalog.finishRpc(catalog.lastCall(), true, cannedCatalog(), QString(), QString());

    catalog.signIn(SourceFixture::id);
    // 登录提示事件 → 信号 + 属性（QML 直接读 loginPromptId/Qr/Text）
    QString qr;
    connect(&catalog, &SourceCatalog::signInPrompt,
            this, [&](const QString &id, const QString &prompt, const QString &) {
                QCOMPARE(id, SourceFixture::id);
                qr = prompt;
            });
    catalog.onIpcEvent(QStringLiteral("api.sourceSignInPrompt"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("id"), SourceFixture::id},
                           {QStringLiteral("prompt"), QVariantMap{{QStringLiteral("call"), catalog.lastCall()},
                                                                  {QStringLiteral("qr"), QStringLiteral("https://qr/x")}}}}));
    QCOMPARE(qr, QStringLiteral("https://qr/x"));
    QCOMPARE(catalog.loginPromptId(), SourceFixture::id);
    QCOMPARE(catalog.loginPromptQr(), QStringLiteral("https://qr/x"));
    catalog.clearLoginPrompt();
    QCOMPARE(catalog.loginPromptId(), QString());
    QCOMPARE(catalog.loginPromptQr(), QString());

    // 登录态变化 → 信号 + 条目更新
    bool stateChanged = false;
    connect(&catalog, &SourceCatalog::signInStateChanged, this,
            [&](const QString &id, bool loggedIn, const QString &nickname, const QString &) {
                QCOMPARE(id, SourceFixture::id);
                QVERIFY(loggedIn);
                QCOMPARE(nickname, QStringLiteral("Demo"));
                stateChanged = true;
            });
    catalog.onIpcEvent(QStringLiteral("api.sourceStateChanged"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("id"), SourceFixture::id},
                           {QStringLiteral("loggedIn"), true},
                           {QStringLiteral("nickname"), QStringLiteral("Demo")}}));
    QVERIFY(stateChanged);
    QVERIFY(catalog.isSignedIn(SourceFixture::id));

    // 进度事件 → 信号（handle 缺省时落到最近的安装句柄）
    bool progressSeen = false;
    catalog.install(QStringLiteral("https://github.com/x/y")); // 记下安装句柄
    connect(&catalog, &SourceCatalog::progress, this,
            [&](const QString &handle, const QString &stage, int done, int total) {
                QCOMPARE(stage, QStringLiteral("download"));
                QCOMPARE(done, 1);
                QCOMPARE(total, 2);
                QVERIFY(!handle.isEmpty());
                progressSeen = true;
            });
    catalog.onIpcEvent(QStringLiteral("api.sourceInstallProgress"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("stage"), QStringLiteral("download")},
                           {QStringLiteral("done"), 1},
                           {QStringLiteral("total"), 2}}));
    QVERIFY(progressSeen);

    // 推送不得提前完成待处理的 RPC。
    bool okSeen = false;
    catalog.request(SourceFixture::id, QStringLiteral("search"), {}, 5000,
                    [&](const SourceCatalog::Reply &reply) { okSeen = reply.ok; });
    catalog.onIpcEvent(QStringLiteral("api.sourceResult"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("call"), catalog.lastCall()},
                           {QStringLiteral("ok"), true},
                           {QStringLiteral("value"), QVariantList{makeTrack()}}}));
    QVERIFY(!okSeen);
    catalog.onIpcEvent(QStringLiteral("unrelated.event"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("id"), catalog.lastCall()},
                           {QStringLiteral("data"), QVariantList{makeTrack()}}}));
    QVERIFY(!okSeen);
    catalog.finishRpc(catalog.lastCall(), true, QVariantList{makeTrack()}, {}, {});
    QVERIFY(okSeen);

    // sourceChanged 一律重拉（守护侧 setSetting 不变 revision，需覆盖设置回写）；
    // 0ms 定时器把连发的同帧广播合并成一次拉取
    const int pullsBefore = catalog.sent.size();
    catalog.onIpcEvent(QStringLiteral("api.sourceChanged"),
                       QCborMap::fromVariantMap(QVariantMap{{QStringLiteral("revision"), QStringLiteral("digest-1")}}));
    catalog.onIpcEvent(QStringLiteral("api.sourceChanged"),
                       QCborMap::fromVariantMap(QVariantMap{{QStringLiteral("revision"), QStringLiteral("digest-2")}}));
    QTRY_COMPARE(catalog.sent.size(), pullsBefore + 1); // 双广播合并为一次重拉
}

void TestUiApi::catalogTimeout()
{
    TestCatalog catalog;
    bool timedOut = false;
    catalog.request(SourceFixture::id, QStringLiteral("search"), {}, 20,
                    [&](const SourceCatalog::Reply &reply) {
                        timedOut = !reply.ok && reply.code == QStringLiteral("timeout");
                    });
    QTRY_VERIFY_WITH_TIMEOUT(timedOut, 2000);
}

void TestUiApi::catalogRequiresSelection()
{
    TestCatalog catalog;
    const auto load = [&catalog](const QVariantMap &snapshot) {
        catalog.refresh();
        catalog.finishRpc(catalog.lastCall(), true, snapshot, QString(), QString());
    };
    QSignalSpy changed(&catalog, &SourceCatalog::currentSourceIdChanged);
    QVERIFY(!catalog.ready());
    load({});
    QVERIFY(!catalog.ready());
    load({{QStringLiteral("sources"), QVariantList{}}});
    QVERIFY(catalog.ready());
    load(cannedCatalog());
    QCOMPARE(catalog.sourceIds().size(), 1);
    QVERIFY(catalog.currentSourceId().isEmpty());
    QCOMPARE(changed.count(), 0);

    // 刷新目录保留有效选择。回包缺少目录，不能清空选择。
    catalog.setCurrentSourceId(SourceFixture::id);
    load(cannedCatalog());
    load({});
    QCOMPARE(catalog.currentSourceId(), SourceFixture::id);
    QCOMPARE(changed.count(), 1);

    // 停用当前源、卸载当前源都不应回退到列表第一项。
    QVariantList rows = cannedCatalog().value(QStringLiteral("sources")).toList();
    QVariantMap first = rows.first().toMap();
    first.insert(QStringLiteral("enabled"), false);
    rows[0] = first;
    QVariantMap other = rows.last().toMap();
    other.insert(QStringLiteral("enabled"), true);
    rows[1] = other;
    load({{QStringLiteral("sources"), rows}});
    QVERIFY(catalog.currentSourceId().isEmpty());
    QCOMPARE(changed.count(), 2);
    catalog.setCurrentSourceId(other.value(QStringLiteral("id")).toString());
    load({{QStringLiteral("sources"), QVariantList{}}});
    load(cannedCatalog());
    QVERIFY(catalog.currentSourceId().isEmpty());
    QCOMPARE(changed.count(), 4);
}

void TestUiApi::transportRequestFrame()
{
    // 真传输往返（进程内）：默认 sendRpc 走 IpcClient::beginCall 标准请求帧，
    // 对端真 IpcServer 按守护进程 ApiRpcHandler 的形状应答——异步方法
    // sendResponse(id, result.ok, result{ok,value/error})，catalog 走 respondOk。
    // notify 帧不含传输 id，无法关联 id=0 的应答。
    const ProcessMode savedMode = processMode();
    setProcessMode(ProcessMode::UiClient);
    const QString serverName = QStringLiteral("wan-test-uirt-%1")
                                   .arg(QCoreApplication::applicationPid());
    IpcServer server;
    QVERIFY(server.start(serverName));
    QObject::connect(&server, &IpcServer::requestReceived, &server,
                     [&](QLocalSocket *client, qint64 id, const QString &method,
                         const QCborMap &params) {
                         if (method == QLatin1String("api.sourceCatalog")) {
                             server.sendResponse(client, id, true,
                                                 QCborMap::fromVariantMap(cannedCatalog()));
                             return;
                         }
                         if (method == QLatin1String("api.sourceRequest")) {
                             const auto p = params.toVariantMap();
                             const bool wantError =
                                 p.value(QStringLiteral("args")).toMap()
                                     .value(QStringLiteral("echo")).toString()
                                 == QLatin1String("fail");
                             QVariantMap result{
                                 {QStringLiteral("ok"), !wantError},
                                 {QStringLiteral("source"), p.value(QStringLiteral("id")).toString()},
                                 {QStringLiteral("method"), p.value(QStringLiteral("method")).toString()}};
                             if (wantError)
                                 result.insert(QStringLiteral("error"),
                                               QVariantMap{{QStringLiteral("code"),
                                                            QStringLiteral("signIn")},
                                                           {QStringLiteral("message"),
                                                            QStringLiteral("need login")}});
                             else
                                 result.insert(QStringLiteral("value"),
                                               QVariantMap{{QStringLiteral("answer"), 42}});
                             server.sendResponse(client, id, !wantError,
                                                 QCborMap::fromVariantMap(result));
                         }
                     });

    IpcClient *ipc = IpcClient::instance();
    QVERIFY(ipc->connectToServer(serverName, 2000));

    // 单例默认带真传输（processMode=UiClient 时挂 callFinished/eventReceived）
    SourceCatalog *catalog = SourceCatalog::instance();
    QVERIFY(catalog);

    // 目录往返：请求帧 → sendResponse → applyCatalog
    QSignalSpy changedSpy(catalog, &SourceCatalog::changed);
    catalog->refresh();
    QVERIFY(changedSpy.wait(2000));
    QCOMPARE(catalog->revision().toString(), QStringLiteral("digest-1"));
    QVERIFY(catalog->sourceIds().contains(SourceFixture::id));

    // sourceRequest 成功：payload.value 进 handler
    bool okSeen = false;
    catalog->request(SourceFixture::id, QStringLiteral("echo"),
                     {{QStringLiteral("echo"), QStringLiteral("ok")}}, 3000,
                     [&](const SourceCatalog::Reply &reply) {
                         okSeen = reply.ok
                             && reply.value.toMap().value(QStringLiteral("answer")).toInt() == 42;
                     });
    QTRY_VERIFY_WITH_TIMEOUT(okSeen, 2000);

    // sourceRequest 错误：error.{code,message} 上浮；code=signIn 触发 loginRequested
    bool loginAsked = false;
    connect(catalog, &SourceCatalog::loginRequested, this,
            [&](const QString &id, const QString &) {
                QCOMPARE(id, SourceFixture::id);
                loginAsked = true;
            });
    bool errSeen = false;
    catalog->request(SourceFixture::id, QStringLiteral("echo"),
                     {{QStringLiteral("echo"), QStringLiteral("fail")}}, 3000,
                     [&](const SourceCatalog::Reply &reply) {
                         errSeen = !reply.ok && reply.code == QLatin1String("signIn")
                             && reply.message == QLatin1String("need login");
                     });
    QTRY_VERIFY_WITH_TIMEOUT(errSeen, 2000);
    QTRY_VERIFY_WITH_TIMEOUT(loginAsked, 2000);

    // 事件通道：真传输下 api.sourceChanged 广播 → 触发重拉
    QSignalSpy changedSpy2(catalog, &SourceCatalog::changed);
    server.broadcastEvent(QStringLiteral("api.sourceChanged"),
                          QCborMap{{QStringLiteral("revision"), QStringLiteral("digest-2")}});
    QVERIFY(changedSpy2.wait(2000));

    ipc->disconnectFromServer();
    server.stop();
    setProcessMode(savedMode);
}

void TestUiApi::signInFlow()
{
    TestCatalog catalog;
    catalog.refresh();
    catalog.finishRpc(catalog.lastCall(), true, cannedCatalog(), QString(), QString());

    // signIn → 进行中态立即可观测（登录页转圈并绑定源）
    QVERIFY(!catalog.signingIn());
    catalog.signIn(SourceFixture::id);
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceSignIn"));
    QVERIFY(catalog.signingIn());
    QCOMPARE(catalog.signingInId(), SourceFixture::id);

    // 推送提示 → 属性先落地再发信号，QML 信号槽里读属性即可渲染
    QString promptSeen;
    connect(&catalog, &SourceCatalog::signInPrompt, this,
            [&](const QString &, const QString &qr, const QString &text) {
                promptSeen = catalog.loginPromptId() + QStringLiteral("|") + qr
                             + QStringLiteral("|") + text;
            });
    catalog.onIpcEvent(QStringLiteral("api.sourceSignInPrompt"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("id"), SourceFixture::id},
                           {QStringLiteral("prompt"),
                            QVariantMap{{QStringLiteral("call"), catalog.lastCall()},
                                        {QStringLiteral("text"), QStringLiteral("扫码")}}}}));
    QCOMPARE(promptSeen, SourceFixture::id + QStringLiteral("||扫码"));
    QCOMPARE(catalog.loginPromptText(), QStringLiteral("扫码"));

    // abortSignIn：清进行中态与提示；迟到的成功回包不再触发目录重拉
    const QString cancelled = catalog.lastCall();
    catalog.abortSignIn(SourceFixture::id);
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceAbortSignIn"));
    QCOMPARE(catalog.sent.last().params.value("signInCall").toString(), cancelled);
    QVERIFY(!catalog.signingIn());
    QVERIFY(catalog.loginPromptId().isEmpty());
    QVERIFY(catalog.loginPromptText().isEmpty());
    const QString abort = catalog.lastCall();
    catalog.signIn(SourceFixture::id);
    const int pullsAfterAbort = catalog.sent.size();
    const QString retry = catalog.lastCall();
    catalog.onIpcEvent(QStringLiteral("api.sourceSignInPrompt"),
                       QCborMap::fromVariantMap({{"id", SourceFixture::id},
                           {"prompt", QVariantMap{{"call", cancelled}, {"qr", "stale"}}}}));
    catalog.finishRpc(cancelled, true, QVariantMap{}, QString(), QString());
    catalog.finishRpc(abort, true, QVariantMap{}, QString(), QString());
    QVERIFY(catalog.signingIn());
    QVERIFY(catalog.loginPromptId().isEmpty());
    QCOMPARE(catalog.sent.size(), pullsAfterAbort);

    // 登录成功：退进行中态、清旧提示并重拉目录
    catalog.finishRpc(retry, true, QVariantMap{}, QString(), QString());
    QVERIFY(!catalog.signingIn());
    QVERIFY(catalog.loginPromptText().isEmpty());
    QVERIFY(catalog.sent.size() > pullsAfterAbort);

    // 失败且 code=signIn → loginRequested，reason 按源名插值可直显
    QString loginId;
    QString reason;
    connect(&catalog, &SourceCatalog::loginRequested, this,
            [&](const QString &id, const QString &why) {
                loginId = id;
                reason = why;
            });
    catalog.signIn(SourceFixture::id);
    catalog.finishRpc(catalog.lastCall(), false, QVariant{}, QStringLiteral("signIn"), QString());
    QVERIFY(!catalog.signingIn());
    QCOMPARE(loginId, SourceFixture::id);
    QCOMPARE(reason, QStringLiteral("Aurora Radio：请先登录"));

    // 任意 api.source* 回包 code=signIn 同样触发（契约错误映射）
    catalog.request(SourceFixture::id, QStringLiteral("liked"), {}, 5000,
                    [](const SourceCatalog::Reply &) {});
    catalog.finishRpc(catalog.lastCall(), false, QVariant{}, QStringLiteral("signIn"),
                      QStringLiteral("need login"));
    QCOMPARE(loginId, SourceFixture::id);
    QCOMPARE(reason, QStringLiteral("Aurora Radio：请先登录"));
}

void TestUiApi::webSignInAsk()
{
    TestCatalog catalog;
    QString askedId;
    QString askedUrl;
    connect(&catalog, &SourceCatalog::webSignInAsked, this,
            [&](const QString &id, const QString &url) {
                askedId = id;
                askedUrl = url;
            });

    // 事件落地为属性 + 信号（属性先行，QML 信号槽里读属性即可弹提示）
    catalog.onIpcEvent(QStringLiteral("api.sourceWebSignInAsk"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("id"), SourceFixture::id},
                           {QStringLiteral("requestId"), QStringLiteral("web-1")},
                           {QStringLiteral("url"), QStringLiteral("https://example.com/login")},
                           {QStringLiteral("cookies"), QString()},
                           {QStringLiteral("until"), QStringList{QStringLiteral("SESSDATA")}}}));
    QCOMPARE(catalog.webSignInAskId(), SourceFixture::id);
    QCOMPARE(catalog.webSignInAskUrl(), QStringLiteral("https://example.com/login"));
    QCOMPARE(askedId, SourceFixture::id);
    QCOMPARE(askedUrl, QStringLiteral("https://example.com/login"));

    // 取消 = 回传 api.sourceWebSignIn 错误应答并清空询问（插件等待立即结束）
    catalog.dismissWebSignIn();
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceWebSignIn"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("id")).toString(),
             SourceFixture::id);
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("requestId")).toString(),
             QStringLiteral("web-1"));
    QVERIFY(!catalog.sent.last().params.value(QStringLiteral("error")).toString().isEmpty());
    QVERIFY(catalog.webSignInAskId().isEmpty());
    QVERIFY(catalog.webSignInAskUrl().isEmpty());

    // 无询问时取消是空操作
    const int sentBefore = catalog.sent.size();
    catalog.dismissWebSignIn();
    QCOMPARE(catalog.sent.size(), sentBefore);

    // 新询问（新 requestId）覆盖旧值；同询问重复推送不重发信号
    catalog.onIpcEvent(QStringLiteral("api.sourceWebSignInAsk"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("id"), SourceFixture::id},
                           {QStringLiteral("requestId"), QStringLiteral("web-2")},
                           {QStringLiteral("url"), QStringLiteral("https://example.com/again")}}));
    QCOMPARE(catalog.webSignInAskId(), SourceFixture::id);
    QCOMPARE(catalog.webSignInAskUrl(), QStringLiteral("https://example.com/again"));
    QCOMPARE(askedId, SourceFixture::id);
    QCOMPARE(askedUrl, QStringLiteral("https://example.com/again"));
    catalog.onIpcEvent(QStringLiteral("api.sourceWebSignInAsk"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("id"), SourceFixture::id},
                           {QStringLiteral("requestId"), QStringLiteral("web-2")},
                           {QStringLiteral("url"), QStringLiteral("https://example.com/again")}}));
    QCOMPARE(catalog.webSignInAskUrl(), QStringLiteral("https://example.com/again"));

    // 缺 requestId 的事件忽略（无法回传应答的询问没有意义）
    catalog.onIpcEvent(QStringLiteral("api.sourceWebSignInAsk"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("id"), SourceFixture::id},
                           {QStringLiteral("url"), QStringLiteral("https://example.com/x")}}));
    QCOMPARE(catalog.webSignInAskUrl(), QStringLiteral("https://example.com/again"));
}

void TestUiApi::installStateMachine()
{
    TestCatalog catalog;
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QVERIFY(!catalog.installPending());

    bool installResult = false;
    QString finishedId;
    QVariant gotPermissions;
    connect(&catalog, &SourceCatalog::installFinished, this,
            [&](bool ok, const QString &id, const QVariant &permissions, const QString &) {
                installResult = ok;
                finishedId = id;
                gotPermissions = permissions;
            });

    // idle → fetching：发起安装立即置态
    catalog.install(QStringLiteral("https://github.com/x/y"));
    QCOMPARE(catalog.installState(), QStringLiteral("fetching"));

    // fetching → awaitingConfirm：守护侧终值 {ok,id,handle,permissions:{network,process}}
    // 不落地安装，停在确认态等 QML 确认（permissions 为对象形状）
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("id"), SourceFixture::id},
                                  {QStringLiteral("handle"), 42},
                                  {QStringLiteral("permissions"),
                                   QVariantMap{{QStringLiteral("network"),
                                                QStringList{QStringLiteral("api.example.com")}},
                                               {QStringLiteral("process"), QStringList{}}}}},
                      QString(), QString());
    QVERIFY(installResult);
    QCOMPARE(finishedId, SourceFixture::id);
    QCOMPARE(catalog.installState(), QStringLiteral("awaitingConfirm"));
    QVERIFY(catalog.installPending());
    QCOMPARE(gotPermissions.toMap().value(QStringLiteral("network")).toList().first().toString(),
             QStringLiteral("api.example.com"));
    QCOMPARE(catalog.pendingPermissions().toMap()
                 .value(QStringLiteral("network")).toList().size(), 1);

    // awaitingConfirm → installing：确认按守护侧读法发 int handle（不再发 input）
    catalog.confirmInstall();
    QCOMPARE(catalog.installState(), QStringLiteral("installing"));
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceConfirmInstall"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("handle")).toInt(), 42);
    QVERIFY(!catalog.sent.last().params.contains(QStringLiteral("input")));

    // installing → idle：确认成功后清 pending 并重拉目录
    const int pullsBefore = catalog.sent.size();
    catalog.finishRpc(catalog.lastCall(), true, QVariantMap{{QStringLiteral("ok"), true}},
                      QString(), QString());
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QVERIFY(!catalog.installPending());
    QVERIFY(!catalog.pendingPermissions().isValid());
    QVERIFY(catalog.sent.size() > pullsBefore);

    // idle 下 confirmInstall 是空操作（防 QML 误触重发确认）
    const int pullsIdle = catalog.sent.size();
    catalog.confirmInstall();
    QCOMPARE(catalog.sent.size(), pullsIdle);

    // fetching → idle：失败终值回 idle，installFinished(ok=false)
    catalog.install(QStringLiteral("bad"));
    QCOMPARE(catalog.installState(), QStringLiteral("fetching"));
    installResult = true;
    catalog.finishRpc(catalog.lastCall(), false, QVariant{}, QStringLiteral("engine"),
                      QStringLiteral("boom"));
    QVERIFY(!installResult);
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QVERIFY(!catalog.installPending());

    // 无句柄的安装结果不能冒充成功。
    const auto beforeMalformed = catalog.sent.size();
    installResult = true;
    catalog.install(QStringLiteral("https://github.com/a/b"));
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("id"), SourceFixture::id}}, QString(),
                      QString());
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QCOMPARE(catalog.sent.size(), beforeMalformed + 1);
    QVERIFY(!installResult);

    // awaitingConfirm → discard：句柄回传守护侧放弃安装，迟到的终值不再处理
    catalog.install(QStringLiteral("https://github.com/c/d"));
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("id"), SourceFixture::id},
                                  {QStringLiteral("handle"), 43},
                                  {QStringLiteral("permissions"),
                                   QVariantMap{{QStringLiteral("network"), QStringList{}}}}},
                      QString(), QString());
    QCOMPARE(catalog.installState(), QStringLiteral("awaitingConfirm"));
    catalog.discardInstall();
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QVERIFY(!catalog.installPending());
    QVERIFY(!catalog.pendingPermissions().isValid());
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceDiscardInstall"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("handle")).toInt(), 43);
    const int pullsDiscard = catalog.sent.size();
    installResult = false; // 迟到终值若误发 installFinished 会翻回 true
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("id"), SourceFixture::id},
                                  {QStringLiteral("handle"), 43},
                                  {QStringLiteral("permissions"),
                                   QVariantMap{{QStringLiteral("network"), QStringList{}}}}},
                      QString(), QString());
    QCOMPARE(catalog.sent.size(), pullsDiscard); // 作废回包不重拉
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QVERIFY(!installResult); // 迟到终值没有再发 installFinished

    // 新安装取代旧确认：旧回包按 input 判旧，不污染新状态机
    catalog.install(QStringLiteral("https://github.com/e/f"));
    const QString supersededCall = catalog.lastCall();
    catalog.install(QStringLiteral("https://github.com/g/h"));
    QVERIFY(supersededCall != catalog.lastCall());
    QCOMPARE(catalog.installState(), QStringLiteral("fetching"));
    installResult = false;
    catalog.finishRpc(supersededCall, true,
                      QVariantMap{{QStringLiteral("id"), SourceFixture::id},
                                  {QStringLiteral("handle"), 44},
                                  {QStringLiteral("permissions"),
                                   QVariantMap{{QStringLiteral("network"), QStringList{}}}}},
                      QString(), QString());
    QCOMPARE(catalog.installState(), QStringLiteral("fetching")); // 仍是新安装的 fetching
    QVERIFY(!catalog.installPending());
}

// checkUpdates 解包守护侧 {ok,updates:[...]} 信封
void TestUiApi::checkUpdatesUnpack()
{
    TestCatalog catalog;
    QVariantMap result;
    catalog.checkUpdates([&](const SourceCatalog::Reply &reply) {
        result = {{QStringLiteral("ok"), reply.ok},
                  {QStringLiteral("updates"), catalog.updateRows(reply.value)}};
    });
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceCheckUpdates"));
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("ok"), true},
                                  {QStringLiteral("updates"),
                                   QVariantList{
                                       // 有新版本：守护侧行是 {id,name,version,repo,new}
                                       QVariantMap{{QStringLiteral("id"), SourceFixture::id},
                                                   {QStringLiteral("name"), QStringLiteral("Aurora Radio")},
                                                   {QStringLiteral("version"), QStringLiteral("1.0")},
                                                   {QStringLiteral("repo"), SourceFixture::repository},
                                                   {QStringLiteral("new"), QStringLiteral("2.0")}},
                                       // 检查失败：{id,...,error:kind,message}
                                       QVariantMap{{QStringLiteral("id"), QStringLiteral("satellite-remote")},
                                                   {QStringLiteral("name"), QStringLiteral("X")},
                                                   {QStringLiteral("version"), QStringLiteral("1.0")},
                                                   {QStringLiteral("repo"), QStringLiteral("a/x")},
                                                   {QStringLiteral("error"), QStringLiteral("RateLimited")},
                                                   {QStringLiteral("message"), QStringLiteral("限额")}},
                                       // 已是最新：仅基础字段
                                       QVariantMap{{QStringLiteral("id"), QStringLiteral("stable-radio")},
                                                   {QStringLiteral("name"), QStringLiteral("Y")},
                                                   {QStringLiteral("version"), QStringLiteral("3.0")},
                                                   {QStringLiteral("repo"), QStringLiteral("a/y")}}}}},
                      QString(), QString());
    QVERIFY(result.value(QStringLiteral("ok")).toBool());
    const QVariantList updates = result.value(QStringLiteral("updates")).toList();
    QCOMPARE(updates.size(), 3);
    // new → newVersion（QML 行内"更新到 vX"读法）
    QCOMPARE(updates.at(0).toMap().value(QStringLiteral("newVersion")).toString(),
             QStringLiteral("2.0"));
    // error 行优先取 message 当文案
    QCOMPARE(updates.at(1).toMap().value(QStringLiteral("error")).toString(),
             QStringLiteral("限额"));
    // 已是最新行不带 newVersion
    QVERIFY(!updates.at(2).toMap().contains(QStringLiteral("newVersion")));

    // 非当前格式的裸数组不能产生可更新记录。
    catalog.checkUpdates([&](const SourceCatalog::Reply &reply) {
        result = {{QStringLiteral("ok"), reply.ok},
                  {QStringLiteral("updates"), catalog.updateRows(reply.value)}};
    });
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantList{QVariantMap{{QStringLiteral("id"), SourceFixture::id},
                                               {QStringLiteral("new"), QStringLiteral("9.9")}}},
                      QString(), QString());
    QVERIFY(result.value(QStringLiteral("updates")).toList().isEmpty());
}

// update 需确认时置 awaitingConfirm 复用安装确认弹窗（确认按 handle 发）
void TestUiApi::updateConfirmFlow()
{
    TestCatalog catalog;
    catalog.refresh();
    catalog.finishRpc(catalog.lastCall(), true, cannedCatalog(), QString(), QString());

    // 需确认的更新：终值 {ok,id,permissions,handle,needsConfirm:true} → awaitingConfirm
    bool updateOk = false;
    QString updateId;
    connect(&catalog, &SourceCatalog::installFinished, this,
            [&](bool ok, const QString &id, const QVariant &, const QString &) {
                updateOk = ok;
                updateId = id;
            });
    catalog.update(SourceFixture::id);
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceUpdate"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("id")).toString(),
             SourceFixture::id);
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("ok"), true},
                                  {QStringLiteral("id"), SourceFixture::id},
                                  {QStringLiteral("handle"), 45},
                                  {QStringLiteral("needsConfirm"), true},
                                  {QStringLiteral("permissions"),
                                   QVariantMap{{QStringLiteral("process"),
                                                QStringList{QStringLiteral("ffmpeg")}}}}},
                      QString(), QString());
    QCOMPARE(catalog.installState(), QStringLiteral("awaitingConfirm"));
    QVERIFY(catalog.installPending());
    QVERIFY(updateOk);
    QCOMPARE(updateId, SourceFixture::id);
    QCOMPARE(catalog.pendingPermissions().toMap()
                 .value(QStringLiteral("process")).toList().first().toString(),
             QStringLiteral("ffmpeg"));

    // 确认沿用安装路径：api.sourceConfirmInstall {handle}
    catalog.confirmInstall();
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.sourceConfirmInstall"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("handle")).toInt(), 45);
    const int pullsBefore = catalog.sent.size();
    catalog.finishRpc(catalog.lastCall(), true, QVariantMap{{QStringLiteral("ok"), true}},
                      QString(), QString());
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QVERIFY(catalog.sent.size() > pullsBefore); // 确认成功重拉目录

    // 无需确认的更新直接落地：只重拉目录，不进确认态
    catalog.update(SourceFixture::id);
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("ok"), true},
                                  {QStringLiteral("id"), SourceFixture::id}},
                      QString(), QString());
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QVERIFY(!catalog.installPending());

    // 更新失败：报错并重拉
    const int pullsFail = catalog.sent.size();
    catalog.update(SourceFixture::id);
    catalog.finishRpc(catalog.lastCall(), false, QVariant{}, QStringLiteral("engine"),
                      QStringLiteral("boom"));
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QVERIFY(catalog.sent.size() > pullsFail);
}

// 目录源信息的 playback 字段 → playbackRemote 标志与切换信号
void TestUiApi::remoteFlagFromCatalog()
{
    TestCatalog catalog;
    catalog.refresh();
    catalog.finishRpc(catalog.lastCall(), true, cannedCatalog(), QString(), QString());

    RemotePlaybackBinding binding;
    binding.setCatalog(&catalog);
    binding.setSourceIds(QHash<int, QString>{{11, SourceFixture::id},
                                             {22, QStringLiteral("satellite-remote")}});
    QSignalSpy spy(&binding, &RemotePlaybackBinding::playbackRemoteChanged);

    // 目录推导：stream 源 → false；换到 remote 源 → 翻转并只发一次信号
    binding.setSongSource(11);
    QVERIFY(!binding.playbackRemote());
    binding.setSongSource(22);
    QVERIFY(binding.playbackRemote());
    QCOMPARE(spy.count(), 1);
    binding.setSongSource(11);
    QVERIFY(!binding.playbackRemote());
    QCOMPARE(spy.count(), 2);

    // 播放中的源优先于选中源（Playback.musicSource 等价钩子）；-1 回落 songSource
    binding.setPlayingSource(22);
    QVERIFY(binding.playbackRemote());
    QCOMPARE(spy.count(), 3);
    binding.setPlayingSource(-1);
    QVERIFY(!binding.playbackRemote());
    QCOMPARE(spy.count(), 4);

    // 目录刷新把当前源的 playback 由 stream 改为 remote → 标志跟随（重渲染信号）
    QVariantMap flipped = cannedCatalog();
    QVariantList sources = flipped.value(QStringLiteral("sources")).toList();
    QVariantMap firstSource = sources.first().toMap();
    firstSource.insert(QStringLiteral("playback"), QStringLiteral("remote"));
    sources[0] = firstSource;
    flipped.insert(QStringLiteral("sources"), sources);
    const int before = spy.count();
    catalog.refresh();
    catalog.finishRpc(catalog.lastCall(), true, flipped, QString(), QString());
    QVERIFY(binding.playbackRemote()); // 当前 songSource=11
    QCOMPARE(spy.count(), before + 1);

    // 目录中已消失的源不应继续沿用旧的远程标志。
    binding.setSourceIds({});
    QVERIFY(!binding.playbackRemote());
    QCOMPARE(spy.count(), before + 2);
}

// remote 命令按契约走 playback.remote* notify（传输缝隙捕获断言字段名）
void TestUiApi::remoteCommands()
{
    TestBinding binding;
    binding.remoteSeek(1500);
    binding.remoteVolume(40);
    binding.remotePlay(QVariantList{QStringLiteral("t1"), QStringLiteral("t2")}, 1, 500);
    binding.remotePause();
    binding.remoteResume();
    binding.remoteUseDevice(QStringLiteral("dev-9"));

    QCOMPARE(binding.commands.size(), 6);
    QCOMPARE(binding.commands.at(0).method, QStringLiteral("playback.remoteSeek"));
    QCOMPARE(binding.commands.at(0).payload.value(QStringLiteral("position")).toInteger(),
             qlonglong(1500));
    QCOMPARE(binding.commands.at(1).method, QStringLiteral("playback.remoteVolume"));
    QCOMPARE(binding.commands.at(1).payload.value(QStringLiteral("percent")).toInteger(),
             qlonglong(40));
    QCOMPARE(binding.commands.at(2).method, QStringLiteral("playback.remotePlay"));
    QCOMPARE(binding.commands.at(2).payload.value(QStringLiteral("ids")).toArray().size(), 2);
    QCOMPARE(binding.commands.at(2).payload.value(QStringLiteral("ids")).toArray().at(0).toString(),
             QStringLiteral("t1"));
    QCOMPARE(binding.commands.at(2).payload.value(QStringLiteral("start")).toInteger(),
             qlonglong(1));
    QCOMPARE(binding.commands.at(2).payload.value(QStringLiteral("position")).toInteger(),
             qlonglong(500));
    QCOMPARE(binding.commands.at(3).method, QStringLiteral("playback.remotePause"));
    QVERIFY(binding.commands.at(3).payload.isEmpty());
    QCOMPARE(binding.commands.at(4).method, QStringLiteral("playback.remoteResume"));
    QCOMPARE(binding.commands.at(5).method, QStringLiteral("playback.remoteUse"));
    QCOMPARE(binding.commands.at(5).payload.value(QStringLiteral("device")).toString(),
             QStringLiteral("dev-9"));
}

// 快照/positionTick 透传的 remote 状态流与换源作废
void TestUiApi::remoteSnapshotFlow()
{
    TestBinding binding;
    QSignalSpy flagSpy(&binding, &RemotePlaybackBinding::playbackRemoteChanged);
    QSignalSpy devicesSpy(&binding, &RemotePlaybackBinding::remoteDevicesChanged);
    QSignalSpy stateSpy(&binding, &RemotePlaybackBinding::remoteStateChanged);

    // 快照透传：remote 标志 + 设备列表 + 会话状态
    binding.applySnapshot(QCborMap::fromVariantMap(QVariantMap{
        {QStringLiteral("remote"), true},
        {QStringLiteral("remoteDevices"),
         QVariantList{QVariantMap{{QStringLiteral("id"), QStringLiteral("d1")},
                                  {QStringLiteral("name"), QStringLiteral("客厅")}}}},
        {QStringLiteral("remoteState"),
         QVariantMap{{QStringLiteral("playing"), true},
                     {QStringLiteral("trackId"), QStringLiteral("t9")},
                     {QStringLiteral("position"), 1000},
                     {QStringLiteral("duration"), 200000},
                     {QStringLiteral("volume"), 40},
                     {QStringLiteral("device"), QStringLiteral("d1")}}}}));
    QVERIFY(binding.playbackRemote());
    QCOMPARE(flagSpy.count(), 1);
    QCOMPARE(binding.remoteDevices().size(), 1);
    QCOMPARE(devicesSpy.count(), 1);
    QCOMPARE(binding.remoteState().value(QStringLiteral("trackId")).toString(),
             QStringLiteral("t9"));
    QCOMPARE(binding.remoteState().value(QStringLiteral("position")).toLongLong(),
             qlonglong(1000));
    QCOMPARE(stateSpy.count(), 1);

    // positionTick 注入：remote 生效时合并进 remoteState
    binding.applyPositionTick(QCborMap::fromVariantMap(QVariantMap{
        {QStringLiteral("position"), 1500},
        {QStringLiteral("duration"), 200000},
        {QStringLiteral("playing"), true}}));
    QCOMPARE(binding.remoteState().value(QStringLiteral("position")).toLongLong(),
             qlonglong(1500));
    QCOMPARE(stateSpy.count(), 2);

    // 换到本地源：快照不带 remote 段 → 标志翻回 false、会话状态清空（设备保留）
    binding.applySnapshot(QCborMap::fromVariantMap(
        QVariantMap{{QStringLiteral("musicSource"), 11}}));
    QVERIFY(!binding.playbackRemote());
    QCOMPARE(flagSpy.count(), 2);
    QVERIFY(binding.remoteState().isEmpty());
    QCOMPARE(binding.remoteDevices().size(), 1);
    QCOMPARE(stateSpy.count(), 3); // 清空也发 remoteStateChanged

    // 本地 tick 不再污染 remoteState
    binding.applyPositionTick(QCborMap::fromVariantMap(
        QVariantMap{{QStringLiteral("position"), 9999}}));
    QCOMPARE(stateSpy.count(), 3);

    // daemon 显式 remote:false / true 同样驱动标志
    binding.applySnapshot(QCborMap::fromVariantMap(QVariantMap{
        {QStringLiteral("remote"), true},
        {QStringLiteral("remoteState"),
         QVariantMap{{QStringLiteral("position"), 10}}}}));
    QVERIFY(binding.playbackRemote());
    QCOMPARE(flagSpy.count(), 3);
    QCOMPARE(binding.remoteState().value(QStringLiteral("position")).toLongLong(),
             qlonglong(10));
    binding.applySnapshot(QCborMap::fromVariantMap(
        QVariantMap{{QStringLiteral("remote"), false}}));
    QVERIFY(!binding.playbackRemote());
    QCOMPARE(flagSpy.count(), 4);
    QVERIFY(binding.remoteState().isEmpty());
    QCOMPARE(stateSpy.count(), 5);
}

// ============ 歌词界面（api.extension*）============

// 目录解析：内置与已安装界面，选中状态和市场配置。
void TestUiApi::extensionCatalogParse()
{
    TestExtensionCatalog catalog;
    catalog.refresh();
    QCOMPARE(catalog.sent.size(), 1);
    QCOMPARE(catalog.sent.first().method, QStringLiteral("api.extensionCatalog"));
    catalog.finishRpc(catalog.lastCall(), true, cannedExtensionCatalog(), QString(), QString());

    QCOMPARE(catalog.lyrics().size(), 2);
    QCOMPARE(catalog.lyrics().first().toMap().value(QStringLiteral("id")).toString(),
             QStringLiteral("builtin.default"));
    QCOMPARE(catalog.lyricsId(), QStringLiteral("lyrix"));
    QCOMPARE(catalog.revision().toString(), QStringLiteral("ext-digest-1"));
    QCOMPARE(catalog.server(), QStringLiteral("http://8.133.18.144/"));
    QCOMPARE(catalog.defaultServer(), QStringLiteral("http://8.133.18.144/"));

    QCOMPARE(catalog.selectedLyrics().value("name").toString(), QStringLiteral("Lyrix"));
    const QVariantMap lyrix = catalog.lyricInfo(QStringLiteral("lyrix"));
    QCOMPARE(lyrix.value(QStringLiteral("enabled")).toBool(), true); // 选中态镜像在 enabled
    QVERIFY(catalog.lyricInfo(QStringLiteral("builtin.default"))
                .value(QStringLiteral("builtin")).toBool());
    QVERIFY(catalog.lyricInfo(QStringLiteral("gone")).isEmpty());
}

// 不可选的插件不得替换当前歌词界面，错误上浮后重新拉取。
void TestUiApi::extensionSelectionRejected()
{
    TestExtensionCatalog catalog;
    catalog.refresh();
    catalog.finishRpc(catalog.lastCall(), true, cannedExtensionCatalog(), {}, {});
    QSignalSpy prompts(&catalog, &ExtensionCatalog::prompt);
    catalog.selectLyrics(QStringLiteral("unknown"));
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.extensionSelectLyrics"));
    catalog.finishRpc(catalog.lastCall(), false, {}, {}, QStringLiteral("no such lyrics extension"));
    QCOMPARE(prompts.count(), 1);
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.extensionCatalog"));
    QCOMPARE(catalog.lyricsId(), QStringLiteral("lyrix"));
    catalog.finishRpc(catalog.lastCall(), true, cannedExtensionCatalog(), {}, {});
    QCOMPARE(catalog.selectedLyrics().value("id").toString(), QStringLiteral("lyrix"));
}

// 歌词选择：单选 RPC + 卸载选中的歌词插件回退 builtin（目录重拉体现）。
void TestUiApi::extensionLyricsSelection()
{
    TestExtensionCatalog catalog;
    catalog.refresh();
    catalog.finishRpc(catalog.lastCall(), true, cannedExtensionCatalog(), QString(), QString());

    catalog.selectLyrics(QStringLiteral("builtin.default"));
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.extensionSelectLyrics"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("id")).toString(),
             QStringLiteral("builtin.default"));
    const int pulls = catalog.sent.size();
    catalog.finishRpc(catalog.lastCall(), true, QVariantMap{{QStringLiteral("ok"), true}},
                      QString(), QString());
    QTRY_COMPARE(catalog.sent.size(), pulls + 1);

    // 守护侧回退：卸载选中歌词 → changed 重拉 → lyricsId 落回 builtin.default
    catalog.uninstall(QStringLiteral("lyrix"));
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.extensionUninstall"));
    catalog.finishRpc(catalog.lastCall(), true, QVariantMap{{QStringLiteral("ok"), true}},
                      QString(), QString());
    QVariantMap fallback = cannedExtensionCatalog();
    QVariantList lyrics = fallback.value(QStringLiteral("lyrics")).toList();
    lyrics.removeLast();
    for (int i = 0; i < lyrics.size(); ++i) {
        QVariantMap row = lyrics.at(i).toMap();
        row.insert(QStringLiteral("enabled"),
                   row.value(QStringLiteral("id")).toString() == QLatin1String("builtin.default"));
        lyrics[i] = row;
    }
    fallback.insert(QStringLiteral("lyrics"), lyrics);
    fallback.insert(QStringLiteral("lyricsId"), QStringLiteral("builtin.default"));
    catalog.finishRpc(catalog.sent.last().params.value(QStringLiteral("call")).toString(), true,
                      fallback, QString(), QString());
    QCOMPARE(catalog.lyricsId(), QStringLiteral("builtin.default"));
    QVERIFY(catalog.lyricInfo(QStringLiteral("builtin.default"))
                .value(QStringLiteral("enabled")).toBool());
}

// 市场列表：请求帧、items/server/error 落地属性、marketBusy 镜像、错误态。
void TestUiApi::extensionMarket()
{
    TestExtensionCatalog catalog;
    QSignalSpy busySpy(&catalog, &ExtensionCatalog::marketBusyChanged);
    QSignalSpy marketSpy(&catalog, &ExtensionCatalog::marketChanged);

    bool listed = false;
    catalog.marketList([&](const ExtensionCatalog::Reply &reply) { listed = reply.ok; });
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.extensionMarketList"));
    QVERIFY(catalog.marketBusy());
    QCOMPARE(busySpy.count(), 1);

    const QVariantMap marketReply{
        {QStringLiteral("ok"), true},
        {QStringLiteral("items"),
         QVariantList{QVariantMap{{QStringLiteral("id"), QStringLiteral("example")},
                                  {QStringLiteral("name"), QStringLiteral("歌词界面示例")},
                                  {QStringLiteral("version"), QStringLiteral("1.1.0")},
                                  {QStringLiteral("type"), QStringLiteral("lyrics")},
                                  {QStringLiteral("installed"), true},
                                  {QStringLiteral("localVersion"), QStringLiteral("1.0.0")},
                                  {QStringLiteral("updatable"), true}}}},
        {QStringLiteral("server"), QStringLiteral("http://8.133.18.144/")}};
    catalog.finishRpc(catalog.lastCall(), true, marketReply, QString(), QString());
    QVERIFY(listed);
    QVERIFY(!catalog.marketBusy());
    QCOMPARE(busySpy.count(), 2);
    QCOMPARE(marketSpy.count(), 1);
    QCOMPARE(catalog.marketItems().size(), 1);
    QCOMPARE(catalog.marketItems().first().toMap().value(QStringLiteral("updatable")).toBool(),
             true);
    QCOMPARE(catalog.marketError(), QString());

    // 错误态：ok=true 但 error 字段非空 = 守护侧拉索引失败 → marketError
    catalog.marketList(ExtensionCatalog::ReplyHandler{});
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("ok"), true},
                                  {QStringLiteral("items"), QVariantList{}},
                                  {QStringLiteral("error"),
                                   QStringLiteral("索引下载失败：404")}},
                      QString(), QString());
    QVERIFY(catalog.marketItems().isEmpty());
    QCOMPARE(catalog.marketError(), QStringLiteral("索引下载失败：404"));

    // 服务器编辑：SetServer {url}，空串恢复默认，成功刷新目录带回新值
    catalog.setServer(QStringLiteral("http://mirror.local/"));
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.extensionSetServer"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("url")).toString(),
             QStringLiteral("http://mirror.local/"));
    catalog.finishRpc(catalog.lastCall(), true, QVariantMap{{QStringLiteral("ok"), true}},
                      QString(), QString());
    const QString refreshCall = catalog.sent.last().params.value(QStringLiteral("call")).toString();
    QVariantMap updated = cannedExtensionCatalog();
    updated.insert(QStringLiteral("server"), QStringLiteral("http://mirror.local/"));
    catalog.finishRpc(refreshCall, true, updated, QString(), QString());
    QCOMPARE(catalog.server(), QStringLiteral("http://mirror.local/"));
}

// 安装流（zip/文件夹 + 市场安装共用状态机）：installing → 进度事件 →
// 终值 {ok, id?, error?} → 收口回 idle；新安装取代旧装时迟到终值作废。
void TestUiApi::extensionInstallFlow()
{
    TestExtensionCatalog catalog;
    QSignalSpy stateSpy(&catalog, &ExtensionCatalog::installStateChanged);

    catalog.install(QStringLiteral("/tmp/example.zip"));
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.extensionInstall"));
    QCOMPARE(catalog.installState(), QStringLiteral("installing"));
    QCOMPARE(stateSpy.count(), 1);

    // 进度事件透传（api.extensionProgress {id,stage,done,total}）
    bool progressSeen = false;
    connect(&catalog, &ExtensionCatalog::progress, this,
            [&](const QString &id, const QString &stage, int done, int total) {
                QCOMPARE(id, QStringLiteral("example"));
                QCOMPARE(stage, QStringLiteral("download"));
                QCOMPARE(done, 1);
                QCOMPARE(total, 2);
                progressSeen = true;
            });
    catalog.onIpcEvent(QStringLiteral("api.extensionProgress"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("id"), QStringLiteral("example")},
                           {QStringLiteral("stage"), QStringLiteral("download")},
                           {QStringLiteral("done"), 1},
                           {QStringLiteral("total"), 2}}));
    QVERIFY(progressSeen);

    // 成功终值 {ok, id} → installFinished + 状态回 idle + 重拉
    QSignalSpy finishedSpy(&catalog, &ExtensionCatalog::installFinished);
    const QString installCall = catalog.lastCall();
    const int pulls = catalog.sent.size();
    catalog.finishRpc(installCall, true,
                      QVariantMap{{QStringLiteral("ok"), true},
                                  {QStringLiteral("id"), QStringLiteral("example")}},
                      QString(), QString());
    QCOMPARE(stateSpy.count(), 2);
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(finishedSpy.at(0).at(1).toString(), QStringLiteral("example"));
    QTRY_COMPARE(catalog.sent.size(), pulls + 1);

    // 失败终值：{ok:false,error} → 文案上浮，状态回 idle
    catalog.marketInstall(QStringLiteral("example"));
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.extensionMarketInstall"));
    QCOMPARE(catalog.sent.last().params.value(QStringLiteral("id")).toString(),
             QStringLiteral("example"));
    catalog.finishRpc(catalog.lastCall(), true,
                      QVariantMap{{QStringLiteral("ok"), false},
                                  {QStringLiteral("error"), QStringLiteral("sha256 不匹配")}},
                      QString(), QString());
    QCOMPARE(catalog.installState(), QStringLiteral("idle"));
    QCOMPARE(finishedSpy.count(), 2);
    QCOMPARE(finishedSpy.at(1).at(2).toString(), QStringLiteral("sha256 不匹配"));

    // 新安装取代旧装：旧装迟到终值按句柄作废，不收口新装状态
    catalog.install(QStringLiteral("/tmp/a.zip"));
    const QString staleCall = catalog.lastCall();
    catalog.install(QStringLiteral("/tmp/b.zip"));
    QVERIFY(catalog.installState() == QStringLiteral("installing"));
    catalog.finishRpc(staleCall, true,
                      QVariantMap{{QStringLiteral("ok"), true},
                                  {QStringLiteral("id"), QStringLiteral("a")}},
                      QString(), QString());
    QCOMPARE(catalog.installState(), QStringLiteral("installing")); // 未被旧终值收口
    QCOMPARE(finishedSpy.count(), 2);
}

// 事件通道：api.extensionChanged 0ms 合并连发广播；Rescan 请求帧。
void TestUiApi::extensionEventsAndMerge()
{
    TestExtensionCatalog catalog;
    catalog.rescan();
    QCOMPARE(catalog.sent.last().method, QStringLiteral("api.extensionRescan"));

    // 连发两帧 changed → 合并为一次重拉
    const int pulls = catalog.sent.size();
    catalog.onIpcEvent(QStringLiteral("api.extensionChanged"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("revision"), QStringLiteral("d1")}}));
    catalog.onIpcEvent(QStringLiteral("api.extensionChanged"),
                       QCborMap::fromVariantMap(QVariantMap{
                           {QStringLiteral("revision"), QStringLiteral("d2")}}));
    QTRY_COMPARE(catalog.sent.size(), pulls + 1);
}

// ---- LocalFavoritesStore（本地跨源收藏，纯 UI 进程 JSON 记账）----

// 增/删/幂等：同曲目重复添加不移动位置不刷时间，remove 缺项返回 false。
void TestUiApi::localFavoritesAddRemoveIdempotent()
{
    const QVariantMap meta{
        {QStringLiteral("title"), QStringLiteral("Song A")},
        {QStringLiteral("artist"), QStringLiteral("Singer")},
        {QStringLiteral("duration"), 231000}};
    LocalFavoritesStore store(nullptr);
    QSignalSpy changedSpy(&store, &LocalFavoritesStore::changed);

    QVERIFY(store.add(SourceFixture::id, QStringLiteral("t1"), meta));
    QCOMPARE(store.count(), 1);
    QVERIFY(store.isFavorite(SourceFixture::id, QStringLiteral("t1")));
    const qint64 addedAt = store.itemAt(0).value(QStringLiteral("addedAt")).toLongLong();
    QTest::qWait(5); // addedAt 是毫秒时间戳：等待让幂等 no-op 的"未刷新"可观测

    // 幂等：重复添加 = no-op（false 返回、count 不变、addedAt 不刷新、无 changed）
    QVERIFY(!store.add(SourceFixture::id, QStringLiteral("t1"), meta));
    QCOMPARE(store.count(), 1);
    QCOMPARE(store.itemAt(0).value(QStringLiteral("addedAt")).toLongLong(), addedAt);
    QCOMPARE(changedSpy.count(), 1);

    QVERIFY(store.add(SourceFixture::id, QStringLiteral("t2"), meta));
    QCOMPARE(store.count(), 2);
    // 空键拒绝
    QVERIFY(!store.add(QString(), QStringLiteral("t3"), meta));
    QVERIFY(!store.add(SourceFixture::id, QString(), meta));
    QCOMPARE(store.count(), 2);

    QVERIFY(store.remove(SourceFixture::id, QStringLiteral("t2")));
    QCOMPARE(store.count(), 1);
    QVERIFY(!store.isFavorite(SourceFixture::id, QStringLiteral("t2")));
    QVERIFY(!store.remove(SourceFixture::id, QStringLiteral("t2"))); // 缺项 false
    QCOMPARE(changedSpy.count(), 3); // add t1 + add t2 + remove t2；幂等 no-op 与空键拒绝不触发
}

// 列表序（新在前）+ 元数据快照逐字段落地。
void TestUiApi::localFavoritesOrderAndSnapshot()
{
    const QVariantMap a{{QStringLiteral("title"), QStringLiteral("A")},
                        {QStringLiteral("artist"), QStringLiteral("AA")},
                        {QStringLiteral("album"), QStringLiteral("Album A")},
                        {QStringLiteral("duration"), 100000},
                        {QStringLiteral("cover"), QStringLiteral("https://img/a.png")}};
    const QVariantMap b{{QStringLiteral("title"), QStringLiteral("B")},
                        {QStringLiteral("duration"), 200000}};
    const QVariantMap c{{QStringLiteral("title"), QStringLiteral("C")}};

    LocalFavoritesStore store(nullptr);
    QVERIFY(store.add(SourceFixture::id, QStringLiteral("a"), a));
    QVERIFY(store.add(SourceFixture::id, QStringLiteral("b"), b));
    QVERIFY(store.add(QStringLiteral("remote-src"), QStringLiteral("c"), c));

    // 新在前
    QCOMPARE(store.itemAt(0).value(QStringLiteral("trackId")).toString(), QStringLiteral("c"));
    QCOMPARE(store.itemAt(1).value(QStringLiteral("trackId")).toString(), QStringLiteral("b"));
    QCOMPARE(store.itemAt(2).value(QStringLiteral("trackId")).toString(), QStringLiteral("a"));
    QCOMPARE(store.items().size(), 3);
    QCOMPARE(store.items().at(0).toMap().value(QStringLiteral("sourceId")).toString(),
             QStringLiteral("remote-src"));
    QCOMPARE(store.items().at(2).toMap().value(QStringLiteral("isLocal")).toBool(), false);

    // 快照：A 的全量元数据、B 的缺省字段
    const QVariantMap rowA = store.itemAt(2);
    QCOMPARE(rowA.value(QStringLiteral("title")).toString(), QStringLiteral("A"));
    QCOMPARE(rowA.value(QStringLiteral("artist")).toString(), QStringLiteral("AA"));
    QCOMPARE(rowA.value(QStringLiteral("album")).toString(), QStringLiteral("Album A"));
    QCOMPARE(rowA.value(QStringLiteral("duration")).toLongLong(), qint64(100000));
    QCOMPARE(rowA.value(QStringLiteral("cover")).toString(), QStringLiteral("https://img/a.png"));
    QCOMPARE(rowA.value(QStringLiteral("path")).toString(), QString());
    QVERIFY(rowA.value(QStringLiteral("addedAt")).toLongLong() > 0);
    const QVariantMap rowB = store.itemAt(1);
    QCOMPARE(rowB.value(QStringLiteral("title")).toString(), QStringLiteral("B"));
    QCOMPARE(rowB.value(QStringLiteral("artist")).toString(), QString());
    QCOMPARE(rowB.value(QStringLiteral("duration")).toLongLong(), qint64(200000));

    // 删除中间项不扰动其余顺序
    QVERIFY(store.remove(SourceFixture::id, QStringLiteral("b")));
    QCOMPARE(store.itemAt(0).value(QStringLiteral("trackId")).toString(), QStringLiteral("c"));
    QCOMPARE(store.itemAt(1).value(QStringLiteral("trackId")).toString(), QStringLiteral("a"));

    // itemAt 越界安全
    QVERIFY(store.itemAt(99).isEmpty());
    QVERIFY(store.itemAt(-1).isEmpty());
}

// 持久化重载：写盘后新实例读回全部条目与快照（AppData JSON，UI 进程自理）。
void TestUiApi::localFavoritesPersistenceReload()
{
    const QVariantMap meta{{QStringLiteral("title"), QStringLiteral("Persist")},
                           {QStringLiteral("artist"), QStringLiteral("PA")},
                           {QStringLiteral("duration"), 305000},
                           {QStringLiteral("cover"), QStringLiteral("https://img/p.png")}};
    const QString localPath = QStringLiteral("/tmp/wanmusic-fav-test/song.flac");
    {
        LocalFavoritesStore writer(nullptr);
        QVERIFY(writer.add(SourceFixture::id, QStringLiteral("keep-1"), meta));
        QVERIFY(writer.addLocal(localPath,
                                QVariantMap{{QStringLiteral("title"), QStringLiteral("Local")},
                                            {QStringLiteral("duration"), 42000}}));
        QCOMPARE(writer.count(), 2);
    }
    QVERIFY(QDir(appDataDir()).exists()); // 存储确实落了盘

    LocalFavoritesStore reader(nullptr);
    QCOMPARE(reader.count(), 2);
    // 新在前：本地文件先加入于最后，但两次 add 顺序决定 reader 里的次序
    QVERIFY(reader.isFavorite(SourceFixture::id, QStringLiteral("keep-1")));
    QVERIFY(reader.isLocalFavorite(localPath));
    const QVariantMap row = reader.itemAt(1);
    QCOMPARE(row.value(QStringLiteral("sourceId")).toString(), SourceFixture::id);
    QCOMPARE(row.value(QStringLiteral("title")).toString(), QStringLiteral("Persist"));
    QCOMPARE(row.value(QStringLiteral("duration")).toLongLong(), qint64(305000));
    QCOMPARE(row.value(QStringLiteral("cover")).toString(), QStringLiteral("https://img/p.png"));
    // 本地曲快照：路径本身可读回（播放要走真实路径）
    const QVariantMap localRow = reader.itemAt(0);
    QCOMPARE(localRow.value(QStringLiteral("isLocal")).toBool(), true);
    QCOMPARE(localRow.value(QStringLiteral("path")).toString(), localPath);
    QCOMPARE(localRow.value(QStringLiteral("title")).toString(), QStringLiteral("Local"));
    QCOMPARE(localRow.value(QStringLiteral("duration")).toLongLong(), qint64(42000));

    // 删除同样要持久化
    {
        LocalFavoritesStore remover(nullptr);
        QVERIFY(remover.remove(SourceFixture::id, QStringLiteral("keep-1")));
    }
    LocalFavoritesStore after(nullptr);
    QCOMPARE(after.count(), 1);
    QVERIFY(!after.isFavorite(SourceFixture::id, QStringLiteral("keep-1")));
}

// 本地路径身份：归一（file:// URL 与裸路径同键）+ 路径哈希去重键 + addLocal 幂等。
void TestUiApi::localFavoritesLocalPathIdentity()
{
    LocalFavoritesStore store(nullptr);
    const QString bare = QStringLiteral("/Users/jh/Music/demo.mp3");
    QVERIFY(store.addLocal(bare, QVariantMap{{QStringLiteral("title"), QStringLiteral("L1")}}));
    QVERIFY(store.isLocalFavorite(bare));
    const QString key = store.trackIdForPath(bare);
    QVERIFY(key.size() == 64); // SHA-256 hex
    QCOMPARE(store.itemAt(0).value(QStringLiteral("trackId")).toString(), key);

    // 同一文件两种书写形式（DB song.path 与 fileUrl.toString()）同键幂等
    const QString url = QUrl::fromLocalFile(bare).toString();
    QVERIFY(!store.addLocal(url, QVariantMap{}));
    QCOMPARE(store.count(), 1);

    QVERIFY(store.removeLocal(url));
    QCOMPARE(store.count(), 0);
    QVERIFY(!store.isLocalFavorite(bare));
    QVERIFY(store.trackIdForPath(bare) != store.trackIdForPath(QStringLiteral("/other/x.mp3")));
    QVERIFY(!store.addLocal(QString(), QVariantMap{})); // 空路径拒绝
}

// generic add*/toggle 借道入库的本地条目必须把 meta["path"] 收进
// 快照（收藏页播放读它），拒绝缺少本地路径的收藏。
void TestUiApi::localFavoritesGenericAddCarriesPath()
{
    LocalFavoritesStore store(nullptr);
    const QString bare = QStringLiteral("/Users/jh/Music/b8e.mp3");
    const QString key = store.trackIdForPath(bare);

    // 收藏页/PlayBar 形态：sourceId="local" + 哈希键 + meta 带真实路径
    QVERIFY(store.add(QStringLiteral("local"), key,
                      QVariantMap{{QStringLiteral("title"), QStringLiteral("L")},
                                  {QStringLiteral("path"), bare}}));
    const QVariantMap row = store.itemAt(0);
    QVERIFY(row.value(QStringLiteral("isLocal")).toBool());
    QCOMPARE(row.value(QStringLiteral("path")).toString(), bare);

    // file:// 书写形式同样归一进快照
    QVERIFY(!store.add(QStringLiteral("local"), store.trackIdForPath(bare),
                       QVariantMap{{QStringLiteral("path"),
                                    QUrl::fromLocalFile(bare).toString()}})); // 幂等 no-op
    QCOMPARE(store.itemAt(0).value(QStringLiteral("path")).toString(), bare);

    // 音源条目带 path 也不收（path 只归本地）
    QVERIFY(store.add(SourceFixture::id, QStringLiteral("t9"),
                      QVariantMap{{QStringLiteral("path"), QStringLiteral("/x.mp3")}}));
    QVERIFY(!store.itemAt(0).value(QStringLiteral("isLocal")).toBool());
    QVERIFY(store.itemAt(0).value(QStringLiteral("path")).toString().isEmpty());

    const QString missing = QStringLiteral("/test/missing.mp3");
    const QString missingId = store.trackIdForPath(missing);
    QSignalSpy changed(&store, &LocalFavoritesStore::changed);
    QVERIFY(!store.add(QStringLiteral("local"), missingId, {}));
    QCOMPARE(changed.count(), 0);
    QCOMPARE(store.count(), 2);
    LocalFavoritesStore reloaded(nullptr);
    QVERIFY(!reloaded.isLocalFavorite(missing));
    QVERIFY(reloaded.addLocal(missing, {}));
    QCOMPARE(reloaded.itemAt(0).value(QStringLiteral("path")).toString(), missing);
}

// toggle 语义 + favoriteChanged 信号 + clear。
void TestUiApi::localFavoritesToggleSignalsAndClear()
{
    LocalFavoritesStore store(nullptr);
    QSignalSpy changedSpy(&store, &LocalFavoritesStore::changed);
    QSignalSpy favSpy(&store, &LocalFavoritesStore::favoriteChanged);

    QVERIFY(store.toggle(SourceFixture::id, QStringLiteral("t1"),
                         QVariantMap{{QStringLiteral("title"), QStringLiteral("T")}}));
    QCOMPARE(favSpy.count(), 1);
    QCOMPARE(favSpy.at(0).at(0).toString(), SourceFixture::id);
    QCOMPARE(favSpy.at(0).at(1).toString(), QStringLiteral("t1"));
    QCOMPARE(favSpy.at(0).at(2).toBool(), true);

    QVERIFY(!store.toggle(SourceFixture::id, QStringLiteral("t1"), QVariantMap{}));
    QCOMPARE(favSpy.count(), 2);
    QCOMPARE(favSpy.at(1).at(2).toBool(), false);
    QCOMPARE(store.count(), 0);
    QCOMPARE(changedSpy.count(), 2);

    QVERIFY(store.toggleLocal(QStringLiteral("/tmp/x.mp3"), QVariantMap{}));
    QVERIFY(store.toggleLocal(QStringLiteral("/tmp/y.mp3"), QVariantMap{}));
    QCOMPARE(store.count(), 2);
    store.clear();
    QCOMPARE(store.count(), 0);
    QCOMPARE(changedSpy.count(), 5);
    store.clear(); // 空表 clear 无事发生
    QCOMPARE(changedSpy.count(), 5);
}

// QML_SINGLETON 约束：create() 工厂返回单例（不可默认构造已在编译期由
// 必填 parent 保证，这里锁运行期身份）。
void TestUiApi::localFavoritesSingletonCreate()
{
    LocalFavoritesStore *first = LocalFavoritesStore::create(nullptr, nullptr);
    LocalFavoritesStore *second = LocalFavoritesStore::instance();
    QVERIFY(first != nullptr);
    QCOMPARE(first, second);
    QCOMPARE(second, LocalFavoritesStore::create(nullptr, nullptr));
    // 单例与直构实例并存但不互串（各自读同一文件，直构实例供页面/测试隔离用）
    QVERIFY(second->parent() == QCoreApplication::instance());
}

// ---- 收藏夹维度 ----

namespace {

QVariantMap folderById(const QVariantList &folders, const QString &id)
{
    for (const QVariant &entry : folders) {
        if (entry.toMap().value(QStringLiteral("id")).toString() == id)
            return entry.toMap();
    }
    return {};
}

} // namespace

// 收藏夹模型：默认夹恒在、建/改名/删夹、删夹曲目回默认夹、默认夹受保护。
void TestUiApi::localFavoritesFolderModel()
{
    LocalFavoritesStore store(nullptr);
    QSignalSpy changedSpy(&store, &LocalFavoritesStore::changed);

    // 默认夹：恒在首位、builtin、id 常量
    const QString def = store.defaultFolderId();
    QCOMPARE(def, QStringLiteral("default"));
    QCOMPARE(store.folders().size(), 1);
    QVariantMap defaultMeta = store.folders().at(0).toMap();
    QCOMPARE(defaultMeta.value(QStringLiteral("id")).toString(), def);
    QCOMPARE(defaultMeta.value(QStringLiteral("name")).toString(), QStringLiteral("默认收藏夹"));
    QCOMPARE(defaultMeta.value(QStringLiteral("builtin")).toBool(), true);

    // 建夹：返回 id；空名/重名（不区分大小写）拒绝
    const QString jazz = store.createFolder(QStringLiteral("  Jazz  "));
    QVERIFY(!jazz.isEmpty());
    QCOMPARE(folderById(store.folders(), jazz).value(QStringLiteral("name")).toString(),
             QStringLiteral("Jazz")); // 名字去首尾空白
    QVERIFY(store.createFolder(QStringLiteral("")).isEmpty());
    QVERIFY(store.createFolder(QStringLiteral("jazz")).isEmpty()); // 重名
    QCOMPARE(store.folders().size(), 2);

    // 加曲目进默认夹与自定义夹：countIn/itemsIn/isFavoriteIn 各自正确
    const QVariantMap meta{{QStringLiteral("title"), QStringLiteral("A")}};
    QVERIFY(store.addToFolder(def, SourceFixture::id, QStringLiteral("t1"), meta));
    QVERIFY(store.addToFolder(jazz, SourceFixture::id, QStringLiteral("t2"), meta));
    QVERIFY(store.addLocalToFolder(jazz, QStringLiteral("/tmp/a.mp3"),
                                   QVariantMap{{QStringLiteral("title"), QStringLiteral("L")}}));
    QCOMPARE(store.countIn(def), 1);
    QCOMPARE(store.countIn(jazz), 2);
    QCOMPARE(store.count(), 3);
    QVERIFY(store.isFavoriteIn(def, SourceFixture::id, QStringLiteral("t1")));
    QVERIFY(!store.isFavoriteIn(jazz, SourceFixture::id, QStringLiteral("t1")));
    QVERIFY(store.isFavorite(SourceFixture::id, QStringLiteral("t2"))); // 全夹任一命中
    QCOMPARE(folderById(store.folders(), jazz).value(QStringLiteral("count")).toInt(), 2);
    // 条目带归属夹元数据（页面按夹过滤直接可用）
    QCOMPARE(store.itemAt(0).value(QStringLiteral("folder")).toString(), jazz);

    // 移动语义：t1 已在默认夹，加入 jazz = 移动（同一时刻只属一个夹）
    QVERIFY(store.addToFolder(jazz, SourceFixture::id, QStringLiteral("t1"), meta));
    QVERIFY(!store.isFavoriteIn(def, SourceFixture::id, QStringLiteral("t1")));
    QVERIFY(store.isFavoriteIn(jazz, SourceFixture::id, QStringLiteral("t1")));
    QCOMPARE(store.count(), 3); // 移动不新增
    QVERIFY(!store.addToFolder(jazz, SourceFixture::id, QStringLiteral("t1"), meta));
    QCOMPARE(changedSpy.count() > 0, true);

    // 默认夹保护：不可删、不可改名
    QVERIFY(!store.deleteFolder(def));
    QVERIFY(!store.renameFolder(def, QStringLiteral("My Favorites")));
    QCOMPARE(store.folders().size(), 2);

    // 改名
    QVERIFY(store.renameFolder(jazz, QStringLiteral("爵士")));
    QCOMPARE(folderById(store.folders(), jazz).value(QStringLiteral("name")).toString(),
             QStringLiteral("爵士"));
    QVERIFY(!store.renameFolder(jazz, QStringLiteral(" "))); // 空名拒绝
    QVERIFY(!store.renameFolder(QStringLiteral("nope"), QStringLiteral("X"))); // 越界

    // 删夹：曲目回默认夹，收藏不丢
    QVERIFY(store.deleteFolder(jazz));
    QCOMPARE(store.folders().size(), 1);
    QCOMPARE(store.count(), 3);
    QCOMPARE(store.countIn(def), 3);
    QVERIFY(store.isFavoriteIn(def, SourceFixture::id, QStringLiteral("t2")));
    QVERIFY(store.isLocalFavorite(QStringLiteral("/tmp/a.mp3")));
    QVERIFY(!store.deleteFolder(jazz)); // 二次删除 false

    // clearFolder：只清指定夹
    QVERIFY(store.add(SourceFixture::id, QStringLiteral("t3"), meta));
    QCOMPARE(store.count(), 4);
    store.clearFolder(def);
    QCOMPARE(store.count(), 0);
    QCOMPARE(store.folders().size(), 1); // 夹还在

    // clear：全夹清空（夹保留）
    QVERIFY(store.add(SourceFixture::id, QStringLiteral("t4"), meta));
    const QString extra = store.createFolder(QStringLiteral("Extra"));
    QVERIFY(store.addToFolder(extra, SourceFixture::id, QStringLiteral("t5"), meta));
    QCOMPARE(store.count(), 2);
    store.clear();
    QCOMPARE(store.count(), 0);
    QCOMPARE(store.folders().size(), 2);
}

// 选择器语义（星形弹窗的后端契约）：isFavoriteIn 勾选态、addToFolder 即点即收、
// removeFromFolder 只对勾选夹生效（不跨夹误删）、toggle= 任一夹命中即移出。
void TestUiApi::localFavoritesPickerSemantics()
{
    LocalFavoritesStore store(nullptr);
    const QString def = store.defaultFolderId();
    const QString fav = store.createFolder(QStringLiteral("最爱"));
    QVERIFY(!fav.isEmpty());
    const QVariantMap meta{{QStringLiteral("title"), QStringLiteral("Song")},
                           {QStringLiteral("artist"), QStringLiteral("Singer")},
                           {QStringLiteral("duration"), 210000}};

    // 初始全空：任何夹都没勾选
    QVERIFY(!store.isFavoriteIn(def, SourceFixture::id, QStringLiteral("s1")));
    QVERIFY(!store.isFavoriteIn(fav, SourceFixture::id, QStringLiteral("s1")));

    // 点默认夹 = 立即收藏到默认夹并落勾选态
    QVERIFY(store.addToFolder(def, SourceFixture::id, QStringLiteral("s1"), meta));
    QVERIFY(store.isFavoriteIn(def, SourceFixture::id, QStringLiteral("s1")));
    QVERIFY(store.isFavorite(SourceFixture::id, QStringLiteral("s1")));

    // 点另一个夹 = 移动过去（勾选态跟着走，旧夹取消勾选）
    QVERIFY(store.addToFolder(fav, SourceFixture::id, QStringLiteral("s1"), meta));
    QVERIFY(store.isFavoriteIn(fav, SourceFixture::id, QStringLiteral("s1")));
    QVERIFY(!store.isFavoriteIn(def, SourceFixture::id, QStringLiteral("s1")));

    // 再点勾选夹 = 从该夹移出（选择器的取消收藏路径）
    QVERIFY(store.removeFromFolder(fav, SourceFixture::id, QStringLiteral("s1")));
    QVERIFY(!store.isFavorite(SourceFixture::id, QStringLiteral("s1")));
    QVERIFY(!store.removeFromFolder(fav, SourceFixture::id, QStringLiteral("s1")));

    // toggle 快速路径：未收藏 → 默认夹；已收藏（哪怕在自定义夹）→ 移出
    QVERIFY(store.toggle(SourceFixture::id, QStringLiteral("s1"), meta));
    QVERIFY(store.isFavoriteIn(def, SourceFixture::id, QStringLiteral("s1")));
    QVERIFY(store.addToFolder(fav, SourceFixture::id, QStringLiteral("s1"), meta));
    QVERIFY(!store.toggle(SourceFixture::id, QStringLiteral("s1"), QVariantMap{}));
    QVERIFY(!store.isFavorite(SourceFixture::id, QStringLiteral("s1")));

    // 本地曲同语义：路径身份键，夹间移动/移除一致
    QVERIFY(store.addLocalToFolder(fav, QStringLiteral("/tmp/pick.mp3"),
                                   QVariantMap{{QStringLiteral("title"), QStringLiteral("本地")}}));
    const QString key = store.trackIdForPath(QStringLiteral("/tmp/pick.mp3"));
    QVERIFY(store.isFavoriteIn(fav, QStringLiteral("local"), key));
    QVERIFY(store.addToFolder(def, QStringLiteral("local"), key,
                              QVariantMap{{QStringLiteral("path"), QStringLiteral("/tmp/pick.mp3")}}));
    QCOMPARE(store.itemAt(0).value(QStringLiteral("path")).toString(),
             QStringLiteral("/tmp/pick.mp3")); // 移动不丢播放路径
    QVERIFY(store.removeFromFolder(def, QStringLiteral("local"), key));
    QCOMPARE(store.count(), 0);
}

// ---- 主内容区导航历史（NavHistory） ----

namespace {

// 快照构造辅助：与 ShellWindow 导航快照同字段形状的最小子集
QVariantMap navEntry(int page, const QString &search = QString(),
                     const QString &viewKind = QString(),
                     const QString &mode = QStringLiteral("source"),
                     int libraryView = 0)
{
    QVariantMap e;
    e.insert(QStringLiteral("page"), page);
    e.insert(QStringLiteral("returnPage"), -1);
    e.insert(QStringLiteral("search"), search);
    e.insert(QStringLiteral("tab"), 0);
    e.insert(QStringLiteral("src"), QStringLiteral("src-a"));
    e.insert(QStringLiteral("bsid"), QStringLiteral("src-a"));
    e.insert(QStringLiteral("bpage"), QString());
    e.insert(QStringLiteral("bbuiltin"), QStringLiteral("home"));
    e.insert(QStringLiteral("btitle"), QStringLiteral("首页"));
    e.insert(QStringLiteral("vkind"), viewKind);
    e.insert(QStringLiteral("vid"), QString());
    e.insert(QStringLiteral("vtitle"), QString());
    // 双模式侧栏——快照记录所属模式与本地库视图序号
    e.insert(QStringLiteral("mode"), mode);
    e.insert(QStringLiteral("lview"), libraryView);
    return e;
}

} // namespace

// back/forward 双栈序列：tab → 搜索页 → Browse 下钻逐层下钻/回退/前进，
// 栈空时 back/forward 返回空表（后退调暗、前进按钮隐藏的驱动条件）。
void TestUiApi::navHistoryBackForwardSequence()
{
    NavHistory nav;

    // 空栈：后退不可用、前进按钮隐藏，back/forward 返回空表（navApply 早退）
    QVERIFY(!nav.canBack());
    QVERIFY(!nav.canForward());
    QVERIFY(nav.back(navEntry(3)).isEmpty());
    QVERIFY(nav.forward(navEntry(3)).isEmpty());

    // 用户路径：push 记"离开前"的快照——本地页(3) → 搜索页(6) → Browse 首页(7)
    // → 页内下钻 album（当前态，不入栈）
    nav.push(navEntry(3));
    nav.push(navEntry(6, QStringLiteral("林青岚")));
    nav.push(navEntry(7));
    QCOMPARE(nav.backCount(), 3);
    QCOMPARE(nav.forwardCount(), 0);
    QVERIFY(nav.canBack());
    QVERIFY(!nav.canForward());

    // back：当前快照进前进栈，弹出目标快照逐层回退（下钻 → Browse 首页 → 搜索页）
    const QVariantMap toBrowse = nav.back(navEntry(7, QString(), QStringLiteral("album")));
    QCOMPARE(toBrowse.value(QStringLiteral("page")).toInt(), 7);
    QCOMPARE(toBrowse.value(QStringLiteral("vkind")).toString(), QString());
    QCOMPARE(nav.forwardCount(), 1);
    const QVariantMap toSearch = nav.back(navEntry(7));
    QCOMPARE(toSearch.value(QStringLiteral("page")).toInt(), 6);
    QCOMPARE(toSearch.value(QStringLiteral("search")).toString(), QStringLiteral("林青岚"));
    QVERIFY(nav.canBack());
    QVERIFY(nav.canForward());

    // 退到底再退：空表
    const QVariantMap toLocal = nav.back(toSearch);
    QCOMPARE(toLocal.value(QStringLiteral("page")).toInt(), 3);
    QVERIFY(!nav.canBack());
    QVERIFY(nav.back(toLocal).isEmpty());

    // 前进时将当前快照压入历史栈，再弹出前进栈顶，逐层返回详情页。
    QCOMPARE(nav.forward(toLocal).value(QStringLiteral("page")).toInt(), 6);
    QCOMPARE(nav.forward(toSearch).value(QStringLiteral("page")).toInt(), 7);
    const QVariantMap fwd = nav.forward(toBrowse);
    QCOMPARE(fwd.value(QStringLiteral("page")).toInt(), 7);
    QCOMPARE(fwd.value(QStringLiteral("vkind")).toString(), QStringLiteral("album"));
    QVERIFY(!nav.canForward());
    QCOMPARE(nav.forwardCount(), 0);
    QCOMPARE(nav.backCount(), 3);
}

// 双模式侧栏：本地库视图（页 8）可入栈和回退，跨模式导航时从快照的
// mode/lview 字段恢复所属模式与视图序号。
// 页内详情不入快照（Esc 层语义，与 Browse 下钻不同）。
void TestUiApi::navHistoryLibraryModeRoundTrip()
{
    NavHistory nav;

    // 用户路径：音源 Browse 首页(7) → 切到本地库歌曲视图(8, mode=local, lview=1)
    // → 切到我的歌单视图(8, lview=5)。push 记"离开前"快照：当前=我的歌单，
    // 栈内是 Browse 首页与歌曲两次离开快照
    nav.push(navEntry(7));
    nav.push(navEntry(8, QString(), QString(), QStringLiteral("local"), 1));
    QCOMPARE(nav.backCount(), 2);
    QVERIFY(nav.canBack());
    QVERIFY(!nav.canForward());

    // 本地库内后退：我的歌单 → 歌曲（mode/lview 原样恢复）
    const QVariantMap toSongs = nav.back(navEntry(8, QString(), QString(),
                                                  QStringLiteral("local"), 5));
    QCOMPARE(toSongs.value(QStringLiteral("page")).toInt(), 8);
    QCOMPARE(toSongs.value(QStringLiteral("mode")).toString(), QStringLiteral("local"));
    QCOMPARE(toSongs.value(QStringLiteral("lview")).toInt(), 1);
    QVERIFY(nav.canForward());
    QCOMPARE(nav.forwardCount(), 1);
    QCOMPARE(nav.backCount(), 1);

    // 跨模式后退：本地 → 音源 Browse 首页（mode=source，音源路由字段原样带出）
    const QVariantMap toBrowse = nav.back(navEntry(8, QString(), QString(),
                                                  QStringLiteral("local"), 1));
    QCOMPARE(toBrowse.value(QStringLiteral("page")).toInt(), 7);
    QCOMPARE(toBrowse.value(QStringLiteral("mode")).toString(), QStringLiteral("source"));
    QCOMPARE(toBrowse.value(QStringLiteral("bbuiltin")).toString(), QStringLiteral("home"));
    QCOMPARE(nav.forwardCount(), 2);
    QCOMPARE(nav.backCount(), 0);
    QVERIFY(!nav.canBack());

    // 跨模式前进：音源 → 本地歌曲视图 → 我的歌单
    const QVariantMap fwdSongs = nav.forward(navEntry(7));
    QCOMPARE(fwdSongs.value(QStringLiteral("page")).toInt(), 8);
    QCOMPARE(fwdSongs.value(QStringLiteral("mode")).toString(), QStringLiteral("local"));
    QCOMPARE(fwdSongs.value(QStringLiteral("lview")).toInt(), 1);
    const QVariantMap fwdPlaylists = nav.forward(navEntry(8, QString(), QString(),
                                                           QStringLiteral("local"), 1));
    QCOMPARE(fwdPlaylists.value(QStringLiteral("page")).toInt(), 8);
    QCOMPARE(fwdPlaylists.value(QStringLiteral("lview")).toInt(), 5);
    QVERIFY(!nav.canForward());
    QCOMPARE(nav.forwardCount(), 0);
    QCOMPARE(nav.backCount(), 2);
}

// ---- 侧栏选中联动 ----

// 首页的每日推荐卡与侧栏入口共用 bpage="daily" 路由，bbuiltin 和 vkind 为空。
// 下钻到歌单详情后，连续后退应依次回到每日推荐与首页。
void TestUiApi::navHistoryBrowseSubpageRoundTrip()
{
    NavHistory nav;

    // 用户路径：Browse 首页 → 每日推荐卡（bpage 路由）→ 歌单详情卡。
    // push 记"离开前"快照：首页、每日推荐两次离开；当前态 = 详情（不入栈）
    nav.push(navEntry(7));                                 // 离开首页
    QVariantMap daily = navEntry(7);
    daily.insert(QStringLiteral("bpage"), QStringLiteral("daily"));
    daily.insert(QStringLiteral("bbuiltin"), QString());
    daily.insert(QStringLiteral("btitle"), QString());
    QCOMPARE(daily.value(QStringLiteral("vkind")).toString(), QString());
    nav.push(daily);                                       // 离开每日推荐（进详情）
    QCOMPARE(nav.backCount(), 2);
    QVERIFY(!nav.canForward());

    // 详情态（openBrowseView 详情分支写 vkind/vid，bpage 保持每日推荐）
    QVariantMap detail = navEntry(7, QString(), QStringLiteral("playlist"));
    detail.insert(QStringLiteral("bpage"), QStringLiteral("daily"));
    detail.insert(QStringLiteral("bbuiltin"), QString());
    detail.insert(QStringLiteral("vid"), QStringLiteral("p1"));

    // 后退：详情 → 每日推荐（vkind 剥离、bpage 原样；侧栏选中态绑定
    // browsePage==="daily" 即点亮同一条件的输入）
    const QVariantMap toDaily = nav.back(detail);
    QCOMPARE(toDaily.value(QStringLiteral("page")).toInt(), 7);
    QCOMPARE(toDaily.value(QStringLiteral("bpage")).toString(), QStringLiteral("daily"));
    QCOMPARE(toDaily.value(QStringLiteral("vkind")).toString(), QString());
    QCOMPARE(nav.forwardCount(), 1);

    // 再后退：每日推荐 → 首页（bbuiltin 形态）
    const QVariantMap toHome = nav.back(toDaily);
    QCOMPARE(toHome.value(QStringLiteral("bbuiltin")).toString(), QStringLiteral("home"));
    QCOMPARE(toHome.value(QStringLiteral("bpage")).toString(), QString());
    QCOMPARE(nav.forwardCount(), 2);

    // 前进：首页 → 每日推荐 → 详情，形态逐层还原
    const QVariantMap fwdDaily = nav.forward(toHome);
    QCOMPARE(fwdDaily.value(QStringLiteral("bpage")).toString(), QStringLiteral("daily"));
    QCOMPARE(fwdDaily.value(QStringLiteral("bbuiltin")).toString(), QString());
    const QVariantMap fwdDetail = nav.forward(fwdDaily);
    QCOMPARE(fwdDetail.value(QStringLiteral("vkind")).toString(), QStringLiteral("playlist"));
    QCOMPARE(fwdDetail.value(QStringLiteral("vid")).toString(), QStringLiteral("p1"));
    QVERIFY(!nav.canForward());
    QCOMPARE(nav.backCount(), 2);
}

// tab 切换入栈/后退可达：底部固定 tab（收藏/WebDAV/下载）与侧栏
// 条目切换共用 contentIndexed 的入栈语义——从 Browse 页切到收藏 tab 时
// push"离开前"快照，后退回到原 Browse 路由（bpage 形态原样），前进再回 tab。
void TestUiApi::navHistoryTabSwitchBackReachable()
{
    NavHistory nav;

    // 用户路径：每日推荐（Browse 页）→ 收藏 tab(2)。push 记离开前的 Browse 态
    QVariantMap browse = navEntry(7);
    browse.insert(QStringLiteral("bpage"), QStringLiteral("daily"));
    browse.insert(QStringLiteral("bbuiltin"), QString());
    nav.push(browse);
    QCOMPARE(nav.backCount(), 1);
    QVERIFY(nav.canBack());

    // 后退：收藏 tab → 每日推荐（tab 切换前的 Browse 路由可达）
    const QVariantMap back = nav.back(navEntry(2));
    QCOMPARE(back.value(QStringLiteral("page")).toInt(), 7);
    QCOMPARE(back.value(QStringLiteral("bpage")).toString(), QStringLiteral("daily"));
    QVERIFY(nav.canForward());

    // 前进：回收藏 tab
    QCOMPARE(nav.forward(back).value(QStringLiteral("page")).toInt(), 2);
    QVERIFY(!nav.canForward());
    QCOMPARE(nav.backCount(), 1);
}


// push 去重与新分支清前进栈：相同快照不入栈；后退中途发起新导航时前进作废
//（前进按钮随之隐藏——"前进按钮在可以前进的时候出现"的负面条件）。
void TestUiApi::navHistoryPushDedupAndForwardClear()
{
    NavHistory nav;
    QSignalSpy changedSpy(&nav, &NavHistory::changed);

    nav.push(navEntry(3));
    const int before = changedSpy.count();
    nav.push(navEntry(3)); // 与栈顶逐键相同：去重不入栈
    QCOMPARE(nav.backCount(), 1);
    QCOMPARE(changedSpy.count(), before);

    nav.push(navEntry(6, QStringLiteral("灵犀")));
    QCOMPARE(nav.backCount(), 2);
    nav.back(navEntry(6, QStringLiteral("灵犀")));
    QVERIFY(nav.canForward());
    QCOMPARE(nav.forwardCount(), 1);

    // 新导航：前进栈清空
    nav.push(navEntry(4));
    QVERIFY(!nav.canForward());
    QCOMPARE(nav.forwardCount(), 0);
    QCOMPARE(nav.backCount(), 2);

    // 空快照不入栈（防御）
    nav.push(QVariantMap{});
    QCOMPARE(nav.backCount(), 2);
}

// 搜索流与历史交互：发起搜索入栈"离开前"页面快照；离开搜索页（叉叉
// clearSearch → leaveSearch 或 Esc）也入栈——后退回结果页时关键词从快照
// 原样恢复，前进再回来源页。
void TestUiApi::navHistorySearchRoundTrip()
{
    NavHistory nav;

    // 在本地页(3)发起搜索：push 离开前的本地页快照 → 落搜索页
    nav.push(navEntry(3));
    QCOMPARE(nav.backCount(), 1);

    // 结果页点叉叉/Esc 离开：push 离开前的搜索页快照（含关键词）→ 回来源页
    const QVariantMap searchEntry = navEntry(6, QStringLiteral("林青岚"));
    nav.push(searchEntry);
    QCOMPARE(nav.backCount(), 2);
    QCOMPARE(searchEntry.value(QStringLiteral("search")).toString(), QStringLiteral("林青岚"));

    // 后退 = 回搜索结果页：快照带关键词（navApply 据此重查恢复结果）
    const QVariantMap backEntry = nav.back(navEntry(3));
    QCOMPARE(backEntry.value(QStringLiteral("page")).toInt(), 6);
    QCOMPARE(backEntry.value(QStringLiteral("search")).toString(), QStringLiteral("林青岚"));
    QVERIFY(nav.canForward());

    // 前进 = 回离开搜索时的来源页
    const QVariantMap fwdEntry = nav.forward(backEntry);
    QCOMPARE(fwdEntry.value(QStringLiteral("page")).toInt(), 3);
    QVERIFY(!nav.canForward());
    QCOMPARE(nav.backCount(), 2);
}

 QTEST_MAIN(TestUiApi)
#include "tst_uiapi.moc"
