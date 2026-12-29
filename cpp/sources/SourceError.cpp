// SPDX-License-Identifier: Apache-2.0
#include "SourceError.h"

const char *SourceError::kindName(Kind kind)
{
    switch (kind) {
    case Kind::None: return "none";
    case Kind::BadInput: return "badInput";
    case Kind::BadManifest: return "badManifest";
    case Kind::NeedsNewerApp: return "needsNewerApp";
    case Kind::NoRepo: return "noRepo";
    case Kind::Offline: return "offline";
    case Kind::Unauthorized: return "unauthorized";
    case Kind::Forbidden: return "forbidden";
    case Kind::RateLimited: return "rateLimited";
    case Kind::NotFound: return "notFound";
    case Kind::Http: return "http";
    case Kind::Malformed: return "malformed";
    case Kind::TooLarge: return "tooLarge";
    case Kind::UnsafeArchive: return "unsafeArchive";
    case Kind::Host: return "host";
    case Kind::Io: return "io";
    case Kind::Cancelled: return "cancelled";
    }
    return "none";
}

QVariantMap SourceError::toVariant() const
{
    QVariantMap out{{"kind", kindName(kind)}, {"message", message}};
    if (status) out.insert(QStringLiteral("status"), status);
    if (!detail.isEmpty()) out.insert(QStringLiteral("detail"), detail);
    if (retryAfter >= 0) out.insert(QStringLiteral("retryAfter"), retryAfter);
    return out;
}
