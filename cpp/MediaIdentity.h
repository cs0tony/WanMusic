// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QString>

// The numeric handle is only for Qt models and local IPC. Persist providerId + trackId.
namespace MediaIdentity {
inline constexpr int Local = -1;
inline constexpr int WebDav = 0;
int handle(const QString &providerId);
QString providerId(int handle);
inline QString key(int handle, const QString &trackId)
{
    return QString::number(handle) + QLatin1Char('/') + trackId;
}
}
