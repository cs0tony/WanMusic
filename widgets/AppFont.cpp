// SPDX-License-Identifier: Apache-2.0
// Modified for WanMusic.

#include "AppFont.h"

#include "controls/QWIcon.h"

#include <QFontDatabase>
#include <QGuiApplication>

namespace {

// 平台默认字体。必须在任何 setFont 之前取，否则会把我们设置过的字体当成系统默认。
QFont systemFont()
{
    static const QFont font = QGuiApplication::font();
    return font;
}

QString figtreeFamily()
{
    static const QString family = [] {
        const int id = QFontDatabase::addApplicationFont(
            QStringLiteral(":/WanMusic/resources/fonts/Figtree.otf"));
        if (id < 0)
            return QString();
        const QStringList families = QFontDatabase::applicationFontFamilies(id);
        return families.isEmpty() ? QString() : families.first();
    }();
    return family;
}

// 显式指定缺字回退的中文字族：系统默认字体（macOS .AppleSystemUIFont）不含
// 中文字形，中文一缺字就触发 Qt 全 writing-system 枚举——CoreText 逐个打开
// (mmap) 系统大字体文件排序，映射常驻进程几十 MB。显式命中可避免枚举。
// apply 时记录的文本主族（链首主字体；非空才可作自绘钉族依据）
QString g_textFamily;

QString cjkFallbackFamily()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("PingFang SC");
#elif defined(Q_OS_WIN)
    return QStringLiteral("Microsoft YaHei");
#elif defined(Q_OS_LINUX)
    return QStringLiteral("Noto Sans CJK SC");
#else
    return QString();
#endif
}

// offscreen 的默认族名可能是合成名，如 Sans Serif。只选字体库里能匹配的族，
// 否则 lucide 会成为首选字体，导致部分拉丁字符不可见。
QString realSystemFamily(const QString &preferred)
{
    const QStringList db = QFontDatabase::families();
    if (db.contains(preferred, Qt::CaseInsensitive))
        return preferred;
    for (const QString &candidate : { QStringLiteral(".AppleSystemUIFont"),
                                      QStringLiteral("SF Pro Text"),
                                      QStringLiteral("Helvetica Neue"),
                                      QStringLiteral("PingFang SC") }) {
        if (db.contains(candidate, Qt::CaseInsensitive))
            return candidate;
    }
    return preferred;
}

} // namespace

QString AppFont::textFamily()
{
    if (!g_textFamily.isEmpty())
        return g_textFamily;
    return QGuiApplication::font().family();
}

void AppFont::apply(int mode, const QString &fontStyle)
{
    QFont font = systemFont();
    const QString system = realSystemFamily(font.family());

    const QString primary = mode == 0 ? figtreeFamily() : mode == 2 ? fontStyle.trimmed() : QString();
    // 字体不存在时退回系统默认，别把界面变成方框
    QStringList chain;
    if (!primary.isEmpty() && primary.compare(system, Qt::CaseInsensitive) != 0
        && QFontDatabase::families().contains(primary, Qt::CaseInsensitive)) {
        // 第一项是主字体，其后按序缺字回退；中文走显式中文字族，
        // 而不是 Qt 自己挑（Windows 上会挑成楷体）。
        chain << primary;
    }
    chain << system;
    // QSS 合并样式时可能重置显式字体，因此应用回退链也要包含图标字体。
    // lucide 的部分 ASCII 码点对应空字形，必须排在系统文字字体之后。
    const QString iconFamily = QWIcon::fontFamily();
    if (!iconFamily.isEmpty() && QFontDatabase::families().contains(iconFamily))
        chain << iconFamily;

    const QString cjk = cjkFallbackFamily();
    if (!cjk.isEmpty() && QFontDatabase::families().contains(cjk, Qt::CaseInsensitive))
        chain << cjk;
#if defined(Q_OS_MACOS)
    // emoji 不在上述任何字族里，显式接住可免掉最后一次全量枚举
    const QString emoji = QStringLiteral("Apple Color Emoji");
    if (QFontDatabase::families().contains(emoji, Qt::CaseInsensitive))
        chain << emoji;
#endif

    font.setFamilies(chain);

    // 文本主族 = 主字体（非空且非系统族）；mode1/2 缺省时是系统族。
    // 不能取 chain.first()——默认链含图标族，取到 lucide 会让自绘文本
    // 钉族后反而吞字形。
    g_textFamily = primary.isEmpty() || primary.compare(system, Qt::CaseInsensitive) == 0
        ? system : primary;
    QGuiApplication::setFont(font);
}
