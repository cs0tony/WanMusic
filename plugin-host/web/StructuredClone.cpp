// SPDX-License-Identifier: Apache-2.0
#include "WebApiInternal.h"

#include <QByteArray>

namespace WebApi {
namespace {

// structuredClone for what exists without host objects: primitives, the
// wrappers, Date, RegExp, Array, ordinary objects, Map, Set, Error objects,
// ArrayBuffer, the typed arrays and DataView, with cycles and shared
// references preserved and ArrayBuffers moved by the transfer list. Anything
// else, functions and symbols included, throws DataCloneError, standing in
// for the DOMException of the same name.

constexpr int MaxDepth = 128;

struct CloneState;
struct CloneIntrinsics {
    JSValue map, set, date, regexp, error, dataview, boolean, number, string, bigint;
    static CloneIntrinsics read(JSContext *ctx, bool *ok);
};

struct CloneState {
    JSContext *ctx;
    Env *env;
    QHash<void *, JSValue> memory; // the copy of each object reached so far
    CloneIntrinsics *intrinsics;
};

bool cloneValue(CloneState &s, JSValueConst v, int depth, JSValue *out);

JSValue cloneError(CloneState &s, const QString &message)
{
    return newDomException(s.ctx, QStringLiteral("DataCloneError"), message);
}

bool isInstance(CloneState &s, JSValueConst v, const JSValue &ctor)
{
    if (JS_IsException(ctor) || !JS_IsObject(ctor))
        return false;
    return JS_IsInstanceOf(s.ctx, v, ctor) > 0;
}

// The bytes and size of an ArrayBuffer value, or a failure for a detached one.
bool bufferBytes(CloneState &s, JSValueConst v, uint8_t **bytes, size_t *size)
{
    *bytes = JS_GetArrayBuffer(s.ctx, size, v);
    if (!*bytes) {
        JS_FreeValue(s.ctx, JS_GetException(s.ctx));
        return false;
    }
    return true;
}

// Clones a buffer source: the memo's copy, or a fresh copy of the bytes.
bool cloneBuffer(CloneState &s, JSValueConst v, int depth, JSValue *out)
{
    if (auto it = s.memory.constFind(JS_VALUE_GET_PTR(v)); it != s.memory.cend()) {
        *out = JS_DupValue(s.ctx, it.value());
        return true;
    }
    uint8_t *bytes = nullptr;
    size_t size = 0;
    if (!bufferBytes(s, v, &bytes, &size))
        return false;
    const JSValue copy = JS_NewArrayBufferCopy(s.ctx, bytes, size);
    if (JS_IsException(copy))
        return false;
    s.memory.insert(JS_VALUE_GET_PTR(v), JS_DupValue(s.ctx, copy));
    *out = copy;
    return true;
}

// Own enumerable string properties, in the object's own order.
bool ownEnumerable(JSContext *ctx, JSValueConst o, JSPropertyEnum **props, uint32_t *count)
{
    return JS_GetOwnPropertyNames(ctx, props, count, o, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) >= 0;
}

bool cloneObjectProps(CloneState &s, JSValueConst src, JSValueConst dst, int depth)
{
    JSPropertyEnum *props = nullptr;
    uint32_t count = 0;
    if (!ownEnumerable(s.ctx, src, &props, &count))
        return false;
    for (uint32_t i = 0; i < count; ++i) {
        const JSAtom atom = props[i].atom;
        const JSValue value = JS_GetProperty(s.ctx, src, atom);
        JSValue cloned = JS_UNDEFINED;
        const bool ok = !JS_IsException(value) && cloneValue(s, value, depth + 1, &cloned);
        JS_FreeValue(s.ctx, value);
        if (!ok || JS_SetProperty(s.ctx, dst, atom, cloned) < 0) {
            if (!ok)
                JS_FreeValue(s.ctx, cloned);
            for (uint32_t j = i; j < count; ++j)
                JS_FreeAtom(s.ctx, props[j].atom);
            js_free_rt(JS_GetRuntime(s.ctx), props);
            return false;
        }
    }
    for (uint32_t i = 0; i < count; ++i)
        JS_FreeAtom(s.ctx, props[i].atom);
    js_free_rt(JS_GetRuntime(s.ctx), props);
    return true;
}

bool cloneValue(CloneState &s, JSValueConst v, int depth, JSValue *out)
{
    JSContext *ctx = s.ctx;
    if (depth > MaxDepth) {
        JS_Throw(ctx, cloneError(s, QStringLiteral("structuredClone: the value is nested too deeply")));
        return false;
    }
    switch (JS_VALUE_GET_NORM_TAG(v)) {
    case JS_TAG_INT:
    case JS_TAG_FLOAT64:
    case JS_TAG_BOOL:
    case JS_TAG_UNDEFINED:
    case JS_TAG_NULL:
    case JS_TAG_STRING:
    case JS_TAG_SYMBOL: {
        if (JS_VALUE_GET_NORM_TAG(v) == JS_TAG_SYMBOL) {
            JS_Throw(ctx, cloneError(s, QStringLiteral("structuredClone: a symbol could not be cloned")));
            return false;
        }
        *out = JS_DupValue(ctx, v);
        return true;
    }
    default:
        break;
    }
    if (JS_IsBigInt(v)) {
        *out = JS_DupValue(ctx, v);
        return true;
    }
    if (!JS_IsObject(v)) {
        *out = JS_DupValue(ctx, v);
        return true;
    }
    if (auto it = s.memory.constFind(JS_VALUE_GET_PTR(v)); it != s.memory.cend()) {
        *out = JS_DupValue(ctx, it.value());
        return true;
    }
    Env *env = s.env;
    JSValue copy = JS_UNDEFINED;
    // Functions and proxies do not clone; the proxy shows itself when asked
    // for its target.
    // quickjs-ng's JS_GetProxyTarget answers the target for a proxy and throws
    // for anything else; the throw is the answer, but it must not stay pending.
    const JSValue proxyTarget = JS_GetProxyTarget(ctx, v);
    const bool isProxy = !JS_IsException(proxyTarget);
    if (JS_HasException(ctx))
        JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, proxyTarget);
    if (JS_IsFunction(ctx, v) || isProxy) {
        JS_Throw(ctx, cloneError(s, QStringLiteral("structuredClone: a function could not be cloned")));
        return false;
    }
    const CloneIntrinsics &it = *s.intrinsics;
    if (JS_IsArrayBuffer(v)) {
        if (!cloneBuffer(s, v, depth, &copy))
            return false;
        *out = copy;
        return true;
    }
    if (JS_GetTypedArrayType(v) >= 0) {
        // A view clones to a view of the buffer's clone, with the same bounds.
        size_t offset = 0, length = 0, element = 0;
        const JSValue sourceBuffer = JS_GetTypedArrayBuffer(ctx, v, &offset, &length, &element);
        if (JS_IsException(sourceBuffer)) {
            JS_FreeValue(ctx, sourceBuffer);
            JS_Throw(ctx, cloneError(s, QStringLiteral("structuredClone: a view of a detached buffer could not be cloned")));
            return false;
        }
        JSValue clonedBuffer = JS_UNDEFINED;
        const bool ok = cloneValue(s, sourceBuffer, depth + 1, &clonedBuffer);
        JS_FreeValue(ctx, sourceBuffer);
        if (!ok)
            return false;
        const JSValue ctor = JS_GetPropertyStr(ctx, v, "constructor");
        JSValue args[] = { clonedBuffer, JS_NewInt64(ctx, qsizetype(offset)), JS_NewInt64(ctx, qsizetype(length)) };
        copy = JS_IsException(ctor) ? ctor : JS_CallConstructor(ctx, ctor, 3, args);
        JS_FreeValue(ctx, ctor);
        JS_FreeValue(ctx, args[1]);
        JS_FreeValue(ctx, args[2]);
        JS_FreeValue(ctx, clonedBuffer);
        if (JS_IsException(copy))
            return false;
        *out = copy;
        return true;
    }
    if (isInstance(s, v, it.dataview)) {
        // The engine has no DataView C API, so the instance's own buffer,
        // byteOffset and byteLength properties are the way in.
        const JSValue sourceBuffer = JS_GetPropertyStr(ctx, v, "buffer");
        const JSValue offsetV = JS_GetPropertyStr(ctx, v, "byteOffset");
        const JSValue lengthV = JS_GetPropertyStr(ctx, v, "byteLength");
        bool ok = !JS_IsException(sourceBuffer) && !JS_IsException(offsetV) && !JS_IsException(lengthV);
        int64_t offset = 0, length = 0;
        if (ok)
            ok = JS_ToInt64(ctx, &offset, offsetV) >= 0 && JS_ToInt64(ctx, &length, lengthV) >= 0;
        JS_FreeValue(ctx, offsetV);
        JS_FreeValue(ctx, lengthV);
        if (!ok) {
            JS_FreeValue(ctx, sourceBuffer);
            JS_Throw(ctx, cloneError(s, QStringLiteral("structuredClone: a view of a detached buffer could not be cloned")));
            return false;
        }
        JSValue clonedBuffer = JS_UNDEFINED;
        ok = cloneValue(s, sourceBuffer, depth + 1, &clonedBuffer);
        JS_FreeValue(ctx, sourceBuffer);
        if (!ok)
            return false;
        const JSValue ctor = JS_GetPropertyStr(ctx, v, "constructor");
        JSValue args[] = { clonedBuffer, JS_NewInt64(ctx, offset), JS_NewInt64(ctx, length) };
        copy = JS_IsException(ctor) ? ctor : JS_CallConstructor(ctx, ctor, 3, args);
        JS_FreeValue(ctx, ctor);
        JS_FreeValue(ctx, args[1]);
        JS_FreeValue(ctx, args[2]);
        JS_FreeValue(ctx, clonedBuffer);
        if (JS_IsException(copy))
            return false;
        *out = copy;
        return true;
    }
    if (isInstance(s, v, it.map) || isInstance(s, v, it.set)) {
        const bool isMap = isInstance(s, v, it.map);
        const JSValue ctor = JS_GetPropertyStr(ctx, v, "constructor");
        copy = JS_IsException(ctor) ? ctor : JS_CallConstructor(ctx, ctor, 0, nullptr);
        JS_FreeValue(ctx, ctor);
        if (JS_IsException(copy))
            return false;
        s.memory.insert(JS_VALUE_GET_PTR(v), JS_DupValue(ctx, copy));
        const JSValue entriesFn = JS_GetPropertyStr(ctx, v, isMap ? "entries" : "values");
        JSValue entries = JS_UNDEFINED;
        bool ok = JS_IsFunction(ctx, entriesFn);
        if (ok) {
            entries = JS_Call(ctx, entriesFn, v, 0, nullptr);
            ok = !JS_IsException(entries);
        } else {
            JS_Throw(ctx, cloneError(s, QStringLiteral("structuredClone: the collection could not be read")));
        }
        JS_FreeValue(ctx, entriesFn);
        if (!ok) {
            JS_FreeValue(ctx, copy);
            return false;
        }
        const bool iterated = iterateJS(env, entries, [&](JSValue entry) {
            if (!isMap) {
                const JSValue add = JS_GetPropertyStr(ctx, copy, "add");
                JSValue arg[] = { entry };
                const JSValue ret = JS_Call(ctx, add, copy, 1, arg);
                JS_FreeValue(ctx, add);
                const bool added = !JS_IsException(ret);
                JS_FreeValue(ctx, ret);
                return added;
            }
            // An entry is itself an iterable pair; read it as one.
            JSValue key = JS_UNDEFINED, value = JS_UNDEFINED;
            bool entryOk = true;
            int at = 0;
            entryOk = iterateJS(env, entry, [&](JSValue item) {
                if (at == 0) {
                    key = JS_DupValue(ctx, item);
                    at = 1;
                } else if (at == 1) {
                    value = JS_DupValue(ctx, item);
                    at = 2;
                }
                // A false return would end iterateJS as a failure, and the
                // entry array is done on its own after the value.
                return true;
            });
            if (!entryOk || at != 2) {
                JS_FreeValue(ctx, key);
                JS_FreeValue(ctx, value);
                JS_Throw(ctx, cloneError(s, QStringLiteral("structuredClone: the map entry could not be read")));
                return false;
            }
            JSValue clonedKey = JS_UNDEFINED, clonedValue = JS_UNDEFINED;
            entryOk = cloneValue(s, key, depth + 1, &clonedKey) && cloneValue(s, value, depth + 1, &clonedValue);
            JS_FreeValue(ctx, key);
            JS_FreeValue(ctx, value);
            if (!entryOk) {
                JS_FreeValue(ctx, clonedKey);
                JS_FreeValue(ctx, clonedValue);
                return false;
            }
            const JSValue setFn = JS_GetPropertyStr(ctx, copy, "set");
            JSValue args[] = { clonedKey, clonedValue };
            const JSValue ret = JS_Call(ctx, setFn, copy, 2, args);
            JS_FreeValue(ctx, setFn);
            JS_FreeValue(ctx, clonedKey);
            JS_FreeValue(ctx, clonedValue);
            const bool set = !JS_IsException(ret);
            JS_FreeValue(ctx, ret);
            return set;
        });
        JS_FreeValue(ctx, entries);
        if (!iterated) {
            JS_FreeValue(ctx, copy);
            return false;
        }
        *out = copy;
        return true;
    }
    if (isInstance(s, v, it.date)) {
        const JSValue getTime = JS_GetPropertyStr(ctx, v, "getTime");
        JSValue time = JS_IsException(getTime) ? getTime : JS_Call(ctx, getTime, v, 0, nullptr);
        JS_FreeValue(ctx, getTime);
        if (JS_IsException(time))
            return false;
        const JSValue global = JS_GetGlobalObject(ctx);
        JSValue ctor = JS_GetPropertyStr(ctx, global, "Date");
        JS_FreeValue(ctx, global);
        JSValue args[] = { time };
        copy = JS_IsException(ctor) ? ctor : JS_CallConstructor(ctx, ctor, 1, args);
        JS_FreeValue(ctx, ctor);
        JS_FreeValue(ctx, time);
        if (JS_IsException(copy))
            return false;
        *out = copy;
        return true;
    }
    if (isInstance(s, v, it.regexp)) {
        const JSValue source = JS_GetPropertyStr(ctx, v, "source");
        const JSValue flags = JS_GetPropertyStr(ctx, v, "flags");
        const JSValue global = JS_GetGlobalObject(ctx);
        const JSValue ctor = JS_GetPropertyStr(ctx, global, "RegExp");
        JS_FreeValue(ctx, global);
        JSValue args[] = { source, flags };
        copy = JS_IsException(ctor) ? ctor : JS_CallConstructor(ctx, ctor, 2, args);
        JS_FreeValue(ctx, ctor);
        JS_FreeValue(ctx, source);
        JS_FreeValue(ctx, flags);
        if (JS_IsException(copy))
            return false;
        *out = copy;
        return true;
    }
    if (isInstance(s, v, it.error)) {
        // The clone keeps the error's prototype, message, name and cause.
        const JSValue proto = JS_GetPrototype(ctx, v);
        copy = JS_IsException(proto) ? proto : JS_NewObjectProto(ctx, proto);
        JS_FreeValue(ctx, proto);
        if (JS_IsException(copy))
            return false;
        s.memory.insert(JS_VALUE_GET_PTR(v), JS_DupValue(ctx, copy));
        for (const char *name : { "message", "name", "cause" }) {
            const JSValue value = JS_GetPropertyStr(ctx, v, name);
            if (JS_IsUndefined(value) || (name[0] == 'c' && JS_IsUndefined(value)))
                JS_FreeValue(ctx, value);
            else if (JS_SetPropertyStr(ctx, copy, name, value) < 0)
                JS_FreeValue(ctx, value);
        }
        *out = copy;
        return true;
    }
    // Boolean, Number, String and BigInt wrappers clone as themselves.
    if (isInstance(s, v, it.boolean) || isInstance(s, v, it.number) || isInstance(s, v, it.string)
        || isInstance(s, v, it.bigint)) {
        const JSValue primitive = JS_GetPropertyStr(ctx, v, "valueOf");
        JSValue value = JS_IsException(primitive) ? primitive : JS_Call(ctx, primitive, v, 0, nullptr);
        JS_FreeValue(ctx, primitive);
        if (JS_IsException(value))
            return false;
        JSValue ctor2 = JS_UNDEFINED;
        if (isInstance(s, v, it.boolean))
            ctor2 = JS_DupValue(ctx, it.boolean);
        else if (isInstance(s, v, it.number))
            ctor2 = JS_DupValue(ctx, it.number);
        else if (isInstance(s, v, it.string))
            ctor2 = JS_DupValue(ctx, it.string);
        else
            ctor2 = JS_DupValue(ctx, it.bigint);
        JSValue args[] = { value };
        copy = JS_CallConstructor(ctx, ctor2, 1, args);
        JS_FreeValue(ctx, ctor2);
        JS_FreeValue(ctx, value);
        if (JS_IsException(copy))
            return false;
        *out = copy;
        return true;
    }
    // Arrays and ordinary objects: the own enumerable string properties are
    // cloned, and the copy is remembered first, so cycles land in it instead
    // of recursing. An array clones to a real array: Array.isArray reads the
    // object's class, which a plain copy of the prototype does not restore.
    if (JS_IsArray(v)) {
        copy = JS_NewArray(ctx);
        if (JS_IsException(copy))
            return false;
    } else {
        const JSValue proto = JS_GetPrototype(ctx, v);
        copy = JS_IsException(proto) ? proto : JS_NewObjectProto(ctx, proto);
        JS_FreeValue(ctx, proto);
        if (JS_IsException(copy))
            return false;
    }
    s.memory.insert(JS_VALUE_GET_PTR(v), JS_DupValue(ctx, copy));
    if (!cloneObjectProps(s, v, copy, depth)) {
        JS_FreeValue(ctx, copy);
        return false;
    }
    *out = copy;
    return true;
}

CloneIntrinsics CloneIntrinsics::read(JSContext *ctx, bool *ok)
{
    *ok = true;
    const JSValue global = JS_GetGlobalObject(ctx);
    const auto get = [&](const char *name) {
        JSValue v = JS_GetPropertyStr(ctx, global, name);
        if (JS_IsException(v))
            *ok = false;
        return v;
    };
    CloneIntrinsics it { get("Map"), get("Set"), get("Date"), get("RegExp"), get("Error"),
        get("DataView"), get("Boolean"), get("Number"), get("String"), get("BigInt") };
    JS_FreeValue(ctx, global);
    return it;
}

JSValue structuredCloneFn(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    if (argc < 1)
        return throwTypeError(ctx, QStringLiteral("structuredClone requires 1 argument"));
    bool ok = true;
    CloneIntrinsics intrinsics = CloneIntrinsics::read(ctx, &ok);
    CloneState s { ctx, env, {}, &intrinsics };
    QList<std::pair<JSValue, JSValue>> transfers;
    JSValue out = JS_UNDEFINED;
    bool failed = !ok;
    if (!failed && !JS_HasException(ctx) && argc >= 2 && !JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1])) {
        // The transfer list: ArrayBuffers only, each once. Their copies are
        // made now, empty, and filled and detached after the value is cloned.
        if (!JS_IsObject(argAt(argc, argv, 1))) {
            throwTypeError(ctx, QStringLiteral("structuredClone: options must be an object"));
            failed = true;
        } else {
            const JSValue list = JS_GetPropertyStr(ctx, argAt(argc, argv, 1), "transfer");
            if (JS_IsException(list)) {
                failed = true;
            } else if (!JS_IsUndefined(list) && !JS_IsNull(list)) {
                const bool iterated = iterateJS(env, list, [&](JSValue item) {
                    if (!JS_IsArrayBuffer(item)) {
                        JS_FreeValue(ctx, JS_DupValue(ctx, item));
                        throwTypeError(ctx, QStringLiteral("structuredClone: an ArrayBuffer could not be transferred"));
                        return false;
                    }
                    for (const auto &[source, copy] : transfers) {
                        if (JS_IsSameValue(ctx, source, item)) {
                            JS_FreeValue(ctx, JS_DupValue(ctx, item));
                            throwTypeError(ctx, QStringLiteral("structuredClone: an ArrayBuffer is listed twice in the transfer list"));
                            return false;
                        }
                    }
                    uint8_t *bytes = nullptr;
                    size_t size = 0;
                    if (!bufferBytes(s, item, &bytes, &size))
                        return false;
                    const JSValue copy = JS_NewArrayBufferCopy(ctx, nullptr, size);
                    if (JS_IsException(copy))
                        return false;
                    s.memory.insert(JS_VALUE_GET_PTR(item), JS_DupValue(ctx, copy));
                    transfers.append({ JS_DupValue(ctx, item), copy });
                    return true;
                });
                if (!iterated)
                    failed = true;
            }
            JS_FreeValue(ctx, list);
        }
    }
    if (!failed) {
        failed = JS_HasException(ctx) || !cloneValue(s, argv[0], 0, &out);
        if (!failed) {
            // The move: each copy takes its bytes, and the original detaches.
            for (const auto &[source, copy] : transfers) {
                uint8_t *from = nullptr, *to = nullptr;
                size_t fromSize = 0, toSize = 0;
                if (bufferBytes(s, source, &from, &fromSize) && bufferBytes(s, copy, &to, &toSize)
                    && fromSize == toSize)
                    memcpy(to, from, fromSize);
                else if (JS_HasException(ctx))
                    JS_FreeValue(ctx, JS_GetException(ctx));
                JS_DetachArrayBuffer(ctx, source);
            }
        }
    }
    // One exit, so every reference the call took goes back on every path.
    for (const auto &[source, copy] : transfers) {
        JS_FreeValue(ctx, source);
        JS_FreeValue(ctx, copy);
    }
    for (const JSValue v : s.memory)
        JS_FreeValue(ctx, v);
    for (JSValue v : { intrinsics.map, intrinsics.set, intrinsics.date, intrinsics.regexp,
             intrinsics.error, intrinsics.dataview, intrinsics.boolean, intrinsics.number,
             intrinsics.string, intrinsics.bigint })
        JS_FreeValue(ctx, v);
    return failed ? JS_EXCEPTION : out;
}

} // namespace

bool installCloneGlobal(Env *env)
{
    // The engine provides structuredClone when it has one of its own; the
    // QuickJS-NG runtime has not, so this one defines it.
    return defineGlobal(env, "structuredClone", JS_NewCFunction(env->ctx, structuredCloneFn, "structuredClone", 1), true);
}

} // namespace WebApi
