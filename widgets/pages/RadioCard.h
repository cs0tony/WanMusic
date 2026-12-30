// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QWidget>
#include <QVariantMap>

class QLabel;
class QWButton;
class QWTabBar;

class RadioCard final : public QWidget
{
    Q_OBJECT
public:
    RadioCard(const QString &source, const QVariantList &stations, QWTabBar *tabs, QWidget *parent);

signals:
    void artistRequested(const QString &id, const QString &name);

protected:
    bool event(QEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;

private:
    void refresh();
    void layoutCard();
    void loadCover(int slot, const QString &url);
    void fetchCover(int slot);
    void refreshLike(const QString &id);
    void setLiked(bool liked);
    void toggleLike();

    QString m_source;
    QVariantList m_stations;
    QWTabBar *m_tabs;
    QLabel *m_station, *m_title, *m_info;
    QWButton *m_start, *m_like, *m_toggle, *m_next;
    QString m_heading, m_detail;
    QVariantList m_artists;
    QRect m_art;
    QString m_urls[2];
    QPixmap m_covers[2];
    QImage m_tint;
    QString m_likeId;
    quint64 m_likeRequest = 0;
};
