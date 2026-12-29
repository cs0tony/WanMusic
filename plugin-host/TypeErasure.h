// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QByteArray>
#include <QString>

// Turns a plugin's TypeScript into the JavaScript it already holds, as Node's
// strip-only loader does: every type becomes blanks and nothing else moves, so
// each line of the output is the line it came from, and a stack trace of it
// names the TypeScript.
namespace TypeErasure {
// Erases the type syntax of source, which is what tsFileName holds. False, and
// error says what and where, for syntax whose erasing would lose code that
// runs: an enum, a namespace with values, a parameter property.
bool erase(const QString &tsFileName, const QByteArray &source, QByteArray *out, QString *error);
}
