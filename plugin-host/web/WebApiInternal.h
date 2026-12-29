// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "WebApi.h"
#include "UrlRecord.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QNetworkAccessManager>
#include <QSet>
#include <QTimer>
#include <functional>

// The pieces the web API's files share: the per-context state and the small
// helpers around the QuickJS C API.
namespace WebApi {

class FetchJob;

// The state of the API for one context: the options, the wake, the timers and
// the fetches in flight, and the JS classes. Lives only on the thread install
// ran on.
struct Env;

// --- events and aborts (Events.cpp) ----------------------------------------------

// One listener of an EventTarget.
struct Listener {
    QString type;
    JSValue callback = JS_UNDEFINED; // a function, or an object with handleEvent
    bool capture = false, once = false, passive = false, removed = false;
};

// The listener list of an EventTarget, or of an AbortSignal.
struct TargetState {
    QList<Listener *> listeners;
    ~TargetState();
};

// The state of an Event.
struct EventState {
    QString type;
    JSValue target = JS_NULL, currentTarget = JS_NULL;
    int phase = 0;
    bool bubbles = false, cancelable = false, composed = false;
    bool trusted = false, canceled = false, stop = false, stopNow = false;
    bool dispatching = false, inPassive = false;
    double timeStamp = 0;
};

// One abort algorithm: runs with the reason when the signal aborts. The id
// removes it again, as a finished fetch does. False when a listener threw.
// self is the object the algorithm acts on, owned by the entry: the
// collector sees it through markSignal, the abort frees it after the run
// and the finalizer frees what the abort never ran, so a lambda holds no
// JSValue of its own. An algorithm with a self therefore only leaves the
// list by aborting or by the state's death.
struct AbortAlgorithm {
    quint64 id = 0;
    JSValue self = JS_UNDEFINED;
    std::function<bool(JSContext *ctx, JSValueConst self, JSValue reason)> run;
};

// The state of an AbortSignal: an event target plus the abort state.
struct SignalState {
    TargetState target;
    bool aborted = false;
    JSValue reason = JS_UNDEFINED;
    QList<AbortAlgorithm> algorithms;
    JSValue onabort = JS_UNDEFINED; // the handler attribute's value or null

    quint64 addAlgorithm(std::function<bool(JSContext *ctx, JSValueConst self, JSValue reason)> run,
        JSValue self = JS_UNDEFINED);
    void removeAlgorithm(quint64 id);
};

// The state of this when it is an EventTarget or an AbortSignal; a TypeError
// and nullptr otherwise.
TargetState *targetOf(JSContext *ctx, JSValueConst thisVal, const char *method);
// The signal state of this, or nullptr when it is no AbortSignal.
SignalState *signalOf(JSContext *ctx, JSValueConst thisVal);
// dispatch: runs the listeners of type; reports whether the event was not
// canceled. What a listener throws is re-thrown at the end. target and event
// are the JS objects the state belongs to.
bool dispatchEvent(Env *env, TargetState *listeners, JSValueConst targetObj, EventState *event,
    JSValueConst eventObj, const QString &type);
// Fires a trusted event of type at the target; false when a listener threw.
bool fireEvent(Env *env, TargetState *listeners, JSValueConst targetObj, const QString &type);
// Aborts the signal with reason, or a fresh AbortError; runs the abort
// algorithms, fires abort. targetObj is the JS object of the signal, the
// abort event's target. Returns false when a listener threw.
bool abortSignal(JSContext *ctx, SignalState *signal, JSValueConst targetObj, JSValue reason);

// Calls f with each value of the iterable v; false when iteration threw, and
// the exception is left pending.
bool iterateJS(Env *env, JSValueConst v, const std::function<bool(JSValue)> &f);

// --- helpers (WebApi.cpp) --------------------------------------------------------

// The state of ctx, or nullptr when install has not run or shutdown has.
Env *envOf(JSContext *ctx);

// A string as USVString takes it: lone surrogates become U+FFFD.
QString strFromJS(JSContext *ctx, JSValueConst v, bool *ok);
// A ByteString: a code unit above 0xFF fails.
QString byteFromJS(JSContext *ctx, JSValueConst v, bool *ok);
// The UTF-16 units of a string value.
QList<uint> unitsFromJS(JSContext *ctx, JSValueConst v, bool *ok);

// The i-th argument, or undefined when the call passed fewer. Reading argv
// beyond argc is undefined, so every optional argument goes through this.
inline JSValueConst argAt(int argc, JSValueConst *argv, int i)
{
    return i < argc ? argv[i] : JS_UNDEFINED;
}

inline JSValue strToJS(JSContext *ctx, const QString &s)
{
    const auto bytes = s.toUtf8();
    return JS_NewStringLen(ctx, bytes.constData(), bytes.size());
}

inline JSValue throwTypeError(JSContext *ctx, const QString &m)
{
    const auto bytes = m.toUtf8();
    return JS_ThrowTypeError(ctx, "%.*s", int(bytes.size()), bytes.constData());
}

inline JSValue throwRangeError(JSContext *ctx, const QString &m)
{
    const auto bytes = m.toUtf8();
    return JS_ThrowRangeError(ctx, "%.*s", int(bytes.size()), bytes.constData());
}

// A DOMException of the API's own class, as abort errors are.
JSValue newDomException(JSContext *ctx, const QString &name, const QString &message);

// --- classes ---------------------------------------------------------------------

// Allocates the class id and registers the class with its finalizer; a class
// whose state owns JSValues passes its gc_mark so the collector sees them.
bool registerClass(Env *env, JSClassID *id, const char *name, JSClassFinalizer *finalizer,
    JSClassGCMark *gc_mark = nullptr);

// Makes a class's prototype (of parentProto) and, with ctorFn, its
// constructor; the prototype holds constructor and [Symbol.toStringTag].
// The caller owns *ctorOut when that is given.
bool makeClass(Env *env, JSClassID id, const char *name, JSValueConst parentProto,
    JSCFunction *ctorFn, int ctorLength, JSValue *ctorOut);

// A fresh object of the class holding state.
JSValue newInstanceOf(JSContext *ctx, JSClassID id, void *state);
// The state of this when it is of class id; a TypeError otherwise.
void *stateOf(JSContext *ctx, JSValueConst thisVal, JSClassID id, const char *method);

// Defines a global: writable and configurable, not enumerable. With
// onlyIfMissing, a global the engine already provides stays.
bool defineGlobal(Env *env, const char *name, JSValue value, bool onlyIfMissing);

// A method or constant on a prototype, with Web IDL's attributes.
bool defineMethod(JSContext *ctx, JSValueConst proto, const char *name, JSCFunction *fn, int length);
bool defineMethodData(JSContext *ctx, JSValueConst proto, const char *name, JSCFunctionData *fn, int magic);
bool defineConstant(JSContext *ctx, JSValueConst o, const char *name, int value);

// --- promises --------------------------------------------------------------------

JSValue newPromise(JSContext *ctx, JSValue funcs[2]);
// Settles the promise of resolving funcs, frees them and wakes the runtime.
// An exception a reaction throws stays pending for the runtime to see.
void settlePromise(JSContext *ctx, JSValue funcs[2], JSValue arg, bool rejected);
JSValue rejectTypeError(JSContext *ctx, JSValue funcs[2], const QString &m);
// Rejects with reason, or with a fresh AbortError when it is undefined.
JSValue rejectAbort(JSContext *ctx, JSValue funcs[2], JSValueConst reason);

// The state of a URLSearchParams: the pairs, and the URL whose query this is.
// The url edge is owned and declared through the classes' gc_mark, so the
// collector sees the params-and-URL cycle.
struct ParamsState {
    QList<UrlRecord::FormPair> list;
    JSValue url = JS_UNDEFINED; // the URL whose query this edits, owned
};

// A pair iterator over a snapshot of pairs: keys (0), values (1) or entries.
JSValue newPairIterator(Env *env, const QList<UrlRecord::FormPair> &pairs, int kind);

// install's pieces, one file each.
bool setupClasses(Env *env);
bool installExceptionClass(Env *env);
bool installUrlGlobals(Env *env);
bool installEventGlobals(Env *env);
bool installFetchGlobals(Env *env);
bool installCodecGlobals(Env *env);
bool installCloneGlobal(Env *env);
bool installTimerGlobals(Env *env);

// --- a fetch in flight -----------------------------------------------------------

// The state of a Timeout object: just its id, so the handle stays readable
// after the timer has fired and its callback state has gone.
struct TimeoutHandle {
    int id = 0;
};

// One fetch, from the call to the settled promise. Lives on the thread of its
// context; the reply's signals run there too.
struct FetchJob {
    Env *env = nullptr;
    JSValue funcs[2] = { JS_UNDEFINED, JS_UNDEFINED };
    JSValue signal = JS_UNDEFINED; // the request's AbortSignal, or undefined
    QString method;
    UrlRecord url;
    QByteArray body;
    QString bodyType; // the body content type, set for a form body // what a redirect of a 307 or 308 may resend
    QList<UrlRecord::FormPair> headers;
    QNetworkReply *reply = nullptr;
    int requestKey = 0;
    int redirects = 0;
    quint64 abortId = 0; // the abort algorithm on the signal
    bool done = false; // the promise settled
    bool aborting = false; // a signal stopped it

    static void finished(FetchJob *job);
    static void fail(FetchJob *job, const QString &message);
    void stop(); // disconnects, aborts and drops the reply; nothing calls JS
    void settle(JSValue arg, bool rejected);
};

// The state of the API for one context: the options, the wake, the timers and
// the fetches in flight, and the JS classes. Lives only on the thread install
// ran on.
struct Env {
    JSContext *ctx = nullptr;
    Options options;
    int requestKey = 0;
    Wake wake;
    QElapsedTimer clock;
    QObject owner;
    QNetworkAccessManager manager;

    // Timers: one pump fires what is due, in (when, sequence) order. A hook
    // timer (AbortSignal.timeout) runs its own step instead of a function,
    // with keep holding what the hook's pointers need alive.
    struct Timer {
        int id = 0;
        int requestKey = 0;
        bool interval = false;
        bool cleared = false;
        double delay = 0;
        qint64 when = 0;
        quint64 seq = 0;
        JSValue fn = JS_UNDEFINED;
        QList<JSValue> args;
        JSValue keep = JS_UNDEFINED;
        std::function<void()> hook;
    };
    QHash<int, Timer *> timers;
    int nextTimerId = 1;
    quint64 timerSeq = 0;
    QTimer *pump = nullptr;
    void schedulePump();

    QSet<FetchJob *> fetches;

    JSClassID clsUrl = 0, clsParams = 0, clsPairIter = 0, clsHeaders = 0, clsRequest = 0,
              clsResponse = 0, clsEvent = 0, clsTarget = 0, clsSignal = 0, clsController = 0,
              clsException = 0, clsTimeout = 0, clsEncoder = 0, clsDecoder = 0;
    QHash<JSClassID, JSValue> protos; // class id -> prototype, owned
    QHash<JSClassID, JSValue> ctors; // class id -> constructor, owned
    JSValue iteratorProto = JS_UNDEFINED; // %IteratorPrototype%
    JSValue symbolIterator = JS_UNDEFINED;
    JSValue symbolToPrimitive = JS_UNDEFINED;
    JSValue uint8Proto = JS_UNDEFINED;

    bool shuttingDown = false;

    explicit Env(JSContext *c) : ctx(c) { manager.setParent(&owner); }
    void wakeNow()
    {
        if (!shuttingDown && wake)
            wake();
    }
};

// JS_GetOpaque demands the exact class id, which a finalizer only has through
// the value itself.
inline void *opaqueOf(JSValueConst v)
{
    return JS_GetOpaque(v, JS_GetClassID(v));
}

// The engine consumes the getter and setter, but the property atom stays
// caller-owned, so it goes back right after the call.
inline bool defineAccessor(JSContext *ctx, JSValueConst obj, const char *name,
                           JSValue getter, JSValue setter, int flags)
{
    const JSAtom atom = JS_NewAtom(ctx, name);
    const bool ok = JS_DefinePropertyGetSet(ctx, obj, atom, getter, setter, flags) >= 0;
    JS_FreeAtom(ctx, atom);
    return ok;
}

} // namespace WebApi
