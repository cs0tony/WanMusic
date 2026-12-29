// SPDX-License-Identifier: Apache-2.0
#include "WebApiInternal.h"

namespace WebApi {
namespace {

// --- state -----------------------------------------------------------------------

struct UrlState {
    UrlRecord record;
    JSValue params = JS_UNDEFINED; // the searchParams object, once made
};

struct PairIterState {
    QList<UrlRecord::FormPair> pairs;
    int kind = 2; // 0 keys, 1 values, 2 entries
    qsizetype index = 0;
};

enum IterKind { IterKeys = 0, IterValues = 1, IterEntries = 2 };

void finalizeUrl(JSRuntime *rt, JSValue v)
{
    auto *state = static_cast<UrlState *>(opaqueOf(v));
    if (!state)
        return;
    JS_FreeValueRT(rt, state->params);
    state->params = JS_UNDEFINED;
    delete state;
}

void finalizeParams(JSRuntime *rt, JSValue v)
{
    auto *state = static_cast<ParamsState *>(opaqueOf(v));
    if (!state)
        return;
    JS_FreeValueRT(rt, state->url);
    state->url = JS_UNDEFINED;
    delete state;
}

void markUrl(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    if (auto *state = static_cast<UrlState *>(opaqueOf(v)); state && !JS_IsUndefined(state->params))
        JS_MarkValue(rt, state->params, mark);
}

void markParams(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    if (auto *state = static_cast<ParamsState *>(opaqueOf(v)); state && !JS_IsUndefined(state->url))
        JS_MarkValue(rt, state->url, mark);
}

void finalizePairIter(JSRuntime *, JSValue v) { delete static_cast<PairIterState *>(opaqueOf(v)); }

UrlState *urlStateOf(JSContext *ctx, JSValueConst thisVal, const char *method)
{
    Env *env = envOf(ctx);
    if (!env || JS_GetClassID(thisVal) != env->clsUrl)
        return nullptr;
    return static_cast<UrlState *>(JS_GetOpaque(thisVal, env->clsUrl));
}

ParamsState *paramsStateOf(JSContext *ctx, JSValueConst thisVal, const char *method)
{
    Env *env = envOf(ctx);
    if (!env || JS_GetClassID(thisVal) != env->clsParams)
        return nullptr;
    return static_cast<ParamsState *>(JS_GetOpaque(thisVal, env->clsParams));
}

// Rewrites the linked URL's query from the params list, as the standard's
// "update" steps do.
bool updateUrl(Env *env, ParamsState *params)
{
    if (JS_IsUndefined(params->url))
        return true;
    auto *url = urlStateOf(env->ctx, params->url, "update");
    if (!url)
        return true;
    const QString serialized = UrlRecord::formSerialize(params->list);
    url->record.query = serialized;
    url->record.hasQuery = !serialized.isEmpty();
    return true;
}

// The parse of the API URL parser: base given as a string or undefined.
bool apiParse(Env *env, JSValueConst input, JSValueConst base, UrlRecord *out)
{
    bool ok = true;
    UrlRecord parsedBase;
    const UrlRecord *basePtr = nullptr;
    if (!JS_IsUndefined(base) && !JS_IsNull(base)) {
        const QString text = strFromJS(env->ctx, base, &ok);
        if (!ok || !UrlRecord::parse(text, nullptr, &parsedBase))
            return false;
        basePtr = &parsedBase;
    }
    const QString text = strFromJS(env->ctx, input, &ok);
    if (!ok)
        return false;
    return UrlRecord::parse(text, basePtr, out);
}

// --- URL construction ------------------------------------------------------------

JSValue urlConstructor(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    if (argc < 1)
        return throwTypeError(ctx, QStringLiteral("Failed to construct 'URL': 1 argument required, but only 0 present."));
    auto *state = new UrlState;
    if (!apiParse(env, argAt(argc, argv, 0), argAt(argc, argv, 1), &state->record)) {
        delete state;
        return throwTypeError(ctx, QStringLiteral("Failed to construct 'URL': Invalid URL"));
    }
    return newInstanceOf(ctx, env->clsUrl, state);
}

// The getters, by magic: href, origin, protocol, username, password, host,
// hostname, port, pathname, search, hash.
enum { UrlHref = 0, UrlOrigin, UrlProtocol, UrlUsername, UrlPassword, UrlHost, UrlHostname,
    UrlPort, UrlPathname, UrlSearch, UrlHash };

JSValue urlGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int magic)
{
    const auto *state = urlStateOf(ctx, thisVal, "URL getter");
    if (!state)
        return JS_EXCEPTION;
    const UrlRecord &u = state->record;
    QString text;
    switch (magic) {
    case UrlHref: text = u.href(); break;
    case UrlOrigin: text = u.origin(); break;
    case UrlProtocol: text = u.scheme + ':'; break;
    case UrlUsername: text = u.username; break;
    case UrlPassword: text = u.password; break;
    case UrlHost:
        text = u.host;
        if (!u.port.isEmpty())
            text += ':' + u.port;
        break;
    case UrlHostname: text = u.host; break;
    case UrlPort: text = u.port; break;
    case UrlPathname: text = u.opaquePath ? u.path : u.path; break;
    case UrlSearch: text = u.search(); break;
    default: text = u.hash(); break;
    }
    return strToJS(ctx, text);
}

// Rebuilds the params object's list from the URL's query, as the URL's query
// and href setters must.
void syncParams(Env *env, UrlState *state)
{
    if (JS_IsUndefined(state->params))
        return;
    auto *params = paramsStateOf(env->ctx, state->params, "sync");
    if (!params)
        return;
    params->list = state->record.parseForm(state->record.query);
}

JSValue urlSetter(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv, int magic)
{
    Env *env = envOf(ctx);
    auto *state = env ? urlStateOf(ctx, thisVal, "URL setter") : nullptr;
    if (!state)
        return JS_EXCEPTION;
    bool ok = true;
    const QString value = argc >= 1 ? strFromJS(ctx, argv[0], &ok) : QString();
    if (!ok)
        return JS_EXCEPTION;
    UrlRecord &u = state->record;
    switch (magic) {
    case UrlHref: {
        UrlRecord parsed;
        if (!UrlRecord::parse(value, nullptr, &parsed))
            return throwTypeError(ctx, QStringLiteral("Failed to set the 'href' property on 'URL': Invalid URL"));
        u = parsed;
        syncParams(env, state);
        return JS_UNDEFINED;
    }
    case UrlProtocol:
        u.setProtocol(value);
        return JS_UNDEFINED;
    case UrlUsername:
        u.setUsername(value);
        return JS_UNDEFINED;
    case UrlPassword:
        u.setPassword(value);
        return JS_UNDEFINED;
    case UrlHost:
        u.setHost(value);
        return JS_UNDEFINED;
    case UrlHostname:
        u.setHostname(value);
        return JS_UNDEFINED;
    case UrlPort:
        u.setPort(value);
        return JS_UNDEFINED;
    case UrlPathname:
        u.setPathname(value);
        return JS_UNDEFINED;
    case UrlSearch:
        u.setSearch(value);
        syncParams(env, state);
        return JS_UNDEFINED;
    default:
        u.setHash(value);
        return JS_UNDEFINED;
    }
}

JSValue searchParamsGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    Env *env = envOf(ctx);
    auto *state = env ? urlStateOf(ctx, thisVal, "URL.prototype.searchParams") : nullptr;
    if (!state)
        return JS_EXCEPTION;
    if (JS_IsUndefined(state->params)) {
        auto *params = new ParamsState;
        params->list = state->record.parseForm(state->record.query);
        params->url = JS_DupValue(ctx, thisVal);
        state->params = newInstanceOf(ctx, env->clsParams, params);
        if (JS_IsException(state->params)) {
            delete params;
            return JS_EXCEPTION;
        }
    }
    return JS_DupValue(ctx, state->params);
}

JSValue urlToStringFn(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    const auto *state = urlStateOf(ctx, thisVal, "URL.prototype.toString");
    if (!state)
        return JS_EXCEPTION;
    return strToJS(ctx, state->record.href());
}

JSValue canParseStatic(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    UrlRecord parsed;
    bool ok = true;
    if (!apiParse(env, argAt(argc, argv, 0), argAt(argc, argv, 1), &parsed)) {
        if (JS_HasException(ctx))
            JS_FreeValue(ctx, JS_GetException(ctx));
        return JS_FALSE;
    }
    return JS_TRUE;
}

JSValue parseStatic(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    UrlRecord parsed;
    if (!apiParse(env, argAt(argc, argv, 0), argAt(argc, argv, 1), &parsed)) {
        if (JS_HasException(ctx))
            JS_FreeValue(ctx, JS_GetException(ctx));
        return JS_NULL;
    }
    return newInstanceOf(ctx, env->clsUrl, new UrlState { parsed, JS_UNDEFINED });
}

// --- URLSearchParams -------------------------------------------------------------

JSValue paramsConstructor(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    auto *state = new ParamsState;
    const JSValue init = argv[0];
    bool ok = true;
    if (JS_IsObject(init)) {
        // A sequence of pairs, or a record; the iterator wins.
        const JSAtom iteratorAtom = JS_ValueToAtom(ctx, env->symbolIterator);
        const JSValue method = JS_GetProperty(ctx, init, iteratorAtom);
        JS_FreeAtom(ctx, iteratorAtom);
        if (JS_IsException(method))
            return JS_EXCEPTION;
        const bool iterable = JS_IsFunction(ctx, method);
        JS_FreeValue(ctx, method);
        if (iterable) {
            ok = iterateJS(env, init, [&](JSValue pair) {
                int count = 0;
                QString name, value;
                const bool pairOk = iterateJS(env, pair, [&](JSValue item) {
                    if (count == 0)
                        name = strFromJS(ctx, item, &ok);
                    else if (count == 1)
                        value = strFromJS(ctx, item, &ok);
                    count++;
                    return ok;
                });
                if (!pairOk)
                    return false;
                if (count != 2) {
                    throwTypeError(ctx, QStringLiteral("Failed to construct 'URLSearchParams': Sequence initializer must only contain pair elements"));
                    return false;
                }
                state->list.append({ name, value });
                return true;
            });
            if (!ok) {
                delete state;
                return JS_EXCEPTION;
            }
            return newInstanceOf(ctx, env->clsParams, state);
        }
        // The record: every own enumerable string key.
        JSPropertyEnum *props = nullptr;
        uint32_t count = 0;
        if (JS_GetOwnPropertyNames(ctx, &props, &count, init, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
            delete state;
            return JS_EXCEPTION;
        }
        for (uint32_t i = 0; i < count; ++i) {
            const JSAtom atom = props[i].atom;
            const JSValue key = JS_AtomToValue(ctx, atom);
            const QString name = strFromJS(ctx, key, &ok);
            JS_FreeValue(ctx, key);
            const JSValue item = JS_GetProperty(ctx, init, atom);
            const QString value = ok ? strFromJS(ctx, item, &ok) : QString();
            JS_FreeValue(ctx, item);
            if (!ok) {
                JS_FreeAtom(ctx, atom);
                break;
            }
            state->list.append({ name, value });
        }
        for (uint32_t i = 0; i < count; ++i)
            JS_FreeAtom(ctx, props[i].atom);
        js_free_rt(JS_GetRuntime(ctx), props);
        if (!ok) {
            delete state;
            return JS_EXCEPTION;
        }
        return newInstanceOf(ctx, env->clsParams, state);
    }
    if (!JS_IsUndefined(init) && !JS_IsNull(init)) {
        const QString text = strFromJS(ctx, init, &ok);
        if (!ok) {
            delete state;
            return JS_EXCEPTION;
        }
        state->list = UrlRecord::parseForm(text.startsWith('?') ? text.mid(1) : text);
    }
    return newInstanceOf(ctx, env->clsParams, state);
}

// The pairs a method of the params reads, fresh from its list.
QList<UrlRecord::FormPair> *paramsListOf(JSContext *ctx, JSValueConst thisVal, const char *method)
{
    auto *state = paramsStateOf(ctx, thisVal, method);
    return state ? &state->list : nullptr;
}

JSValue paramsSize(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    const auto *list = paramsListOf(ctx, thisVal, "size");
    if (!list)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, int(list->size()));
}

JSValue paramsAppend(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    auto *state = env ? paramsStateOf(ctx, thisVal, "append") : nullptr;
    if (!state || argc < 2)
        return JS_EXCEPTION;
    bool ok = true;
    const QString name = strFromJS(ctx, argv[0], &ok);
    const QString value = ok ? strFromJS(ctx, argv[1], &ok) : QString();
    if (!ok)
        return JS_EXCEPTION;
    state->list.append({ name, value });
    updateUrl(env, state);
    return JS_UNDEFINED;
}

JSValue paramsDelete(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    auto *state = env ? paramsStateOf(ctx, thisVal, "delete") : nullptr;
    if (!state || argc < 1)
        return JS_EXCEPTION;
    bool ok = true;
    const QString name = strFromJS(ctx, argv[0], &ok);
    const bool hasValue = !JS_IsUndefined(argAt(argc, argv, 1));
    const QString value = hasValue ? strFromJS(ctx, argAt(argc, argv, 1), &ok) : QString();
    if (!ok)
        return JS_EXCEPTION;
    state->list.removeIf([&](const UrlRecord::FormPair &p) {
        return p.first == name && (!hasValue || p.second == value);
    });
    updateUrl(env, state);
    return JS_UNDEFINED;
}

JSValue paramsGet(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    const auto *list = paramsListOf(ctx, thisVal, "get");
    if (!list || argc < 1)
        return JS_EXCEPTION;
    bool ok = true;
    const QString name = strFromJS(ctx, argv[0], &ok);
    if (!ok)
        return JS_EXCEPTION;
    for (const auto &p : *list)
        if (p.first == name)
            return strToJS(ctx, p.second);
    return JS_NULL;
}

JSValue paramsGetAll(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    const auto *list = paramsListOf(ctx, thisVal, "getAll");
    if (!list || argc < 1)
        return JS_EXCEPTION;
    bool ok = true;
    const QString name = strFromJS(ctx, argv[0], &ok);
    if (!ok)
        return JS_EXCEPTION;
    const JSValue array = JS_NewArray(ctx);
    uint32_t at = 0;
    for (const auto &p : *list)
        if (p.first == name)
            JS_SetPropertyUint32(ctx, array, at++, strToJS(ctx, p.second));
    return array;
}

JSValue paramsHas(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    const auto *list = paramsListOf(ctx, thisVal, "has");
    if (!list || argc < 1)
        return JS_EXCEPTION;
    bool ok = true;
    const QString name = strFromJS(ctx, argv[0], &ok);
    const bool hasValue = !JS_IsUndefined(argAt(argc, argv, 1));
    const QString value = hasValue ? strFromJS(ctx, argAt(argc, argv, 1), &ok) : QString();
    if (!ok)
        return JS_EXCEPTION;
    for (const auto &p : *list)
        if (p.first == name && (!hasValue || p.second == value))
            return JS_TRUE;
    return JS_FALSE;
}

JSValue paramsSet(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    auto *state = env ? paramsStateOf(ctx, thisVal, "set") : nullptr;
    if (!state || argc < 2)
        return JS_EXCEPTION;
    bool ok = true;
    const QString name = strFromJS(ctx, argv[0], &ok);
    const QString value = ok ? strFromJS(ctx, argv[1], &ok) : QString();
    if (!ok)
        return JS_EXCEPTION;
    bool found = false;
    QList<UrlRecord::FormPair> kept;
    kept.reserve(state->list.size());
    for (const auto &p : std::as_const(state->list)) {
        if (p.first != name) {
            kept.append(p);
        } else if (!found) {
            found = true;
            kept.append({ name, value });
        }
    }
    if (!found)
        kept.append({ name, value });
    state->list = kept;
    updateUrl(env, state);
    return JS_UNDEFINED;
}

// Compares by UTF-16 code unit, as the sort of the standard does. Qt compares
// QStrings by code unit too, so the plain compare is the one.
JSValue paramsSort(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    Env *env = envOf(ctx);
    auto *state = env ? paramsStateOf(ctx, thisVal, "sort") : nullptr;
    if (!state)
        return JS_EXCEPTION;
    std::stable_sort(state->list.begin(), state->list.end(),
        [](const UrlRecord::FormPair &a, const UrlRecord::FormPair &b) { return a.first < b.first; });
    updateUrl(env, state);
    return JS_UNDEFINED;
}

JSValue paramsToString(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    const auto *list = paramsListOf(ctx, thisVal, "toString");
    if (!list)
        return JS_EXCEPTION;
    return strToJS(ctx, UrlRecord::formSerialize(*list));
}

JSValue paramsForEach(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    auto *list = env ? paramsListOf(ctx, thisVal, "forEach") : nullptr;
    if (!list || !env)
        return JS_EXCEPTION;
    if (argc < 1 || !JS_IsFunction(ctx, argv[0]))
        return throwTypeError(ctx, QStringLiteral("Failed to execute 'forEach' on 'URLSearchParams': The callback provided as parameter 1 is not a function."));
    for (const auto &p : *list) {
        JSValue values[] = { strToJS(ctx, p.second), strToJS(ctx, p.first) };
        const JSValue ret = JS_Call(ctx, argv[0], JS_UNDEFINED, 2, values);
        JS_FreeValue(ctx, values[0]);
        JS_FreeValue(ctx, values[1]);
        if (JS_IsException(ret))
            return ret;
        JS_FreeValue(ctx, ret);
    }
    return JS_UNDEFINED;
}

// --- pair iterators --------------------------------------------------------------

JSValue pairIterNext(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    Env *env = envOf(ctx);
    auto *state = env ? static_cast<PairIterState *>(stateOf(ctx, thisVal, env->clsPairIter, "next")) : nullptr;
    if (!state)
        return JS_EXCEPTION;
    const bool done = state->index >= state->pairs.size();
    const JSValue result = JS_NewObjectProto(ctx, JS_NULL);
    if (done) {
        JS_SetPropertyStr(ctx, result, "value", JS_UNDEFINED);
        JS_SetPropertyStr(ctx, result, "done", JS_TRUE);
        return result;
    }
    const auto &pair = state->pairs.at(int(state->index++));
    JSValue value = JS_UNDEFINED;
    switch (state->kind) {
    case IterKeys: value = strToJS(ctx, pair.first); break;
    case IterValues: value = strToJS(ctx, pair.second); break;
    default: {
        value = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, value, 0, strToJS(ctx, pair.first));
        JS_SetPropertyUint32(ctx, value, 1, strToJS(ctx, pair.second));
        break;
    }
    }
    JS_SetPropertyStr(ctx, result, "value", value);
    JS_SetPropertyStr(ctx, result, "done", JS_FALSE);
    return result;
}

} // namespace

JSValue newPairIterator(Env *env, const QList<UrlRecord::FormPair> &pairs, int kind)
{
    auto *state = new PairIterState;
    state->pairs = pairs;
    state->kind = kind;
    return newInstanceOf(env->ctx, env->clsPairIter, state);
}

namespace {

// entries, keys and values, by magic in the arguments.
JSValue paramsIterMethod(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv, int magic)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    auto *state = paramsStateOf(ctx, thisVal, "iterator");
    if (!state)
        return JS_EXCEPTION;
    return newPairIterator(env, state->list, magic);
}

// [Symbol.iterator] is the entries method.
JSValue paramsIteratorMethod(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    return paramsIterMethod(ctx, thisVal, argc, argv, IterEntries);
}

} // namespace

bool installUrlGlobals(Env *env)
{
    JSContext *ctx = env->ctx;
    if (!registerClass(env, &env->clsUrl, "URL", finalizeUrl, markUrl)
        || !registerClass(env, &env->clsParams, "URLSearchParams", finalizeParams, markParams)
        || !registerClass(env, &env->clsPairIter, "PairIterator", finalizePairIter))
        return false;
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue object = JS_GetPropertyStr(ctx, global, "Object");
    JS_FreeValue(ctx, global);
    JSValue objectProto = JS_GetPropertyStr(ctx, object, "prototype");
    JS_FreeValue(ctx, object);
    if (JS_IsException(objectProto))
        return false;

    JSValue urlCtor = JS_UNDEFINED;
    bool ok = makeClass(env, env->clsUrl, "URL", objectProto, urlConstructor, 1, &urlCtor);
    JSValue proto = env->protos.value(env->clsUrl);
    ok = ok && defineAccessor(ctx, proto, "href", JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int, JSValueConst *, int, JSValueConst *) -> JSValue {
                 return urlGetter(c, t, 0, nullptr, UrlHref);
             }, 0, 0, 0, nullptr),
             JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int, JSValueConst *a, int, JSValueConst *) -> JSValue {
                 return urlSetter(c, t, 1, a, UrlHref);
             }, 1, 0, 0, nullptr),
             JS_PROP_C_W_E | JS_PROP_ENUMERABLE);
    const auto accessor = [&](const char *name, int magic, bool writable) {
        JSValue get = JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int, JSValueConst *, int m, JSValueConst *) -> JSValue {
            return urlGetter(c, t, 0, nullptr, m);
        }, 0, magic, 0, nullptr);
        if (!writable)
            return defineAccessor(ctx, proto, name, get, JS_UNDEFINED, JS_PROP_C_W_E | JS_PROP_ENUMERABLE);
        JSValue set = JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int, JSValueConst *a, int m, JSValueConst *) -> JSValue {
            return urlSetter(c, t, 1, a, m);
        }, 1, magic, 0, nullptr);
        return defineAccessor(ctx, proto, name, get, set, JS_PROP_C_W_E | JS_PROP_ENUMERABLE);
    };
    ok = ok && accessor("origin", UrlOrigin, false) && accessor("protocol", UrlProtocol, true)
        && accessor("username", UrlUsername, true) && accessor("password", UrlPassword, true)
        && accessor("host", UrlHost, true) && accessor("hostname", UrlHostname, true)
        && accessor("port", UrlPort, true) && accessor("pathname", UrlPathname, true)
        && accessor("search", UrlSearch, true) && accessor("hash", UrlHash, true);
    ok = ok && defineAccessor(ctx, proto, "searchParams", JS_NewCFunction(ctx, searchParamsGetter, "get searchParams", 0), JS_UNDEFINED,
             JS_PROP_C_W_E | JS_PROP_ENUMERABLE);
    ok = ok && defineMethod(ctx, proto, "toString", urlToStringFn, 0)
        && defineMethod(ctx, proto, "toJSON", urlToStringFn, 0);
    if (ok)
        ok = JS_DefinePropertyValueStr(ctx, urlCtor, "canParse", JS_NewCFunction(ctx, canParseStatic, "canParse", 1), JS_PROP_C_W_E) >= 0
            && JS_DefinePropertyValueStr(ctx, urlCtor, "parse", JS_NewCFunction(ctx, parseStatic, "parse", 1), JS_PROP_C_W_E) >= 0;
    ok = ok && defineGlobal(env, "URL", urlCtor, false);
    if (!ok)
        return false;

    // URLSearchParams.
    JSValue paramsCtor = JS_UNDEFINED;
    ok = makeClass(env, env->clsParams, "URLSearchParams", objectProto, paramsConstructor, 0, &paramsCtor);
    JSValue paramsProto = env->protos.value(env->clsParams);
    JSAtom iteratorAtom = JS_ATOM_NULL, atom = JS_ATOM_NULL;
    ok = ok && defineAccessor(ctx, paramsProto, "size", JS_NewCFunction(ctx, paramsSize, "get size", 0), JS_UNDEFINED, JS_PROP_C_W_E | JS_PROP_ENUMERABLE);
    ok = ok && defineMethod(ctx, paramsProto, "append", paramsAppend, 2)
        && defineMethod(ctx, paramsProto, "delete", paramsDelete, 1)
        && defineMethod(ctx, paramsProto, "get", paramsGet, 1)
        && defineMethod(ctx, paramsProto, "getAll", paramsGetAll, 1)
        && defineMethod(ctx, paramsProto, "has", paramsHas, 1)
        && defineMethod(ctx, paramsProto, "set", paramsSet, 2)
        && defineMethod(ctx, paramsProto, "sort", paramsSort, 0)
        && defineMethod(ctx, paramsProto, "toString", paramsToString, 0)
        && defineMethod(ctx, paramsProto, "forEach", paramsForEach, 1);
    if (ok) {
        const auto iterMethod = [ctx](int kind) -> JSValue {
            return JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int a, JSValueConst *v, int m, JSValueConst *) -> JSValue {
                return paramsIterMethod(c, t, a, v, m);
            }, 0, kind, 0, nullptr);
        };
        ok = JS_DefinePropertyValueStr(ctx, paramsProto, "entries", iterMethod(IterEntries), JS_PROP_C_W_E) >= 0
            && JS_DefinePropertyValueStr(ctx, paramsProto, "keys", iterMethod(IterKeys), JS_PROP_C_W_E) >= 0
            && JS_DefinePropertyValueStr(ctx, paramsProto, "values", iterMethod(IterValues), JS_PROP_C_W_E) >= 0
            && (atom = JS_ValueToAtom(ctx, env->symbolIterator), true)
            && JS_SetProperty(ctx, paramsProto, atom, iterMethod(IterEntries)) >= 0
            && (JS_FreeAtom(ctx, atom), true);
    }
    ok = ok && defineGlobal(env, "URLSearchParams", paramsCtor, false);
    if (!ok)
        return false;

    // The pair iterators, of %IteratorPrototype%.
    JSValue iterProto = JS_NewObjectProto(ctx, env->iteratorProto);
    if (JS_IsException(iterProto))
        return false;
    ok = JS_DefinePropertyValueStr(ctx, iterProto, "next", JS_NewCFunction(ctx, pairIterNext, "next", 0), JS_PROP_C_W_E) >= 0;
    env->protos.insert(env->clsPairIter, iterProto);
    JS_FreeValue(ctx, objectProto);
    return ok;
}

} // namespace WebApi
