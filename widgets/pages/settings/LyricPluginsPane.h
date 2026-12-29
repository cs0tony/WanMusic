// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QWidget>

class QLabel;
class QWButton;
class QWTabBar;
class QVBoxLayout;

// The extension market and single selection are independent of music sources.
class LyricPluginsPane final : public QWidget
{
    Q_OBJECT
public:
    explicit LyricPluginsPane(QWidget *parent);
    void openMenu();
    void installLocal(const QString &path);

private:
    void showEvent(QShowEvent *event) override;
    void configureMarket();
    void refresh();
    void rebuild();
    void confirmInstall(const QString &input, const QString &marketName = {});

    QWTabBar *m_tabs;
    QWButton *m_refresh;
    QLabel *m_status;
    QVBoxLayout *m_cards;
};
