// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QObject>
#include <QVariantMap>

class Playback;

// 电台由播放会话持有，离开浏览页也要补歌。只认这次 FM 入队的范围和来源。
class RadioSession final : public QObject
{
    Q_OBJECT
public:
    static RadioSession *instance();
    static bool needsLogin(const QString &source);
    void play(const QString &source, const QVariantMap &station);
    void next();
    void clearError() { m_error.clear(); }

    QVariantMap station() const { return m_station; }
    QVariantMap starting() const { return m_starting; }
    QVariantMap track(int ahead = 0) const;
    QString error() const { return m_error; }
    bool awaiting() const { return m_awaiting; }

signals:
    void changed();

private:
    explicit RadioSession(Playback *player);
    void reset();
    void sync();
    void fetch(const QVariantMap &station, bool refill, int attempts = 3);

    Playback *m_player;
    QString m_source;
    QVariantMap m_station, m_starting;
    QVariantList m_tracks;
    int m_first = -1;
    int m_index = -1;
    quint64 m_request = 0;
    bool m_editing = false;
    bool m_fetching = false;
    bool m_awaiting = false;
    QString m_error;
};
