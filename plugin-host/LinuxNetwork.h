// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QCryptographicHash>

// The source session and its isolated host authenticate the same loopback broker.
namespace LinuxNetwork {
inline QByteArray password(const QByteArray &nonce)
{
    return QCryptographicHash::hash("WanMusic broker v1/" + nonce, QCryptographicHash::Sha256).toHex();
}
} // namespace LinuxNetwork
