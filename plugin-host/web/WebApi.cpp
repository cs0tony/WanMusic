// SPDX-License-Identifier: Apache-2.0
#include "WebApiInternal.h"

#include <QCoreApplication>
#include <algorithm>
#include <limits>

namespace WebApi {
namespace {
// One context, one state: the runtime owns the context opaque, so the API
// keeps its own registry.
QHash<JSContext *, Env *> &registry()
{
    static QHash<JSContext *, Env *> table;
    return table;
}
} // namespace

Env *envOf(JSContext *ctx) { return registry().value(ctx, nullptr); }

QString strFromJS(JSContext *ctx, JSValueConst v, bool *ok)
{
    *ok = true;
    size_t size = 0;
    const char *text = JS_ToCStringLen(ctx, &size, v);
    if (!text) {
        *ok = false;
        return {};
    }
    const QString out = QString::fromUtf8(text, qsizetype(size));
    JS_FreeCString(ctx, text);
    return out;
}

QList<uint> unitsFromJS(JSContext *ctx, JSValueConst v, bool *ok)
{
    *ok = true;
    size_t size = 0;
    const uint16_t *units = JS_ToCStringLenUTF16(ctx, &size, v);
    if (!units) {
        *ok = false;
        return {};
    }
    QList<uint> out;
    out.reserve(qsizetype(size));
    for (size_t i = 0; i < size; ++i) {
        uint unit = units[i];
        // USVString: a lone surrogate reads as U+FFFD.
        if (unit >= 0xD800 && unit < 0xDC00 && i + 1 < size && units[i + 1] >= 0xDC00 && units[i + 1] < 0xE000) {
            const uint hi = unit, lo = units[++i];
            unit = 0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00);
        } else if (unit >= 0xD800 && unit < 0xE000) {
            unit = 0xFFFD;
        }
        out.append(unit);
    }
    return out;
}

QString byteFromJS(JSContext *ctx, JSValueConst v, bool *ok)
{
    const QList<uint> units = unitsFromJS(ctx, v, ok);
    if (!*ok)
        return {};
    QString out;
    out.reserve(units.size());
    for (int i = 0; i < units.size(); ++i) {
        if (units.at(i) > 0xFF) {
            *ok = false;
            throwTypeError(ctx, QStringLiteral("Cannot convert argument to a ByteString because the character at index %1 has a value of %2 which is greater than 255.").arg(i).arg(units.at(i)));
            return {};
        }
        out.append(QChar(ushort(units.at(i))));
    }
    return out;
}

// --- classes ---------------------------------------------------------------------

bool registerClass(Env *env, JSClassID *id, const char *name, JSClassFinalizer *finalizer,
    JSClassGCMark *gc_mark)
{
    JSClassID next = 0;
    if (JS_NewClassID(JS_GetRuntime(env->ctx), &next) < 0)
        return false;
    *id = next;
    JSClassDef def {};
    def.class_name = name;
    def.finalizer = finalizer;
    // The collector can only free cycles of opaque-held values it is told
    // about, so every class whose state owns JSValues declares them here.
    def.gc_mark = gc_mark;
    return JS_NewClass(JS_GetRuntime(env->ctx), *id, &def) >= 0;
}

bool makeClass(Env *env, JSClassID id, const char *name, JSValueConst parentProto,
    JSCFunction *ctorFn, int ctorLength, JSValue *ctorOut)
{
    JSContext *ctx = env->ctx;
    JSValue proto = JS_NewObjectProto(ctx, parentProto);
    if (JS_IsException(proto))
        return false;
    JSValue ctor = JS_UNDEFINED;
    bool ok = true;
    if (ctorFn) {
        ctor = JS_NewCFunction(ctx, ctorFn, name, ctorLength);
        if (JS_IsException(ctor)) {
            ok = false;
        } else {
            JS_SetConstructorBit(ctx, ctor, true);
            ok = JS_SetPropertyStr(ctx, ctor, "prototype", JS_DupValue(ctx, proto)) >= 0
                && JS_SetPropertyStr(ctx, proto, "constructor", JS_DupValue(ctx, ctor)) >= 0;
        }
    }
    if (ok)
        ok = JS_DefinePropertyValueStr(ctx, proto, "[Symbol.toStringTag]", strToJS(ctx, QString::fromLatin1(name)),
                  JS_PROP_CONFIGURABLE)
            >= 0;
    if (ok) {
        env->protos.insert(id, proto);
        env->ctors.insert(id, JS_DupValue(ctx, ctor));
        if (ctorOut)
            *ctorOut = ctor;
        else
            JS_FreeValue(ctx, ctor);
    } else {
        JS_FreeValue(ctx, proto);
        JS_FreeValue(ctx, ctor);
    }
    return ok;
}

JSValue newInstanceOf(JSContext *ctx, JSClassID id, void *state)
{
    Env *env = envOf(ctx);
    if (!env)
        return throwTypeError(ctx, QStringLiteral("The web API is not installed"));
    JSValue obj = JS_NewObjectProtoClass(ctx, env->protos.value(id, JS_UNDEFINED), id);
    if (JS_IsException(obj))
        return obj;
    if (JS_SetOpaque(obj, state) < 0)
        return JS_EXCEPTION;
    return obj;
}

void *stateOf(JSContext *ctx, JSValueConst thisVal, JSClassID id, const char *method)
{
    void *state = JS_GetOpaque(thisVal, id);
    if (!state)
        throwTypeError(ctx, QStringLiteral("Method %1 called on incompatible receiver").arg(QString::fromLatin1(method)));
    return state;
}

// --- DOMException ----------------------------------------------------------------

struct ExceptionState {
    QString name = QStringLiteral("Error");
    QString message;
};

void finalizeException(JSRuntime *, JSValue v) { delete static_cast<ExceptionState *>(opaqueOf(v)); }

// The getters read through the object's own class id, which lives per env;
// magic tells name (0) from message (1).
static JSValue exceptionGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int magic, JSValueConst *)
{
    const auto *state = static_cast<const ExceptionState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!state)
        return JS_EXCEPTION;
    return strToJS(ctx, magic == 0 ? state->name : state->message);
}

JSValue newDomException(JSContext *ctx, const QString &name, const QString &message)
{
    Env *env = envOf(ctx);
    if (!env)
        return throwTypeError(ctx, QStringLiteral("The web API is not installed"));
    return newInstanceOf(ctx, env->clsException, new ExceptionState { name, message });
}

static JSValue exceptionConstructor(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    QString message, name = QStringLiteral("Error");
    bool ok = true;
    if (argc >= 1 && !JS_IsUndefined(argv[0]))
        message = strFromJS(ctx, argv[0], &ok);
    if (ok && argc >= 2 && !JS_IsUndefined(argv[1])) {
        // The name, or an options object with name, as Node's is.
        if (JS_IsObject(argv[1])) {
            JSValue n = JS_GetPropertyStr(ctx, argv[1], "name");
            if (!JS_IsUndefined(n))
                name = strFromJS(ctx, n, &ok);
            else
                JS_FreeValue(ctx, n);
        } else {
            name = strFromJS(ctx, argv[1], &ok);
        }
    }
    if (!ok)
        return JS_EXCEPTION;
    return newDomException(ctx, name, message);
}

// The legacy codes of the names that have one, and the constants both the
// class and its prototype carry.
static const struct {
    const char *name;
    int code;
} legacyCodes[] = {
    { "IndexSizeError", 1 }, { "HierarchyRequestError", 3 }, { "WrongDocumentError", 4 },
    { "InvalidCharacterError", 5 }, { "NoModificationAllowedError", 7 }, { "NotFoundError", 8 },
    { "NotSupportedError", 9 }, { "InvalidStateError", 11 }, { "SyntaxError", 12 },
    { "InvalidModificationError", 13 }, { "NamespaceError", 14 }, { "InvalidAccessError", 15 },
    { "TypeMismatchError", 17 }, { "SecurityError", 18 }, { "NetworkError", 19 },
    { "AbortError", 20 }, { "URLMismatchError", 21 }, { "QuotaExceededError", 22 },
    { "TimeoutError", 23 }, { "InvalidNodeTypeError", 24 }, { "DataCloneError", 25 },
};

static const struct {
    const char *name;
    int code;
} exceptionConstants[] = {
    { "INDEX_SIZE_ERR", 1 }, { "DOMSTRING_SIZE_ERR", 2 }, { "HIERARCHY_REQUEST_ERR", 3 },
    { "WRONG_DOCUMENT_ERR", 4 }, { "INVALID_CHARACTER_ERR", 5 }, { "NO_DATA_ALLOWED_ERR", 6 },
    { "NO_MODIFICATION_ALLOWED_ERR", 7 }, { "NOT_FOUND_ERR", 8 }, { "NOT_SUPPORTED_ERR", 9 },
    { "INUSE_ATTRIBUTE_ERR", 10 }, { "INVALID_STATE_ERR", 11 }, { "SYNTAX_ERR", 12 },
    { "INVALID_MODIFICATION_ERR", 13 }, { "NAMESPACE_ERR", 14 }, { "INVALID_ACCESS_ERR", 15 },
    { "VALIDATION_ERR", 16 }, { "TYPE_MISMATCH_ERR", 17 }, { "SECURITY_ERR", 18 },
    { "NETWORK_ERR", 19 }, { "ABORT_ERR", 20 }, { "URL_MISMATCH_ERR", 21 },
    { "QUOTA_EXCEEDED_ERR", 22 }, { "TIMEOUT_ERR", 23 }, { "INVALID_NODE_TYPE_ERR", 24 },
    { "DATA_CLONE_ERR", 25 },
};

// Registers the DOMException class: the constructor, the prototype off
// Error.prototype with name and message, the code getter and the constants.
bool installExceptionClass(Env *env)
{
    JSContext *ctx = env->ctx;
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue error = JS_GetPropertyStr(ctx, global, "Error");
    JS_FreeValue(ctx, global);
    if (JS_IsException(error))
        return false;
    JSValue errorProto = JS_GetPropertyStr(ctx, error, "prototype");
    JS_FreeValue(ctx, error);
    if (JS_IsException(errorProto)) {
        JS_FreeValue(ctx, errorProto);
        return false;
    }
    JSValue ctor = JS_UNDEFINED;
    bool ok = registerClass(env, &env->clsException, "DOMException", finalizeException)
        && makeClass(env, env->clsException, "DOMException", errorProto, exceptionConstructor, 0, &ctor);
    JS_FreeValue(ctx, errorProto);
    if (!ok)
        return false;
    const JSValue proto = env->protos.value(env->clsException, JS_UNDEFINED);
    JSValue nameGet = JS_NewCFunctionData(ctx, exceptionGetter, 0, 0, 0, nullptr);
    JSValue messageGet = JS_NewCFunctionData(ctx, exceptionGetter, 0, 1, 0, nullptr);
    ok = defineAccessor(ctx, proto, "name", nameGet, JS_UNDEFINED,
             JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE)
        && defineAccessor(ctx, proto, "message", messageGet, JS_UNDEFINED,
               JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
    // code reads the name's legacy code, 0 for the names without one.
    if (ok) {
        JSValue codeGet = JS_NewCFunction(ctx, [](JSContext *c, JSValueConst thisVal, int, JSValueConst *) -> JSValue {
            const auto *state = static_cast<const ExceptionState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
            int code = 0;
            if (state) {
                for (const auto &legacy : legacyCodes)
                    if (state->name == QLatin1String(legacy.name))
                        code = legacy.code;
            }
            return JS_NewInt32(c, code);
        }, "get code", 0);
        ok = defineAccessor(ctx, proto, "code", codeGet, JS_UNDEFINED,
                 JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
    }
    // The constants, on the prototype and the class as Web IDL puts them.
    for (const auto &constant : exceptionConstants) {
        ok = ok && JS_DefinePropertyValueStr(ctx, proto, constant.name, JS_NewInt32(ctx, constant.code), JS_PROP_ENUMERABLE) >= 0;
        ok = ok && JS_DefinePropertyValueStr(ctx, ctor, constant.name, JS_NewInt32(ctx, constant.code), JS_PROP_ENUMERABLE) >= 0;
    }
    return ok && defineGlobal(env, "DOMException", ctor, false);
}

// --- property helpers ------------------------------------------------------------

bool defineMethod(JSContext *ctx, JSValueConst proto, const char *name, JSCFunction *fn, int length)
{
    JSValue f = JS_NewCFunction(ctx, fn, name, length);
    if (JS_IsException(f))
        return false;
    return JS_DefinePropertyValueStr(ctx, proto, name, f, JS_PROP_C_W_E) >= 0;
}

bool defineMethodData(JSContext *ctx, JSValueConst proto, const char *name, JSCFunctionData *fn, int magic)
{
    JSValue f = JS_NewCFunctionData(ctx, fn, 0, magic, 0, nullptr);
    if (JS_IsException(f))
        return false;
    return JS_DefinePropertyValueStr(ctx, proto, name, f, JS_PROP_C_W_E) >= 0;
}

bool defineConstant(JSContext *ctx, JSValueConst o, const char *name, int value)
{
    return JS_DefinePropertyValueStr(ctx, o, name, JS_NewInt32(ctx, value), JS_PROP_ENUMERABLE) >= 0;
}

// --- promises --------------------------------------------------------------------

JSValue newPromise(JSContext *ctx, JSValue funcs[2])
{
    return JS_NewPromiseCapability(ctx, funcs);
}

void settlePromise(JSContext *ctx, JSValue funcs[2], JSValue arg, bool rejected)
{
    Env *env = envOf(ctx);
    const JSValue ret = JS_Call(ctx, rejected ? funcs[1] : funcs[0], JS_UNDEFINED, 1, &arg);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, arg);
    JS_FreeValue(ctx, funcs[0]);
    JS_FreeValue(ctx, funcs[1]);
    funcs[0] = funcs[1] = JS_UNDEFINED;
    if (env)
        env->wakeNow();
}

JSValue rejectTypeError(JSContext *ctx, JSValue funcs[2], const QString &m)
{
    // A real TypeError, not a DOMException that is merely named TypeError: a
    // plugin's `e instanceof TypeError` has to hold.
    throwTypeError(ctx, m);
    const JSValue reason = JS_GetException(ctx);
    settlePromise(ctx, funcs, reason, true);
    return JS_UNDEFINED;
}

JSValue rejectAbort(JSContext *ctx, JSValue funcs[2], JSValueConst reason)
{
    JSValue reasonValue = JS_IsUndefined(reason)
        ? newDomException(ctx, QStringLiteral("AbortError"), QStringLiteral("This operation was aborted"))
        : JS_DupValue(ctx, reason);
    settlePromise(ctx, funcs, reasonValue, true);
    return JS_UNDEFINED;
}

// --- classes and install ---------------------------------------------------------

bool setupClasses(Env *env)
{
    // %IteratorPrototype%, through an array iterator's prototype's prototype.
    JSValue array = JS_Eval(env->ctx, "[].values()", 11, "<webapi>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(array))
        return false;
    JSValue arrayIterProto = JS_GetPrototype(env->ctx, array);
    JS_FreeValue(env->ctx, array);
    if (JS_IsException(arrayIterProto))
        return false;
    env->iteratorProto = JS_GetPrototype(env->ctx, arrayIterProto);
    JS_FreeValue(env->ctx, arrayIterProto);
    if (JS_IsException(env->iteratorProto))
        return false;
    // Symbol.iterator and Symbol.toPrimitive, for reading iterables and for
    // the timeout handle's number conversion.
    JSValue global = JS_GetGlobalObject(env->ctx);
    JSValue symbol = JS_GetPropertyStr(env->ctx, global, "Symbol");
    if (JS_IsException(symbol)) {
        JS_FreeValue(env->ctx, global);
        return false;
    }
    env->symbolIterator = JS_GetPropertyStr(env->ctx, symbol, "iterator");
    env->symbolToPrimitive = JS_GetPropertyStr(env->ctx, symbol, "toPrimitive");
    JS_FreeValue(env->ctx, symbol);
    JSValue uint8 = JS_GetPropertyStr(env->ctx, global, "Uint8Array");
    JS_FreeValue(env->ctx, global);
    if (JS_IsException(uint8))
        return false;
    env->uint8Proto = JS_GetPropertyStr(env->ctx, uint8, "prototype");
    JS_FreeValue(env->ctx, uint8);
    return !JS_IsException(env->uint8Proto) && !JS_IsException(env->symbolIterator)
        && !JS_IsException(env->symbolToPrimitive);
}

// Defines a global as Web IDL defines an interface object: writable and
// configurable, not enumerable. A global the engine already provides stays.
bool defineGlobal(Env *env, const char *name, JSValue value, bool onlyIfMissing)
{
    JSContext *ctx = env->ctx;
    JSValue global = JS_GetGlobalObject(ctx);
    bool ok = true;
    if (onlyIfMissing) {
        JSAtom atom = JS_NewAtom(ctx, name);
        const bool has = JS_HasProperty(ctx, global, atom);
        JS_FreeAtom(ctx, atom);
        if (has) {
            JS_FreeValue(ctx, value);
            JS_FreeValue(ctx, global);
            return true;
        }
    }
    ok = JS_SetPropertyStr(ctx, global, name, value) >= 0;
    if (!ok)
        JS_FreeValue(ctx, value);
    JS_FreeValue(ctx, global);
    return ok;
}

bool install(JSContext *ctx, const Options &options)
{
    if (registry().contains(ctx))
        return true;
    auto *env = new Env(ctx);
    env->options = options;
    env->clock.start();
    env->pump = new QTimer(&env->owner);
    env->pump->setSingleShot(true);
    registry().insert(ctx, env);
    if (!setupClasses(env) || !installExceptionClass(env) || !installEventGlobals(env)
        || !installUrlGlobals(env) || !installFetchGlobals(env) || !installCodecGlobals(env)
        || !installCloneGlobal(env) || !installTimerGlobals(env))
        return false;
    // QuickJS-NG already provides atob, btoa, performance and queueMicrotask.
    return true;
}

void setWake(JSContext *ctx, Wake wake)
{
    if (Env *env = envOf(ctx))
        env->wake = std::move(wake);
}

// --- timers ----------------------------------------------------------------------

void Env::schedulePump()
{
    qint64 earliest = std::numeric_limits<qint64>::max();
    for (Timer *timer : timers)
        if (!timer->cleared && timer->when < earliest)
            earliest = timer->when;
    if (earliest == std::numeric_limits<qint64>::max()) {
        pump->stop();
        return;
    }
    pump->start(int(qBound<qint64>(qint64(0), earliest - clock.elapsed(), qint64(60'000))));
}

void freeTimer(Env *env, Env::Timer *timer)
{
    env->timers.remove(timer->id);
    for (JSValue arg : timer->args)
        JS_FreeValue(env->ctx, arg);
    JS_FreeValue(env->ctx, timer->fn);
    JS_FreeValue(env->ctx, timer->keep);
    delete timer;
}

// clearTimeout and clearInterval are the same, as Node's are.
JSValue clearTimerFn(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_UNDEFINED;
    Env::Timer *timer = nullptr;
    const JSValue handle = argAt(argc, argv, 0);
    if (!JS_IsUndefined(handle) && !JS_IsNull(handle)) {
        if (JS_GetClassID(handle) == env->clsTimeout) {
            if (auto *th = static_cast<TimeoutHandle *>(opaqueOf(handle)))
                timer = env->timers.value(th->id, nullptr);
        } else {
            int32_t id = 0;
            if (JS_ToInt32(ctx, &id, handle) >= 0)
                timer = env->timers.value(id, nullptr);
        }
    }
    if (timer && !timer->cleared) {
        timer->cleared = true;
        freeTimer(env, timer);
        env->schedulePump();
    }
    return JS_UNDEFINED;
}

// Runs every due timer in scheduling order, then re-arms the pump. A callback
// that throws leaves its exception pending: the runtime sees it on the next
// entry into the engine.
void pumpTimers(Env *env)
{
    if (env->shuttingDown)
        return;
    const qint64 now = env->clock.elapsed();
    QList<int> due;
    for (Env::Timer *timer : env->timers)
        if (!timer->cleared && timer->when <= now)
            due.append(timer->id);
    std::sort(due.begin(), due.end(), [env](int a, int b) {
        const Env::Timer *x = env->timers.value(a);
        const Env::Timer *y = env->timers.value(b);
        return x && y && (x->when != y->when ? x->when < y->when : x->seq < y->seq);
    });
    QScopedValueRollback<int> scope(env->requestKey);
    for (const int id : due) {
        Env::Timer *timer = env->timers.value(id);
        if (!timer || timer->cleared || env->shuttingDown)
            continue;
        if (timer->requestKey != env->requestKey) {
            // Drain the preceding owner's await continuations before switching.
            // A continuation can clear any other timer in this batch.
            env->wakeNow();
            timer = env->timers.value(id);
            if (!timer || timer->cleared || env->shuttingDown)
                continue;
            env->requestKey = timer->requestKey;
        }
        if (timer->interval) {
            timer->when += qint64(timer->delay);
            if (timer->when <= now)
                timer->when = now + qint64(timer->delay);
        } else {
            timer->cleared = true;
        }
        if (timer->hook) {
            // A hook timer runs its own step while its keep still owns its
            // reference; the timer, and the keep with it, go afterwards.
            const std::function<void()> hook = timer->hook;
            hook();
            if (!timer->interval)
                freeTimer(env, timer);
            continue;
        }
        const JSValue fn = JS_DupValue(env->ctx, timer->fn);
        QList<JSValue> args;
        args.reserve(timer->args.size());
        for (JSValue arg : timer->args)
            args.append(JS_DupValue(env->ctx, arg));
        if (!timer->interval)
            freeTimer(env, timer);
        const int argc = args.size();
        const JSValue ret = JS_Call(env->ctx, fn, JS_UNDEFINED, argc, argc ? args.data() : nullptr);
        JS_FreeValue(env->ctx, ret);
        for (JSValue arg : args)
            JS_FreeValue(env->ctx, arg);
        JS_FreeValue(env->ctx, fn);
    }
    env->schedulePump();
    env->wakeNow();
}

JSValue setTimerFn(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv, bool interval)
{
    Env *env = envOf(ctx);
    if (!env || env->shuttingDown)
        return JS_UNDEFINED;
    if (argc < 1 || !JS_IsFunction(ctx, argv[0]))
        return throwTypeError(ctx, QStringLiteral("The \"callback\" argument must be of type function"));
    double delay = 0;
    if (argc >= 2 && JS_ToFloat64(ctx, &delay, argv[1]) < 0)
        return JS_EXCEPTION;
    // Node's bounds: below 1 ms and above about 24.8 days are the limits.
    if (!(delay >= 1) || delay > double((qulonglong(1) << 31) - 1))
        delay = 1;
    auto *timer = new Env::Timer;
    timer->requestKey = env->requestKey;
    timer->id = env->nextTimerId++;
    timer->interval = interval;
    timer->delay = delay;
    timer->when = env->clock.elapsed() + qint64(delay);
    timer->seq = env->timerSeq++;
    timer->fn = JS_DupValue(ctx, argv[0]);
    for (int i = 2; i < argc; ++i)
        timer->args.append(JS_DupValue(ctx, argv[i]));
    env->timers.insert(timer->id, timer);
    const JSValue handle = newInstanceOf(ctx, env->clsTimeout, new TimeoutHandle { timer->id });
    if (JS_IsException(handle)) {
        freeTimer(env, timer);
        return handle;
    }
    env->schedulePump();
    env->wakeNow();
    return handle;
}

JSValue setTimeoutFn(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv)
{
    return setTimerFn(ctx, t, argc, argv, false);
}

JSValue setIntervalFn(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv)
{
    return setTimerFn(ctx, t, argc, argv, true);
}

void finalizeTimeout(JSRuntime *, JSValue v)
{
    delete static_cast<TimeoutHandle *>(opaqueOf(v));
}

JSValue timeoutToPrimitive(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    Env *env = envOf(ctx);
    const auto *handle = static_cast<const TimeoutHandle *>(opaqueOf(thisVal));
    return JS_NewInt32(ctx, handle ? handle->id : 0);
}

bool installTimerGlobals(Env *env)
{
    JSContext *ctx = env->ctx;
    QObject::connect(env->pump, &QTimer::timeout, env->pump, [env] { pumpTimers(env); });
    if (!registerClass(env, &env->clsTimeout, "Timeout", finalizeTimeout))
        return false;
    // The prototype carries Symbol.toPrimitive, which reads as the id, so
    // clearTimeout takes the handle or the number it reads as.
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue object = JS_GetPropertyStr(ctx, global, "Object");
    JS_FreeValue(ctx, global);
    JSValue objectProto = JS_IsException(object) ? object : JS_GetPropertyStr(ctx, object, "prototype");
    JS_FreeValue(ctx, object);
    if (JS_IsException(objectProto))
        return false;
    JSValue proto = JS_NewObjectProto(ctx, objectProto);
    JS_FreeValue(ctx, objectProto);
    if (JS_IsException(proto))
        return false;
    const JSValue primitive = JS_NewCFunction(ctx, timeoutToPrimitive, "[Symbol.toPrimitive]", 0);
    if (JS_IsException(primitive))
        return false;
    const JSAtom toPrimitiveAtom = JS_ValueToAtom(ctx, env->symbolToPrimitive);
    const bool okSet = JS_SetProperty(ctx, proto, toPrimitiveAtom, primitive) >= 0;
    JS_FreeAtom(ctx, toPrimitiveAtom);
    if (!okSet)
        return false;
    env->protos.insert(env->clsTimeout, proto);
    const struct {
        const char *name;
        JSValue (*fn)(JSContext *, JSValueConst, int, JSValueConst *);
    } functions[] = {
        { "setTimeout", setTimeoutFn }, { "clearTimeout", clearTimerFn },
        { "setInterval", setIntervalFn }, { "clearInterval", clearTimerFn },
    };
    for (const auto &f : functions) {
        const JSValue fn = JS_NewCFunction(ctx, f.fn, f.name, 1);
        if (JS_IsException(fn) || !defineGlobal(env, f.name, fn, false))
            return false;
    }
    return true;
}

int &requestKey(JSContext *ctx)
{
    return envOf(ctx)->requestKey;
}

// Disconnect before aborting. Rejecting a promise here would let a plugin's
// retry loop re-enter JS and schedule another poll during cancellation.
static void discardFetch(Env *env, FetchJob *job)
{
    env->fetches.remove(job);
    if (!JS_IsUndefined(job->signal)) {
        if (auto *signal = signalOf(env->ctx, job->signal))
            signal->removeAlgorithm(job->abortId);
    }
    job->stop();
    for (JSValue f : job->funcs)
        JS_FreeValue(env->ctx, f);
    JS_FreeValue(env->ctx, job->signal);
    delete job;
}

void cancelRequest(JSContext *ctx, int key)
{
    Env *env = envOf(ctx);
    if (!env || !key)
        return;
    const auto timers = env->timers.values();
    for (auto *timer : timers)
        if (timer->requestKey == key && !timer->cleared)
            freeTimer(env, timer);
    env->schedulePump();
    const auto jobs = env->fetches.values();
    for (auto *job : jobs)
        if (job->requestKey == key)
            discardFetch(env, job);
}

void shutdown(JSContext *ctx)
{
    Env *env = registry().take(ctx);
    if (!env)
        return;
    env->shuttingDown = true;
    if (env->pump) {
        env->pump->disconnect();
        env->pump->stop();
    }
    // Timers: nothing of them may call into the context again.
    const auto timerList = env->timers.values();
    for (Env::Timer *timer : timerList) {
        for (JSValue arg : timer->args)
            JS_FreeValue(ctx, arg);
        JS_FreeValue(ctx, timer->fn);
        JS_FreeValue(ctx, timer->keep);
        delete timer;
    }
    env->timers.clear();
    // Fetches: the replies go, their handlers disconnected first, and the
    // values the jobs hold go back while the context still lives.
    const auto jobs = env->fetches.values();
    for (FetchJob *job : jobs)
        discardFetch(env, job);
    // The classes' constructor and prototype reference each other; the
    // cycle would outlive the context, so it goes first.
    for (const JSValue proto : env->protos) {
        JSAtom atom = JS_NewAtom(ctx, "constructor");
        JS_DeleteProperty(ctx, proto, atom, JS_PROP_THROW);
        JS_FreeAtom(ctx, atom);
    }
    for (const JSValue ctor : env->ctors) {
        JSAtom atom = JS_NewAtom(ctx, "prototype");
        JS_DeleteProperty(ctx, ctor, atom, JS_PROP_THROW);
        JS_FreeAtom(ctx, atom);
    }
    // The values the API holds, while the context still lives.
    JS_FreeValue(ctx, env->iteratorProto);
    JS_FreeValue(ctx, env->symbolIterator);
    JS_FreeValue(ctx, env->symbolToPrimitive);
    JS_FreeValue(ctx, env->uint8Proto);
    for (const JSValue proto : env->protos)
        JS_FreeValue(ctx, proto);
    env->protos.clear();
    for (const JSValue ctor : env->ctors)
        JS_FreeValue(ctx, ctor);
    env->ctors.clear();
    // Collect what is left unreachable now that the API dropped everything
    // it held, so the host can free the context and runtime safely.
    JS_RunGC(JS_GetRuntime(ctx));
    // The manager and the pump are children of owner and go with it.
    delete env;
}

} // namespace WebApi
