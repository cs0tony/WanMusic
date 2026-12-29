// SPDX-License-Identifier: Apache-2.0

// 云端歌单的创建、删除、改名和曲目管理。
#ifndef WANMUSIC_PAGES_CLOUDPLAYLISTS_H
#define WANMUSIC_PAGES_CLOUDPLAYLISTS_H

#include <QStringList>
#include <QVariantMap>

class QWidget;

namespace CloudPlaylists {

// 打开「加入云歌单」选择器：列出目录当前源的用户歌单（getUserPlaylists 透传），
// 点歌单即加入；顶部内建「新建歌单」行（createPlaylist 透传后直接加入）。
void pickAndAdd(QWidget *parent, const QStringList &trackIds, const QString &sourceId);

// 从歌单移出（removeFromPlaylist {id, trackIds}）；成功 toast 由这里发。
void removeTracks(QWidget *parent, const QString &playlistId, const QStringList &trackIds,
                  const QString &successText);

// 排序（movePlaylistTrack {id, from, to}）；结果经回调返回（页面刷新）。
void moveTrack(QWidget *parent, const QString &playlistId, int from, int to,
               const std::function<void(bool)> &onDone);

// 新建歌单：弹输入框（createPlaylist {name}）→ onDone(newId)。
void create(QWidget *parent, const QString &sourceId,
            const std::function<void(const QString &)> &onDone);

// 改名：弹输入框预填（renamePlaylist {id, name}）。
void rename(QWidget *parent, const QString &sourceId, const QString &playlistId,
            const QString &oldName, const std::function<void(bool)> &onDone);

// 删除：确认弹窗（deletePlaylist {id}）。
void remove(QWidget *parent, const QString &sourceId, const QString &playlistId,
            const QString &name, const std::function<void(bool)> &onDone);

// 歌曲信息只读，允许复制字段值。
void showSongInfo(QWidget *parent, const QVariantMap &row);

} // namespace CloudPlaylists

#endif // WANMUSIC_PAGES_CLOUDPLAYLISTS_H
