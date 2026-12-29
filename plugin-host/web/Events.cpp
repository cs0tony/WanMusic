// SPDX-License-Identifier: Apache-2.0
#include "WebApiInternal.h"

#include <algorithm>

namespace WebApi {

// --- state -----------------------------------------------------------------------

TargetState::~TargetState()
{
    for (Listener *listener : listeners)
        delete listener;
    listeners.clear();
}

quint64 SignalState::addAlgorithm(std::function<bool(JSContext *ctx, JSValueConst self, JSValue reason)> run,
    JSValue self)
{
    static quint64 nextId = 1;
    algorithms.append({ nextId, self, std::move(run) });
    return nextId++;
}

void SignalState::removeAlgorithm(quint64 id)
{
    algorithms.removeIf([id](const AbortAlgorithm &a) { return a.id == id; });
}

namespace {

void freeTargetState(JSRuntime *rt, TargetState *state)
{
    for (Listener *listener : state->listeners) {
        JS_FreeValueRT(rt, listener->callback);
        delete listener;
    }
    state->listeners.clear();
}

void finalizeTarget(JSRuntime *rt, JSValue v)
{
    if (auto *state = static_cast<TargetState *>(opaqueOf(v))) {
        freeTargetState(rt, state);
        delete state;
    }
}

void finalizeSignal(JSRuntime *rt, JSValue v)
{
    auto *state = static_cast<SignalState *>(opaqueOf(v));
    if (!state)
        return;
    // The captures the abort never ran with go back here. One that holds the
    // signal itself is the ref the collector has already counted on the way
    // here; freeing it would re-enter this finalizer.
    for (const AbortAlgorithm &algorithm : state->algorithms) {
        if (!JS_IsUndefined(algorithm.self)
            && !(JS_IsObject(algorithm.self) && JS_IsObject(v) && JS_VALUE_GET_PTR(algorithm.self) == JS_VALUE_GET_PTR(v)))
            JS_FreeValueRT(rt, algorithm.self);
    }
    state->algorithms.clear();
    freeTargetState(rt, &state->target);
    JS_FreeValueRT(rt, state->reason);
    JS_FreeValueRT(rt, state->onabort);
    state->reason = state->onabort = JS_UNDEFINED;
    delete state;
}

void finalizeController(JSRuntime *rt, JSValue v)
{
    auto *signal = static_cast<JSValue *>(opaqueOf(v));
    if (!signal)
        return;
    JS_FreeValueRT(rt, *signal);
    delete signal;
}

void markListeners(JSRuntime *rt, const TargetState &state, JS_MarkFunc *mark)
{
    for (const Listener *listener : state.listeners)
        JS_MarkValue(rt, listener->callback, mark);
}

void markTarget(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    if (auto *state = static_cast<TargetState *>(opaqueOf(v)))
        markListeners(rt, *state, mark);
}

void markEvent(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    if (auto *state = static_cast<EventState *>(opaqueOf(v))) {
        JS_MarkValue(rt, state->target, mark);
        JS_MarkValue(rt, state->currentTarget, mark);
    }
}

void markSignal(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    if (auto *state = static_cast<SignalState *>(opaqueOf(v))) {
        markListeners(rt, state->target, mark);
        JS_MarkValue(rt, state->reason, mark);
        JS_MarkValue(rt, state->onabort, mark);
        for (const AbortAlgorithm &algorithm : state->algorithms)
            JS_MarkValue(rt, algorithm.self, mark);
    }
}

void markController(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    if (auto *signal = static_cast<JSValue *>(opaqueOf(v)); signal && !JS_IsUndefined(*signal))
        JS_MarkValue(rt, *signal, mark);
}

TargetState *targetStateOf(JSContext *ctx, JSValueConst thisVal, const char *method)
{
    Env *env = envOf(ctx);
    if (!env)
        return nullptr;
    if (JS_GetClassID(thisVal) == env->clsTarget)
        return static_cast<TargetState *>(JS_GetOpaque(thisVal, env->clsTarget));
    if (JS_GetClassID(thisVal) == env->clsSignal) {
        auto *signal = static_cast<SignalState *>(JS_GetOpaque(thisVal, env->clsSignal));
        if (signal)
            return &signal->target;
    }
    throwTypeError(ctx, QStringLiteral("Method %1 called on incompatible receiver").arg(QString::fromLatin1(method)));
    return nullptr;
}

// The state the getter at hand reads, with the phase constants by magic.
enum { GetterType = 0, GetterTarget, GetterCurrentTarget, GetterPhase, GetterBubbles,
    GetterCancelable, GetterComposed, GetterReturnValue, GetterDefaultPrevented,
    GetterTrusted, GetterTimeStamp };

// --- dispatch --------------------------------------------------------------------

bool newEventObject(Env *env, const QString &type, bool trusted, JSValue *out)
{
    auto *x = new EventState;
    x->type = type;
    x->trusted = trusted;
    x->timeStamp = env->clock.elapsed();
    *out = newInstanceOf(env->ctx, env->clsEvent, x);
    if (JS_IsException(*out)) {
        delete x;
        return false;
    }
    return true;
}

} // namespace

TargetState *targetOf(JSContext *ctx, JSValueConst thisVal, const char *method)
{
    return targetStateOf(ctx, thisVal, method);
}

SignalState *signalOf(JSContext *ctx, JSValueConst thisVal)
{
    Env *env = envOf(ctx);
    if (!env || JS_GetClassID(thisVal) != env->clsSignal)
        return nullptr;
    return static_cast<SignalState *>(JS_GetOpaque(thisVal, env->clsSignal));
}

bool dispatchEvent(Env *env, TargetState *listeners, JSValueConst targetObj, EventState *x,
    JSValueConst eventObj, const QString &type)
{
    JSContext *ctx = env->ctx;
    x->dispatching = true;
    JS_FreeValue(ctx, x->target);
    JS_FreeValue(ctx, x->currentTarget);
    x->target = JS_DupValue(ctx, targetObj);
    x->currentTarget = JS_DupValue(ctx, targetObj);
    x->phase = 2; // at target: there is no tree to capture or bubble through
    JSValue thrown = JS_UNDEFINED;
    // A snapshot: a listener may add or remove others while it runs.
    const QList<Listener *> snapshot = listeners->listeners;
    for (Listener *listener : snapshot) {
        if (listener->removed || listener->type != type || x->stopNow)
            continue;
        if (listener->once)
            listener->removed = true;
        JSValue callable = JS_UNDEFINED;
        if (JS_IsFunction(ctx, listener->callback)) {
            callable = JS_DupValue(ctx, listener->callback);
        } else if (JS_IsObject(listener->callback)) {
            callable = JS_GetPropertyStr(ctx, listener->callback, "handleEvent");
            if (!JS_IsFunction(ctx, callable))
                JS_FreeValue(ctx, callable), callable = JS_UNDEFINED;
        }
        x->inPassive = listener->passive;
        if (!JS_IsUndefined(callable)) {
            const JSValue ret = JS_Call(ctx, callable, targetObj, 1, &eventObj);
            JS_FreeValue(ctx, ret);
        }
        JS_FreeValue(ctx, callable);
        x->inPassive = false;
        if (JS_HasException(ctx)) {
            const JSValue pending = JS_GetException(ctx);
            if (JS_IsUndefined(thrown))
                thrown = pending;
            else
                JS_FreeValue(ctx, pending);
        }
    }
    // What a dispatch removed goes when it is over.
    listeners->listeners.removeIf([ctx](Listener *l) {
        if (!l->removed)
            return false;
        JS_FreeValue(ctx, l->callback);
        delete l;
        return true;
    });
    // The dispatch's answer is whether propagation ran to the end, read
    // before the flags are cleared for the event's next life.
    const bool completed = !x->stop;
    x->dispatching = false;
    JS_FreeValue(ctx, x->currentTarget);
    x->currentTarget = JS_NULL;
    x->phase = 0;
    x->stop = false;
    x->stopNow = false;
    if (!JS_IsUndefined(thrown)) {
        // What a listener threw reaches the caller, as nothing else would.
        JS_Throw(ctx, thrown);
        return false;
    }
    return completed;
}

bool fireEvent(Env *env, TargetState *listeners, JSValueConst targetObj, const QString &type)
{
    bool has = false;
    for (const Listener *l : listeners->listeners)
        if (!l->removed && l->type == type)
            has = true;
    if (!has)
        return true;
    JSValue obj = JS_UNDEFINED;
    if (!newEventObject(env, type, true, &obj))
        return false;
    auto *x = static_cast<EventState *>(JS_GetOpaque(obj, env->clsEvent));
    const bool ok = dispatchEvent(env, listeners, targetObj, x, obj, type);
    JS_FreeValue(env->ctx, obj);
    return ok;
}

bool abortSignal(JSContext *ctx, SignalState *signal, JSValueConst targetObj, JSValue reason)
{
    Env *env = envOf(ctx);
    if (!env || signal->aborted)
        return true;
    signal->aborted = true;
    signal->reason = JS_IsUndefined(reason)
        ? newDomException(ctx, QStringLiteral("AbortError"), QStringLiteral("This operation was aborted"))
        : JS_DupValue(ctx, reason);
    // The algorithms leave the list before they run, so a settle during the
    // run cannot remove twice; each capture goes back once it has run.
    const QList<AbortAlgorithm> algorithms = std::move(signal->algorithms);
    signal->algorithms.clear();
    bool ran = true;
    for (const AbortAlgorithm &algorithm : algorithms) {
        ran = algorithm.run(ctx, algorithm.self, signal->reason) && ran;
        if (!JS_IsUndefined(algorithm.self))
            JS_FreeValue(ctx, algorithm.self);
    }
    if (!ran)
        return false;
    // The abort listeners run after the algorithms, as the event does.
    if (!JS_IsUndefined(signal->onabort) && !JS_IsNull(signal->onabort) && JS_IsFunction(ctx, signal->onabort)) {
        JSValue eventObj = JS_UNDEFINED;
        if (!newEventObject(env, QStringLiteral("abort"), true, &eventObj))
            return false;
        if (auto *x = static_cast<EventState *>(opaqueOf(eventObj))) {
            // The abort event's target is the signal, as dispatch would set it.
            x->target = JS_DupValue(ctx, targetObj);
            x->currentTarget = JS_DupValue(ctx, targetObj);
        }
        const JSValue ret = JS_Call(ctx, signal->onabort, JS_UNDEFINED, 1, &eventObj);
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, eventObj);
    }
    return fireEvent(env, &signal->target, targetObj, QStringLiteral("abort"));
}

// --- Event -----------------------------------------------------------------------

namespace {

void finalizeEvent(JSRuntime *rt, JSValue v)
{
    auto *state = static_cast<EventState *>(opaqueOf(v));
    if (!state)
        return;
    JS_FreeValueRT(rt, state->target);
    JS_FreeValueRT(rt, state->currentTarget);
    state->target = state->currentTarget = JS_UNDEFINED;
    delete state;
}

JSValue eventConstructor(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    if (argc < 1)
        return throwTypeError(ctx, QStringLiteral("Failed to construct 'Event': 1 argument required, but only 0 present."));
    bool ok = true;
    const QString type = strFromJS(ctx, argAt(argc, argv, 0), &ok);
    if (!ok)
        return JS_EXCEPTION;
    auto *x = new EventState;
    x->type = type;
    x->timeStamp = env->clock.elapsed();
    if (argc >= 2 && !JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1])) {
        if (!JS_IsObject(argv[1])) {
            delete x;
            return throwTypeError(ctx, QStringLiteral("Failed to construct 'Event': The provided value is not of type 'EventInit'."));
        }
        for (const char *name : { "bubbles", "cancelable", "composed" }) {
            JSValue v = JS_GetPropertyStr(ctx, argv[1], name);
            const bool truthy = JS_ToBool(ctx, v) > 0;
            JS_FreeValue(ctx, v);
            if (name[0] == 'b')
                x->bubbles = truthy;
            else if (name[1] == 'a')
                x->cancelable = truthy;
            else
                x->composed = truthy;
        }
    }
    return newInstanceOf(ctx, env->clsEvent, x);
}

JSValue eventGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int magic, JSValueConst *)
{
    const auto *x = static_cast<const EventState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!x)
        return JS_EXCEPTION;
    switch (magic) {
    case GetterType: return strToJS(ctx, x->type);
    case GetterTarget: return JS_DupValue(ctx, x->target);
    case GetterCurrentTarget: return JS_DupValue(ctx, x->currentTarget);
    case GetterPhase: return JS_NewInt32(ctx, x->phase);
    case GetterBubbles: return JS_NewBool(ctx, x->bubbles);
    case GetterCancelable: return JS_NewBool(ctx, x->cancelable);
    case GetterComposed: return JS_NewBool(ctx, x->composed);
    case GetterReturnValue: return JS_NewBool(ctx, !x->canceled);
    case GetterDefaultPrevented: return JS_NewBool(ctx, x->canceled);
    case GetterTrusted: return JS_NewBool(ctx, x->trusted);
    default: return JS_NewFloat64(ctx, x->timeStamp);
    }
}

// stopPropagation (0), stopImmediatePropagation (1) and preventDefault (2).
JSValue eventAction(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int magic, JSValueConst *)
{
    auto *x = static_cast<EventState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!x)
        return JS_EXCEPTION;
    if (magic == 2) {
        // Only a cancelable event cancels, and not from a passive listener.
        if (x->cancelable && !x->inPassive)
            x->canceled = true;
    } else if (magic == 1) {
        x->stop = true;
        x->stopNow = true;
    } else {
        x->stop = true;
    }
    return JS_UNDEFINED;
}

JSValue cancelBubbleGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    const auto *x = static_cast<const EventState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!x)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, x->stop);
}

JSValue cancelBubbleSetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *argv)
{
    auto *x = static_cast<EventState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!x)
        return JS_EXCEPTION;
    if (JS_ToBool(ctx, argv[0]) > 0)
        x->stop = true;
    return JS_UNDEFINED;
}

JSValue composedPathFn(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    const auto *x = static_cast<const EventState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!x)
        return JS_EXCEPTION;
    const JSValue array = JS_NewArray(ctx);
    if (JS_IsNull(x->target) || JS_IsUndefined(x->target))
        return array;
    JS_SetPropertyUint32(ctx, array, 0, JS_DupValue(ctx, x->target));
    return array;
}

// The capture of an options argument: a boolean or a dictionary's capture.
bool captureOption(JSContext *ctx, JSValueConst v, bool *out)
{
    if (!JS_IsObject(v)) {
        *out = JS_ToBool(ctx, v) > 0;
        return true;
    }
    JSValue capture = JS_GetPropertyStr(ctx, v, "capture");
    *out = JS_ToBool(ctx, capture) > 0;
    JS_FreeValue(ctx, capture);
    return true;
}

JSValue addEventListenerFn(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    TargetState *t = env ? targetStateOf(ctx, thisVal, "addEventListener") : nullptr;
    if (!t)
        return JS_EXCEPTION;
    bool ok = true;
    const QString type = strFromJS(ctx, argAt(argc, argv, 0), &ok);
    if (!ok)
        return JS_EXCEPTION;
    SignalState *abortSource = nullptr;
    if (!JS_IsUndefined(argAt(argc, argv, 2))) {
        if (JS_IsObject(argAt(argc, argv, 2))) {
            JSValue signalValue = JS_GetPropertyStr(ctx, argAt(argc, argv, 2), "signal");
            if (!JS_IsUndefined(signalValue)) {
                abortSource = signalOf(ctx, signalValue);
                if (!abortSource) {
                    JS_FreeValue(ctx, signalValue);
                    return throwTypeError(ctx, QStringLiteral("Failed to execute 'addEventListener' on 'EventTarget': member signal is not of type 'AbortSignal'."));
                }
            }
            JS_FreeValue(ctx, signalValue);
        }
    }
    if (abortSource && abortSource->aborted)
        return JS_UNDEFINED;
    if (JS_IsNull(argAt(argc, argv, 1)) || JS_IsUndefined(argAt(argc, argv, 1)))
        return JS_UNDEFINED;
    if (!JS_IsObject(argAt(argc, argv, 1)))
        return throwTypeError(ctx, QStringLiteral("Failed to execute 'addEventListener' on 'EventTarget': parameter 2 is not of type 'Object'."));
    auto *listener = new Listener;
    listener->type = type;
    if (!JS_IsUndefined(argAt(argc, argv, 2))) {
        if (JS_IsObject(argAt(argc, argv, 2))) {
            for (const char *name : { "capture", "once", "passive" }) {
                JSValue v = JS_GetPropertyStr(ctx, argAt(argc, argv, 2), name);
                const bool truthy = JS_ToBool(ctx, v) > 0;
                JS_FreeValue(ctx, v);
                if (name[0] == 'c')
                    listener->capture = truthy;
                else if (name[0] == 'o')
                    listener->once = truthy;
                else
                    listener->passive = truthy;
            }
        } else {
            captureOption(ctx, argAt(argc, argv, 2), &listener->capture);
        }
    }
    listener->callback = JS_DupValue(ctx, argAt(argc, argv, 1));
    for (const Listener *l : t->listeners) {
        if (!l->removed && l->type == type && l->capture == listener->capture
            && JS_IsSameValue(ctx, l->callback, listener->callback)) {
            JS_FreeValue(ctx, listener->callback);
            delete listener;
            return JS_UNDEFINED;
        }
    }
    t->listeners.append(listener);
    if (abortSource) {
        // The abort marks the listener removed; the sweep of the dispatch in
        // flight, or the finalizer, frees it. The receiver rides as the
        // algorithm's self, so the collector sees the hold.
        abortSource->addAlgorithm([listener](JSContext *abortCtx, JSValueConst self, JSValue) {
            if (TargetState *held = targetOf(abortCtx, self, "addEventListener"))
                listener->removed = true;
            return true;
        }, JS_DupValue(ctx, thisVal));
    }
    return JS_UNDEFINED;
}

JSValue removeEventListenerFn(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    TargetState *t = env ? targetStateOf(ctx, thisVal, "removeEventListener") : nullptr;
    if (!t)
        return JS_EXCEPTION;
    bool ok = true;
    const QString type = strFromJS(ctx, argAt(argc, argv, 0), &ok);
    if (!ok)
        return JS_EXCEPTION;
    bool capture = false;
    captureOption(ctx, argAt(argc, argv, 2), &capture);
    for (Listener *l : t->listeners) {
        if (!l->removed && l->type == type && l->capture == capture && JS_IsSameValue(ctx, l->callback, argAt(argc, argv, 1))) {
            // Marked only: a dispatch running now holds the object in its
            // snapshot, and the sweep after it frees the listener.
            l->removed = true;
            break;
        }
    }
    return JS_UNDEFINED;
}

JSValue dispatchEventFn(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    TargetState *t = env ? targetStateOf(ctx, thisVal, "dispatchEvent") : nullptr;
    if (!t || !env)
        return JS_EXCEPTION;
    if (JS_GetClassID(argAt(argc, argv, 0)) != env->clsEvent)
        return throwTypeError(ctx, QStringLiteral("Failed to execute 'dispatchEvent' on 'EventTarget': parameter 1 is not of type 'Event'."));
    auto *x = static_cast<EventState *>(JS_GetOpaque(argAt(argc, argv, 0), env->clsEvent));
    if (!x)
        return JS_EXCEPTION;
    if (x->dispatching)
        return JS_Throw(ctx, newDomException(ctx, QStringLiteral("InvalidStateError"), QStringLiteral("The event is already being dispatched.")));
    x->trusted = false;
    const bool ok = dispatchEvent(env, t, thisVal, x, argAt(argc, argv, 0), x->type);
    // False means canceled, a fine answer; an exception is only pending when
    // a listener threw, and dispatchEvent already re-threw it.
    if (JS_HasException(ctx))
        return JS_EXCEPTION;
    return JS_NewBool(ctx, ok);
}

// --- AbortSignal and AbortController ---------------------------------------------

void newSignal(Env *env, SignalState **stateOut, JSValue *objOut)
{
    auto *state = new SignalState;
    state->onabort = JS_NULL;
    *objOut = newInstanceOf(env->ctx, env->clsSignal, state);
    if (JS_IsException(*objOut)) {
        delete state;
        stateOut = nullptr;
        return;
    }
    *stateOut = state;
}

JSValue signalGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int magic, JSValueConst *)
{
    const auto *s = static_cast<const SignalState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!s)
        return JS_EXCEPTION;
    if (magic == 0)
        return JS_NewBool(ctx, s->aborted);
    return JS_DupValue(ctx, s->reason);
}

JSValue throwIfAbortedFn(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    const auto *s = static_cast<const SignalState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!s)
        return JS_EXCEPTION;
    if (s->aborted)
        return JS_Throw(ctx, JS_DupValue(ctx, s->reason));
    return JS_UNDEFINED;
}

JSValue onabortGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int, JSValueConst *)
{
    const auto *s = static_cast<const SignalState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!s)
        return JS_EXCEPTION;
    return JS_DupValue(ctx, s->onabort);
}

JSValue onabortSetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *argv)
{
    auto *s = static_cast<SignalState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!s)
        return JS_EXCEPTION;
    JS_FreeValue(ctx, s->onabort);
    s->onabort = JS_IsObject(argv[0]) ? JS_DupValue(ctx, argv[0]) : JS_DupValue(ctx, JS_NULL);
    return JS_UNDEFINED;
}

// Aborts a signal from AbortController.abort, AbortSignal.timeout or
// AbortSignal.any's sources. A listener's exception propagates to the caller.
JSValue signalAbortFn(Env *env, SignalState *signal, JSValueConst targetObj, JSValueConst reason)
{
    if (!abortSignal(env->ctx, signal, targetObj, JS_IsUndefined(reason) ? JS_UNDEFINED : reason))
        return JS_EXCEPTION;
    return JS_UNDEFINED;
}

// The hook timer of AbortSignal.timeout: aborts its signal when it fires.
// The timer's keep holds the signal object, so the state stays alive.
void timeoutHook(JSContext *ctx, SignalState *signal, JSValueConst keep)
{
    if (Env *env = envOf(ctx)) {
        // A timeout's abort reason is its own TimeoutError, not the default.
        // abortSignal borrows the reason, so the fresh exception goes back
        // after it.
        JSValue reason = newDomException(ctx, QStringLiteral("TimeoutError"),
            QStringLiteral("The operation timed out."));
        abortSignal(ctx, signal, keep, reason); // a listener's throw stays pending
        JS_FreeValue(ctx, reason);
        env->schedulePump();
        env->wakeNow();
    }
}

JSValue abortSignalStatic(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    SignalState *state = nullptr;
    JSValue obj = JS_UNDEFINED;
    newSignal(env, &state, &obj);
    if (JS_IsException(obj))
        return obj;
    state->aborted = true;
    state->reason = JS_IsUndefined(argAt(argc, argv, 0))
        ? newDomException(ctx, QStringLiteral("AbortError"), QStringLiteral("This operation was aborted"))
        : JS_DupValue(ctx, argAt(argc, argv, 0));
    return obj;
}

JSValue timeoutSignalStatic(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    double ms = 0;
    if (argc < 1 || JS_ToFloat64(ctx, &ms, argv[0]) < 0)
        return JS_EXCEPTION;
    if (!(ms >= 0) || ms > double((qulonglong(1) << 53) - 1))
        return throwTypeError(ctx, QStringLiteral("Failed to execute 'timeout' on 'AbortSignal': Value is outside the 'unsigned long long' value range."));
    SignalState *signal = nullptr;
    JSValue obj = JS_UNDEFINED;
    newSignal(env, &signal, &obj);
    if (JS_IsException(obj))
        return obj;
    auto *timer = new Env::Timer;
    timer->requestKey = env->requestKey;
    timer->id = env->nextTimerId++;
    timer->delay = ms;
    timer->when = env->clock.elapsed() + qint64(ms);
    timer->seq = env->timerSeq++;
    timer->keep = JS_DupValue(ctx, obj); // the signal object lives as long as the timer does
    timer->hook = [ctx, signal, keep = timer->keep] { timeoutHook(ctx, signal, keep); };
    env->timers.insert(timer->id, timer);
    env->schedulePump();
    return obj;
}

JSValue anySignalStatic(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    SignalState *result = nullptr;
    JSValue obj = JS_UNDEFINED;
    newSignal(env, &result, &obj);
    if (JS_IsException(obj))
        return obj;
    bool ok = true;
    const bool done = iterateJS(env, argAt(argc, argv, 0), [&](JSValue item) {
        SignalState *source = signalOf(ctx, item);
        if (!source) {
            throwTypeError(ctx, QStringLiteral("Failed to execute 'any' on 'AbortSignal': Failed to convert value to 'AbortSignal'."));
            return false;
        }
        if (source->aborted) {
            // An aborted source aborts the dependent at once, with its reason.
            result->aborted = true;
            result->reason = JS_DupValue(ctx, source->reason);
            return false;
        }
        // The dependent object rides as the algorithm's self, so the hold is
        // declared to the collector and the abort event's target stays valid.
        source->addAlgorithm([](JSContext *abortCtx, JSValueConst self, JSValue reason) {
            if (SignalState *state = signalOf(abortCtx, self))
                return abortSignal(abortCtx, state, self, reason);
            return true;
        }, JS_DupValue(ctx, obj));
        return true;
    });
    if (!ok) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

JSValue controllerConstructor(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    SignalState *state = nullptr;
    JSValue signal = JS_UNDEFINED;
    newSignal(env, &state, &signal);
    if (JS_IsException(signal))
        return signal;
    auto *held = new JSValue(JS_DupValue(ctx, signal));
    JS_FreeValue(ctx, signal);
    const JSValue obj = newInstanceOf(ctx, env->clsController, held);
    if (JS_IsException(obj)) {
        JS_FreeValue(ctx, *held);
        delete held;
        return obj;
    }
    return obj;
}

JSValue controllerSignalGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int, JSValueConst *)
{
    const auto *signal = static_cast<const JSValue *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!signal)
        return JS_EXCEPTION;
    return JS_DupValue(ctx, *signal);
}

JSValue controllerAbortFn(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    const auto *held = static_cast<const JSValue *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!held)
        return JS_EXCEPTION;
    Env *env = envOf(ctx);
    SignalState *signal = env ? signalOf(ctx, *held) : nullptr;
    if (!signal)
        return JS_EXCEPTION;
    return signalAbortFn(env, signal, *held, argAt(argc, argv, 0));
}

// --- iteration -------------------------------------------------------------------

} // namespace

bool iterateJS(Env *env, JSValueConst v, const std::function<bool(JSValue)> &f)
{
    JSContext *ctx = env->ctx;
    if (!JS_IsObject(v))
        return true;
    const JSAtom iteratorAtom = JS_ValueToAtom(ctx, env->symbolIterator);
    const JSValue method = JS_GetProperty(ctx, v, iteratorAtom);
    JS_FreeAtom(ctx, iteratorAtom);
    if (JS_IsException(method))
        return false;
    if (!JS_IsFunction(ctx, method)) {
        JS_FreeValue(ctx, method);
        return true;
    }
    const JSValue iterator = JS_Call(ctx, method, v, 0, nullptr);
    JS_FreeValue(ctx, method);
    if (JS_IsException(iterator))
        return false;
    bool ok = true;
    for (;;) {
        const JSValue next = JS_GetPropertyStr(ctx, iterator, "next");
        if (!JS_IsFunction(ctx, next)) {
            JS_FreeValue(ctx, next);
            throwTypeError(ctx, QStringLiteral("The iterator has no next method"));
            ok = false;
            break;
        }
        const JSValue result = JS_Call(ctx, next, iterator, 0, nullptr);
        JS_FreeValue(ctx, next);
        if (JS_IsException(result)) {
            ok = false;
            break;
        }
        const JSValue done = JS_GetPropertyStr(ctx, result, "done");
        const bool isDone = JS_ToBool(ctx, done) > 0;
        JS_FreeValue(ctx, done);
        if (isDone) {
            JS_FreeValue(ctx, result);
            break;
        }
        const JSValue value = JS_GetPropertyStr(ctx, result, "value");
        JS_FreeValue(ctx, result);
        if (!f(value)) {
            JS_FreeValue(ctx, value);
            ok = false;
            break;
        }
        JS_FreeValue(ctx, value);
    }
    JS_FreeValue(ctx, iterator);
    return ok;
}

// --- install ---------------------------------------------------------------------

namespace {

// Defines an accessor on proto; the getter is a native with a magic.
bool defineGetter(JSContext *ctx, JSValueConst proto, const char *name, JSCFunctionData *get, int magic)
{
    JSValue getter = JS_NewCFunctionData(ctx, get, 0, magic, 0, nullptr);
    if (JS_IsException(getter))
        return false;
    return defineAccessor(ctx, proto, name, getter, JS_UNDEFINED,
               JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
}


// The phase constants of Event.
constexpr int PhaseNone = 0, PhaseCapturing = 1, PhaseAtTarget = 2, PhaseBubbling = 3;
} // namespace

bool installEventGlobals(Env *env)
{
    JSContext *ctx = env->ctx;
    if (!registerClass(env, &env->clsEvent, "Event", finalizeEvent, markEvent)
        || !registerClass(env, &env->clsTarget, "EventTarget", finalizeTarget, markTarget)
        || !registerClass(env, &env->clsSignal, "AbortSignal", finalizeSignal, markSignal)
        || !registerClass(env, &env->clsController, "AbortController", finalizeController, markController))
        return false;

    // Event.
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue object = JS_GetPropertyStr(ctx, global, "Object");
    JS_FreeValue(ctx, global);
    JSValue objectProto = JS_GetPropertyStr(ctx, object, "prototype");
    JS_FreeValue(ctx, object);
    if (JS_IsException(objectProto))
        return false;
    JSValue eventCtor = JS_UNDEFINED;
    if (!makeClass(env, env->clsEvent, "Event", objectProto, eventConstructor, 1, &eventCtor))
        return false;
    JSValue eventProto = env->protos.value(env->clsEvent);
    bool ok = defineGetter(ctx, eventProto, "type", eventGetter, GetterType)
        && defineGetter(ctx, eventProto, "target", eventGetter, GetterTarget)
        && defineGetter(ctx, eventProto, "srcElement", eventGetter, GetterTarget)
        && defineGetter(ctx, eventProto, "currentTarget", eventGetter, GetterCurrentTarget)
        && defineGetter(ctx, eventProto, "eventPhase", eventGetter, GetterPhase)
        && defineGetter(ctx, eventProto, "bubbles", eventGetter, GetterBubbles)
        && defineGetter(ctx, eventProto, "cancelable", eventGetter, GetterCancelable)
        && defineGetter(ctx, eventProto, "composed", eventGetter, GetterComposed)
        && defineGetter(ctx, eventProto, "returnValue", eventGetter, GetterReturnValue)
        && defineGetter(ctx, eventProto, "defaultPrevented", eventGetter, GetterDefaultPrevented)
        && defineGetter(ctx, eventProto, "isTrusted", eventGetter, GetterTrusted)
        && defineGetter(ctx, eventProto, "timeStamp", eventGetter, GetterTimeStamp)
        && defineMethod(ctx, eventProto, "composedPath", composedPathFn, 0)
        && defineMethodData(ctx, eventProto, "stopPropagation", eventAction, 0)
        && defineMethodData(ctx, eventProto, "stopImmediatePropagation", eventAction, 1)
        && defineMethodData(ctx, eventProto, "preventDefault", eventAction, 2);
    // cancelBubble reads and writes stopPropagation.
    if (ok) {
        JSValue bubbleGet = JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst thisVal, int, JSValueConst *, int, JSValueConst *) -> JSValue {
            return cancelBubbleGetter(c, thisVal, 0, nullptr);
        }, 0, 0, 0, nullptr);
        JSValue bubbleSet = JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst thisVal, int, JSValueConst *argv, int, JSValueConst *) -> JSValue {
            return cancelBubbleSetter(c, thisVal, 0, argv);
        }, 1, 0, 0, nullptr);
        ok = defineAccessor(ctx, eventProto, "cancelBubble", bubbleGet, bubbleSet,
                 JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
    }
    for (const auto &phase : { std::pair {"NONE", PhaseNone}, { "CAPTURING_PHASE", PhaseCapturing },
             { "AT_TARGET", PhaseAtTarget }, { "BUBBLING_PHASE", PhaseBubbling } }) {
        ok = ok && defineConstant(ctx, eventProto, phase.first, phase.second)
            && defineConstant(ctx, eventCtor, phase.first, phase.second);
    }
    ok = ok && defineGlobal(env, "Event", eventCtor, false);
    JS_FreeValue(ctx, objectProto);
    if (!ok)
        return false;

    // EventTarget.
    JSValue targetProto = JS_NewObjectProto(ctx, objectProto);
    if (JS_IsException(targetProto))
        return false;
    JSValue targetCtor = JS_NewCFunction(ctx, [](JSContext *ctx, JSValueConst, int, JSValueConst *) -> JSValue {
        return newInstanceOf(ctx, envOf(ctx)->clsTarget, new TargetState);
    }, "EventTarget", 0);
    if (JS_IsException(targetCtor)) {
        JS_FreeValue(ctx, targetProto);
        return false;
    }
    JS_SetConstructorBit(ctx, targetCtor, true);
    ok = JS_SetPropertyStr(ctx, targetCtor, "prototype", JS_DupValue(ctx, targetProto)) >= 0
        && JS_SetPropertyStr(ctx, targetProto, "constructor", JS_DupValue(ctx, targetCtor)) >= 0
        && JS_DefinePropertyValueStr(ctx, targetProto, "[Symbol.toStringTag]", strToJS(ctx, QStringLiteral("EventTarget")), JS_PROP_CONFIGURABLE) >= 0
        && defineMethod(ctx, targetProto, "addEventListener", addEventListenerFn, 2)
        && defineMethod(ctx, targetProto, "removeEventListener", removeEventListenerFn, 2)
        && defineMethod(ctx, targetProto, "dispatchEvent", dispatchEventFn, 1);
    env->protos.insert(env->clsTarget, targetProto);
    env->ctors.insert(env->clsTarget, JS_DupValue(ctx, targetCtor));
    ok = ok && defineGlobal(env, "EventTarget", targetCtor, false);
    if (!ok)
        return false;

    // AbortSignal, of EventTarget's prototype.
    JSValue signalProto = JS_NewObjectProto(ctx, targetProto);
    if (JS_IsException(signalProto))
        return false;
    ok = JS_DefinePropertyValueStr(ctx, signalProto, "[Symbol.toStringTag]", strToJS(ctx, QStringLiteral("AbortSignal")), JS_PROP_CONFIGURABLE) >= 0
        && defineGetter(ctx, signalProto, "aborted", signalGetter, 0)
        && defineGetter(ctx, signalProto, "reason", signalGetter, 1)
        && defineMethod(ctx, signalProto, "throwIfAborted", throwIfAbortedFn, 0);
    if (ok) {
        JSValue abortGet = JS_NewCFunctionData(ctx, onabortGetter, 0, 0, 0, nullptr);
        JSValue abortSet = JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst thisVal, int, JSValueConst *argv, int, JSValueConst *) -> JSValue {
            return onabortSetter(c, thisVal, 0, argv);
        }, 1, 0, 0, nullptr);
        ok = defineAccessor(ctx, signalProto, "onabort", abortGet, abortSet,
                 JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
    }
    env->protos.insert(env->clsSignal, signalProto);
    if (!ok)
        return false;
    {
        JSValue signalCtor = JS_NewCFunction(ctx, [](JSContext *, JSValueConst, int, JSValueConst *) -> JSValue {
            return JS_UNDEFINED;
        }, "AbortSignal", 0);
        if (JS_IsException(signalCtor))
            return false;
        // AbortSignal is not constructible; the statics carry the uses.
        JS_SetConstructorBit(ctx, signalCtor, false);
        ok = JS_SetPropertyStr(ctx, signalCtor, "prototype", JS_DupValue(ctx, signalProto)) >= 0
            && JS_SetPropertyStr(ctx, signalProto, "constructor", JS_DupValue(ctx, signalCtor)) >= 0;
        if (ok)
            ok = JS_DefinePropertyValueStr(ctx, signalCtor, "abort", JS_NewCFunction(ctx, abortSignalStatic, "abort", 0), JS_PROP_C_W_E) >= 0
                && JS_DefinePropertyValueStr(ctx, signalCtor, "timeout", JS_NewCFunction(ctx, timeoutSignalStatic, "timeout", 1), JS_PROP_C_W_E) >= 0
                && JS_DefinePropertyValueStr(ctx, signalCtor, "any", JS_NewCFunction(ctx, anySignalStatic, "any", 1), JS_PROP_C_W_E) >= 0;
        env->ctors.insert(env->clsSignal, JS_DupValue(ctx, signalCtor));
        ok = ok && defineGlobal(env, "AbortSignal", signalCtor, false);
    }
    if (!ok)
        return false;

    // AbortController.
    JSValue controllerCtor = JS_UNDEFINED;
    ok = makeClass(env, env->clsController, "AbortController", objectProto, controllerConstructor, 0, &controllerCtor)
        && defineGetter(ctx, env->protos.value(env->clsController), "signal", controllerSignalGetter, 0)
        && defineMethod(ctx, env->protos.value(env->clsController), "abort", controllerAbortFn, 0);
    ok = ok && defineGlobal(env, "AbortController", controllerCtor, false);
    return ok;
}

} // namespace WebApi
