// SPDX-License-Identifier: Apache-2.0
#include "DownloadFiles.h"
#include "DbService.h"
#include "MediaIdentity.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSemaphore>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryFile>
#include <QUrl>

#include <audioproperties.h>
#include <fileref.h>
#include <tpropertymap.h>
#include <tvariant.h>

#include <memory>

namespace {

bool enabled(const QVariantMap &meta, const QString &key)
{
    return meta.value(key, true).toBool();
}

QString timedLyrics(const QVariantMap &meta)
{
    if (!enabled(meta, "downloadLyrics"))
        return {};
    const auto lines = meta.value("lyrics").toList();
    const auto translations = meta.value("translate").toList();
    QStringList text;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const auto line = lines.at(i).toMap();
        const qint64 ms = qMax<qint64>(0, line.value("time").toLongLong());
        const auto stamp = QStringLiteral("[%1:%2.%3]").arg(ms / 60000, 2, 10, QChar('0'))
            .arg(ms / 1000 % 60, 2, 10, QChar('0')).arg(ms % 1000, 3, 10, QChar('0'));
        const auto original = line.value("text").toString().trimmed();
        if (original.isEmpty())
            continue;
        text.append(stamp + original);
        const auto value = translations.value(i);
        const auto translation = value.toMap().value("text", value).toString().trimmed();
        if (!translation.isEmpty() && translation != original)
            text.append(stamp + translation);
    }
    return text.join('\n');
}

QByteArray coverBytes(const QVariantMap &meta, bool jpegOnly)
{
    auto bytes = meta.value("coverData").toByteArray();
    if (bytes.isEmpty() || !enabled(meta, "downloadCover"))
        return {};
    QBuffer input(&bytes);
    input.open(QIODevice::ReadOnly);
    QImageReader reader(&input);
    const auto size = reader.size();
    if (!size.isValid() || qint64(size.width()) * size.height() > 32 * 1024 * 1024)
        return {};
    const auto format = reader.format();
    const auto image = reader.read();
    if (image.isNull())
        return {};
    if (format == "jpeg" || (!jpegOnly && format == "png"))
        return bytes;
    QByteArray jpeg;
    QBuffer output(&jpeg);
    output.open(QIODevice::WriteOnly);
    return image.save(&output, "JPEG", 92) ? jpeg : QByteArray();
}

TagLib::FileRef openAudio(const QString &path, bool properties = false)
{
#ifdef Q_OS_WIN
    return TagLib::FileRef(path.toStdWString().c_str(), properties);
#else
    return TagLib::FileRef(QFile::encodeName(path).constData(), properties);
#endif
}

TagLib::String utf8(const QString &text)
{
    return TagLib::String(text.toUtf8().constData(), TagLib::String::UTF8);
}

TagLib::ByteVector imageData(const QByteArray &cover)
{
    return TagLib::ByteVector(cover.constData(), size_t(cover.size()));
}

bool patchTags(const QString &path, const QVariantMap &tags, const QString &lyrics,
               const QByteArray &cover)
{
    auto ref = openAudio(path, true);
    if (ref.isNull() || !ref.audioProperties() || ref.audioProperties()->sampleRate() <= 0)
        return false;
    if (!tags.isEmpty() || !lyrics.isEmpty()) {
        auto properties = ref.properties();
        for (auto i = tags.cbegin(); i != tags.cend(); ++i)
            properties.replace(utf8(i.key()), TagLib::StringList(utf8(i.value().toString())));
        if (!lyrics.isEmpty())
            properties.replace("LYRICS", TagLib::StringList(utf8(lyrics)));
        ref.setProperties(properties);
    }
    if (!cover.isEmpty()) {
        const char *mime = cover.startsWith("\x89PNG") ? "image/png" : "image/jpeg";
        TagLib::List<TagLib::VariantMap> pictures{
            {{"data", imageData(cover)}, {"pictureType", "Front Cover"},
             {"mimeType", TagLib::String(mime)}, {"description", TagLib::String()}}};
        for (const auto &picture : ref.complexProperties("PICTURE")) {
            if (picture.value("pictureType").toString() != "Front Cover")
                pictures.append(picture);
        }
        ref.setComplexProperties("PICTURE", pictures);
    }
    return ref.save();
}

// TagLib 可能已部分写入才返回失败。只用校验过的同目录副本替换暂存文件。
bool patchCopy(const QString &path, const QVariantMap &tags, const QString &lyrics,
               const QByteArray &cover)
{
    const QFileInfo file(path);
    QTemporaryFile copy(file.absolutePath() + "/.wan-tags-XXXXXX." + file.suffix());
    QFile audio(path);
    if (file.isSymLink() || !audio.open(QIODevice::ReadOnly) || !copy.open())
        return false;
    QByteArray block(256 * 1024, Qt::Uninitialized);
    for (;;) {
        const auto n = audio.read(block.data(), block.size());
        if (n < 0 || copy.write(block.constData(), n) != n)
            return false;
        if (!n)
            break;
    }
    if (!copy.flush())
        return false;
    audio.close();
    const auto name = copy.fileName();
    copy.close();
    if (!patchTags(name, tags, lyrics, cover))
        return false;
    {
        const auto check = openAudio(name, true);
        if (check.isNull() || !check.audioProperties() || check.audioProperties()->sampleRate() <= 0)
            return false;
    }
    if (!copy.renameOverwrite(path))
        return false;
    copy.setAutoRemove(false);
    return true;
}

bool hasCover(const TagLib::FileRef &ref, const QByteArray &cover)
{
    if (ref.isNull())
        return false;
    const auto bytes = imageData(cover);
    for (const auto &picture : ref.complexProperties("PICTURE")) {
        if (picture.value("data").toByteVector() == bytes)
            return true;
    }
    return false;
}

QString sidecar(const QString &path, const QString &extension)
{
    const QFileInfo file(path);
    return file.absolutePath() + '/' + file.completeBaseName() + extension;
}

QString digest(const QByteArray &contents)
{
    return QString::fromLatin1(QCryptographicHash::hash(contents, QCryptographicHash::Sha256).toHex());
}

bool saveSidecar(const QString &path, const QByteArray &contents)
{
    // rename 不覆盖已有同名文件，也不留下只写了一半的附件。
    QTemporaryFile out(QFileInfo(path).absolutePath() + "/.wan-attachment-XXXXXX");
    if (contents.isEmpty() || !out.open() || out.write(contents) != contents.size() || !out.flush())
        return false;
    out.close();
    if (!out.rename(path))
        return false;
    out.setAutoRemove(false);
    return true;
}

// 只让下载工作线程等候 SQL 完成，确保任务切换到“已完成”时另一进程能立刻查到记录。
bool runQuery(const QString &sql, const QVariantList &params,
              const std::function<void(QSqlQuery &)> &read = {})
{
    QSemaphore done;
    bool ok = false;
    // 写失败时 DbService 会重开连接并重放任务，直到任务对象销毁才允许调用方返回。
    DbService::instance()->submit([&, finished = std::make_shared<QSemaphoreReleaser>(done)](QSqlDatabase &db) {
        if (ok)
            return;
        QSqlQuery query(db);
        if (db.isOpen() && query.prepare(sql)) {
            for (const auto &value : params)
                query.addBindValue(value);
            ok = query.exec();
            if (ok && read)
                read(query);
            if (!ok)
                DbService::markWriteFailed(query.lastError());
        }
    });
    done.acquire();
    return ok;
}

QString serialize(const QVariantMap &metadata)
{
    return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(metadata)).toJson(QJsonDocument::Compact));
}

QVariantMap deserialize(const QVariant &data)
{
    return QJsonDocument::fromJson(data.toByteArray()).object().toVariantMap();
}

} // namespace

QString DownloadFiles::prepare(const QString &tempAudioPath, const QString &finalPath,
                               const QVariantMap &meta)
{
    const bool embed = enabled(meta, "downloadEmbed");
    const auto lyrics = embed ? timedLyrics(meta) : QString();
    const auto cover = embed ? coverBytes(meta, false) : QByteArray();
    QVariantMap tags;
    if (enabled(meta, "downloadMetadata")) {
        for (const auto &key : {"title", "artist", "album"}) {
            const auto value = meta.value(key).toString().trimmed();
            if (!value.isEmpty())
                tags.insert(QString::fromLatin1(key).toUpper(), value);
        }
    }
    if (tags.isEmpty() && lyrics.isEmpty() && cover.isEmpty())
        return {};
    if (QFileInfo(tempAudioPath) == QFileInfo(finalPath)
        || !patchCopy(tempAudioPath, tags, lyrics, cover))
        return QObject::tr("无法写入标签，已保留原音频");
    return {};
}

QString DownloadFiles::record(const QString &finalPath, const QVariantMap &meta)
{
    const QFileInfo file(finalPath);
    if (!file.isFile())
        return QObject::tr("下载的音频文件不存在");
    QStringList warnings;
    QVariantMap row;
    for (const auto &key : {"title", "artist", "album", "duration", "hash", "quality", "type"}) {
        if (meta.contains(key))
            row.insert(key, meta.value(key));
    }
    row.insert("providerId", meta.value("providerId", MediaIdentity::providerId(meta.value("source", -2).toInt())));
    const bool embed = enabled(meta, "downloadEmbed");
    const auto lyrics = timedLyrics(meta);
    const bool downloadCover = enabled(meta, "downloadCover");
    const auto cover = downloadCover ? meta.value("coverData").toByteArray() : QByteArray();
    const auto ref = embed && (!lyrics.isEmpty() || !cover.isEmpty())
        ? openAudio(finalPath) : TagLib::FileRef();
    auto save = [&](const QString &ext, const QByteArray &data, const QString &label) {
        const auto path = sidecar(finalPath, ext);
        if (!saveSidecar(path, data)) {
            warnings << QObject::tr("%1无法保存为独立文件（同名文件已存在或写入失败）").arg(label);
            return;
        }
        row.insert(ext, digest(data));
        if (ext == ".jpg")
            row.insert("cover", QUrl::fromLocalFile(path).toString());
        if (embed)
            warnings << QObject::tr("%1无法内嵌，已另存为 %2").arg(label, QFileInfo(path).fileName());
    };
    if (downloadCover) {
        row.insert("cover", meta.value("cover"));
        // 正常内嵌的 JPEG/PNG 直接比对字节，不重复解码大图。其它格式会在写入时转为 JPEG。
        if (!cover.isEmpty() && (!embed || !hasCover(ref, cover))) {
            const auto jpeg = coverBytes(meta, true);
            if (jpeg.isEmpty())
                warnings << QObject::tr("封面图片无效");
            else if (!embed || jpeg == cover || !hasCover(ref, jpeg))
                save(".jpg", jpeg, QObject::tr("封面"));
        }
    }
    if (!lyrics.isEmpty()) {
        row.insert("lyrics", meta.value("lyrics"));
        row.insert("translate", meta.value("translate"));
        if (!embed || ref.isNull() || !ref.properties().value("LYRICS").contains(utf8(lyrics)))
            save(".lrc", lyrics.toUtf8(), QObject::tr("歌词"));
    }
    if (!runQuery("INSERT OR REPLACE INTO download_files(path,metadata,imported) VALUES(?,?,?)",
                  {file.absoluteFilePath(), serialize(row), meta.value("downloadAutoImport").toBool()}))
        warnings << QObject::tr("无法保存下载记录");
    return warnings.join(QStringLiteral("，"));
}

static QMap<QString, QVariantMap> readRecords(bool importedOnly)
{
    // 歌词 JSON 的解析移出共享 SQL 线程。本地库无需取回歌词正文。
    QMap<QString, QByteArray> rows;
    const auto sql = importedOnly
        ? "SELECT path,json_remove(metadata,'$.lyrics','$.translate') FROM download_files WHERE imported=1"
        : "SELECT path,metadata FROM download_files";
    runQuery(sql, {}, [&](QSqlQuery &query) {
        while (query.next())
            rows.insert(query.value(0).toString(), query.value(1).toByteArray());
    });
    QMap<QString, QVariantMap> result;
    for (auto it = rows.cbegin(); it != rows.cend(); ++it) {
        if (importedOnly) {
            const QFileInfo file(it.key());
            if (!file.isFile() || file.isSymLink())
                continue;
        }
        auto fields = deserialize(it.value());
        fields.remove(".jpg");
        fields.remove(".lrc");
        result.insert(it.key(), fields);
    }
    return result;
}

QMap<QString, QVariantMap> DownloadFiles::records()
{
    return readRecords(false);
}

QMap<QString, QVariantMap> DownloadFiles::importedSongs()
{
    return readRecords(true);
}

void DownloadFiles::syncMetadata(const QString &path, const QVariantMap &fields)
{
    runQuery("UPDATE download_files SET metadata=json_patch(metadata, ?) WHERE path=?",
             {serialize(fields), path});
}

void DownloadFiles::forget(const QString &path)
{
    QVariantMap meta;
    runQuery("SELECT metadata FROM download_files WHERE path=?", {path}, [&](QSqlQuery &query) {
        if (query.next())
            meta = deserialize(query.value(0));
    });
    if (meta.isEmpty())
        return;
    // 同名附件可能是用户事先放好或后来修改过的，只清理由本次下载生成且未变化的文件。
    for (const auto &ext : {".jpg", ".lrc"}) {
        const auto expected = meta.value(ext).toString();
        QFile attachment(sidecar(path, ext));
        if (!expected.isEmpty() && !QFileInfo(attachment).isSymLink()
            && attachment.open(QIODevice::ReadOnly) && attachment.size() <= 32 * 1024 * 1024
            && digest(attachment.readAll()) == expected)
            attachment.remove();
    }
    runQuery("DELETE FROM download_files WHERE path=?", {path});
}
