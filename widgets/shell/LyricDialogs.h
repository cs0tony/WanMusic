// SPDX-License-Identifier: Apache-2.0

//
// 歌词界面切换器。样式面板由 LyricShellPage.qml 按需创建。
#ifndef WANMUSIC_SHELL_LYRICDIALOGS_H
#define WANMUSIC_SHELL_LYRICDIALOGS_H

#include "../controls/QWDialogs.h"

class LyricThemeDialog final : public QWDialog
{
    Q_OBJECT
public:
    explicit LyricThemeDialog(QWidget *parent = nullptr);
    void refreshRows();   // ExtensionCatalog::changed / 打开前调用

private:
    QWidget *buildRow(const QVariantMap &info);
    void refreshSelection();

    class QVBoxLayout *m_rowsLayout = nullptr;
    QList<class QWidget *> m_rowWidgets;
};

#endif // WANMUSIC_SHELL_LYRICDIALOGS_H
