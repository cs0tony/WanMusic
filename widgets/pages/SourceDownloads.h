// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QVariantMap>

class QWidget;

namespace SourceDownloads {
void remember(int source, const QVariantMap &song);
QVariantMap enrich(QVariantMap song);
bool available(const QVariantMap &song);
void enqueue(QWidget *parent, const QVariantList &songs, bool saveAs = false);
}
