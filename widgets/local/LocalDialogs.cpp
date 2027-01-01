// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.

#include "LocalDialogs.h"

#include "QWContextMenu.h"
#include "QWTheme.h"
#include "QWWidgets.h"
#include "api/MusicApiService.h"

#include <QApplication>
#include <QFileInfo>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

// 标签:值 行（值可选中复制，SongInfoDialog 语义）
void addInfoRow(QGridLayout *grid, int row, const QString &label, const QString &value)
{
    auto *l = new QLabel(label);
    l->setStyleSheet(QStringLiteral("color: %1;")
                         .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
    auto *v = new QLabel(value);
    v->setTextFormat(Qt::PlainText);
    v->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QWContextMenu::installOn(v);
    v->setWordWrap(true);
    v->setStyleSheet(QStringLiteral("color: %1;")
                         .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink)));
    grid->addWidget(l, row, 0, Qt::AlignTop);
    grid->addWidget(v, row, 1);
}

} // namespace

namespace LocalDialogs {

void showAudioInfo(const QString &filePath)
{
    const QVariantMap info = MusicApiService::instance()->readLocalAudioInfo(filePath);
    auto *d = new QWDialog(QApplication::activeWindow());
    d->setTitle(QStringLiteral("音频详情"));
    auto *grid = new QGridLayout;
    grid->setColumnStretch(1, 1);
    grid->setHorizontalSpacing(16);
    grid->setVerticalSpacing(8);
    int row = 0;
    const auto add = [&grid, &row](const QString &label, const QVariant &value) {
        const QString text = value.toString();
        if (!text.isEmpty() && text != QLatin1String("0"))
            addInfoRow(grid, row++, label, text);
    };
    add(QStringLiteral("标题"), info.value(QStringLiteral("title")));
    add(QStringLiteral("歌手"), info.value(QStringLiteral("artist")));
    add(QStringLiteral("专辑"), info.value(QStringLiteral("album")));
    add(QStringLiteral("流派"), info.value(QStringLiteral("genre")));
    add(QStringLiteral("年份"), info.value(QStringLiteral("year")));
    add(QStringLiteral("音轨号"), info.value(QStringLiteral("track")));
    if (info.value(QStringLiteral("duration")).toInt() > 0) {
        const int secs = info.value(QStringLiteral("duration")).toInt();
        add(QStringLiteral("时长"),
            QStringLiteral("%1:%2").arg(secs / 60).arg(secs % 60, 2, 10, QLatin1Char('0')));
    }
    add(QStringLiteral("格式"), info.value(QStringLiteral("format")));
    if (info.value(QStringLiteral("bitrate")).toInt() > 0)
        add(QStringLiteral("比特率"),
            QStringLiteral("%1 kbps").arg(info.value(QStringLiteral("bitrate")).toInt()));
    if (info.value(QStringLiteral("sampleRate")).toInt() > 0)
        add(QStringLiteral("采样率"),
            QStringLiteral("%1 Hz").arg(info.value(QStringLiteral("sampleRate")).toInt()));
    add(QStringLiteral("声道"), info.value(QStringLiteral("channels")));
    if (info.value(QStringLiteral("size")).toLongLong() > 0)
        add(QStringLiteral("大小"),
            QStringLiteral("%1 MB").arg(info.value(QStringLiteral("size")).toLongLong()
                                            / 1048576.0, 0, 'f', 2));
    add(QStringLiteral("文件名"), info.value(QStringLiteral("fileName")));
    d->contentLayout()->addLayout(grid);
    d->setConfirmOnly(QStringLiteral("关闭"));
    d->openInWindow();
}

// ─────────────────────────── 元数据编辑 ───────────────────────────

class MetaEditDialog final : public QWDialog
{
    Q_OBJECT
public:
    MetaEditDialog(const QString &filePath, int source,
                   const std::function<void(const QString &, int)> &onSaved,
                   QWidget *parent)
        : QWDialog(parent)
        , m_filePath(filePath)
        , m_source(source)
        , m_onSaved(onSaved)
    {
        setTitle(QStringLiteral("编辑元数据"));
        const QVariantMap info =
            MusicApiService::instance()->readLocalAudioInfo(filePath);
        auto *form = new QGridLayout;
        form->setHorizontalSpacing(12);
        form->setVerticalSpacing(8);
        const QList<QPair<QString, QString>> fields = {
            { QStringLiteral("标题"),
              info.value(QStringLiteral("title")).toString().isEmpty()
                  ? QFileInfo(filePath).completeBaseName()
                  : info.value(QStringLiteral("title")).toString() },
            { QStringLiteral("歌手"), info.value(QStringLiteral("artist")).toString() },
            { QStringLiteral("专辑"), info.value(QStringLiteral("album")).toString() },
            { QStringLiteral("流派"), info.value(QStringLiteral("genre")).toString() },
            { QStringLiteral("年份"),
              info.value(QStringLiteral("year")).toInt() > 0
                  ? QString::number(info.value(QStringLiteral("year")).toInt())
                  : QString() },
            { QStringLiteral("音轨"),
              info.value(QStringLiteral("track")).toInt() > 0
                  ? QString::number(info.value(QStringLiteral("track")).toInt())
                  : QString() },
        };
        for (int i = 0; i < fields.size(); ++i) {
            auto *label = new QLabel(fields.at(i).first);
            label->setStyleSheet(QStringLiteral("color: %1;")
                                     .arg(QWTheme::instance()->colorName(
                                         QWTheme::Role::Ink2)));
            auto *edit = new QWLineEdit;
            edit->setText(fields.at(i).second);
            static const QStringList keys{"title", "artist", "album", "genre", "year", "track"};
            m_edits.insert(keys.at(i), edit);
            form->addWidget(label, i, 0);
            form->addWidget(edit, i, 1);
        }
        contentLayout()->addLayout(form);
        auto *hint = new QLabel(QStringLiteral("文件：%1").arg(filePath));
        hint->setWordWrap(true);
        hint->setStyleSheet(QStringLiteral("color: %1;")
                                .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
        contentLayout()->addWidget(hint);
        setButtons(QStringLiteral("保存"), QStringLiteral("取消"));
        connect(this, &QWDialog::accepted, this, &MetaEditDialog::save);
    }

private slots:
    void save()
    {
        QVariantMap meta;
        for (auto it = m_edits.cbegin(); it != m_edits.cend(); ++it)
            meta.insert(it.key(), it.value()->text().trimmed());
        meta.insert(QStringLiteral("lyrics"), QString());
        meta.insert(QStringLiteral("cover"), m_coverPath);
        auto *api = MusicApiService::instance();
        auto *pending = new QObject(parentWidget() ? parentWidget() : static_cast<QObject *>(api));
        connect(api, &MusicApiService::localMetadataSaved, pending,
                [pending, path = m_filePath, onSaved = m_onSaved, source = m_source](const QString &file, bool ok) {
            if (file != path) return;
            pending->deleteLater();
            if (!ok) QWTip::show("无法保存元数据，请检查文件权限和音频格式", 2);
            else if (onSaved) onSaved(file, source);
        });
        api->writeLocalMetadata(m_filePath, meta);
    }

private:
    QString m_filePath;
    int m_source = 1;
    QString m_coverPath;
    std::function<void(const QString &, int)> m_onSaved;
    QHash<QString, QWLineEdit *> m_edits;
};

void editMetadata(const QString &filePath, int source,
                  const std::function<void(const QString &, int)> &onSaved)
{
    auto *d = new MetaEditDialog(filePath, source, onSaved,
                                 QApplication::activeWindow());
    d->openInWindow();
}

// ─────────────────────────── 输入弹窗 ───────────────────────────

void inputText(const QString &title, const QString &message, const QString &initial,
               const std::function<void(bool, const QString &)> &onDone)
{
    auto *d = new QWDialog(QApplication::activeWindow());
    d->setTitle(title);
    if (!message.isEmpty()) {
        auto *label = new QLabel(message, d);
        label->setWordWrap(true);
        label->setStyleSheet(QStringLiteral("color: %1;")
                                 .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink)));
        d->contentLayout()->addWidget(label);
    }
    auto *edit = new QWLineEdit(d);
    edit->setText(initial);
    edit->setPlaceholderText(QStringLiteral("请输入名称"));
    d->contentLayout()->addWidget(edit);
    d->setButtons(QStringLiteral("确定"), QStringLiteral("取消"));
    QObject::connect(edit, &QLineEdit::returnPressed, d, [d] {
        emit d->accepted();   // QWDialog 非 QDialog：确认语义 = accepted + close
        d->close();
    });
    QObject::connect(d, &QWDialog::accepted, d, [edit, onDone] {
        if (onDone)
            onDone(true, edit->text());
    });
    QObject::connect(d, &QWDialog::rejected, d, [onDone] {
        if (onDone)
            onDone(false, QString());
    });
    d->openInWindow();
    edit->setFocus();
    edit->selectAll();
}

// ─────────────────────────── 回收站进度 ───────────────────────────

TrashProgressDialog *TrashProgressDialog::openInstance()
{
    static QPointer<TrashProgressDialog> s;
    if (!s) {
        s = new TrashProgressDialog();
        s->openInWindow();
    }
    return s.data();
}

TrashProgressDialog::TrashProgressDialog()
{
    setTitle(QStringLiteral("正在移入回收站"));
    auto *hint = new QLabel(QStringLiteral("删除过程中请勿关闭程序"));
    hint->setStyleSheet(QStringLiteral("color: %1;")
                            .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink2)));
    m_label = new QLabel(QStringLiteral("准备中…"));
    m_label->setStyleSheet(QStringLiteral("color: %1;")
                               .arg(QWTheme::instance()->colorName(QWTheme::Role::Ink)));
    contentLayout()->addWidget(m_label);
    contentLayout()->addWidget(hint);
    hideButtons();
}

void TrashProgressDialog::setProgress(int processed, int total)
{
    m_label->setText(QStringLiteral("%1 / %2").arg(processed).arg(total));
}

void TrashProgressDialog::finish(int removed, int failedCount)
{
    if (failedCount > 0) {
        QWTip::show(QStringLiteral("移入回收站失败 %1 个").arg(failedCount), 0);
    } else {
        QWTip::show(QStringLiteral("已移入回收站 %1 个文件").arg(removed), 1);
    }
    // QWDialog::reject → closeEvent：出全局链 + 用完即焚（openInstance 的
    // QPointer 守卫随之失效，下次删除重新开）
    reject();
}

void TrashProgressDialog::keyPressEvent(QKeyEvent *event)
{
    // NoAutoClose：删除进行中忽略 Esc/回车
    if (event->key() == Qt::Key_Escape || event->key() == Qt::Key_Return) {
        event->ignore();
        return;
    }
    QWDialog::keyPressEvent(event);
}

} // namespace LocalDialogs

#include "LocalDialogs.moc"   // cpp 内 Q_OBJECT 类（MetaEditDialog）的元对象
