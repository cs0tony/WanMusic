// SPDX-License-Identifier: Apache-2.0
#include "ShellWindow.h"
#include "SearchSuggestions.h"

#include "api/SourceCatalog.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/local/LocalLibraryPages.h"
#include "widgets/pages/SearchPage.h"

QString ShellWindow::searchScope() const
{
    return m_localMode ? QStringLiteral("local")
                       : QStringLiteral("source:") + SourceCatalog::instance()->currentSourceId();
}

void ShellWindow::syncSearchInput()
{
    m_suggestions->sync(m_localMode, m_searchRoutes.value(searchScope()).query);
}

void ShellWindow::submitSearch(QString query, QString kind)
{
    query = query.trimmed();
    if (query.isEmpty())
        return;
    m_suggestions->remember(query);
    const auto scope = searchScope();
    const auto previous = m_searchRoutes.value(scope);
    if (kind.isEmpty())
        kind = previous.kind.isEmpty() ? QStringLiteral("tracks") : previous.kind;
    const auto target = m_localMode ? PageLocalSearch : PageSearch;
    const auto current = navSnapshot();
    if (current.page != target || !current.detailKind.isEmpty()
        || previous.query != query || previous.kind != kind)
        navPush();
    if (!m_localMode) {
        // 回车重搜和切换分类始终发新请求，回到已有结果页则保留已加载的分页。
        m_search->search(query, kind);
        kind = m_search->kind();
    }
    m_searchRoutes.insert(scope, {query, kind});
    if (previous.query.isEmpty())
        rebuildNav();
    switchPage(target);
}

void ShellWindow::showSearch(PageId id)
{
    const auto scope = searchScope();
    const auto route = m_searchRoutes.value(scope);
    if (route.query.isEmpty() || (id == PageLocalSearch) != m_localMode)
        return;
    syncSearchInput();
    if (id == PageLocalSearch) {
        m_localContainer->search(route.query, route.kind);
    } else if (m_search->keyword() != route.query || m_search->kind() != route.kind) {
        m_search->search(route.query, route.kind);
        // The active provider may expose a subset of result kinds.
        m_searchRoutes[scope].kind = m_search->kind();
    }
}

void ShellWindow::clearSearch()
{
    m_suggestions->sync(m_localMode, {});
    const auto scope = searchScope();
    if (!m_searchRoutes.contains(scope))
        return;
    const auto current = navSnapshot();
    const bool showing = current.page == (m_localMode ? PageLocalSearch : PageSearch)
        && current.detailKind.isEmpty();
    if (showing)
        navPush();
    m_searchRoutes.remove(scope);
    if (m_localMode)
        m_localContainer->search({}, {});
    else
        m_search->clearResults();
    if (showing)
        switchPage(m_localMode ? PageLocalHome : PageSourceHome);
    rebuildNav();
}
