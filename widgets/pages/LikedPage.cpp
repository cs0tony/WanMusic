// SPDX-License-Identifier: Apache-2.0

#include "LikedPage.h"

#include "QWPage.h"
#include "PageKit.h"
#include "SongListView.h"
#include "api/OnlineListModel.h"
#include "api/SourceCatalog.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/controls/QWIcon.h"
#include "widgets/controls/QWTheme.h"

#include <QBoxLayout>
#include <QLabel>

LikedPage::LikedPage(QWidget *parent)
    : CachedPage(parent)
    , m_model(new OnlineListModel(this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto *headRow = new QWidget(this);
    headRow->setObjectName(QStringLiteral("centralArea"));
    auto *hl = new QHBoxLayout(headRow);
    hl->setContentsMargins(QWPage::kHeader);
    hl->setSpacing(12);
    auto *title = new QLabel(tr("我喜欢的音乐"), headRow);
    QWPage::setTitleStyle(title);
    m_meta = new QLabel(headRow);
    m_meta->setObjectName(QStringLiteral("pageHint"));
    m_loginBtn = QWButton::primary(QStringLiteral("登录后查看"), headRow);
    m_loginBtn->setFixedHeight(QWPage::kTitleActionHeight);
    m_loginBtn->setIcon(QWIcon::iconPixmap(QStringLiteral("user"), Qt::white, 15));
    m_loginBtn->hide();
    hl->addWidget(title);
    hl->addWidget(m_meta);
    hl->addStretch(1);
    hl->addWidget(m_loginBtn);
    layout->addWidget(headRow);

    m_list = new SongListView(this);
    m_list->setPageMargins();
    m_list->setModel(m_model);
    m_list->setLikedMode(true);
    m_list->setCloudAddEnabled(true);
    layout->addWidget(m_list, 1);

    connect(m_list, &SongListView::playRequested, this, &LikedPage::playRequested);
    connect(m_list, &SongListView::loadMore, this, [this] {
        if (isVisible() && !loading())
            loadPage(PageCache::More);
    });
    connect(m_list, &SongListView::artistClicked, this,
            [this](const QString &name, int row) {
                const QVariantMap r = m_model->get(row);
                const QVariantList artists = r.value(QStringLiteral("artists")).toList();
                for (const QVariant &e : artists) {
                    const QVariantMap a = e.toMap();
                    if (a.value(QStringLiteral("name")).toString() == name
                        && !a.value(QStringLiteral("id")).toString().isEmpty()) {
                        emit artistOpenRequested(a.value(QStringLiteral("id")).toString(), name);
                        return;
                    }
                }
                emit artistSearchRequested(name);
            });
    // trackLikedChanged invalidates both liked views after a successful edit.
    connect(this, &CachedPage::refreshRequested, this, [this] { loadPage(PageCache::Refresh); });
    connect(this, &CachedPage::contextChanged, this, [this] {
        unbind();
        m_model->clear();
        m_list->scrollToTop();
        if (isVisible())
            refresh();
    });
    connect(m_model, &OnlineListModel::countChanged, this, [this] {
        m_meta->setText(QStringLiteral("%1 首").arg(m_model->rowCount()));
    });
    connect(m_loginBtn, &QAbstractButton::clicked, this, [this] {
        if (!m_sourceId.isEmpty())
            PageKit::promptSignIn(m_sourceId);
    });
}

void LikedPage::refresh()
{
    m_sourceId = SourceCatalog::instance()->currentSourceId();
    loadPage(PageCache::Open);
}

void LikedPage::loadPage(PageCache::Mode mode)
{
    auto *catalog = SourceCatalog::instance();
    const bool signedIn = catalog->isSignedIn(m_sourceId);
    m_loginBtn->setVisible(!signedIn);
    m_list->setEnabled(signedIn);
    if (!signedIn) {
        bind(m_sourceId, {}, mode, {});
        m_model->clear();
        m_meta->setText(tr("登录后同步平台「我喜欢」"));
        return;
    }
    m_meta->setText(QStringLiteral("%1 首").arg(m_model->rowCount()));
    bindLiked(m_sourceId, m_list, m_model, mode);
}
