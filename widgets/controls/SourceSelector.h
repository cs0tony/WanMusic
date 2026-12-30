// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "QWPopup.h"
#include "QWWidgets.h"
#include "api/SourceCatalog.h"

#include <QSignalBlocker>

// 侧栏与设置页展示同一份已启用目录。只投影运行时选项，填充列表不代表用户选择。
class SourceSelector final : public QWComboBox
{
public:
    explicit SourceSelector(QWidget *parent) : QWComboBox(parent)
    {
        auto *catalog = SourceCatalog::instance();
        connect(catalog, &SourceCatalog::changed, this, [this] { refresh(); });
        connect(catalog, &SourceCatalog::currentSourceIdChanged, this, [this, catalog] {
            const QSignalBlocker blocker(this);
            setCurrentIndex(findData(catalog->currentSourceId()));
        });
        // 展开期间保持菜单的行号和 ID 映射稳定，关闭后再应用新的目录。
        connect(static_cast<QWPopup *>(popupWindow()), &QWPopup::closed, this, [this] {
            if (m_deferred)
                refresh();
        }, Qt::QueuedConnection);
        refresh();
    }

private:
    void refresh()
    {
        m_deferred = isPopupOpen();
        if (m_deferred)
            return;
        const auto *catalog = SourceCatalog::instance();
        const auto ids = catalog->sourceIds();
        const auto names = catalog->sourceNames();
        const QSignalBlocker blocker(this);
        clear();
        for (int i = 0; i < ids.size(); ++i)
            addItem(names.at(i), ids.at(i));
        setPlaceholderText(!catalog->ready() ? tr("正在加载音乐源")
                           : catalog->sources().isEmpty() ? tr("未安装音乐源")
                           : ids.isEmpty() ? tr("无可用音乐源") : tr("请选择音乐源"));
        setCurrentIndex(findData(catalog->currentSourceId()));
        setEnabled(!ids.isEmpty());
    }

    bool m_deferred = false;
};
