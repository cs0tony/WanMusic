// SPDX-License-Identifier: Apache-2.0

#include "LyricPageHost.h"

#include <QQmlEngine>
#include <QQuickWidget>
#include <QTimer>
#include <QVBoxLayout>

#if defined(Q_OS_MACOS)
#include <malloc/malloc.h>
#endif

namespace {
constexpr int kDestroyDelayMs = 60 * 1000;   // 终态约定：关闭后延迟 60 秒销毁
constexpr const char *kLyricShellQml =
    "qrc:/WanMusic/widgets/shell/LyricShellPage.qml";
}

LyricPageHost::LyricPageHost(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    m_destroyTimer = new QTimer(this);
    m_destroyTimer->setSingleShot(true);
    m_destroyTimer->setInterval(kDestroyDelayMs);
    connect(m_destroyTimer, &QTimer::timeout, this, &LyricPageHost::destroyNow);

#ifdef Q_OS_WIN
    // 在顶层原生窗口创建前让 Qt 确定合成方式，避免首次打开时重建 HWND。
    // 此时不访问 engine()，也不加载歌词或封面。
    createLyricView();
#endif
}

int LyricPageHost::secondsUntilDestroy() const
{
    if (m_destroyTimer->isActive())
        return static_cast<int>((m_destroyTimer->remainingTime() + 999) / 1000);
    return 0;
}

bool LyricPageHost::styleActive() const
{
    const auto *root = stageRootItem();
    return root && root->property("styleActive").toBool();
}

void LyricPageHost::setStyleOpen(bool open)
{
    if (auto *root = stageRootItem()) {
        if (open)
            m_view->setFocus(Qt::OtherFocusReason);
        root->setProperty("styleOpen", open);
    }
}

void LyricPageHost::openLyrics(const QVariantMap &initialProperties)
{
    m_open = true;
    m_destroyTimer->stop();
    if (!m_view)
        createLyricView();
    if (m_view->source().isEmpty()) {
        m_view->engine()->addImportPath(QStringLiteral("qrc:/"));
        m_view->setInitialProperties(initialProperties);
        m_view->setSource(QUrl(QLatin1String(kLyricShellQml)));
        if (auto *root = stageRootItem())
            connect(root, SIGNAL(styleActiveChanged()), this, SIGNAL(styleActiveChanged()));
    }
    m_view->show();
}

void LyricPageHost::closeLyrics()
{
    if (!m_open)
        return;
    m_open = false;
    if (m_view) {
        if (styleActive())
            QMetaObject::invokeMethod(stageRootItem(), "releaseStyle");
        m_view->hide();
        m_view->setSource(QUrl());
        if (auto *w = m_view->quickWindow())
            w->releaseResources();
        m_destroyTimer->start();
    }
}

void LyricPageHost::createLyricView()
{
    m_view = new QQuickWidget(this);
    m_view->hide();
    m_view->setResizeMode(QQuickWidget::SizeRootObjectToView);
    m_view->setClearColor(QColor(0x18, 0x18, 0x1b));
    layout()->addWidget(m_view);
}

void LyricPageHost::destroyLyricNow()
{
    destroyNow();
}

QString LyricPageHost::lyricSource() const
{
    return m_view.isNull() ? QString() : m_view->source().toString();
}

QObject *LyricPageHost::stageRootItem() const
{
    return m_view.isNull() ? nullptr : m_view->rootObject();
}

void LyricPageHost::destroyNow()
{
    if (m_view.isNull())
        return;
    m_destroyTimer->stop();
    QQuickWidget *view = m_view.data();
    m_view.clear();
    // 记录销毁时机以便检查引擎生命周期。
    connect(view, &QObject::destroyed, this, [] {
        qInfo() << "[shell] lyric QQuickWidget destroyed (engine released)";
    });
    // 页面已解除引用。同步销毁可保证下方释放内存时引擎和场景图已经析构。
    delete view;
#if defined(Q_OS_MACOS)
    // 先回收空闲页，两秒后再处理图像和字体缓存延迟释放的内存。
    malloc_zone_pressure_relief(malloc_default_zone(), 0);
    QTimer::singleShot(2000, this, [] {
        malloc_zone_pressure_relief(malloc_default_zone(), 0);
    });
#endif
}
