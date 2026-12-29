// SPDX-License-Identifier: Apache-2.0

// 插件中心展示已安装和社区插件，安装及权限确认由 SourceCatalog 管理。
#ifndef WANMUSIC_PAGES_SETTINGS_PLUGINCENTERPAGE_H
#define WANMUSIC_PAGES_SETTINGS_PLUGINCENTERPAGE_H

#include <QPointer>
#include <QVariantMap>
#include <QWidget>

#include <functional>

class QGridLayout;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTabBar;
class QVBoxLayout;
class QWDialog;

class PluginCenterPage final : public QWidget
{
    Q_OBJECT
public:
    explicit PluginCenterPage(QWidget *parent = nullptr);

    // 分区 0 为已安装，1 为社区。首次打开社区时加载默认列表。
    void showPane(int index);

signals:
    // 所有行共享同一安装任务的忙碌状态。
    void installBusyChanged(bool busy);

private:
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    // —— 已装源 ——
    void rebuildInstalled();
    void checkUpdates(const QString &toastId);   // 空 = 全部检查
    void setUpdateMap(const QVariantList &rows);
    QString permissionText(const QVariant &perms) const;
    void openSourceSettings(const QString &sourceId, const QVariantList &rows);
    // —— 社区 ——
    void searchCommunity(bool reset);
    void rebuildListings();
    void layoutListings();
    // —— 安装链 ——
    void installInput(const QString &input, const QString &repo);
    void showPermissionDialog(const QString &sourceId, const QVariant &perms);
    void syncBusyUi();

    QStackedWidget *m_panes = nullptr;
    QTabBar *m_tabs = nullptr;
    // 已装源
    QWidget *m_installedPane = nullptr;
    QVBoxLayout *m_installedBody = nullptr;
    QLabel *m_emptyInstalled = nullptr;
    QWidget *m_progCard = nullptr;
    QLabel *m_progTitle = nullptr;
    QProgressBar *m_progBar = nullptr;
    // 社区
    QWidget *m_communityPane = nullptr;
    QLineEdit *m_search = nullptr;
    QGridLayout *m_listBody = nullptr;
    int m_columns = 1;
    QPushButton *m_moreBtn = nullptr;
    QLabel *m_emptyListings = nullptr;
    QLabel *m_searchingLabel = nullptr;
    // 权限确认弹窗（单例复用，QPointer 防外部销毁悬挂）
    QPointer<QWDialog> m_permDialog;
    QLabel *m_permName = nullptr;
    QLabel *m_permDetail = nullptr;
    QVariantMap m_updateMap;
    QString m_updatingId;
    QString m_installingRepo;
    QVariantList m_listings;
    QString m_listingQuery;
    quint64 m_searchGeneration = 0;
    bool m_installedDirty = true;
    bool m_moreListings = false;
    int m_listingPage = 1;
    bool m_communityLoaded = false;
    bool m_searching = false;
    int m_progDone = 0;
    int m_progTotal = 0;
    // 更新按钮忙态（一次一个更新流，所有行禁用防抖）
    struct UpdBtn
    {
        QString id;
        QPointer<QPushButton> btn;
        std::function<void()> sync;
    };
    QList<UpdBtn> m_updButtons;
};

#endif // WANMUSIC_PAGES_SETTINGS_PLUGINCENTERPAGE_H
