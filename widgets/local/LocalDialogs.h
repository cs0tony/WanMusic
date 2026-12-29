// SPDX-License-Identifier: Apache-2.0

// 本地音频信息、元数据编辑和文件操作对话框。
#ifndef WANMUSIC_LOCAL_LOCALDIALOGS_H
#define WANMUSIC_LOCAL_LOCALDIALOGS_H

#include "QWDialogs.h"

#include <functional>

class QWLineEdit;
class QLabel;

namespace LocalDialogs {

// 音频详情只读，允许选中复制。
void showAudioInfo(const QString &filePath);

// 元数据编辑（标题/歌手/专辑/流派/年份/音轨 + 封面选择）：
// 保存走 MusicApi.writeLocalMetadata；onSaved 供调用方触发重扫
//（source: 0=歌单 Songs.rescanTags 语义 / 1=本地库全量重扫语义）
class MetaEditDialog;
void editMetadata(const QString &filePath, int source,
                  const std::function<void(const QString &, int)> &onSaved);

// 输入弹窗（新建/重命名收藏夹、歌单共用）：确认回调 ok=true
void inputText(const QString &title, const QString &message,
               const QString &initial,
               const std::function<void(bool ok, const QString &text)> &onDone);

class TrashProgressDialog final : public QWDialog
{
    Q_OBJECT
public:
    static TrashProgressDialog *openInstance();
    void setProgress(int processed, int total);
    void finish(int removed, int failedCount);

protected:
    // 删除期间禁止 Esc 关闭。
    void keyPressEvent(QKeyEvent *event) override;

private:
    explicit TrashProgressDialog();
    QLabel *m_label = nullptr;
};

} // namespace LocalDialogs

#endif // WANMUSIC_LOCAL_LOCALDIALOGS_H
