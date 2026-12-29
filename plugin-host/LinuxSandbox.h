// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QString>

namespace LinuxSandbox {
// Called before loading any package entry point. Zero means no direct networking.
// The data directory is the one path the host may write under; empty for none.
enum class Result { Applied, Partial, Failed };
Result enter(const QString &package, const QString &data, quint16 brokerPort);
}
