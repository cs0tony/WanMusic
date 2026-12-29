// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "CoverHelper.h"
#include <QHash>

// 一次扫描或一批歌单共用一个实例。只在工作线程调用，目录图片每批只枚举一次。
class LocalTrackReader {
public:
    CoverHelper::Metadata read(const QString &source, const QString &cacheDir, bool &failed);
    QString nearbyCover(const QFileInfo &file);

private:
    QHash<QString, QHash<QString, QString>> m_pictures;
};
