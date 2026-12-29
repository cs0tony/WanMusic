// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "SettingsUi.h"
#include <QVariantMap>

class QHBoxLayout;

// 插件中心两种卡片共用图标与身份信息。操作区由页面接入安装/更新状态机。
class PluginCard final : public SettingsUi::Card
{
public:
    enum class Kind { Installed, Community, Lyrics };
    PluginCard(Kind kind, const QVariantMap &info, QWidget *parent);
    QHBoxLayout *header() const { return m_header; }
    void addPermissions(const QVariantMap &source);

private:
    QHBoxLayout *m_header = nullptr;
};
