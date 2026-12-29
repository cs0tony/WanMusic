// SPDX-License-Identifier: Apache-2.0

#include "CachedPage.h"

#include "Browse.h"
#include "SongListView.h"
#include "api/MygoConvert.h"
#include "api/OnlineListModel.h"
#include "cpp/MediaIdentity.h"
#include "widgets/controls/QWDialogs.h"

#include <QShortcut>
#include <algorithm>
#include <limits>
#include <utility>

namespace {
QVariantList identity(const QString &source)
{
    const auto info = SourceCatalog::instance()->sourceInfo(source);
    return {info.value("enabled"), info.value("version"), info.value("settings"),
            info.value("loggedIn").toBool(), info.value("nickname").toString()};
}

// The show contract supplies episodes and more. Some sources also expose
// the next offset or the size of the page before unplayable rows were removed.
int episodeCursor(const QVariantMap &reply, int offset, int count)
{
    const auto next = reply.value("nextOffset").toString().toInt();
    if (next > offset)
        return next;
    const auto size = reply.value("pageSize").toString().toInt();
    if (size >= count && size > 0 && size <= std::numeric_limits<int>::max() - offset)
        return offset + size;
    return 0;
}

// Always try the real offset first. A page-indexed source filtering out
// episodes can return the preceding page again. Only on zero progress,
// advance by 1, 2, 4, ... until a new page arrives. Five probes cover up to
// 31 omitted rows and bound the cost of sources ignoring the offset.
bool appendEpisodes(PageCache::Entry &entry, const QVariant &value, int offset)
{
    const auto reply = value.toMap();
    const auto rows = Browse::firstTrackRows(Browse::normalize(value));
    const int count = rows.size();
    const int cursor = episodeCursor(reply, offset, count);
    const bool more = MygoConvert::pickMore(value);
    auto combined = offset ? entry.value.toList() : QVariantList{};
    if (!offset) {
        entry.episodeIds.clear();
        entry.show.clear();
    }
    const auto before = combined.size();
    // Preserve unkeyed items (e.g. unavailable episodes), but never append
    // a verbatim repeat of the last page. Keyed overlaps can span any page.
    if (count && (before < count || !std::equal(rows.cbegin(), rows.cend(), combined.cend() - count))) {
        for (const auto &row : rows) {
            const auto id = row.toMap().value("hash").toString();
            if (!id.isEmpty()) {
                if (entry.episodeIds.contains(id))
                    continue;
                entry.episodeIds.insert(id);
            }
            combined.append(row);
        }
    }
    const bool added = combined.size() > before;
    constexpr int maxProbes = 5;
    if (!added && count && more && !cursor && entry.episodeProbe >= 0 && entry.episodeProbe < maxProbes) {
        const int step = 1 << entry.episodeProbe;
        if (step <= std::numeric_limits<int>::max() - offset) {
            ++entry.episodeProbe;
            entry.nextOffset = offset + step;
            return false;
        }
    }
    auto metadata = reply.value("show").toMap();
    if (metadata.isEmpty()) {
        metadata = reply;
        metadata.remove("episodes");
        metadata.remove("tracks");
    }
    if (offset && metadata.value("description").toString().isEmpty())
        metadata.remove("description");
    entry.show.insert(metadata);
    entry.value = combined;
    entry.episodeProbe = cursor ? -1 : 0;
    entry.nextOffset = cursor;
    if (!cursor && count <= std::numeric_limits<int>::max() - offset)
        entry.nextOffset = offset + count;
    entry.more = added && more && entry.nextOffset > offset;
    return true;
}
} // namespace

PageCache *PageCache::instance()
{
    static auto *cache = new PageCache(SourceCatalog::instance());
    return cache;
}

PageCache::PageCache(SourceCatalog *catalog) : QObject(catalog)
{
    connect(catalog, &SourceCatalog::changed, this, [this] {
        // A catalog refresh alone (e.g. exports becoming known) isn't a login.
        for (const auto &id : m_libraries.keys()) {
            if (m_libraries[id].identity != identity(id)) {
                m_libraries.remove(id);
                emit forgotten(id);
            }
        }
    });
    connect(catalog, &SourceCatalog::currentSourceIdChanged, this, [this] {
        // Keep completed answers per source, detach all in-flight responses.
        for (auto &library : m_libraries)
            for (auto &entry : library.entries) {
                entry.request = 0;
                entry.pendingPlay = {};
            }
    });
    connect(catalog, &SourceCatalog::trackLikedChanged, this,
            [this](const QString &source) { invalidate(source, "liked"); });
}

QString PageCache::browseKey(const QString &page)
{
    return page == "fm" ? QStringLiteral("stations") : QStringLiteral("browse:") + page;
}

PageCache::Entry *PageCache::lookup(const QString &source, const QString &key)
{
    auto lib = m_libraries.find(source);
    if (lib == m_libraries.end())
        return nullptr;
    auto it = lib->entries.find(key);
    return it == lib->entries.end() ? nullptr : &it.value();
}

void PageCache::invalidate(const QString &source, const QString &key)
{
    if (auto *e = lookup(source, key)) {
        e->fresh = {};
        e->request = 0; // a mutation wins over an older read
        emit invalidated(source, key);
    }
}

void PageCache::playlistsChanged(const QString &source)
{
    for (const auto &key : {"playlists", "browse:me", "browse:playlists"})
        invalidate(source, key);
}

void PageCache::forPlayback(const QString &source, const QString &id,
                            const std::function<void(const Entry &)> &play)
{
    const QString key = showKey(id);
    load(source, key, Open);
    auto *e = lookup(source, key);
    if (!e)
        return;
    if (e->revision || !e->request)
        play(*e);
    else
        e->pendingPlay = play;
}

void PageCache::load(const QString &source, const QString &key, Mode mode)
{
    auto *catalog = SourceCatalog::instance();
    if (source.isEmpty())
        return;
    auto &library = m_libraries[source];
    if (library.identity.isEmpty())
        library.identity = identity(source);
    if (key.isEmpty() || !catalog->isEnabled(source))
        return;
    const bool browse = key.startsWith("browse:");
    const bool show = key.startsWith("show:");
    if (browse || show) {
        auto &order = show ? library.showOrder : library.browseOrder;
        order.removeOne(key);
        order.append(key);
        if (order.size() > 24)
            library.entries.remove(order.takeFirst());
    }
    auto &e = library.entries[key];
    const bool more = mode == More;
    if (e.request || (mode == Open && e.revision && !e.fresh.hasExpired())
        || (more && !e.more))
        return;

    const auto request = ++m_serial;
    e.request = request;
    e.error.clear();
    const int offset = more ? e.nextOffset : 0;
    // Home and the listener's lists age from dispatch. Browse ages from receipt.
    const QDeadlineTimer deadline(key == "home" ? 3600000 : 30000, Qt::PreciseTimer);
    auto finish = [this, source, key, request, more, browse, show, offset, deadline, catalog](const SourceCatalog::Reply &r) {
        auto *entry = lookup(source, key);
        if (!entry || entry->request != request)
            return;
        entry->request = 0;
        if (!r.ok) {
            if (!show || !entry->revision)
                entry->fresh = {};
            entry->error = r.message.isEmpty() ? catalog->errorText(r.code, source) : r.message;
        } else {
            if (show && !appendEpisodes(*entry, r.value, offset)) {
                load(source, key, More);
                return;
            }
            entry->revision = request;
            if (key == "stations" || show)
                entry->fresh = QDeadlineTimer(QDeadlineTimer::Forever);
            else if (browse)
                entry->fresh = QDeadlineTimer(30000, Qt::PreciseTimer);
            else if (!more)
                entry->fresh = deadline;
            if ((key == "liked" || show) && !more)
                entry->firstPage = request;
            if (key == "liked") {
                const auto rows = MygoConvert::songs(MygoConvert::pickList(r.value, {"tracks", "songs", "list", "info"}));
                auto combined = more ? entry->value.toList() : QVariantList{};
                combined.append(rows);
                entry->value = combined;
                entry->nextOffset = offset + int(rows.size());
                entry->more = !rows.isEmpty() && MygoConvert::pickMore(r.value);
            } else if (!show) {
                entry->value = r.value;
            }
        }
        if (auto play = std::exchange(entry->pendingPlay, {}))
            play(*entry);
        emit updated(source, key);
    };
    emit updated(source, key);
    if (key == "stations") {
        catalog->request(source, key, {}, 25000, [=, this](const SourceCatalog::Reply &r) {
            auto *entry = lookup(source, key);
            if (!entry || entry->request != request)
                return;
            if (!catalog->sourceInfo(source).contains("exports"))
                catalog->refresh();
            if (!r.ok && r.code == "unsupported")
                catalog->request(source, "browse", {{"page", "fm"}}, 25000, finish);
            else
                finish(r);
        });
        return;
    }
    if (show) {
        catalog->request(source, "show", {{"id", key.mid(5)}, {"offset", offset}}, 25000, finish);
        return;
    }
    QVariantMap args;
    if (browse)
        args.insert("page", key.mid(7));
    if (key == "liked")
        args.insert("offset", offset);
    catalog->request(source, browse ? QStringLiteral("browse") : key, args, 25000, finish);
}

CachedPage::CachedPage(QWidget *parent) : OnlinePage(parent)
{
    auto *cache = PageCache::instance();
    connect(cache, &PageCache::updated, this, [this](const QString &id, const QString &key) {
        if (m_source == id && m_key == key)
            sync();
    });
    connect(cache, &PageCache::invalidated, this, [this, cache](const QString &id, const QString &key) {
        if (m_source == id && m_key == key) {
            if (isVisible())
                cache->load(id, key, PageCache::Open);
            else
                resetLoading();
        }
    });
    connect(cache, &PageCache::forgotten, this, [this](const QString &id) {
        if (id == m_source) {
            resetLoading();
            emit contextChanged();
        }
    });
    connect(SourceCatalog::instance(), &SourceCatalog::currentSourceIdChanged,
            this, &CachedPage::contextChanged);
    auto keys = QKeySequence::keyBindings(QKeySequence::Refresh);
    const QKeySequence f5(Qt::Key_F5);
    if (!keys.contains(f5))
        keys.append(f5);
    auto *shortcut = new QShortcut(this);
    shortcut->setKeys(keys);
    connect(shortcut, &QShortcut::activated, this, &CachedPage::refreshRequested);
}

void CachedPage::unbind()
{
    m_key.clear();
    m_source.clear();
    m_displayed = 0;
    m_likedFirstPage = 0;
    m_display = {};
    // Keep the spinner running until bind() projects the next route.
    // Source and account invalidation reset it independently.
}

PageCache::Entry *CachedPage::entry() const
{
    return PageCache::instance()->lookup(m_source, m_key);
}

void CachedPage::bind(const QString &source, const QString &key, PageCache::Mode mode, Display display)
{
    if (source != m_source || key != m_key)
        m_displayed = 0;
    m_key = key;
    m_source = source;
    m_display = std::move(display);
    PageCache::instance()->load(source, key, mode);
    sync();
}

void CachedPage::sync()
{
    const auto *current = entry();
    if (!current) {
        setLoading(false);
        return;
    }
    const auto e = *current; // rendering a list may synchronously request another page
    setLoading(e.request != 0);
    if (e.revision != m_displayed || ((!e.revision || m_key.startsWith("show:")) && !e.error.isEmpty())) {
        m_displayed = e.revision;
        m_display(e);
    }
    if (!e.error.isEmpty() && isVisible() && (e.revision || m_key == "liked" || m_key == "playlists"
                                              || m_key == "browse:following"))
        QWTip::show(e.error, 2);
}

void CachedPage::bindLiked(const QString &source, SongListView *view, OnlineListModel *model,
                           PageCache::Mode mode)
{
    view->setSourceContext(source);
    view->setPageSize(1); // the plugin supplies "more", not a fixed batch size
    bind(source, "liked", mode, [this, view, model](const PageCache::Entry &e) {
        const auto rows = e.value.toList();
        view->setHasMore(e.more);
        if (e.firstPage != m_likedFirstPage) {
            m_likedFirstPage = e.firstPage;
            model->clear();
        }
        if (model->rowCount() >= rows.size())
            return;
        auto added = rows.mid(model->rowCount());
        const int handle = MediaIdentity::handle(view->sourceContext());
        for (auto &v : added) {
            auto row = v.toMap();
            row.insert("source", handle);
            v = row;
        }
        model->append(added);
    });
}
