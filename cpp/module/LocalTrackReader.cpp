// SPDX-License-Identifier: Apache-2.0
#include "LocalTrackReader.h"

#include <QDir>
#include <QUrl>
#include <algorithm>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
}

namespace {
// ADTS AAC 等格式 TagLib 不提供音频属性。只在缺时长时探测本地音频，
// 禁止网络、分片列表等输入，并限定探测量，不创建播放器或解码整曲。
bool probeAudio(const QString &path, CoverHelper::Metadata &meta)
{
    AVFormatContext *ctx = nullptr;
    AVDictionary *options = nullptr;
    av_dict_set(&options, "protocol_whitelist", "file", 0);
    av_dict_set(&options, "format_whitelist",
                "aac,ac3,eac3,asf,avi,flac,matroska,webm,mov,mp4,m4a,3gp,3g2,mj2,mp3,ogg,wav", 0);
    av_dict_set(&options, "probesize", "131072", 0);
    av_dict_set(&options, "analyzeduration", "1000000", 0);
    const int result = avformat_open_input(&ctx, path.toUtf8().constData(), nullptr, &options);
    av_dict_free(&options);
    if (result < 0)
        return false;

    if (ctx->duration <= 0)
        avformat_find_stream_info(ctx, nullptr);
    const int audio = av_find_best_stream(ctx, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (audio >= 0) {
        const auto *stream = ctx->streams[audio];
        const auto fill = [&](QString &value, const char *name) {
            if (!value.isEmpty())
                return;
            const auto *entry = av_dict_get(ctx->metadata, name, nullptr, 0);
            if (!entry)
                entry = av_dict_get(stream->metadata, name, nullptr, 0);
            if (entry)
                value = QString::fromUtf8(entry->value).trimmed();
        };
        fill(meta.title, "title");
        fill(meta.artist, "artist");
        fill(meta.artist, "album_artist");
        fill(meta.album, "album");
        if (ctx->duration > 0)
            meta.duration = qMax(1, int(ctx->duration / AV_TIME_BASE));
        else if (stream->duration > 0)
            meta.duration = qMax(1, int(stream->duration * av_q2d(stream->time_base)));
    }
    avformat_close_input(&ctx);
    return audio >= 0;
}

// 文件名兜底：把「歌手 - 曲名」形态的主干拆进 title/artist。
// 标签或同名 JSON 已给出 title 时文件名完全不参与。
void inferName(const QString &stem, CoverHelper::Metadata &meta)
{
    // 已有标题 → meta 整体冻结，artist/album 一概不动
    if (!meta.title.isEmpty())
        return;
    // 先整段兜底；下面任何一处早退都保持这个标题
    meta.title = stem;
    // 只认第一个「 - 」（空格-横线-空格），子串逐字符精确匹配
    const qsizetype split = stem.indexOf(QLatin1String(" - "));
    // 没有分隔符，或分隔符顶在开头（歌手侧为空）→ 不拆
    if (split <= 0)
        return;
    const QString before = stem.left(split).trimmed();
    const QString after = stem.mid(split + 3).trimmed();
    // 分隔符右侧没有内容 → 不拆
    if (after.isEmpty())
        return;
    // 歌手侧只剩曲序前缀（纯数字/点；trim 后为空串同样命中）→ 不拆
    const bool trackNumberOnly = std::all_of(before.cbegin(), before.cend(), [](QChar c) {
        return c.isDigit() || c == QLatin1Char('.');
    });
    if (trackNumberOnly)
        return;
    meta.title = after;
    // 歌手只在空缺时补；标签/JSON 已给的歌手不覆盖
    if (meta.artist.isEmpty())
        meta.artist = before;
}
} // namespace

CoverHelper::Metadata LocalTrackReader::read(const QString &source, const QString &cacheDir,
                                             bool &failed)
{
    const QUrl url(source);
    const QFileInfo file(url.isLocalFile() ? url.toLocalFile() : source);
    CoverHelper::Metadata meta;
    const QString embedded = CoverHelper::readCoverFromTag(file.absoluteFilePath(), cacheDir,
                                                           &meta, &failed);
    if (meta.duration <= 0 && file.isFile() && probeAudio(file.absoluteFilePath(), meta))
        failed = false;
    inferName(file.completeBaseName(), meta);
    if (!embedded.isEmpty()) {
        meta.cover = embedded;
    } else if (!meta.cover.isEmpty()) {
        // 与播放页一致，同名 JSON 可提供相对路径、绝对路径或 URL。
        const QUrl cover(meta.cover);
        if (cover.isLocalFile() || !meta.cover.contains(QLatin1String("://"))) {
            const QFileInfo image(file.absoluteDir(), cover.isLocalFile() ? cover.toLocalFile() : meta.cover);
            meta.cover = image.isFile() ? QUrl::fromLocalFile(image.absoluteFilePath()).toString()
                                        : QString();
        }
    }
    return meta;
}

QString LocalTrackReader::nearbyCover(const QFileInfo &file)
{
    static const QStringList suffixes = { ".jpg", ".jpeg", ".png", ".webp", ".bmp", ".gif" };
    const QString dir = file.absolutePath();
    auto it = m_pictures.find(dir);
    if (it == m_pictures.end()) {
        it = m_pictures.insert(dir, {});
        QStringList patterns;
        for (const auto &suffix : suffixes)
            patterns << QLatin1Char('*') + suffix;
        const auto names = QDir(dir).entryList(patterns, QDir::Files, QDir::NoSort);
        for (const QString &name : names)
            it->insert(name.toLower(), name);
    }
    if (it->isEmpty())
        return {};
    const QStringList bases = { file.completeBaseName().toLower(), "cover", "folder", "front",
                                "album", "albumart" };
    for (const QString &base : bases) {
        for (const QString &suffix : suffixes) {
            const auto picture = it->constFind(base + suffix);
            if (picture != it->cend())
                return QUrl::fromLocalFile(QDir(dir).filePath(*picture)).toString();
        }
    }
    return {};
}
