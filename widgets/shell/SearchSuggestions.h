// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QPointer>
#include <QTimer>
#include <QWidget>

class LocalLibraryContainer;
class QAbstractButton;
class QLabel;
class QScrollArea;
class QWSearchInput;

// In-window menu. Focus, cursor and the input method stay with the line edit.
class SearchSuggestions final : public QWidget
{
    Q_OBJECT
public:
    SearchSuggestions(QWSearchInput *input, LocalLibraryContainer *library, QWidget *host);
    void sync(bool local, const QString &query);
    void remember(const QString &query);
    void dismiss();

signals:
    void selected(const QString &query);

protected:
    bool eventFilter(QObject *target, QEvent *event) override;
    void paintEvent(QPaintEvent *) override;

private:
    void endSearch();
    void open();
    void updateCapability();
    void fetch();
    void populate(const QStringList &items);
    void place();
    void highlight(int index);
    void choose(int index);
    bool handleKey(QKeyEvent *key);
    void refreshColors();

    QPointer<QWSearchInput> m_input;
    LocalLibraryContainer *m_library;
    QScrollArea *m_scroll;
    QWidget *m_body;
    QLabel *m_heading;
    QWidget *m_divider;
    QList<QAbstractButton *> m_rows;
    QStringList m_values;
    QString m_query;
    QTimer m_delay;
    quint64 m_revision = 0;
    int m_current = -1;
    bool m_local = false;
    bool m_available = false;
    bool m_searchActive = false;
};
