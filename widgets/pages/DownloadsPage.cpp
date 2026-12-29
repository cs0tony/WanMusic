// SPDX-License-Identifier: Apache-2.0
#include "StorageList.h"

#include "QWPage.h"
#include "DownloadedMusicModel.h"
#include "PageKit.h"
#include "QWDialogs.h"
#include "QWElidedLabel.h"
#include "QWWidgets.h"
#include "api/MusicApiService.h"

#include <QDesktopServices>
#include <QFileDialog>
#include <QStackedWidget>

namespace {
using namespace Storage;

QString qualityDetail(int quality, const QString &type)
{
    static const QStringList names{"标准", "高品质", "无损"};
    const auto name = names.value(quality);
    return (name.isEmpty() ? QString() : "  ·  " + name)
        + (type.isEmpty() ? QString() : "  ·  " + type.toUpper());
}

Row fileRow(const QModelIndex &index)
{
    const auto path = index.data(DownloadedMusicModel::FileUrlRole).toUrl().toLocalFile();
    const auto duration = index.data(DownloadedMusicModel::DurationRole).toLongLong();
    QString detail = index.data(DownloadedMusicModel::ArtistRole).toString();
    if (duration > 0)
        detail += (detail.isEmpty() ? "" : "  ·  ") + PageKit::fmtDuration(duration);
    if (detail.isEmpty())
        detail = index.data(DownloadedMusicModel::FileNameRole).toString();
    detail += qualityDetail(index.data(DownloadedMusicModel::QualityRole).toInt(),
                            index.data(DownloadedMusicModel::TypeRole).toString());
    return {index.data(DownloadedMusicModel::TitleRole).toString(), detail, "music",
            {Enqueue, More}, {Play, Next, Enqueue, DeleteAudio},
            index.data(DownloadedMusicModel::CoverRole).toString(), path};
}

Row taskRow(const QModelIndex &index)
{
    Row row{index.data(DownloadManager::TitleRole).toString(), {}, "download", {Cancel}, {NoAction, Cancel}};
    switch (index.data(DownloadManager::StatusRole).toInt()) {
    case DownloadTask::Queued:
        row.detail = "等待下载";
        break;
    case DownloadTask::Downloading:
        row.progress = index.data(DownloadManager::ProgressRole).toReal();
        row.detail = QStringLiteral("正在下载  %1%").arg(qRound(row.progress * 100));
        break;
    case DownloadTask::Completed:
        row.icon = "circle-check";
        row.path = index.data(DownloadManager::FilePathRole).toString();
        row.detail = "已完成" + qualityDetail(index.data(DownloadManager::QualityRole).toInt(),
                                              index.data(DownloadManager::TypeRole).toString());
        if (const auto warning = index.data(DownloadManager::WarningRole).toString(); !warning.isEmpty())
            row.detail += "  ·  " + warning;
        row.buttons = {Play, Forget};
        row.menu = {Play, Next, Enqueue, Forget};
        break;
    case DownloadTask::Error: {
        const QString error = index.data(DownloadManager::ErrorStringRole).toString();
        if (error.contains("://"))
            row.detail = QStringLiteral("下载失败，请检查网络或访问权限");
        else if (error.contains("已跳过") || error.contains("下载失败"))
            row.detail = error;
        else
            row.detail = QStringLiteral("下载失败  %1").arg(error);
        row.icon = "circle-alert";
        row.failed = true;
        row.buttons = {Retry, Forget};
        row.menu = {NoAction, Retry, Forget};
        break;
    }
    }
    return row;
}

void playLocal(const Row &row, const QString &artist, Action action)
{
    if (!QFileInfo::exists(row.path)) {
        QWTip::show("文件已被移动或删除", 1);
        return;
    }
    play(action, row, artist, -1);
}

class DownloadsPage final : public QWidget
{
public:
    explicit DownloadsPage(QWidget *parent) : QWidget(parent)
    {
        setObjectName("downloadsPage");
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *bar = new QHBoxLayout;
        bar->setContentsMargins(QWPage::kHeader);
        bar->setSpacing(8);
        tabs->setObjectName("downloadTabs");
        tabs->setUsesScrollButtons(false);
        tabs->setElideMode(Qt::ElideNone);
        tabs->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        tabs->addTab_("已下载");
        tabs->addTab_("下载任务");
        bar->addWidget(tabs, 1);
        auto *open = button(bar, "downloadsOpen", "folder", "打开目录");
        auto *change = button(bar, "downloadsChoose", "pencil", "更改目录");
        auto *refresh = button(bar, "downloadsReload", "refresh-cw", "刷新");
        layout->addLayout(bar);
        auto *location = new QWElidedLabel(this);
        location->setContentsMargins(QWPage::kContent);
        location->setObjectName("pageHint");
        location->setElideMode(Qt::ElideMiddle);
        layout->addWidget(location);

        auto *stack = new QStackedWidget(this);
        auto *songs = new List(stack, &files, fileRow, [this](const QModelIndex &index, Action action) {
            const Row row = fileRow(index);
            if (action == DeleteAudio) {
                const auto url = index.data(DownloadedMusicModel::FileUrlRole).toString();
                QWDialog::confirm("删除文件", "将删除所选音频以及下载时生成且未被修改的封面和歌词文件。此操作可能无法撤销。",
                    [model = QPointer(&files), item = QPersistentModelIndex(index), url] {
                        if (model && item.isValid() && item.data(DownloadedMusicModel::FileUrlRole) == url)
                            model->removeFile(url);
                    }, "删除", true);
            } else {
                playLocal(row, index.data(DownloadedMusicModel::ArtistRole).toString(), action);
            }
        });
        auto *queue = new List(stack, tasks, taskRow, [this](const QModelIndex &index, Action action) {
            const int id = index.data(DownloadManager::IdRole).toInt();
            if (action == Retry)
                tasks->retryTask(id);
            else if (action == Cancel || action == Forget)
                tasks->removeTask(id);
            else
                playLocal(taskRow(index), index.data(DownloadManager::ArtistRole).toString(), action);
        });
        songs->setObjectName("downloadFiles");
        songs->setEmpty("download", "还没有已下载的音乐", "在歌曲菜单或播放栏点下载，也可以从 WebDAV 下载音频");
        queue->setObjectName("downloadQueue");
        queue->setEmpty("list-music", "暂无下载任务", "本次运行的下载进度和结果会显示在这里");
        stack->addWidget(songs);
        stack->addWidget(queue);
        layout->addWidget(stack, 1);
        connect(tabs, &QTabBar::currentChanged, stack, &QStackedWidget::setCurrentIndex);
        connect(open, &QAbstractButton::clicked, this, [this] {
            const auto path = tasks->effectiveDownloadDir();
            if (!QDir().mkpath(path) || !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
                QWTip::show("打开下载目录失败", 2);
        });
        connect(change, &QAbstractButton::clicked, this, [this] {
            const auto dir = QFileDialog::getExistingDirectory(this, "选择下载目录",
                                                              tasks->downloadPath());
            if (!dir.isEmpty())
                MusicApiService::instance()->setDownloadPath(dir);
        });
        connect(refresh, &QAbstractButton::clicked, &files, &DownloadedMusicModel::reload);
        auto pathChanged = [this, location] {
            files.setDownloadDir(tasks->effectiveDownloadDir());
            location->setText(QDir::toNativeSeparators(files.downloadDir()));
            if (isVisible())
                files.reload();
        };
        connect(tasks, &DownloadManager::downloadPathChanged, this, pathChanged);
        connect(tasks, &DownloadManager::completedCountChanged, this, [this] {
            if (isVisible())
                files.reload();
        });
        connect(&files, &DownloadedMusicModel::countChanged, this, &DownloadsPage::counts);
        connect(&files, &DownloadedMusicModel::countChanged, tasks, &DownloadManager::downloadedFilesChanged);
        connect(tasks, &DownloadManager::taskCountChanged, this, &DownloadsPage::counts);
        pathChanged();
        counts();
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        if (tasks->hasActiveTasks())
            tabs->setCurrentIndex(1);
        files.reload();
    }

private:
    void counts()
    {
        tabs->setTabText(0, QStringLiteral("已下载 %1").arg(files.rowCount()));
        tabs->setTabText(1, QStringLiteral("下载任务 %1").arg(tasks->taskCount()));
    }

    DownloadManager *tasks = MusicApiService::instance()->downloader();
    DownloadedMusicModel files;
    QWTabBar *tabs = new QWTabBar(this);
};
}

QWidget *makeDownloadsPage(QWidget *parent)
{
    return new DownloadsPage(parent);
}
