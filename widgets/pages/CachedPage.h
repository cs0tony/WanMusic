// SPDX-License-Identifier: Apache-2.0

#ifndef WANMUSIC_PAGES_CACHEDPAGE_H
#define WANMUSIC_PAGES_CACHEDPAGE_H

#include "PageKit.h"

#include <QDeadlineTimer>
#include <QSet>

class SongListView;
class OnlineListModel;

// Cache plugin replies, never widgets. Two hosts can observe the same request
// (e.g. sidebar Discover and PageDiscover, or Liked and the account tab).
class PageCache final : public QObject
{
    Q_OBJECT
public:
    enum Mode { Open, Refresh, More };
    struct Entry {
        QVariant value;
        QString error;
        QDeadlineTimer fresh;
        quint64 request = 0;    // zero when idle
        quint64 firstPage = 0;  // unchanged while paginating liked songs or episodes
        quint64 revision = 0;   // zero until the first successful reply
        int scroll = 0;
        QString station;
        bool more = false;
        int nextOffset = 0;    // the source cursor can differ from the number of playable rows
        QVariantMap show;
        QSet<QString> episodeIds;
        int episodeProbe = -1; // retry count for implicit offsets, disabled for explicit ones
        std::function<void(const Entry &)> pendingPlay;
    };
    static PageCache *instance();
    static QString browseKey(const QString &page);
    static QString showKey(const QString &id) { return QStringLiteral("show:") + id; }
    void load(const QString &source, const QString &key, Mode mode);
    // Play the episodes already loaded, or join the initial show request.
    void forPlayback(const QString &source, const QString &id,
                     const std::function<void(const Entry &)> &play);
    void playlistsChanged(const QString &source);
    Entry *lookup(const QString &source, const QString &key);

signals:
    void updated(const QString &source, const QString &key);
    void invalidated(const QString &source, const QString &key);
    void forgotten(const QString &source);

private:
    explicit PageCache(SourceCatalog *catalog);
    void invalidate(const QString &source, const QString &key);
    struct Library {
        QVariantList identity;
        QHash<QString, Entry> entries;
        QStringList browseOrder;
        QStringList showOrder;
    };
    QHash<QString, Library> m_libraries;
    quint64 m_serial = 0;
};

// The active subscription follows the route. A late reply updates only its
// own cache slot and cannot change the new page or the title bar spinner.
class CachedPage : public OnlinePage
{
    Q_OBJECT
protected:
    explicit CachedPage(QWidget *parent);
    using Display = std::function<void(const PageCache::Entry &)>;
    void bind(const QString &source, const QString &key, PageCache::Mode mode, Display display);
    void bindLiked(const QString &source, SongListView *view, OnlineListModel *model,
                   PageCache::Mode mode);
    PageCache::Entry *entry() const;
    void unbind();

signals:
    void contextChanged();
    void refreshRequested();

private:
    void sync();
    QString m_source;
    QString m_key;
    quint64 m_displayed = 0;
    quint64 m_likedFirstPage = 0;
    Display m_display;
};

#endif
