// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.
//
#include "CoverHelper.h"
#include "DbService.h"

#include <QtConcurrent/QtConcurrentRun>

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHash>
#include <QImage>
#include <QTextCodec>
#include <QMultiMap>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSqlError>
#include <QSqlQuery>
#include <QUrl>

#include <fileref.h>
#include <tag.h>
#include <tvariant.h>
#include <tpropertymap.h>

namespace {

QString metadataCacheKey(const QFileInfo &fi)
{
    const QByteArray seed = (fi.absoluteFilePath() + QLatin1Char('@')
                             + QString::number(fi.lastModified().toMSecsSinceEpoch()))
                                .toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(seed, QCryptographicHash::Sha1).toHex());
}

// GBK 候选启发：字节流必须能切成任意个 ASCII 低字节，加上若干高位
// 字节相邻对——首字节取 0x81..0xFE，次字节取 0x80..0xFE。
// 0x80 与 0xFF 作首字节即判否；高位后跟低位、末尾落单高位同样判否。
bool looksLikeGbkPairs(const QByteArray &bytes)
{
    qsizetype i = 0;
    while (i < bytes.size()) {
        const quint8 b = quint8(bytes.at(i));
        if (b < 0x80) {
            ++i;
            continue;
        }
        // 0x80/0xFF 作首字节即拒绝（0x80 允许作次字节）
        if (b == 0x80 || b == 0xFF)
            return false;
        // 末尾落单的高位字节构不成对
        if (i + 1 == bytes.size())
            return false;
        const quint8 next = quint8(bytes.at(i + 1));
        // 次字节排除集只有低位与 0xFF
        if (next < 0x80 || next == 0xFF)
            return false;
        i += 2; // 成对消费两个字节
    }
    return true;
}

// 老标签编码回退：Latin1 码点还原字节后，依次尝试 UTF-8 与 GB18030，
// 都不成立时按 Latin1 原样保留。本函数不 trim（由 tagToQString 负责）。
QString decodeLegacyTagText(const QString &text)
{
    bool hasHigh = false;
    for (const QChar c : text) {
        const auto code = c.unicode();
        // 码点超出 Latin1：帧头声明的编码已解出真文本，不容恢复
        if (code > 0xFF)
            return text;
        if (code >= 0x80)
            hasHigh = true;
    }
    // 纯 ASCII：各编码同形，无需处理
    if (!hasHigh)
        return text;

    // 前面的码点检查保证 Latin1 转换不会丢失字节。
    const QByteArray bytes = text.toLatin1();

    // UTF-8 尝试：字节流本身是合法 UTF-8（往返重编码逐字节一致）→ 采纳。
    // 非法序列会被换成 U+FFFD，重编码后与原字节不等即判失。
    const QString asUtf8 = QString::fromUtf8(bytes);
    if (asUtf8.toUtf8() == bytes)
        return asUtf8;

    // GB18030 尝试：先过成对高位启发，取不到编解码器则整体跳过；
    // 解码结果不含替换符 U+FFFD 才算成功，否则落到 Latin1 兜底
    if (looksLikeGbkPairs(bytes)) {
        if (QTextCodec *codec = QTextCodec::codecForName("GB18030")) {
            const QString asGbk = codec->toUnicode(bytes);
            if (!asGbk.contains(QChar(QChar::ReplacementCharacter)))
                return asGbk;
        }
    }

    // Latin1 兜底：text 本身就是这串字节的 Latin1 解读
    return text;
}

// 旧打标器会将 GBK 或 UTF-8 字节写入 ID3 的 Latin1 槽。TagLib 按 Latin1 读回，
// 码点均不超过 0xFF 时可恢复原始字节，再依次尝试 UTF-8、GB18030 和 Latin1。
QString tagToQString(const TagLib::String &value)
{
    if (value.isEmpty())
        return QString();
    return decodeLegacyTagText(QString::fromUtf8(value.toCString(true))).trimmed();
}

QString jsonFirst(const QJsonObject &object, std::initializer_list<const char *> keys)
{
    for (const char *key : keys) {
        const QString value = object.value(QLatin1String(key)).toString().trimmed();
        if (!value.isEmpty())
            return value;
    }
    return QString();
}

QString propertyFirst(const TagLib::PropertyMap &properties, std::initializer_list<const char *> keys)
{
    for (const char *key : keys) {
        for (const TagLib::String &value : properties.value(key)) {
            const QString text = tagToQString(value);
            if (!text.isEmpty())
                return text;
        }
    }
    return QString();
}

// file:/// 形式的 URL 还原成本地路径；本身已是路径时原样返回
QString localPathFromSource(const QString &sourcePath)
{
    const QUrl url(sourcePath);
    return url.isLocalFile() ? url.toLocalFile() : sourcePath;
}

} // namespace

CoverHelper::CoverHelper(QObject *parent)
    : QObject(parent)
    , m_cacheDir(DbService::cacheDir())
{
    QDir().mkpath(m_cacheDir);
}

QString CoverHelper::findLocalCover(const QString &sourcePath)
{
    if (sourcePath.isEmpty())
        return QString();

    const QString localPath = localPathFromSource(sourcePath);

    const QFileInfo fi(localPath);
    if (!fi.isFile())
        return QString();

    const QDir dir = fi.absoluteDir();

    // 探测顺序与 LocalTrackReader::nearbyCover 一致
    const QStringList names = { fi.completeBaseName(), QStringLiteral("cover"),
                                QStringLiteral("folder"), QStringLiteral("front"),
                                QStringLiteral("album"), QStringLiteral("AlbumArt") };
    const QStringList extensions = { QStringLiteral("jpg"), QStringLiteral("jpeg"),
                                     QStringLiteral("png"), QStringLiteral("webp"),
                                     QStringLiteral("bmp"), QStringLiteral("gif") };

    // 先直接探测，命中就不枚举目录
    for (const QString &name : names) {
        for (const QString &ext : extensions) {
            const QString candidate = dir.filePath(name + QLatin1Char('.') + ext);
            if (QFileInfo(candidate).isFile())
                return QUrl::fromLocalFile(candidate).toString();
        }
    }

    // 大小写不敏感匹配
    const QStringList entries = dir.entryList(QDir::Files);
    if (entries.isEmpty())
        return QString();

    QHash<QString, QString> byLowerName;
    byLowerName.reserve(entries.size());
    for (const QString &entry : entries)
        byLowerName.insert(entry.toLower(), entry);

    for (const QString &name : names) {
        for (const QString &ext : extensions) {
            const auto it = byLowerName.constFind((name + QLatin1Char('.') + ext).toLower());
            if (it != byLowerName.constEnd())
                return QUrl::fromLocalFile(dir.filePath(it.value())).toString();
        }
    }

    return QString();
}

QString CoverHelper::readCoverFromTag(const QString &sourcePath, const QString &cacheDir,
                                      Metadata *metaOut, bool *failedOut)
{
    if (failedOut)
        *failedOut = false;
    const QString localPath = localPathFromSource(sourcePath);
    const QFileInfo fi(localPath);
    if (metaOut)
        *metaOut = Metadata();
    if (!fi.isFile()) {
        if (failedOut)
            *failedOut = true;   // 文件暂时不可用，留待重试
        return QString();
    }

    // 一首歌只有一个封面缓存文件（JPEG，写不出去才退 PNG），与用途无关
    const QString base = cacheDir + QStringLiteral("/cover-") + metadataCacheKey(fi);
    const QString cachedJpg = base + QStringLiteral(".jpg");
    const QString cachedPng = base + QStringLiteral(".png");
    const bool hasJpg = QFileInfo::exists(cachedJpg);
    if (hasJpg || QFileInfo::exists(cachedPng)) {
        if (metaOut)
            *metaOut = readMetadata(fi);
        return QUrl::fromLocalFile(hasJpg ? cachedJpg : cachedPng).toString();
    }

    // 缓存目录写不了也要把标签和时长交回。Windows 的窄字符路径不能覆盖所有歌名。
#ifdef Q_OS_WIN
    TagLib::FileRef ref(localPath.toStdWString().c_str());
#else
    TagLib::FileRef ref(QFile::encodeName(localPath).constData());
#endif
    if (metaOut)
        *metaOut = readMetadata(fi, &ref);
    if (ref.isNull() || !ref.file()) {
        if (failedOut)
            *failedOut = true;
        return {};
    }

    // TagLib 的统一图片接口也覆盖 Ogg/Vorbis、WAV ID3 等，优先封面正面。
    TagLib::ByteVector coverData;
    for (const auto &picture : ref.complexProperties("PICTURE")) {
        const auto data = picture.value("data").toByteVector();
        if (data.isEmpty())
            continue;
        const bool front = picture.value("pictureType").toString() == "Front Cover";
        if (front || coverData.isEmpty())
            coverData = data;
        if (front)
            break;
    }

    if (coverData.isEmpty())   // 没有内嵌封面是常见情况，不值得刷日志，也不需要重试
        return QString();

    if (!QDir().mkpath(cacheDir)) {
        if (failedOut)
            *failedOut = true;
        return {};
    }

    QImage image;
    image.loadFromData(QByteArray(coverData.data(), coverData.size()));
    if (image.isNull()) {
        qWarning() << "[cover] 内嵌封面解码失败:" << localPath;
        if (failedOut)
            *failedOut = true;
        return QString();
    }

    // 覆盖式缩放：短边不小于目标值，配合 QML 的 PreserveAspectCrop 不会被拉糊
    if (qMax(image.width(), image.height()) > kCoverSize)
        image = image.scaled(kCoverSize, kCoverSize, Qt::KeepAspectRatioByExpanding,
                             Qt::SmoothTransformation);
    // JPEG 没有 alpha 通道，带透明通道的封面先转 RGB，免得存出来发黑
    if (image.hasAlphaChannel())
        image = image.convertToFormat(QImage::Format_RGB32);

    QSaveFile out(cachedJpg);
    if (out.open(QIODevice::WriteOnly) && image.save(&out, "JPEG", 88) && out.commit())
        return QUrl::fromLocalFile(cachedJpg).toString();

    QSaveFile png(cachedPng);   // 构建里万一没有 JPEG 支持
    if (png.open(QIODevice::WriteOnly) && image.save(&png, "PNG") && png.commit())
        return QUrl::fromLocalFile(cachedPng).toString();

    qWarning() << "[cover] 封面缓存写入失败:" << cachedJpg;
    if (failedOut)
        *failedOut = true;
    return QString();
}

QString CoverHelper::findEmbeddedCover(const QString &sourcePath)
{
    const QString localPath = localPathFromSource(sourcePath);
    if (!QFileInfo(localPath).isFile())
        return QString();
    return readCoverFromTag(localPath, m_cacheDir);
}

QString CoverHelper::cachedCover(const QString &sourcePath) const
{
    const QFileInfo fi(localPathFromSource(sourcePath));
    if (!fi.isFile())
        return QString();
    const QString base = m_cacheDir + QStringLiteral("/cover-") + metadataCacheKey(fi);
    for (const QString &ext : {QStringLiteral(".jpg"), QStringLiteral(".png")}) {
        const QString path = base + ext;
        if (QFileInfo::exists(path))
            return QUrl::fromLocalFile(path).toString();
    }
    return QString();
}

void CoverHelper::findEmbeddedCoverAsync(const QString &sourcePath)
{
    const QString localPath = localPathFromSource(sourcePath);
    const QString cacheDir = m_cacheDir;

    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, sourcePath]() {
        const QString coverUrl = watcher->result();
        watcher->deleteLater();
        // 空结果也要回传：QML 据此决定保留 json 封面还是回退占位图
        emit localCoverReady(sourcePath, coverUrl);
    });
    watcher->setFuture(QtConcurrent::run([localPath, cacheDir]() {
        return readCoverFromTag(localPath, cacheDir);
    }));
}

CoverHelper::Metadata CoverHelper::readMetadata(const QFileInfo &fileInfo, TagLib::FileRef *openRef)
{
    Metadata meta;

    // 同名.json:人工补全=>TAG
    QFile json(fileInfo.absolutePath() + QLatin1Char('/') + fileInfo.completeBaseName()
               + QStringLiteral(".json"));
    if (json.open(QIODevice::ReadOnly) && json.size() <= 4 * 1024 * 1024) {
        const QJsonDocument doc = QJsonDocument::fromJson(json.readAll());
        if (doc.isObject()) {
            const QJsonObject object = doc.object();
            meta.title = jsonFirst(object, { "title", "name", "TITLE" });
            meta.artist = jsonFirst(object, { "artist", "singer", "songer", "ARTIST" });
            meta.album = jsonFirst(object, { "album", "ALBUM" });
            meta.cover = jsonFirst(object, { "cover" });
            const QJsonValue duration = object.value(QStringLiteral("duration"));
            meta.duration = duration.isString() ? duration.toString().toInt() : duration.toInt();
        }
    }

    if (!meta.title.isEmpty() && !meta.artist.isEmpty() && !meta.album.isEmpty() && meta.duration > 0)
        return meta;

    Metadata fromTag;
    if (openRef) {
        fromTag = metadataFromTag(*openRef);
    } else {
#ifdef Q_OS_WIN
        TagLib::FileRef ref(fileInfo.absoluteFilePath().toStdWString().c_str());
#else
        TagLib::FileRef ref(QFile::encodeName(fileInfo.absoluteFilePath()).constData());
#endif
        fromTag = metadataFromTag(ref);
    }

    if (meta.title.isEmpty()) meta.title = fromTag.title;
    if (meta.artist.isEmpty()) meta.artist = fromTag.artist;
    if (meta.album.isEmpty()) meta.album = fromTag.album;
    if (meta.duration <= 0) meta.duration = fromTag.duration;
    return meta;
}

CoverHelper::Metadata CoverHelper::metadataFromTag(TagLib::FileRef &ref)
{
    Metadata meta;
    if (ref.isNull() || ref.file() == nullptr)
        return meta;

    if (const TagLib::Tag *tag = ref.tag()) {
        meta.title = tagToQString(tag->title());
        meta.artist = tagToQString(tag->artist());
        meta.album = tagToQString(tag->album());
    }

    // 完整标签无需再转换整张属性表（其中可能有很长的歌词）。
    if (meta.title.isEmpty() || meta.artist.isEmpty() || meta.album.isEmpty()) {
        const TagLib::PropertyMap properties = ref.file()->properties();
        if (meta.title.isEmpty())
            meta.title = propertyFirst(properties, { "TITLE" });
        if (meta.artist.isEmpty())
            meta.artist = propertyFirst(properties, { "ARTIST", "ALBUMARTIST" });
        if (meta.album.isEmpty())
            meta.album = propertyFirst(properties, { "ALBUM" });
    }

    if (const TagLib::AudioProperties *audio = ref.audioProperties())
        meta.duration = audio->lengthInSeconds();
    return meta;
}

void CoverHelper::clearCache()
{
    QDir dir(m_cacheDir);
    if (dir.exists())
        dir.removeRecursively();
    if (!dir.mkpath(m_cacheDir))
        qWarning() << "！无法重新创建缓存目录:" << m_cacheDir;

    // 文件删了，DB 里存的封面路径就成了死链：清掉引用并标记未提取，下次打开列表时重新提取
    DbService::instance()->submit([](QSqlDatabase &db) {
        QSqlQuery query(db);
        if (!query.exec(QStringLiteral("UPDATE songs SET tagged = 0, tag_cover = ''")))
            qWarning() << "！无法在数据库重设封面缓存:" << query.lastError().text();
    });
}

void CoverHelper::setCacheDir(const QString &path)
{
    if (path.isEmpty() || path == m_cacheDir) return;
    m_cacheDir = path;
    if (!QDir().mkpath(m_cacheDir))
        qWarning() << "Failed to create cache directory:" << m_cacheDir;
}

// 放到线程池：启动时会调用一次，不能占着 UI 线程
// 按 mtime 从旧到新删，新写入的缓存排在最末，不会被误删
void CoverHelper::pruneCache(int maxMB)
{
    if (maxMB <= 0)
        return;
    const QString cacheDir = m_cacheDir;
    (void)QtConcurrent::run([cacheDir, maxMB] {
        QDir dir(cacheDir);
        if (!dir.exists())
            return;

        const qint64 limit = qint64(maxMB) * 1024 * 1024;
        QMultiMap<qint64, QFileInfo> entries;
        qint64 total = 0;
        const QFileInfoList files = dir.entryInfoList(QDir::Files);
        for (const QFileInfo &fi : files) {
            total += fi.size();
            entries.insert(fi.lastModified().toMSecsSinceEpoch(), fi);
        }

        while (total > limit && !entries.isEmpty()) {
            auto it = entries.begin();
            const QFileInfo fi = it.value();
            entries.erase(it);
            total -= fi.size();
            QFile::remove(fi.absoluteFilePath());
        }
    });
}
