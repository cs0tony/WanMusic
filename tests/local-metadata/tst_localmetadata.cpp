// SPDX-License-Identifier: Apache-2.0
//
// 独立元数据/收藏快照测试。
//
// 1. ID3 编码矩阵：synthetic MP3（C++ 手写 MPEG 帧流 + ID3v2 帧字节）覆盖
//    四种真实世界形态——UTF-16(v2.3) / Latin1 槽装 GBK（老中文打标器）/
//    UTF-8(v2.4) / 无标签。旧标签按编码回退
//    （UTF-8 失败按 GBK 试，GBK 成对高位字节才试，Latin1 兜底）。
// 2. 收藏快照字段完整性：LocalFavoritesStore::addLocal(ToFolder) 落库的
//    title/artist/album/duration(ms)/cover/path/trackId/folder 全字段断言，
//    与 file:// / 本地路径双形态同键。
//
// 造数据不用 ffmpeg（测试机不保证有）：MPEG-1 Layer III CBR 128kbps 44.1kHz
// 的帧头序列即够 TagLib 算时长（无 Xing 头按 CBR 估算）。

#include <QtTest/QtTest>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "module/CoverHelper.h"
#include "LocalFavoritesStore.h"

namespace {

constexpr int kFrames = 231;     // 231 * 1152 / 44100 ≈ 6.02s → CBR 估算 6s
constexpr int kFrameSize = 417;  // 144 * 128000 / 44100 = 417.96 → 417（无 padding）

// 测试用固定中文字符串（GBK 字节来自 `iconv`/Python .encode("gbk")，硬编码免依赖）
constexpr char kGbkTitle[] = "\xd2\xb9\xc7\xfa";                         // 夜曲
constexpr char kGbkArtist[] = "\xd6\xdc\xbd\xdc\xc2\xd7";                // 周杰伦
constexpr char kGbkAlbum[] = "\xca\xae\xd2\xbb\xd4\xc2\xb5\xc4\xcf\xf4\xb0\xee"; // 十一月的萧邦
const QString kTitle = QStringLiteral("夜曲");
const QString kArtist = QStringLiteral("周杰伦");
const QString kAlbum = QStringLiteral("十一月的萧邦");

// MPEG-1 Layer III 帧流：FF FB 90 04 = 128kbps / 44.1kHz / stereo / 无 CRC
QByteArray mpegStream()
{
    QByteArray stream;
    stream.reserve(kFrames * kFrameSize);
    const char header[4] = {char(0xFF), char(0xFB), char(0x90), char(0x04)};
    for (int i = 0; i < kFrames; ++i) {
        stream.append(header, 4);
        stream.append(QByteArray(kFrameSize - 4, '\0'));
    }
    return stream;
}

// ID3v2 帧：id + 大端 size + 2 字节 flags + [编码字节] + 文本字节
QByteArray id3Frame(const char *id, quint8 encoding, const QByteArray &textBytes)
{
    QByteArray body;
    body.append(char(encoding));
    body.append(textBytes);

    QByteArray frame;
    frame.append(id, 4);
    const quint32 size = quint32(body.size());
    frame.append(char((size >> 24) & 0xFF));
    frame.append(char((size >> 16) & 0xFF));
    frame.append(char((size >> 8) & 0xFF));
    frame.append(char(size & 0xFF));
    frame.append(char(0x00));
    frame.append(char(0x00));
    frame.append(body);
    return frame;
}

// ID3v2 tag 头 + 帧组，拼到 MPEG 流前（verMinor=3 → v2.3，4 → v2.4）
QByteArray id3Tag(const QByteArray &frames, quint8 verMinor)
{
    QByteArray tag;
    tag.append("ID3");
    tag.append(char(verMinor));
    tag.append(char(0x00)); // revision
    tag.append(char(0x00)); // flags
    const quint32 size = quint32(frames.size());
    tag.append(char((size >> 21) & 0x7F));
    tag.append(char((size >> 14) & 0x7F));
    tag.append(char((size >> 7) & 0x7F));
    tag.append(char(size & 0x7F));
    tag.append(frames);
    return tag;
}

// UTF-16LE + BOM（老打标器的 v2.3 中文形态；Qt 主机字节序为 LE）
QByteArray utf16LeBytes(const QString &text)
{
    QByteArray out;
    out.append(char(0xFF));
    out.append(char(0xFE)); // BOM LE
    for (const QChar ch : text) {
        out.append(char(ch.unicode() & 0xFF));
        out.append(char((ch.unicode() >> 8) & 0xFF));
    }
    return out;
}

void writeFile(const QString &path, const QByteArray &bytes)
{
    QSaveFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY2(file.write(bytes) == bytes.size(), qPrintable(path));
    QVERIFY(file.commit());
}

} // namespace

class TestLocalMetadata : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;

    QString fixturePath(const QString &name) const
    {
        return m_dir.filePath(name);
    }

    // 三种文本编码同一组中文字段的合成 MP3
    void makeTaggedFixture(const QString &name, quint8 verMinor, quint8 encoding,
                           const QByteArray &titleBytes, const QByteArray &artistBytes,
                           const QByteArray &albumBytes) const
    {
        QByteArray frames;
        frames += id3Frame("TIT2", encoding, titleBytes);
        frames += id3Frame("TPE1", encoding, artistBytes);
        frames += id3Frame("TALB", encoding, albumBytes);
        writeFile(fixturePath(name), id3Tag(frames, verMinor) + mpegStream());
    }

private slots:

    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        // 收藏落盘走 qttest 目录，不碰用户真实数据
        QStandardPaths::setTestModeEnabled(true);
    }

    // ─────────────── ID3 编码矩阵 ───────────────

    void utf16V23Tags()
    {
        makeTaggedFixture("utf16-v23.mp3", 3, 0x01, utf16LeBytes(kTitle),
                          utf16LeBytes(kArtist), utf16LeBytes(kAlbum));
        const auto meta = CoverHelper::readMetadata(QFileInfo(fixturePath("utf16-v23.mp3")));
        QCOMPARE(meta.title, kTitle);
        QCOMPARE(meta.artist, kArtist);
        QCOMPARE(meta.album, kAlbum);
        QCOMPARE(meta.duration, 6);
    }

    // Latin1（编码字节 0x00）槽里装 GBK：老中文打标器的"事实标准"，声明
    // 与真实编码不符。直接按 Latin1 读取会产生乱码，
    // 必须在应用侧按 UTF-8→GBK→Latin1 链回退。
    void gbkInLatin1V23Tags()
    {
        makeTaggedFixture("gbk-latin1-v23.mp3", 3, 0x00, QByteArray(kGbkTitle),
                          QByteArray(kGbkArtist), QByteArray(kGbkAlbum));
        const auto meta = CoverHelper::readMetadata(QFileInfo(fixturePath("gbk-latin1-v23.mp3")));
        QCOMPARE(meta.title, kTitle);
        QCOMPARE(meta.artist, kArtist);
        QCOMPARE(meta.album, kAlbum);
        QCOMPARE(meta.duration, 6);
    }

    void utf8V24Tags()
    {
        const QByteArray u8Title = kTitle.toUtf8();
        const QByteArray u8Artist = kArtist.toUtf8();
        const QByteArray u8Album = kAlbum.toUtf8();
        makeTaggedFixture("utf8-v24.mp3", 4, 0x03, u8Title, u8Artist, u8Album);
        const auto meta = CoverHelper::readMetadata(QFileInfo(fixturePath("utf8-v24.mp3")));
        QCOMPARE(meta.title, kTitle);
        QCOMPARE(meta.artist, kArtist);
        QCOMPARE(meta.album, kAlbum);
        QCOMPARE(meta.duration, 6);
    }

    // Latin1 槽装真 Latin1 文本（如 "Motörhead"）：GBK 成对高位字节启发
    // 不能误伤——高位字节后跟低位字节 → 不进 GBK 分支，按 Latin1 原样
    void latin1AccentedTextUntouched()
    {
        // "Motörhead"：Latin1 编码字节 0x00，0xF6（ö）后跟 0x72（r）
        const QByteArray latin1 = QByteArray("Mot\xf6rhead");
        makeTaggedFixture("latin1-accent.mp3", 3, 0x00, latin1, latin1, latin1);
        const auto meta = CoverHelper::readMetadata(QFileInfo(fixturePath("latin1-accent.mp3")));
        QCOMPARE(meta.title, QString::fromLatin1(latin1));
        QCOMPARE(meta.artist, QString::fromLatin1(latin1));
    }

    void noTagsFallback()
    {
        writeFile(fixturePath("notags.mp3"), mpegStream());
        const auto meta = CoverHelper::readMetadata(QFileInfo(fixturePath("notags.mp3")));
        // 无标签：文本全空（QML 行以 fileName 兜底展示，收藏快照同链路兜底）
        QVERIFY(meta.title.isEmpty());
        QVERIFY(meta.artist.isEmpty());
        QVERIFY(meta.album.isEmpty());
        QCOMPARE(meta.duration, 6); // 时长与标签无关，照样解析
    }

    // ─────────────── 收藏快照字段完整性 ───────────────

    void localSnapshotCompleteness()
    {
        LocalFavoritesStore store(nullptr);
        store.clear();
        // 建夹名带时间戳：store 落盘持久（clear 只清条目不清夹），重名建夹会被拒
        const QString folder = store.createFolder(QStringLiteral("测试夹-") + QString::number(
                                                      QDateTime::currentMSecsSinceEpoch()));
        QVERIFY(!folder.isEmpty());
        QVariantMap meta{
            {QStringLiteral("title"), kTitle},
            {QStringLiteral("artist"), kArtist},
            {QStringLiteral("album"), kAlbum},
            {QStringLiteral("duration"), 6020},          // 毫秒（QML 层 ×1000）
            {QStringLiteral("cover"), QStringLiteral("file:///tmp/wm7c/cover.jpg")},
        };
        const QString fileUrl = QStringLiteral("file:///tmp/wm7c/%E5%A4%9C%E6%9B%B2.mp3");
        const QString localPath = QUrl(fileUrl).toLocalFile(); // /tmp/wm7c/夜曲.mp3

        QVERIFY(store.addLocalToFolder(folder, fileUrl, meta));

        QCOMPARE(store.countIn(folder), 1);
        const QVariantMap item = store.itemAt(0);
        QCOMPARE(item.value(QStringLiteral("sourceId")).toString(), QStringLiteral("local"));
        QCOMPARE(item.value(QStringLiteral("title")).toString(), kTitle);
        QCOMPARE(item.value(QStringLiteral("artist")).toString(), kArtist);
        QCOMPARE(item.value(QStringLiteral("album")).toString(), kAlbum);
        QCOMPARE(item.value(QStringLiteral("duration")).toLongLong(), 6020);
        QCOMPARE(item.value(QStringLiteral("cover")).toString(),
                 QStringLiteral("file:///tmp/wm7c/cover.jpg"));
        // path 归一成真实文件路径（播放要走真实路径），trackId = 归一路径哈希
        QCOMPARE(item.value(QStringLiteral("path")).toString(), localPath);
        QCOMPARE(item.value(QStringLiteral("trackId")).toString(),
                 store.trackIdForPath(fileUrl));
        QCOMPARE(item.value(QStringLiteral("trackId")).toString(),
                 store.trackIdForPath(localPath)); // file:// 与本地路径同键
        QCOMPARE(item.value(QStringLiteral("isLocal")).toBool(), true);
        QCOMPARE(item.value(QStringLiteral("folder")).toString(), folder);
        QVERIFY(item.value(QStringLiteral("addedAt")).toLongLong() > 0);

        // 同文件再点（幂等）不新增；isLocalFavorite 按 URL 形态也命中
        QVERIFY(!store.addLocalToFolder(folder, localPath, meta));
        QCOMPARE(store.countIn(folder), 1);
        QVERIFY(store.isLocalFavorite(fileUrl));
        QVERIFY(store.isLocalFavorite(localPath));
    }

    // meta 缺字段（QML 传参缺 title/artist 的旧病）落库是什么样：缺省字段为
    // 空字符串/0，不崩不造默认值——空 title 的展示兜底是 QML 行职责
    void localSnapshotMissingMeta()
    {
        LocalFavoritesStore store(nullptr);
        store.clear();

        QVERIFY(store.addLocal(QStringLiteral("/tmp/wm7c/notags.mp3"), QVariantMap()));
        const QVariantMap item = store.itemAt(0);
        QVERIFY(item.value(QStringLiteral("title")).toString().isEmpty());
        QVERIFY(item.value(QStringLiteral("artist")).toString().isEmpty());
        QCOMPARE(item.value(QStringLiteral("duration")).toLongLong(), 0);
        QCOMPARE(item.value(QStringLiteral("path")).toString(),
                 QStringLiteral("/tmp/wm7c/notags.mp3"));
        QCOMPARE(item.value(QStringLiteral("folder")).toString(),
                 store.defaultFolderId());
    }
};

QTEST_MAIN(TestLocalMetadata)
#include "tst_localmetadata.moc"
