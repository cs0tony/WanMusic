// SPDX-License-Identifier: Apache-2.0

#include "FavoritePickerDialog.h"

#include "QWElidedLabel.h"
#include "QWIcon.h"
#include "QWTheme.h"
#include "QWWidgets.h"
#include "api/LocalFavoritesStore.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

// 夹行（图标 + 名称 + 计数 + 勾选五角星）：点行即收/移出并关闭
class FolderRow final : public QWidget
{
public:
    FolderRow(const QVariantMap &folder, bool checked, QWidget *parent)
        : QWidget(parent)
    {
        setFixedHeight(48);
        setCursor(Qt::PointingHandCursor);
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(14, 0, 14, 0);
        layout->setSpacing(10);
        auto *icon = new QWIconWidget(QStringLiteral("folder"), this);
        icon->setIconSize(16);
        icon->setRole(QWTheme::Role::Ink2);
        auto *name = new QWElidedLabel(folder.value("name").toString(), this);
        name->setStyleSheet(QStringLiteral("color: %1;")
                                .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink)));
        auto *count = new QLabel(QString::number(
                                     folder.value(QStringLiteral("count")).toInt()), this);
        count->setStyleSheet(QStringLiteral("color: %1;")
                                 .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
        auto *check = new QWIconWidget(QStringLiteral("star"), this);
        check->setIconSize(15);
        check->setRole(checked ? QWTheme::Role::Accent : QWTheme::Role::Line);
        layout->addWidget(icon);
        layout->addWidget(name, 1);
        layout->addWidget(count);
        layout->addWidget(check);
    }

    std::function<void()> onClick;

protected:
    void enterEvent(QEnterEvent *) override
    {
        setStyleSheet(QStringLiteral(
            "FolderRow { background: %1; border-radius: 10px; }")
            .arg(QWTheme::instance()->colorName(QWTheme::Role::Hover)));
    }
    void leaveEvent(QEvent *) override { setStyleSheet(QString()); }
    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && onClick)
            onClick();
    }

};

} // namespace

FavoritePickerDialog::FavoritePickerDialog(const QVariantMap &song, const QVariantList &missing,
                                           QWidget *parent)
    : QWDialog(parent)
    , m_song(song)
    , m_missing(missing)
{
    setTitle(m_missing.isEmpty() ? tr("收藏到收藏夹") : tr("收藏 %1 首歌曲").arg(m_missing.size()));
    const bool saved = isFavorited();
    if (saved || !m_missing.isEmpty()) {
        auto *hint = new QLabel(saved ? tr("选择其他收藏夹会移动这首歌，选择已勾选的收藏夹会移出这首歌。")
                                     : tr("只添加当前列表中尚未收藏的歌曲，已收藏的歌曲保留在原夹。"), this);
        hint->setWordWrap(true);
        hint->setObjectName("pageHint");
        contentLayout()->addWidget(hint);
    }
    // 点夹即收。「取消」只关窗，已收藏时另有「取消收藏」负责移出。
    setCancelOnly(QStringLiteral("取消"));
    m_rowsHost = new QWidget(this);
    auto *rowsLayout = new QVBoxLayout(m_rowsHost);
    rowsLayout->setContentsMargins(0, 0, 0, 0);
    rowsLayout->setSpacing(4);
    contentLayout()->addWidget(m_rowsHost);

    // 新建收藏夹的入口和输入框互斥显示。
    m_createRow = new QWidget(this);
    m_createRow->setFixedHeight(48);
    m_createRow->setCursor(Qt::PointingHandCursor);
    {
        auto *rowLayout = new QHBoxLayout(m_createRow);
        rowLayout->setContentsMargins(14, 0, 14, 0);
        rowLayout->setSpacing(10);
        auto *icon = new QWIconWidget(QStringLiteral("folder-plus"), m_createRow);
        icon->setIconSize(16);
        icon->setRole(QWTheme::Role::Ink2);
        auto *label = new QLabel(QStringLiteral("新建收藏夹并收藏"), m_createRow);
        label->setStyleSheet(QStringLiteral("color: %1;")
                                 .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink)));
        rowLayout->addWidget(icon);
        rowLayout->addWidget(label);
    }
    m_createRow->installEventFilter(this);
    contentLayout()->addWidget(m_createRow);

    m_newRow = new QWidget(this);
    m_newRow->setFixedHeight(48);
    m_newRow->hide();
    {
        auto *rowLayout = new QHBoxLayout(m_newRow);
        rowLayout->setContentsMargins(14, 0, 14, 0);
        rowLayout->setSpacing(8);
        m_newName = new QWLineEdit(m_newRow);
        m_newName->setPlaceholderText(QStringLiteral("收藏夹名称"));
        rowLayout->addWidget(m_newName, 1);
        auto *ok = QWButton::primary(tr("确定"), m_newRow);
        rowLayout->addWidget(ok, 0, Qt::AlignVCenter);
        ok->setEnabled(false);
        connect(m_newName, &QLineEdit::textChanged, ok, [ok](const QString &text) {
            ok->setEnabled(!text.trimmed().isEmpty());
        });
        const auto createAndFavorite = [this] {
            if (m_newName->text().trimmed().isEmpty())
                return;
            LocalFavoritesStore *store = LocalFavoritesStore::instance();
            const QString folderId = store->createFolder(m_newName->text());
            if (folderId.isEmpty()) {
                QWTip::show(QStringLiteral("收藏夹名称无效或已存在"), 0);
                return;
            }
            saveToFolder(folderId, m_newName->text().trimmed());
        };
        connect(ok, &QWButton::clicked, m_newRow, createAndFavorite);
        connect(m_newName, &QLineEdit::returnPressed, m_newRow, createAndFavorite);
    }
    contentLayout()->addWidget(m_newRow);

    // —— 底部"取消收藏"：只在已收藏时出现（点它从所有夹移出）——
    if (saved) {
        auto *cancel = QWButton::ghost(QStringLiteral("取消收藏"), this);
        connect(cancel, &QPushButton::clicked, this, [this] {
            unfavoriteAll();
            reject();
        });
        contentLayout()->addWidget(cancel);
    }
    // 仅“取消收藏”按钮撤销收藏。选中收藏夹后也会调用 reject() 关闭，
    // 因此不能将 rejected 信号直接连接到 unfavoriteAll()。
    rebuildRows();
}

bool FavoritePickerDialog::isFavorited() const
{
    return m_missing.isEmpty()
        && !m_song.value(QStringLiteral("sourceId")).toString().isEmpty()
        && !m_song.value(QStringLiteral("trackId")).toString().isEmpty()
        && LocalFavoritesStore::instance()->isFavorite(
            m_song.value(QStringLiteral("sourceId")).toString(),
            m_song.value(QStringLiteral("trackId")).toString());
}

void FavoritePickerDialog::unfavoriteAll()
{
    LocalFavoritesStore::instance()->remove(
        m_song.value(QStringLiteral("sourceId")).toString(),
        m_song.value(QStringLiteral("trackId")).toString());
    QWTip::show(QStringLiteral("已取消收藏"), 0);
}

void FavoritePickerDialog::saveToFolder(const QString &folderId, const QString &folderName)
{
    auto *store = LocalFavoritesStore::instance();
    const auto source = m_song.value("sourceId").toString();
    if (!m_missing.isEmpty()) {
        const int added = store->addMissingToFolder(folderId, source, m_missing);
        if (added == m_missing.size())
            QWTip::show(tr("已收藏 %1 首到「%2」").arg(added).arg(folderName), 1);
        else
            QWTip::show(tr("已添加 %1 首，已收藏或超出容量的歌曲已跳过").arg(added), 0);
    } else {
        const bool moving = isFavorited();
        if (!store->addToFolder(folderId, source, m_song.value("trackId").toString(), m_song)) {
            QWTip::show(tr("收藏失败"), 2);
            return;
        }
        QWTip::show((moving ? tr("已移动到「%1」") : tr("已收藏到「%1」")).arg(folderName), 1);
    }
    reject();
}

void FavoritePickerDialog::rebuildRows()
{
    auto *layout = qobject_cast<QVBoxLayout *>(m_rowsHost->layout());
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    LocalFavoritesStore *store = LocalFavoritesStore::instance();
    const QString sourceId = m_song.value(QStringLiteral("sourceId")).toString();
    const QString trackId = m_song.value(QStringLiteral("trackId")).toString();
    const bool hasKey = !sourceId.isEmpty() && !trackId.isEmpty();
    const QVariantList folders = store->folders();
    for (const QVariant &entry : folders) {
        const QVariantMap folder = entry.toMap();
        const QString folderId = folder.value(QStringLiteral("id")).toString();
        const bool checked = hasKey && store->isFavoriteIn(folderId, sourceId, trackId);
        auto *row = new FolderRow(folder, checked, m_rowsHost);
        row->onClick = [this, folderId, folderName = folder.value(
                                          QStringLiteral("name")).toString(),
                        checked] {
            if (!checked) {
                saveToFolder(folderId, folderName);
                return;
            }
            if (LocalFavoritesStore::instance()->removeFromFolder(
                    folderId, m_song.value("sourceId").toString(), m_song.value("trackId").toString()))
                QWTip::show(tr("已从「%1」移出").arg(folderName), 0);
            reject();
        };
        layout->addWidget(row);
    }
    layout->addStretch(1);
}

void FavoritePickerDialog::pick(const QVariantMap &song)
{
    if (song.value("sourceId").toString().isEmpty() || song.value("trackId").toString().isEmpty()) {
        QWTip::show(tr("无法识别曲目来源，收藏未记录"), 0);
        return;
    }
    auto *d = new FavoritePickerDialog(song, {}, QApplication::activeWindow());
    d->openInWindow();
}

void FavoritePickerDialog::pickMissing(const QString &sourceId, const QVariantList &songs)
{
    if (sourceId.isEmpty() || songs.isEmpty())
        return;
    auto *d = new FavoritePickerDialog({{"sourceId", sourceId}}, songs, QApplication::activeWindow());
    d->openInWindow();
}

bool FavoritePickerDialog::eventFilter(QObject *watched, QEvent *event)
{
    // 新建收藏夹行：点击展开输入态（customContextMenuRequested connect 置空，
    // 用事件过滤器统一接管左键）
    if (watched == m_createRow && event->type() == QEvent::MouseButtonPress
        && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
        m_createRow->hide();
        m_newRow->show();
        m_newName->setFocus();
        return true;
    }
    return QWDialog::eventFilter(watched, event);
}
