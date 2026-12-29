// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <functional>
#include <QScopedValueRollback>
#include <QString>
#include <QStringList>
#include <quickjs.h>

// Plugin web APIs include fetch, URL, timers and text codecs.
namespace WebApi {
struct Options {
    // What fetch may reach, as the plugin's network permission names it: a host,
    // *.domain for what's under it, * for anything. Empty rejects every fetch.
    QStringList allowHosts;
    // The most one response body may hold; a longer one fails the fetch.
    qint64 maxBodyBytes = 64 * 1024 * 1024;
};

// Defines the globals on ctx. Call once, right after the context is made and
// before any plugin code runs. False when an engine error got in the way.
bool install(JSContext *ctx, const Options &options);

// Wake is called after work of the API settles a promise or queues a job, so the
// runtime runs the jobs. The API never runs jobs itself, nor calls into JS
// from a thread other than the one install ran on.
using Wake = std::function<void()>;
void setWake(JSContext *ctx, Wake wake);

// A cancellable request owns its timers and fetches, including work queued
// by their promise continuations. Zero means ordinary, untracked work.
int &requestKey(JSContext *ctx);
void cancelRequest(JSContext *ctx, int key);

// Ends what the context has in flight, such as fetches and timers. Call before
// freeing the context.
void shutdown(JSContext *ctx);
}
