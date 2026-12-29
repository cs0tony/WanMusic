// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QString>

// The offline manifests installed by the UI harness all use this ID. Keep the
// repository prefix so the catalog must strip it to recover the display name.
namespace SourceFixture {
inline const QString id = QStringLiteral("aurora-radio");
inline const QString repositoryName = QStringLiteral("mygo-music-") + id;
inline const QString repository = QStringLiteral("orbit-labs/") + repositoryName;
}
