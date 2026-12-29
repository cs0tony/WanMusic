// SPDX-License-Identifier: Apache-2.0
#include "AudioDsp.h"
#include "MediaIdentity.h"
#include "SourceRemote.h"
#include "SourceStream.h"
#include "ipc/IpcProtocol.h"

#include <QStandardPaths>
#include <QtTest>

// 播放集成的无头测试：质量映射、stream 描述符解析（字段缺失
// 容忍）、错误码分流、流缓存键，以及描述符 gain/peak 在 AudioDsp 的逐流覆盖
// （含 setSource 语义的 DSP 侧等价物 clearStreamGain 回落标签 ReplayGain）。
// 不起宿主进程、不建 AudioEngine（其构造会拉音频线程/设备探测）。
//
// 检查远程播放的 IPC 方法名、状态与设备解析、快照和 positionTick 字段注入。
// 验证歌词到快照的转换，lrc 分支使用注入的解析器。
namespace {

constexpr double kPeakCapDbOfHalf = 6.02059991;   // -20*log10(0.5)

double closeTo(double a, double b)
{
    return std::abs(a - b) < 1e-6;
}

} // namespace

class PlaybackStreamTest final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // providers.ini 落到临时目录，不碰真实配置
        QStandardPaths::setTestModeEnabled(true);
    }

    // Config.soundQuality 0..3 → 插件质量词；越界收紧，2/3 都给 lossless
    void qualityMapping()
    {
        QCOMPARE(SourceStream::qualityName(0), QStringLiteral("standard"));
        QCOMPARE(SourceStream::qualityName(1), QStringLiteral("high"));
        QCOMPARE(SourceStream::qualityName(2), QStringLiteral("lossless"));
        QCOMPARE(SourceStream::qualityName(3), QStringLiteral("lossless"));
        QCOMPARE(SourceStream::qualityName(-1), QStringLiteral("standard"));
        QCOMPARE(SourceStream::qualityName(-7), QStringLiteral("standard"));
        QCOMPARE(SourceStream::qualityName(4), QStringLiteral("lossless"));
        QCOMPARE(SourceStream::qualityName(99), QStringLiteral("lossless"));
    }

    // 描述符全字段（demo 夹具的形状）
    void descriptorFull()
    {
        const QVariantMap raw{
            {QStringLiteral("url"), QStringLiteral("https://audio.example/tone.mp3")},
            {QStringLiteral("type"), QStringLiteral("mp3")},
            {QStringLiteral("quality"), QStringLiteral("high")},
            {QStringLiteral("bitRate"), 320},
            {QStringLiteral("size"), 12345},
            {QStringLiteral("peak"), 0.8},
            {QStringLiteral("gain"), -3.5},
            {QStringLiteral("headers"), QVariantMap{{QStringLiteral("X-Demo"), QStringLiteral("yes")}}}
        };
        const auto descriptor = SourceStream::parse(raw);
        QVERIFY(descriptor.usable());
        QCOMPARE(descriptor.url, QStringLiteral("https://audio.example/tone.mp3"));
        QCOMPARE(descriptor.type, QStringLiteral("mp3"));
        QCOMPARE(descriptor.quality, QStringLiteral("high"));
        QCOMPARE(descriptor.bitRate, qint64(320));
        QCOMPARE(descriptor.size, qint64(12345));
        QVERIFY(descriptor.hasSize);
        QVERIFY(closeTo(descriptor.peak, 0.8));
        QVERIFY(descriptor.hasPeak);
        QVERIFY(closeTo(descriptor.gain, -3.5));
        QVERIFY(descriptor.hasGain);
        QCOMPARE(descriptor.headers.value(QStringLiteral("X-Demo")).toString(),
                 QStringLiteral("yes"));
    }

    // 字段缺失都要容忍：零值 + has* 为 false，usable 只看 url
    void descriptorMissingFields()
    {
        const auto onlyUrl = SourceStream::parse(
            QVariantMap{{QStringLiteral("url"), QStringLiteral("https://a.example/s.flac")}});
        QVERIFY(onlyUrl.usable());
        QVERIFY(onlyUrl.type.isEmpty());
        QCOMPARE(onlyUrl.bitRate, qint64(0));
        QCOMPARE(onlyUrl.size, qint64(0));
        QVERIFY(!onlyUrl.hasSize);
        QVERIFY(closeTo(onlyUrl.peak, 0.0));
        QVERIFY(!onlyUrl.hasPeak);
        QVERIFY(closeTo(onlyUrl.gain, 0.0));
        QVERIFY(!onlyUrl.hasGain);
        QVERIFY(onlyUrl.headers.isEmpty());

        // size/peak 的非正数视为未知；gain 允许 0 与正值
        const auto weird = SourceStream::parse(QVariantMap{
            {QStringLiteral("url"), QStringLiteral("https://a.example/s.mp3")},
            {QStringLiteral("size"), 0},
            {QStringLiteral("peak"), -1},
            {QStringLiteral("gain"), 1.5}});
        QVERIFY(!weird.hasSize);
        QVERIFY(!weird.hasPeak);
        QVERIFY(weird.hasGain);
        QVERIFY(closeTo(weird.gain, 1.5));

        // 没有地址与不是映射：都不可用
        QVERIFY(!SourceStream::parse(QVariantMap{}).usable());
        QVERIFY(!SourceStream::parse(QVariantMap{
            {QStringLiteral("type"), QStringLiteral("mp3")}}).usable());
        QVERIFY(!SourceStream::parse(QVariantList{}).usable());
        QVERIFY(!SourceStream::parse(QVariant()).usable());
    }

    // 契约错误映射：signIn/setup/unsupported 特判；unavailable 与未知码走 failover
    void errorMapping()
    {
        QCOMPARE(SourceStream::actionFor(QStringLiteral("signIn")),
                 SourceStream::ErrorAction::SignIn);
        QCOMPARE(SourceStream::actionFor(QStringLiteral("setup")),
                 SourceStream::ErrorAction::Setup);
        QCOMPARE(SourceStream::actionFor(QStringLiteral("unsupported")),
                 SourceStream::ErrorAction::Unsupported);
        QCOMPARE(SourceStream::actionFor(QStringLiteral("unavailable")),
                 SourceStream::ErrorAction::Failover);
        QCOMPARE(SourceStream::actionFor(QStringLiteral("timeout")),
                 SourceStream::ErrorAction::Failover);
        QCOMPARE(SourceStream::actionFor(QStringLiteral("engine")),
                 SourceStream::ErrorAction::Failover);
        QCOMPARE(SourceStream::actionFor(QStringLiteral("interrupt")),
                 SourceStream::ErrorAction::Failover);
        QCOMPARE(SourceStream::actionFor(QStringLiteral("cancel")),
                 SourceStream::ErrorAction::Failover);
        QCOMPARE(SourceStream::actionFor(QStringLiteral("needLogin")),
                 SourceStream::ErrorAction::Failover);
        QCOMPARE(SourceStream::actionFor(QString()),
                 SourceStream::ErrorAction::Failover);
    }

    // 流缓存键：source + 曲目 id + quality；quality 变键变；同参确定性；前缀与旧键分开
    void streamCacheKey()
    {
        const int handle = MediaIdentity::handle(QStringLiteral("srcstream-test-source"));
        QVERIFY(handle > 0);
        QCOMPARE(MediaIdentity::providerId(handle), QStringLiteral("srcstream-test-source"));

        const QString key = SourceStream::cacheKey(handle, QStringLiteral("t1"), 1);
        QCOMPARE(key, QStringLiteral("src:srcstream-test-source:t1:1"));
        // 同参同键（播放地址每次不同，键必须落在歌曲身份上）
        QCOMPARE(SourceStream::cacheKey(handle, QStringLiteral("t1"), 1), key);
        // 换音质/换曲目/换来源 → 键变
        QVERIFY(SourceStream::cacheKey(handle, QStringLiteral("t1"), 2) != key);
        QVERIFY(SourceStream::cacheKey(handle, QStringLiteral("t2"), 1) != key);
        const int other = MediaIdentity::handle(QStringLiteral("srcstream-test-other"));
        QVERIFY(SourceStream::cacheKey(other, QStringLiteral("t1"), 1) != key);
        QVERIFY(key.startsWith(QStringLiteral("src:")));
    }

    // 描述符 gain/peak → AudioDsp 逐流覆盖：优先于标签 ReplayGain，峰值封顶
    void streamGainOverridesReplayGain()
    {
        AudioDsp dsp;
        dsp.prepare(48000.0);
        // 标签 ReplayGain：track -6 dB，峰值 1.0（不触发封顶）
        dsp.setReplayGain(-6.0, 0.0, 1, 0.0, true, 1.0);
        QVERIFY(closeTo(dsp.replayGainDb(), -6.0));
        QVERIFY(closeTo(dsp.outputGainDb(), -6.0));

        // 覆盖生效：-3.5 dB，峰 0.8（封顶线 -1.94 dB，不触顶）
        dsp.setStreamGain(-3.5, 0.8);
        QVERIFY(dsp.streamGainValid());
        QVERIFY(closeTo(dsp.replayGainDb(), -3.5));
        QVERIFY(closeTo(dsp.outputGainDb(), -3.5));

        // 防削波：覆盖增益抬升超过峰值允许的余量时被封顶
        dsp.setStreamGain(8.0, 0.5);
        QVERIFY(closeTo(dsp.replayGainDb(), kPeakCapDbOfHalf));

        // preventClip 关闭时不封顶
        dsp.setReplayGain(-6.0, 0.0, 1, 0.0, false, 1.0);
        dsp.setStreamGain(8.0, 0.5);
        QVERIFY(closeTo(dsp.replayGainDb(), 8.0));

        // 清除后回落标签 ReplayGain（AudioEngine::setSource 清除的 DSP 侧等价物）
        dsp.clearStreamGain();
        QVERIFY(!dsp.streamGainValid());
        QVERIFY(closeTo(dsp.replayGainDb(), -6.0));
        QVERIFY(closeTo(dsp.outputGainDb(), -6.0));

        // 无覆盖且 RG 关闭：增益 0，本地文件路径不受影响
        dsp.setReplayGain(0.0, 0.0, 0, 0.0, true, 0.0);
        QVERIFY(closeTo(dsp.replayGainDb(), 0.0));
    }

    // 描述符→引擎参数的映射：解析结果逐字段落 DSP（gain 缺失 = 不覆盖，维持 RG）
    void descriptorLandsInDsp()
    {
        AudioDsp dsp;
        dsp.prepare(48000.0);
        dsp.setReplayGain(-9.0, 0.0, 1, 0.0, true, 1.0);

        // demo 夹具形状的描述符
        const auto descriptor = SourceStream::parse(QVariantMap{
            {QStringLiteral("url"), QStringLiteral("https://audio.example/tone.mp3")},
            {QStringLiteral("gain"), -3.5},
            {QStringLiteral("peak"), 0.8},
            {QStringLiteral("size"), 12345}});
        QVERIFY(descriptor.hasGain && descriptor.hasPeak && descriptor.hasSize);
        // 引擎 setStreamGain(descriptor.gain, descriptor.peak) 的最终落点：
        dsp.setStreamGain(descriptor.gain, descriptor.peak);
        QVERIFY(closeTo(dsp.replayGainDb(), -3.5));

        // gain/peak 缺失的描述符不得覆盖：引擎侧跳过 setStreamGain，DSP 维持标签 RG
        const auto bare = SourceStream::parse(QVariantMap{
            {QStringLiteral("url"), QStringLiteral("https://audio.example/tone.mp3")}});
        QVERIFY(!bare.hasGain && !bare.hasPeak);
        QVERIFY(closeTo(dsp.replayGainDb(), -3.5));
    }

    // 远程播放 IPC 方法名须与 RemotePlaybackBinding 发送的命令相同。
    void remoteWireNames()
    {
        QCOMPARE(QString(IpcMethod::PlaybackRemotePlay), QStringLiteral("playback.remotePlay"));
        QCOMPARE(QString(IpcMethod::PlaybackRemotePause), QStringLiteral("playback.remotePause"));
        QCOMPARE(QString(IpcMethod::PlaybackRemoteResume), QStringLiteral("playback.remoteResume"));
        QCOMPARE(QString(IpcMethod::PlaybackRemoteSeek), QStringLiteral("playback.remoteSeek"));
        QCOMPARE(QString(IpcMethod::PlaybackRemoteVolume), QStringLiteral("playback.remoteVolume"));
        QCOMPARE(QString(IpcMethod::PlaybackRemoteUse), QStringLiteral("playback.remoteUse"));
        // 快照/事件线名（既有常量，UI 按这些名收快照与 tick）
        QCOMPARE(QString(IpcEvent::PlaybackSnapshot), QStringLiteral("playback.snapshot"));
        QCOMPARE(QString(IpcEvent::PlaybackStateChanged), QStringLiteral("playback.stateChanged"));
        QCOMPARE(QString(IpcEvent::AudioPositionTick), QStringLiteral("audio.positionTick"));
    }

    // remoteState/remoteDevices 应答解析（字段缺失容忍）
    void remoteStateParsing()
    {
        const auto full = SourceRemote::parseState(QVariantMap{
            {QStringLiteral("playing"), true},
            {QStringLiteral("trackId"), QStringLiteral("t1")},
            {QStringLiteral("position"), 1000},
            {QStringLiteral("duration"), 120000},
            {QStringLiteral("volume"), 40},
            {QStringLiteral("device"), QStringLiteral("room")}});
        QVERIFY(full.valid);
        QVERIFY(full.playing);
        QCOMPARE(full.trackId, QStringLiteral("t1"));
        QCOMPARE(full.position, qint64(1000));
        QCOMPARE(full.duration, qint64(120000));
        QCOMPARE(full.volume, 40);
        QCOMPARE(full.device, QStringLiteral("room"));

        // 空映射也是有效应答（字段按零值收紧）；volume 越界收紧、负值=未知
        const auto bare = SourceRemote::parseState(QVariantMap{});
        QVERIFY(bare.valid);
        QVERIFY(!bare.playing);
        QCOMPARE(bare.volume, -1);
        QCOMPARE(SourceRemote::parseState(QVariantMap{{QStringLiteral("volume"), 200}}).volume, 100);
        QCOMPARE(SourceRemote::parseState(QVariantMap{{QStringLiteral("volume"), -3}}).volume, -1);
        QCOMPARE(SourceRemote::parseState(QVariantMap{{QStringLiteral("volume"), 7}}).volume, 7);
        // 非映射 = 尚无应答
        QVERIFY(!SourceRemote::parseState(QVariantList{}).valid);
        QVERIFY(!SourceRemote::parseState(QVariant()).valid);

        // 设备列表：缺 id 的条目丢弃，active 缺省 false
        const auto devices = SourceRemote::parseDevices(QVariantList{
            QVariantMap{{QStringLiteral("id"), QStringLiteral("room")},
                        {QStringLiteral("name"), QStringLiteral("Living room")},
                        {QStringLiteral("active"), true}},
            QVariantMap{{QStringLiteral("name"), QStringLiteral("no id")}},
            QVariantMap{{QStringLiteral("id"), QStringLiteral("kitchen")}}});
        QCOMPARE(devices.size(), 2);
        QCOMPARE(devices.at(0).toMap().value(QStringLiteral("id")).toString(),
                 QStringLiteral("room"));
        QCOMPARE(devices.at(0).toMap().value(QStringLiteral("active")).toBool(), true);
        QCOMPARE(devices.at(1).toMap().value(QStringLiteral("active")).toBool(), false);
        QVERIFY(SourceRemote::parseDevices(QVariant()).isEmpty());
    }

    // 快照/positionTick 注入（UI 的 RemotePlaybackBinding::applySnapshot/
    // applyPositionTick 按键读取；playing/position/duration 兼作引擎镜像键）
    void remoteSnapshotAndTickPatches()
    {
        const SourceRemote::RemoteState state{true, true, QStringLiteral("t1"), 1000,
                                              120000, 40, QStringLiteral("room")};
        // 非活动：只带 remote:false，不带设备/状态（设备列表属源，UI 保留旧值不误清）
        const auto off = SourceRemote::snapshotPatch(false, state, {});
        QCOMPARE(off.size(), 1);
        QCOMPARE(off.value(QStringLiteral("remote")).toBool(), false);

        // 活动：remote:true + remoteState 全键 + 设备列表
        const QVariantList devices{
            QVariantMap{{QStringLiteral("id"), QStringLiteral("room")},
                        {QStringLiteral("name"), QStringLiteral("Living room")},
                        {QStringLiteral("active"), true}}};
        const auto on = SourceRemote::snapshotPatch(true, state, devices);
        QCOMPARE(on.value(QStringLiteral("remote")).toBool(), true);
        const auto remoteState = on.value(QStringLiteral("remoteState")).toMap();
        QCOMPARE(remoteState.value(QStringLiteral("playing")).toBool(), true);
        QCOMPARE(remoteState.value(QStringLiteral("trackId")).toString(), QStringLiteral("t1"));
        QCOMPARE(remoteState.value(QStringLiteral("position")).toLongLong(), qint64(1000));
        QCOMPARE(remoteState.value(QStringLiteral("duration")).toLongLong(), qint64(120000));
        QCOMPARE(remoteState.value(QStringLiteral("volume")).toInt(), 40);
        QCOMPARE(remoteState.value(QStringLiteral("device")).toString(), QStringLiteral("room"));
        QCOMPARE(on.value(QStringLiteral("remoteDevices")).toList().size(), 1);

        // volume 未知（-1）→ 键省略（UI 保留旧值）；trackId/device 空串仍带（防残留）；
        // 无设备列表 → 键缺席
        const SourceRemote::RemoteState unknown{true, false, QString(), 0, 0, -1, QString()};
        const auto sparse = SourceRemote::snapshotPatch(true, unknown, {});
        QVERIFY(!sparse.value(QStringLiteral("remoteState")).toMap()
                     .contains(QStringLiteral("volume")));
        QVERIFY(sparse.value(QStringLiteral("remoteState")).toMap()
                    .contains(QStringLiteral("trackId")));
        QVERIFY(!sparse.contains(QStringLiteral("remoteDevices")));

        // tick：活动时 playing/position/duration 必带，volume/device/trackId 可选；
        // 非活动不注入（避免本地 tick 污染 remote 状态）
        const auto tick = SourceRemote::tickPatch(true, state);
        QCOMPARE(tick.value(QStringLiteral("playing")).toBool(), true);
        QCOMPARE(tick.value(QStringLiteral("position")).toLongLong(), qint64(1000));
        QCOMPARE(tick.value(QStringLiteral("duration")).toLongLong(), qint64(120000));
        QCOMPARE(tick.value(QStringLiteral("trackId")).toString(), QStringLiteral("t1"));
        QCOMPARE(tick.value(QStringLiteral("volume")).toInt(), 40);
        QCOMPARE(tick.value(QStringLiteral("device")).toString(), QStringLiteral("room"));
        QVERIFY(SourceRemote::tickPatch(false, state).isEmpty());
    }

    // 歌词形状转换（音源 lines → 歌词快照：行 {time,text,info:[{offset,duration,text}]}，
    // 翻译列表；无序行排序；无逐字行 info 为 null）
    void lyricsConversion()
    {
        const auto parsed = SourceLyrics::convert(QVariantMap{
            {QStringLiteral("lines"), QVariantList{
                QVariantMap{{QStringLiteral("start"), 3000},
                            {QStringLiteral("text"), QStringLiteral("world")}},
                QVariantMap{{QStringLiteral("start"), 500},
                            {QStringLiteral("end"), 2500},
                            {QStringLiteral("text"), QStringLiteral("hello")},
                            {QStringLiteral("translation"), QStringLiteral("嗨")},
                            {QStringLiteral("words"), QVariantList{
                                QVariantMap{{QStringLiteral("start"), 500},
                                            {QStringLiteral("end"), 1500},
                                            {QStringLiteral("text"), QStringLiteral("he")}},
                                QVariantMap{{QStringLiteral("start"), 1500},
                                            {QStringLiteral("end"), 2500},
                                            {QStringLiteral("text"), QStringLiteral("llo")}}}}}}}},
            SourceLyrics::LrcParser());
        QCOMPARE(parsed.lines.size(), 2);
        const auto first = parsed.lines.at(0).toMap();
        QCOMPARE(first.value(QStringLiteral("time")).toLongLong(), qint64(500));
        QCOMPARE(first.value(QStringLiteral("text")).toString(), QStringLiteral("hello"));
        const auto info = first.value(QStringLiteral("info")).toList();
        QCOMPARE(info.size(), 2);
        QCOMPARE(info.at(0).toMap().value(QStringLiteral("offset")).toLongLong(), qint64(0));
        QCOMPARE(info.at(0).toMap().value(QStringLiteral("duration")).toLongLong(), qint64(1000));
        QCOMPARE(info.at(0).toMap().value(QStringLiteral("text")).toString(),
                 QStringLiteral("he"));
        QCOMPARE(info.at(1).toMap().value(QStringLiteral("offset")).toLongLong(), qint64(1000));
        QCOMPARE(info.at(1).toMap().value(QStringLiteral("duration")).toLongLong(), qint64(1000));
        // 行级 translation → 与行同下标的翻译列表；无翻译行补空串
        QCOMPARE(parsed.translate.size(), 2);
        QCOMPARE(parsed.translate.at(0).toString(), QStringLiteral("嗨"));
        QCOMPARE(parsed.translate.at(1).toString(), QString());
        // 无逐字行：info 为 null（整行高亮），行序按 start
        const auto second = parsed.lines.at(1).toMap();
        QCOMPARE(second.value(QStringLiteral("time")).toLongLong(), qint64(3000));
        QVERIFY(second.value(QStringLiteral("info")).isNull());

        // words 里 text 缺失时行文本取逐字拼接；空载荷 → 空结果（调用方维持空歌词）
        const auto joined = SourceLyrics::convert(QVariantMap{
            {QStringLiteral("lines"), QVariantList{QVariantMap{
                {QStringLiteral("start"), 0},
                {QStringLiteral("words"), QVariantList{
                    QVariantMap{{QStringLiteral("start"), 0}, {QStringLiteral("end"), 10},
                                {QStringLiteral("text"), QStringLiteral("a")}},
                    QVariantMap{{QStringLiteral("start"), 10}, {QStringLiteral("end"), 20},
                                {QStringLiteral("text"), QStringLiteral("b")}}}}}}}},
            SourceLyrics::LrcParser());
        QCOMPARE(joined.lines.size(), 1);
        QCOMPARE(joined.lines.at(0).toMap().value(QStringLiteral("text")).toString(),
                 QStringLiteral("ab"));
        QVERIFY(SourceLyrics::convert(QVariantMap{}, SourceLyrics::LrcParser()).lines.isEmpty());
        QVERIFY(SourceLyrics::convert(QVariant(), SourceLyrics::LrcParser()).lines.isEmpty());
    }

    // lrc 分支（契约：lrc 字段存在时优先走 LocalLyricsReader 既有解析；daemon 把
    // LocalLyricsReader::parseLrcWithTranslation 注入为本解析器，测试用桩代替——
    // 避免 TagLib 拖进 cpp/sources 的独立测试）
    void lyricsLrcBranch()
    {
        const SourceLyrics::Parsed fromParser{
            QVariantList{QVariantMap{{QStringLiteral("time"), 0},
                                     {QStringLiteral("text"), QStringLiteral("from lrc")},
                                     {QStringLiteral("info"), QVariant()}}},
            QVariantList{}};
        QStringList inputs;
        const auto parsed = SourceLyrics::convert(QVariantMap{
            {QStringLiteral("lrc"), QStringLiteral("[00:00.00]lrc body")},
            {QStringLiteral("translation"), QStringLiteral("[00:00.00]lrc translation")},
            {QStringLiteral("lines"), QVariantList{QVariantMap{
                {QStringLiteral("start"), 9},
                {QStringLiteral("text"), QStringLiteral("should lose")}}}}},
            [&inputs, fromParser](const QString &text) {
                inputs.append(text);
                if (text.contains(QStringLiteral("translation")))
                    return SourceLyrics::Parsed{{QVariantMap{{"time", 0}, {"text", "translated"}}}, {}};
                return fromParser;
            });
        QCOMPARE(inputs.size(), 2);
        QCOMPARE(inputs.first(), QStringLiteral("[00:00.00]lrc body"));
        QCOMPARE(inputs.last(), QStringLiteral("[00:00.00]lrc translation"));
        QCOMPARE(parsed.translate, QVariantList{QStringLiteral("translated")});
        QCOMPARE(parsed.lines.size(), 1);
        QCOMPARE(parsed.lines.at(0).toMap().value(QStringLiteral("text")).toString(),
                 QStringLiteral("from lrc"));

        // 解析器解不出时间轴行（纯文本 lrc）→ 落回 lines 分支兜底
        const auto fallback = SourceLyrics::convert(QVariantMap{
            {QStringLiteral("lrc"), QStringLiteral("no timestamps")},
            {QStringLiteral("lines"), QVariantList{QVariantMap{
                {QStringLiteral("start"), 42},
                {QStringLiteral("text"), QStringLiteral("kept")}}}}},
            [](const QString &) { return SourceLyrics::Parsed{}; });
        QCOMPARE(fallback.lines.size(), 1);
        QCOMPARE(fallback.lines.at(0).toMap().value(QStringLiteral("time")).toLongLong(),
                 qint64(42));
    }
};

QTEST_MAIN(PlaybackStreamTest)
#include "tst_playbackstream.moc"
