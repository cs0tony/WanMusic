// SPDX-License-Identifier: Apache-2.0

#include "LyricPageHost.h"

#include <QLabel>
#include <QQuickWidget>
#include <QStackedWidget>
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
    m_stack = new QStackedWidget(this);
    layout->addWidget(m_stack);

    m_placeholder = new QLabel(QStringLiteral("歌词已关闭 — QQuickWidget 将在 60 秒后销毁释放"), m_stack);
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_stack->addWidget(m_placeholder);
    // 占位页只作停靠页：关闭动画期间场景已卸载，若它上屏会把内部释放
    // 叙述闪现给用户。永远保持隐藏，栈内它缺席时宿主显示自身底色。
    m_placeholder->hide();

    m_destroyTimer = new QTimer(this);
    m_destroyTimer->setSingleShot(true);
    m_destroyTimer->setInterval(kDestroyDelayMs);
    connect(m_destroyTimer, &QTimer::timeout, this, &LyricPageHost::destroyNow);

    // 占位文案的倒计时每秒刷新（仅 UI 观感，不影响销毁节奏）
    m_statusTicker = new QTimer(this);
    m_statusTicker->setInterval(1000);
    connect(m_statusTicker, &QTimer::timeout, this, [this] { updateStatus(); });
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

void LyricPageHost::openLyrics()
{
    m_open = true;
    m_destroyTimer->stop();
    m_statusTicker->stop();
    if (m_view.isNull()) {
        createLyricView();   // 已销毁 → 整体重建（首帧慢可接受，终态约定）
    } else if (m_stack->indexOf(m_view) < 0) {
        m_stack->addWidget(m_view);   // 挂起销毁期内重开 → 原样重新附着
    }
    // 关闭时内容已卸载（closeLyrics 清了 source）→ 重开重新装载
    if (m_view && m_view->source().isEmpty())
        m_view->setSource(QUrl(QLatin1String(kLyricShellQml)));
    m_stack->setCurrentWidget(m_view);
    if (auto *root = stageRootItem())
        connect(root, SIGNAL(styleActiveChanged()), this, SIGNAL(styleActiveChanged()), Qt::UniqueConnection);
    updateStatus();
}

void LyricPageHost::closeLyrics()
{
    if (!m_open)
        return;
    m_open = false;
    if (m_view) {
        if (styleActive())
            QMetaObject::invokeMethod(stageRootItem(), "releaseStyle");
        // removeWidget 隐藏页面并保留父对象。等待销毁时不能让它变成独立顶层窗。
        m_stack->removeWidget(m_view);
        // 立即卸载场景，避免引擎延迟销毁期间占用位图和渲染目标。
        if (auto *w = m_view->quickWindow())
            w->releaseResources();
        m_view->setSource(QUrl());
        m_destroyTimer->start();         // 60 秒后 delete QQuickWidget+引擎
        m_statusTicker->start();
    }
    m_stack->setCurrentWidget(m_placeholder);   // 停靠（占位页隐藏，不进入画面）
    updateStatus();
}

void LyricPageHost::createLyricView()
{
    // QQuickWidget 自建 QQmlEngine，deleteLater 时一并析构（终态约定的
    // "delete QQuickWidget+引擎"）。C++ 单例（Playback/MusicApi/Style/Config）
    // 是进程级 s_instance，create() 返回既有实例，两引擎共享同一份数据。
    auto *view = new QQuickWidget(m_stack);
    view->setResizeMode(QQuickWidget::SizeRootObjectToView);
    view->setClearColor(QColor(0x10, 0x10, 0x12));
    // 模块类型已在进程入口注册，引擎还需要资源导入路径才能加载 WanMusic 1.0。
    view->engine()->addImportPath(QStringLiteral("qrc:/"));
    view->setSource(QUrl(QLatin1String(kLyricShellQml)));
    m_view = view;
    m_stack->addWidget(view);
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
    m_statusTicker->stop();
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
    updateStatus();
}

void LyricPageHost::updateStatus()
{
    m_placeholder->setText(m_destroyTimer->isActive()
        ? QStringLiteral("歌词已关闭 — QQuickWidget 将在 %1 秒后销毁释放").arg(secondsUntilDestroy())
        : QStringLiteral("歌词已关闭 — 资源已释放（重开将重建）"));
    emit stateChanged();
}
