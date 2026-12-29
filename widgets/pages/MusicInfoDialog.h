// SPDX-License-Identifier: Apache-2.0

// 歌曲详情和评论弹窗。分页状态归当前对话框所有。
#ifndef WANMUSIC_PAGES_MUSICINFODIALOG_H
#define WANMUSIC_PAGES_MUSICINFODIALOG_H

#include "../controls/QWDialogs.h"

class CommentModel;
class QLabel;
class QWCoverBox;
class QLineEdit;
class QWListView;
class QWTabBar;
class QStackedWidget;
class QWButton;

class MusicInfoDialog final : public QWDialog
{
    Q_OBJECT
public:
    explicit MusicInfoDialog(QWidget *parent = nullptr);

    // 以当前播放曲目开窗（Playback 单例取 8 字段）；本地曲自动隐藏评论 tab。
    static void open(QWidget *parent);
    static void openComments(QWidget *parent);

private slots:
    void onTabChanged(int index);
    void loadCommentsPage();
    void sendComment();
    void toggleCommentLike(int row);
    void deleteComment(int row);

private:
    static void openAt(QWidget *parent, bool comments);
    void buildInfoTab();
    void buildCommentsTab();
    void updateCommentCount();
    void updateCommentActions();
    bool exports(const QString &method) const;
    bool ensureSignedIn();           // 提交前登录门控（code=signIn 复用自动弹层）

    QWTabBar *m_tabs = nullptr;
    QStackedWidget *m_pages = nullptr;

    // 信息 tab
    QWCoverBox *m_cover = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_artist = nullptr;      // 头部：歌手
    QLabel *m_album = nullptr;       // 信息行（label 左 + 值右，同一行）
    QLabel *m_durationLabel = nullptr;   // 时长（分:秒）
    QLabel *m_formatLabel = nullptr;     // 音频格式与编码
    QLabel *m_bitrateLabel = nullptr;    // 码率（kbps）
    QLabel *m_hashLabel = nullptr;
    QLabel *m_qualityLabel = nullptr;    // 音质（请求档位，Config.soundQuality 映射）
    QLabel *m_sourceLabel = nullptr;     // 当前音源

    // 评论 tab
    QLabel *m_countLabel = nullptr;
    QWListView *m_commentView = nullptr;
    CommentModel *m_commentModel = nullptr;
    QLineEdit *m_input = nullptr;
    QWButton *m_sendBtn = nullptr;
    QWidget *m_inputRow = nullptr;
    QWButton *m_moreBtn = nullptr;
    QLabel *m_commentEmpty = nullptr;

    QString m_hash;
    QString m_sourceId;
    int m_total = 0;
    bool m_loaded = false;
    bool m_more = false;
    bool m_loading = false;
};

#endif // WANMUSIC_PAGES_MUSICINFODIALOG_H
