// SPDX-License-Identifier: Apache-2.0

// 选择收藏夹后立即保存并关闭。只有显式取消收藏才会移除已有记录。
#ifndef WANMUSIC_LOCAL_FAVORITEPICKERDIALOG_H
#define WANMUSIC_LOCAL_FAVORITEPICKERDIALOG_H

#include "QWDialogs.h"

#include <QVariantMap>

class QWLineEdit;

// 收藏夹选择器：song = {sourceId, trackId, title, artist, album,
// duration(毫秒), cover}；本地文件用 sourceId="local" + trackId=trackIdForPath。
class FavoritePickerDialog final : public QWDialog
{
    Q_OBJECT
public:
    static void pick(const QVariantMap &song);
    // 整表只收尚未收藏的曲目。即使仅剩一首，也不提供移出或移动操作。
    static void pickMissing(const QString &sourceId, const QVariantList &songs);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    FavoritePickerDialog(const QVariantMap &song, const QVariantList &missing, QWidget *parent);
    void saveToFolder(const QString &folderId, const QString &folderName);
    void rebuildRows();
    bool isFavorited() const;
    void unfavoriteAll();

    QVariantMap m_song;
    QVariantList m_missing;
    QWidget *m_rowsHost = nullptr;
    QWLineEdit *m_newName = nullptr;
    QWidget *m_newRow = nullptr;
    QWidget *m_createRow = nullptr;
};

#endif // WANMUSIC_LOCAL_FAVORITEPICKERDIALOG_H
