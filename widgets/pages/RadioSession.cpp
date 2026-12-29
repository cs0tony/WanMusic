// SPDX-License-Identifier: Apache-2.0
#include "RadioSession.h"

#include "PageKit.h"
#include "api/MygoConvert.h"
#include "cpp/MediaIdentity.h"
#include "cpp/QueueModel.h"
#include "cpp/playback/Playback.h"
#include "widgets/controls/QWDialogs.h"

#include <QPointer>
#include <QScopedValueRollback>

RadioSession *RadioSession::instance()
{
    static auto *radio = new RadioSession(Playback::create(nullptr, nullptr));
    return radio;
}

RadioSession::RadioSession(Playback *player)
    : QObject(player), m_player(player)
{
    auto *catalog = SourceCatalog::instance();
    connect(catalog, &SourceCatalog::currentSourceIdChanged, this, &RadioSession::reset);
    connect(catalog, &SourceCatalog::changed, this, [this, catalog] {
        if (!m_source.isEmpty() && (!catalog->isEnabled(m_source) || needsLogin(m_source)))
            reset();
    });
    // IPC 分开发送队列游标与曲目快照。等到此帧提交后再按来源和 hash 对齐。
    connect(player->queue(), &QueueModel::playListIndexChanged, this, &RadioSession::sync,
            Qt::QueuedConnection);
    connect(player->queue(), &QueueModel::contentsChanged, this, [this] {
        // 调序或替换等量曲目也会破坏 FM 范围。编辑后立即让旧请求失效。
        if (!m_editing && (!m_tracks.isEmpty() || m_fetching))
            reset();
    });
    connect(player, &Playback::musicHashChanged, this, &RadioSession::sync, Qt::QueuedConnection);
    connect(player, &Playback::musicSourceChanged, this, &RadioSession::sync, Qt::QueuedConnection);
    connect(player, &Playback::sourceStreamError, this,
            [this](int, const QString &source, const QString &code, const QString &message) {
        if (m_source == source && !m_station.isEmpty()) {
            m_error = message.isEmpty() ? SourceCatalog::instance()->errorText(code, source) : message;
            emit changed();
        }
    });
    // inplay 也表示正尝试播放。不能用一个滞后的加载中快照
    // 抹掉设备已经返回的错误，要等实际载入并播放后再清除。
    auto clearAfterStart = [this] {
        if (m_player->inplay() && m_player->isLoaded() && !m_station.isEmpty()
            && !m_error.isEmpty()) {
            m_error.clear();
            emit changed();
        }
    };
    connect(player, &Playback::inplayChanged, this, clearAfterStart);
    connect(player, &Playback::isLoadedChanged, this, clearAfterStart);
}

void RadioSession::reset()
{
    ++m_request;
    m_tracks.clear();
    m_station.clear();
    m_starting.clear();
    m_source.clear();
    m_error.clear();
    m_first = m_index = -1;
    m_fetching = m_awaiting = false;
    emit changed();
}

bool RadioSession::needsLogin(const QString &source)
{
    auto *catalog = SourceCatalog::instance();
    return !catalog->isSignedIn(source)
        && catalog->sourceInfo(source).value("exports").toStringList().contains("signIn");
}

QVariantMap RadioSession::track(int ahead) const
{
    if (m_index < m_first || m_first < 0)
        return {};
    const QVariantMap row = m_tracks.value(m_index - m_first + ahead).toMap();
    const auto item = m_player->queue()->trackAt(m_index + ahead);
    if (row.isEmpty() || item.path != row.value("id").toString()
        || item.source != MediaIdentity::handle(m_source))
        return {};
    return row;
}

void RadioSession::sync()
{
    if (m_tracks.isEmpty())
        return;
    auto *queue = m_player->queue();
    const int index = queue->playListIndex();
    const auto item = queue->trackAt(index);
    if (item.source != m_player->musicSource() || item.path != m_player->musicHash())
        return; // 队列与播放快照尚未对齐
    if (index == m_index || (m_index < 0 && index < m_first))
        return;
    if (m_index >= 0 && !m_starting.isEmpty()) {
        ++m_request;
        m_starting.clear();
        m_fetching = false;
    }
    m_index = index;
    if (track().isEmpty()) {
        reset();
        return;
    }
    // 即时失败的 stream 错误可能比首条播放快照先抵达。
    if (m_player->inplay() && m_player->isLoaded())
        m_error.clear();
    emit changed();
    if (index >= queue->count() - 2 && !m_fetching)
        fetch(m_station, true);
}

void RadioSession::play(const QString &source, const QVariantMap &station)
{
    auto *catalog = SourceCatalog::instance();
    if (source != catalog->currentSourceId() || !catalog->isEnabled(source)
        || station.value("id").toString().isEmpty())
        return;
    const auto stationSource = catalog->sourceInfo(source);
    const auto exports = stationSource.value("exports").toStringList();
    if (!stationSource.value("exportsPending").toBool() && !exports.contains("stationNext")) {
        QWTip::show(tr("当前音源不支持电台播放"), 2);
        return;
    }
    if (needsLogin(source)) {
        PageKit::promptSignIn(source);
        return;
    }
    if (m_station.value("id") == station.value("id") && !track().isEmpty()) {
        if (!m_starting.isEmpty()) {
            ++m_request;
            m_starting.clear();
            m_fetching = false;
            emit changed();
        }
        if (!m_player->inplay())
            m_player->togglePlay();
        return;
    }
    if (station == m_starting)
        return;
    m_source = source;
    m_starting = station;
    m_awaiting = false;
    m_error.clear();
    emit changed();
    fetch(station, false);
}

void RadioSession::fetch(const QVariantMap &station, bool refill, int attempts)
{
    const auto request = ++m_request;
    m_fetching = true;
    const auto before = m_player->musicHash();
    const int beforeSource = m_player->musicSource();
    SourceCatalog::instance()->request(m_source, "stationNext", {{"id", station.value("id")}},
        20000, [self = QPointer<RadioSession>(this), this, request, station, refill, attempts,
                before, beforeSource](const SourceCatalog::Reply &reply) {
        if (!self || request != m_request)
            return;
        auto *queue = m_player->queue();
        if ((!refill && (m_player->musicHash() != before || m_player->musicSource() != beforeSource))
            || (refill && (queue->count() != m_first + m_tracks.size() || track().isEmpty()))) {
            reset();
            return;
        }
        QVariantList rows;
        QVector<QueueTrack> batch;
        const int source = MediaIdentity::handle(m_source);
        if (reply.ok && source > 0) {
            const auto tracks = MygoConvert::pickList(reply.value, {"tracks"});
            for (const auto &entry : tracks) {
                const auto raw = entry.toMap();
                if (raw.value("unavailable").toBool() || raw.value("id").toString().isEmpty())
                    continue;
                const auto row = MygoConvert::song(raw);
                rows.append(row);
                batch.append({row.value("title").toString(), row.value("id").toString(),
                              row.value("artist").toString(), source, row.value("cover").toString()});
                if (batch.size() == 200)
                    break;
            }
            if (batch.isEmpty() && attempts > 1) {
                fetch(station, refill, attempts - 1);
                return;
            }
        }
        m_fetching = false;
        m_starting.clear();
        const bool advance = m_awaiting;
        m_awaiting = false;
        if (batch.isEmpty()) {
            const QString error = reply.ok ? tr("电台暂时没有可播放的歌曲，请稍后重试")
                : reply.message.isEmpty() ? SourceCatalog::instance()->errorText(reply.code, m_source)
                                          : reply.message;
            if (m_station.isEmpty() || advance)
                m_error = error;
            QWTip::show(error, 2);
            emit changed();
            return;
        }
        const QScopedValueRollback<bool> guard(m_editing, true);
        if (!refill) {
            // 保留用户原有队列。切台时仅撤去尚未播放、且仍属于原电台的尾部。
            if (m_index >= 0 && queue->count() == m_first + m_tracks.size()
                && !track().isEmpty())
                queue->remove(m_index + 1, queue->count() - m_index - 1);
            m_first = queue->count();
            m_index = -1;
            m_tracks.clear();
            m_station = station;
        }
        if (!refill || advance)
            m_error.clear();
        const int first = queue->count();
        m_tracks += rows;
        // 电台可能再次推荐队列内的歌，保留本轮顺序和重复曲目。
        queue->appendTracks(batch, false);
        if (!refill || advance)
            m_player->playIndex(first);
        sync();
        emit changed();
    });
}

void RadioSession::next()
{
    if (track().isEmpty() || !m_starting.isEmpty() || m_awaiting)
        return;
    if (!track(1).isEmpty()) {
        m_player->playIndex(m_index + 1);
        return;
    }
    m_awaiting = true;
    emit changed();
    if (!m_fetching)
        fetch(m_station, true);
}
