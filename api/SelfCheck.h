// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.

#ifndef APISELFCHECK_H
#define APISELFCHECK_H

#include <QStringList>
#include <QVariantList>
#include <QVariantMap>


struct SelfCheckContext
{
    QVariantList sources;
    QVariantList sourceIds;
    QStringList sourceNames;
    int currentSource = -1;
    int pendingRequests = 0;
    bool lyricTimesSorted = true;
};

namespace ApiSelfCheck {
QVariantMap run(const SelfCheckContext &context);
}

#endif // APISELFCHECK_H
