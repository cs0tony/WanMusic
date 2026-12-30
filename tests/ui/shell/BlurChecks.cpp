// SPDX-License-Identifier: Apache-2.0
#include "Checks.h"
#include <QHoverEvent>
#include "widgets/pages/PageKit.h"
#include "widgets/controls/QWLists.h"
#include "widgets/controls/QWOverlayScrollBar.h"
#include "widgets/controls/QWTheme.h"
#include "widgets/controls/QWWidgets.h"
#include "widgets/pages/SourceHomePage.h"
#include "widgets/shell/PlayBarWidget.h"
#include "widgets/shell/ScrollEdges.h"
#include "widgets/shell/ShellWindow.h"
#include "widgets/shell/TitleBarWidget.h"

namespace {
// 与视口错开的强对比色块。只能从实际裁掉的行得到所断言的颜色次序。
class Bands : public QWidget
{
public:
    int maxHeight = 0;
    const QString uri = "data:image/x-portable-pixmap,P3%0A1%201%0A255%0A75%2047%2033%0A";
    void paintEvent(QPaintEvent *event) override
    {
        auto *covers = CoverLoader::instance();
        if (covers->cacheOnly()) {
            maxHeight = qMax(maxHeight, event->rect().height());
            covers->forPaint(uri, {CoverSize::Row, 42}, this);
        }
        QPainter p(this);
        for (int y = 0; y < height(); y += 128) {
            p.fillRect(0, y, width()/2, 128, y % 256 ? Qt::blue : Qt::red);
            p.fillRect(width()/2, y, width(), 128, y % 256 ? Qt::red : Qt::blue);
        }
    }
};
class Swatches : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {200, 64}; }
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override
    {
        p->fillRect(opt.rect, idx.data() == "red" ? Qt::red : Qt::blue);
    }
};
void settle(int ms = 75)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
}

void ShellWindow::runBlurChecks()
{
    const auto spec = qEnvironmentVariable("WANMUSIC_BLUR69_DRIVER");
    if (!spec.startsWith("assert:") || qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") != 1)
        return;
    QTimer::singleShot(1250, this, [this, dir = spec.mid(7)] {
        qInfo() << "[blur69] driver start" << dir;
        bool passed = true;
        auto check = [&](const char *label, bool ok) {
            qInfo().noquote() << "[blur69] CHECK" << label << "=" << (ok ? "ok" : "FAIL");
            passed &= ok;
        };
        auto *edges = findChild<ScrollEdges *>();
        check("attached", edges && !dir.isEmpty() && QDir().mkpath(dir));
        if (!passed)
            return QApplication::exit(1);
        QList<qint64> costs;
        QObject guard;
        connect(edges, &ScrollEdges::sampled, &guard, [&](qint64 micros) { costs << micros; });
        resize(1110, 650);
        openPage(PageSourceHome);
        settle(250);
        const auto hits = [this](QWidget *button) {
            auto *hit = childAt(button->mapTo(this, button->rect().center()));
            return hit == button || button->isAncestorOf(hit);
        };
        auto report = [&](const char *name) {
            std::sort(costs.begin(), costs.end());
            qInfo() << "[blur69]" << name << "samples" << costs.size() << "p50(us)" << costs.value(costs.size()/2)
                    << "p95(us)" << costs.value(costs.size()*95/100);
            return costs.size() >= 8 && costs.value(costs.size()/2) < 10000;
        };
        check("title-size", m_titleBar->height() == 48
              && m_titleBar->mapTo(this, QPoint()).y() == 0
              && m_settingsBtn->y() * 2 + m_settingsBtn->height() == m_titleBar->height());
        auto hover = [&](QEvent::Type type, int x) {
            const QPoint pos(x, m_titleBar->height() / 2);
            QHoverEvent event(type, pos, m_titleBar->mapToGlobal(pos), QPointF());
            QApplication::sendEvent(m_titleBar, &event);
        };
        // 选取无文字和图标的栏底两行，在首屏和纯色投影上检查 1 DIP 细线。
        auto divider = [&](bool visible) {
            const auto img = m_titleBar->grab().toImage();
            const auto dpr = img.devicePixelRatio();
            const int y = img.height() - 1;
            const auto differs = [&](int x) {
                return img.pixelColor(qRound(x*dpr), y) != img.pixelColor(qRound(x*dpr), y - qCeil(dpr));
            };
            return !differs(100) && differs(m_titleBar->width() / 2 - 100) == visible;
        };
        auto *home = m_home->findChild<QScrollArea *>();
        check("home-cards", home && home->verticalScrollBar()->maximum() > 600);
        if (home) {
            for (bool dark : {false, true}) {
                QWTheme::instance()->setDark(dark);
                home->verticalScrollBar()->setValue(0);
                settle();
                hover(QEvent::HoverLeave, -1);
                check("title-at-top", divider(false) && grab().save(dir + (dark ? "/top-dark.png" : "/top-light.png")));
                hover(QEvent::HoverEnter, 500);
                check("title-enter", divider(true));
                hover(QEvent::HoverMove, 100);
                check("title-sidebar", divider(false));
                hover(QEvent::HoverMove, m_settingsBtn->geometry().center().x());
                check("title-settings-button", divider(true));
                hover(QEvent::HoverLeave, -1);
                check("title-leave", divider(false));
                home->verticalScrollBar()->setValue(dark ? 410 : 166);
                settle(220);
                const auto frame = grab();
                check(dark ? "dark" : "light", frame.save(dir + (dark ? "/dark.png" : "/light.png")));
                auto readable = [&](QLabel *label) {
                    if (!label)
                        return false;
                    const auto image = frame.toImage();
                    const auto dpr = image.devicePixelRatio();
                    const auto origin = label->mapTo(this, QPoint());
                    int ink = 0, paper = 0;
                    for (int y = 0; y < label->height(); ++y) {
                        for (int x = 0; x < label->width(); ++x) {
                            int l = qGray(image.pixel((origin + QPoint(x, y)) * dpr));
                            ink += dark ? l > 193 : l < 68;
                            paper += dark ? l < 100 : l > 160;
                        }
                    }
                    return ink > 20 && paper > 60;
                };
                check(dark ? "dark-ink" : "light-ink", readable(m_breadcrumb)
                      && readable(m_playBar->findChild<QLabel *>("nowPlaying")));
            }
            costs.clear();
            for (int i = 0; i < 16; ++i) {
                home->verticalScrollBar()->setValue(420 + i*11);
                settle(27);
            }
            check("real-card-cost", report("home"));
            costs.clear();
            openSettingsView(2);
            settle();
            auto *settings = m_rootStack->currentWidget()->findChild<QScrollArea *>();
            if (settings)
                settings->verticalScrollBar()->setValue(120);
            settle();
            check("settings", settings && settings->verticalScrollBar()->value() > 0 && !m_playBar->isVisible()
                  && !costs.isEmpty() && hits(m_settingsBtn));
            closeSettingsView();
            settle();
            check("back", m_playBar->isVisible() && home->isVisible() && hits(m_playBar->queueButton()));
        }
        for (auto *nav : {m_navList, m_bottomNav}) {
            auto *sb = nav->verticalScrollBar();
            const int value = sb->value();
            bool visible = nav->count() > 0;
            for (int i : {0, nav->count() - 1}) {
                sb->setValue(i == 0 ? 0 : sb->maximum());
                visible = visible && nav->viewport()->rect().contains(nav->visualItemRect(nav->item(i)));
            }
            check(nav == m_navList ? "sidebar-ends" : "bottom-nav-ends", visible);
            sb->setValue(value);
        }

        auto *area = new QScrollArea;
        area->setFrameShape(QFrame::NoFrame);
        area->setWidgetResizable(true);
        QWOverlayScrollBar::attach(area);
        auto *bands = new Bands;
        bands->setMinimumHeight(2048);
        area->setWidget(bands);
        m_pages->addWidget(area);
        m_pages->setCurrentWidget(area);
        settle();
        const int w = m_pages->width();
        auto top = [&] { return m_titleBar->grab(QRect(m_titleBar->width()-w, 0, w, m_titleBar->height())).toImage(); };
        auto bottom = [&] { return m_playBar->grab().toImage(); };
        auto pixel = [](const QImage &img, int x, int y) {
            const qreal dpr = img.devicePixelRatio();
            return img.pixelColor(qRound(x*dpr), qRound(y*dpr));
        };
        auto bias = [&](const QImage &img, int dx, int y) {
            auto c = pixel(img, w/2 + dx, y);
            return c.red() - c.blue();
        };
        auto *bar = area->verticalScrollBar();
        const int sampleY = m_titleBar->height() - 8;
        check("first", bands->y() == 0 && pixel(top(), w/2, sampleY) == QWTheme::instance()->color(QWTheme::Role::WindowBg));
        bar->setValue(128);
        settle();
        check("title-scrolled", divider(true));
        bar->setValue(bar->minimum());
        settle();
        check("title-return-top", divider(false));
        bar->setValue(128);
        settle();
        const auto a = top(), b = bottom();
        qInfo() << "[blur69] viewport" << area->viewport()->size() << "DPR" << a.devicePixelRatio()
                << "bias" << bias(a,-60,sampleY) << bias(a,-3,sampleY) << bias(a,3,sampleY) << bias(a,60,sampleY)
                << bias(b,-60,6) << bias(b,60,6) << "max band" << bands->maxHeight;
        check("top-projection", bias(a,-60,sampleY) > 40 && bias(a,60,sampleY) < -40);
        check("bottom-projection", bias(b,-60,6) < -40 && bias(b,60,6) > 40);
        check("soft-edge", qAbs(bias(a,-3,sampleY)) < 34 && qAbs(bias(a,3,sampleY)) < 34
              && bias(a,-9,sampleY) > 10 && bias(a,9,sampleY) < -10);
        check("bounded-render", bands->maxHeight > 0 && bands->maxHeight <= m_playBar->height());
        auto *loader = CoverLoader::instance();
        check("no-prefetch", !loader->cacheOnly() && loader->cached(bands->uri, {CoverSize::Row, 42}, bands).isNull());
        loader->forPaint(bands->uri, {CoverSize::Row, 42}, bands);
        settle(150);
        check("normal-load", !loader->cached(bands->uri, {CoverSize::Row, 42}, bands).isNull());
        check("button-hits", hits(m_settingsBtn) && hits(m_titleBar->fullScreenButton())
              && hits(m_playBar->optionsButton()) && hits(m_playBar->queueButton()));
        auto *thumb = QWOverlayScrollBar::attachedBar(area);
        check("scrollbar", thumb && thumb->isVisible() && hits(thumb) && thumb->geometry().right() == w-1);
        costs.clear();
        for (int i = 129; i <= 256; ++i)
            bar->setValue(i);
        settle();
        check("coalesced-scroll", costs.size() == 1 && bias(top(),-60,sampleY) < -40 && bias(bottom(),-60,6) > 40);
        costs.clear();
        for (int i = 0; i < 16; ++i) {
            bar->setValue(268 + i * 17);
            settle(25);
        }
        settle();
        check("bounded-cost", report("bands") && costs.size() <= 16);
        costs.clear();
        for (int i = 0; i < 10; ++i) {
            m_titleBar->update();
            m_playBar->update();
            settle(75);
        }
        check("idle-cache", costs.isEmpty());
        bar->setValue(bar->maximum());
        settle();
        check("last", bands->y() + bands->height() == area->viewport()->height()
              && pixel(bottom(), w/2, 6) == QWTheme::instance()->color(QWTheme::Role::WindowBg));
        auto *view = new QWListView;
        auto *model = new QStringListModel(view);
        view->setModel(model);
        view->setPageMargins();
        view->setItemDelegate(new Swatches(view));
        m_pages->addWidget(view);
        m_pages->setCurrentWidget(view);
        model->setStringList(QStringList(10000, "red"));
        settle();
        check("title-page-switch", divider(false));
        view->verticalScrollBar()->setValue(128);
        settle();
        check("title-list-scroll", divider(true));
        check("virtual-rows", bias(top(),-60,sampleY) > 40 && bias(bottom(),-60,6) > 40);
        model->setData(model->index(1), "blue");
        settle();
        check("data-change", bias(top(),-60,sampleY) < -40 && bias(bottom(),-60,6) > 40);
        model->setStringList(QStringList(10000, "blue"));
        settle();
        check("model-reset", bias(bottom(),-60,6) < -40);
        model->setStringList({"red"});
        settle();
        check("no-overflow", pixel(bottom(), w/2, 6) == QWTheme::instance()->color(QWTheme::Role::WindowBg)
              && pixel(top(), w/2, sampleY) == QWTheme::instance()->color(QWTheme::Role::WindowBg));
        QApplication::exit(passed ? 0 : 1);
    });
}
