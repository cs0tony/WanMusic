// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QString>

#include "SourceError.h"

// How much an archive may take, for one that isn't what it says not to fill the
// disk. The installer uses the defaults; tests pass smaller ones.
struct SourceLimits
{
    qint64 archive = 1LL << 30;    // the zip itself
    qint64 unpacked = 2LL << 30;   // everything it holds, unpacked
    int files = 50000;
};

// Unpacking a plugin without letting it land anywhere but its own folder. Links
// go too, as they could point anywhere. A file keeps being executable: a
// plugin's programs have to be.
class SourceArchive
{
public:
    // Unpacks the zip at archive into dir, which is made and must be new or empty.
    // Supports store and deflate, as GitHub's archives do, and not zip64 or encryption.
    static bool unzip(const QString &archive, const QString &dir, SourceError *error = nullptr,
                      const SourceLimits &limits = {});
    // Copies a plugin's folder from into dir, as unzip unpacks one: within the same
    // bounds, without links. What's hidden stays behind, such as .git, and folders
    // being installed, if dir is in from.
    static bool copyFolder(const QString &from, const QString &dir, SourceError *error = nullptr,
                           const SourceLimits &limits = {});
    // Where plugin.json is: at the top of unpacked, or in the one folder there, as
    // GitHub's own archives have it. Empty with an error when it's nowhere.
    static QString pluginRoot(const QString &unpacked, SourceError *error = nullptr);
};
