// SPDX-License-Identifier: Apache-2.0
#include "widgets/controls/QWSpinBox.h"
#include <QHelpEvent>

static void checkSpin89(ShellWindow *shell, const QString &dir)
{
    const auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "CHECK spin89" << name << (ok ? "= ok" : "= FAIL");
    };
    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
        loop.exec();
    };
    // 设置页同尺寸的独立控件，避免触动缓存上限等配置。
    QWSpinBox spin(shell);
    spin.setGeometry(250, 96, 260, 30);
    spin.setRange(200, 1000);
    spin.setStep(10);
    spin.setSuffix(" MB");
    spin.setValue(500);
    spin.show();
    spin.raise();
    QApplication::processEvents();
    const QPoint left(spin.width() - 49, 14), right(spin.width() - 19, 14);
    const auto shot = spin.grab().toImage();
    check("shot", shot.save(dir + "/spin.png"));
    const auto gray = [&](QPoint pt) {
        return qGray(shot.pixelColor(pt * shot.devicePixelRatio()).rgb());
    };
    const auto glyph = [&](QPoint center, bool plus) {
        const int bg = gray(center + QPoint(7, 6));
        const auto ink = [&](int dx, int dy) {
            return qAbs(gray(center + QPoint(dx, dy)) - bg) > 70;
        };
        return ink(-3, 0) && ink(0, 0) && ink(3, 0)
            && ink(0, -3) == plus && ink(0, 3) == plus;
    };
    check("left-minus", glyph(left, false));
    check("right-plus", glyph(right, true));
    const auto tipAt = [&](QPoint pos) {
        QHelpEvent help(QEvent::ToolTip, pos, spin.mapToGlobal(pos));
        QApplication::sendEvent(&spin, &help);
        wait(30);
        for (auto *w : QApplication::topLevelWidgets())
            if (auto *tip = qobject_cast<QWToolTip *>(w); tip && tip->isVisible())
                return tip->accessibleName();
        return QString();
    };
    check("minus-tip", tipAt(left) == "减少");
    check("plus-tip", tipAt(right) == "增加");
    check("gap-no-tip", tipAt((left + right) / 2).isEmpty());

    int signalsSent = 0;
    QObject::connect(&spin, &QWSpinBox::valueChanged, &spin, [&](int) { ++signalsSent; });
    const auto mouse = [&](QEvent::Type type, QPoint pos) {
        QMouseEvent event(type, pos, spin.mapToGlobal(pos),
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(&spin, &event);
    };
    const auto click = [&](QPoint point) {
        mouse(QEvent::MouseButtonPress, point);
        mouse(QEvent::MouseButtonRelease, point);
    };
    click(left);
    check("decrease", spin.value() == 490 && signalsSent == 1);
    click(right);
    check("increase", spin.value() == 500 && signalsSent == 2);
    click((left + right) / 2);
    check("gap", spin.value() == 500 && signalsSent == 2);

    wait(300);
    mouse(QEvent::MouseButtonDblClick, left);
    wait(240); // 上一轮遗留的延时不应提前启动本轮长按。
    check("reverse-waits", spin.value() == 490 && signalsSent == 3);
    wait(360);
    mouse(QEvent::MouseButtonRelease, left);
    const int held = spin.value();
    check("repeat-minus", held <= 470 && (490 - held) % 10 == 0);
    wait(200);
    check("release", spin.value() == held);
    mouse(QEvent::MouseButtonPress, right);
    wait(580);
    const int raised = spin.value();
    check("repeat-plus", raised >= held + 30);
    mouse(QEvent::MouseMove, left);
    wait(200);
    mouse(QEvent::MouseButtonRelease, left);
    check("drag-away-stops", spin.value() == raised);
    for (bool upper : {false, true}) {
        spin.setValue(upper ? 998 : 202);
        const int before = signalsSent;
        click(upper ? right : left);
        click(upper ? right : left);
        check(upper ? "ceiling" : "floor", spin.value() == (upper ? 1000 : 200)
              && signalsSent == before + 1);
    }
}
