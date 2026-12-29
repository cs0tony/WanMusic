// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <QCborMap>
#include <QLocalSocket>
#include <QtEndian>

// Dedicated, length-prefixed CBOR protocol. It does not dispatch application IPC.
//
// Protocol 2 runs a source plugin in this host. Every frame is a CBOR map
// with a "type"; a map's strings are UTF-8, and a JSON value goes as the CBOR
// it parses to (JSON null as CBOR null). Ids of requests are Core's, ids of
// service requests the host's: the two don't meet.
//
// Host -> Core
//   hello {protocol:2, nonce, id, exports:[name...], playback}  once the plugin's
//       module is loaded, after anything its top level asked of Core. exports
//       are the names of the module's exports except default, sorted. playback
//       is stream or remote. On Linux it also says linuxRestricted: false when
//       the kernel couldn't be made to hold the host in.
//   result {id, ok:true, value}                    a request's answer, as JSON
//   result {id, ok:false, error, message}          error is the plugin's code
//       (signIn, setup, unavailable, unsupported, or "" for anything else) or
//       one of the host's: unsupported (no such export), timeout (the request's
//       timeoutMs passed), interrupt (the plugin got stuck), engine (a failure
//       that isn't the plugin's, such as the memory limit), cancel.
//   log {id, requestId, level}                     level 0 log/info, 1 warn,
//       2 error. What was logged stays in the host.
//   openURL {id, url}                        -> urlResult {id, ok, message?}
//   webSignIn {id, url, cookiesOf, until, userAgent}
//                                            -> webSignInResult {id, cookie} | {id, error}
//   waitForRedirect {id, port, path, timeout, page}
//                                            -> redirectResult {id, query} | {id, error}
//   spawn {id, command, args}                -> spawnResult {id, ok:true, pid} | {id, ok:false, message}
//       Core starts the program with the plugin folder as its working directory,
//       and relays its output as the spawn events below. Its programs end when
//       the host does.
//   signInPrompt {prompt:{qr, text}}               no reply
//   spawnWrite {pid, text}, spawnClose {pid}, spawnKill {pid}   no reply
//
// Core -> Host
//   configure {settings:{key:value}, language, granted}   the plugin's settings
//       as a whole, the listener's language (en, zh-CN) and whether they let
//       the plugin start programs. Core sends it first, before the hello: the
//       top level reads settings through it. A later one changes what
//       host.setting, host.t, host.language and host.spawn answer at once; the
//       hosts fetch may reach are fixed at the start, so a change of granted is
//       one Core makes by starting the host over.
//   request {id, method, args?, timeoutMs?}           args is one JSON value,
//       undefined in the plugin when absent; timeoutMs defaults to 30 s.
//   cancel {id}                                        ends the request with cancel
//   shutdown                                           ends it with cancel and exits 0
//   the four results above, and the spawn events: spawnLine {pid, line}, the
//       last one with line null; spawnExit {pid, code}; spawnStderr {pid, tail},
//       the end of the program's stderr as Core has it.
//
// A frame of another type is ignored: the protocol grows by adding them, and
// one that can't be understood is no reason to end a plugin. One that can't be
// read (oversized, not a map) ends the host with exit code 3.
namespace PluginChannel {
inline constexpr int ProtocolVersion = 2;
inline constexpr quint32 MaxFrame = 8 * 1024 * 1024;
inline constexpr int MaxPending = 32;
inline constexpr int DefaultDurationMs = 30'000;
// The longest a request may ask for: a sign-in waits on the listener.
inline constexpr int MaxDurationMs = 600'000;

enum class Read { Incomplete, Invalid, Message };

inline bool write(QLocalSocket *socket, const QVariantMap &message)
{
    if (!socket || socket->state() != QLocalSocket::ConnectedState
        || socket->bytesToWrite() > 2 * MaxFrame)
        return false;
    const QByteArray payload = QCborValue::fromVariant(message).toCbor();
    if (payload.size() > MaxFrame)
        return false;
    char header[4];
    qToBigEndian(quint32(payload.size()), header);
    return socket->write(header, sizeof(header)) == sizeof(header)
        && socket->write(payload) == payload.size();
}

inline Read read(QLocalSocket *socket, QVariantMap &frame)
{
    if (socket->bytesAvailable() < 4)
        return Read::Incomplete;
    const auto header = socket->peek(4);
    if (header.size() != 4)
        return Read::Invalid;
    const auto n = qFromBigEndian<quint32>(header.constData());
    if (!n || n > MaxFrame)
        return Read::Invalid;
    if (socket->bytesAvailable() < n + 4)
        return Read::Incomplete;
    socket->skip(4);
    QCborParserError error;
    const auto value = QCborValue::fromCbor(socket->read(n), &error);
    if (error.error != QCborError::NoError || error.offset != n || !value.isMap())
        return Read::Invalid;
    frame = value.toMap().toVariantMap();
    return Read::Message;
}
}
