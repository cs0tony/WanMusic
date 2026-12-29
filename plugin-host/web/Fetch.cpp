// SPDX-License-Identifier: Apache-2.0
#include "WebApiInternal.h"
#include "Utf8.h"

#include <QBuffer>
#include <QNetworkReply>

namespace WebApi {
namespace {

// --- header lists ----------------------------------------------------------------

// Only the immutable guard is enforced. It protects response headers returned by fetch.
enum Guard { GuardNone = 0, GuardRequest = 1, GuardResponse = 2, GuardImmutable = 3 };

struct HeadersState {
    QList<UrlRecord::FormPair> list;
    int guard = GuardNone;
    // The wrapper this->headers makes owns a heap state of its own; the
    // request or response reads the live state through it then.
    bool owned = true;

    QString get(const QString &name, bool *found = nullptr) const
    {
        QString joined;
        bool any = false;
        for (const auto &p : list) {
            if (p.first != name)
                continue;
            if (any)
                joined += QStringLiteral(", ");
            joined += p.second;
            any = true;
        }
        if (found)
            *found = any;
        return joined;
    }

    bool has(const QString &name) const
    {
        for (const auto &p : list)
            if (p.first == name)
                return true;
        return false;
    }

    // The sorted and combined list: every name once, values joined with
    // ", ", save set-cookie, which stays one per value.
    QList<UrlRecord::FormPair> sorted() const
    {
        QList<UrlRecord::FormPair> out = list;
        std::stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        QList<UrlRecord::FormPair> combined;
        for (const auto &p : out) {
            if (!combined.isEmpty() && combined.last().first == p.first && p.first != QLatin1String("set-cookie"))
                combined.last().second += QStringLiteral(", ") + p.second;
            else
                combined.append(p);
        }
        return combined;
    }
};

// An HTTP header name: an RFC 9110 token, lowercased.
bool isToken(const QString &s)
{
    if (s.isEmpty())
        return false;
    for (const QChar c : s) {
        const ushort u = c.unicode();
        const bool ok = (u >= '0' && u <= '9') || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z')
            || u == '!' || u == '#' || u == '$' || u == '%' || u == '&' || u == '\'' || u == '*'
            || u == '+' || u == '-' || u == '.' || u == '^' || u == '_' || u == '`' || u == '|' || u == '~';
        if (!ok)
            return false;
    }
    return true;
}

QString lowerAscii(const QString &s)
{
    QString out = s;
    for (QChar &c : out)
        if (c.unicode() >= 'A' && c.unicode() <= 'Z')
            c = QChar(c.unicode() | 0x20);
    return out;
}

// A validated header name. False with an exception pending when the argument
// was no ByteString, false with none when it was no token (the caller throws).
bool headerName(JSContext *ctx, JSValueConst v, QString *out)
{
    bool ok = true;
    const QString name = byteFromJS(ctx, v, &ok);
    if (!ok)
        return false;
    if (!isToken(name))
        return false;
    *out = lowerAscii(name);
    return true;
}

// A validated header value: trimmed of HTTP whitespace, and without NUL, CR
// or LF. False with an exception pending for a bad ByteString.
bool headerValue(JSContext *ctx, JSValueConst v, QString *out)
{
    bool ok = true;
    const QString raw = byteFromJS(ctx, v, &ok);
    if (!ok)
        return false;
    qsizetype start = 0, end = raw.size();
    while (start < end && QStringView(raw).mid(start, 1).at(0).unicode() == '\t'
        || start < end && (QStringView(raw).mid(start, 1).at(0).unicode() == '\n'
            || QStringView(raw).mid(start, 1).at(0).unicode() == '\r'
            || QStringView(raw).mid(start, 1).at(0).unicode() == ' '))
        ++start;
    while (end > start) {
        const ushort c = raw.at(end - 1).unicode();
        if (c != '\t' && c != '\n' && c != '\r' && c != ' ')
            break;
        --end;
    }
    const QString value = raw.mid(start, end - start);
    for (const QChar c : value) {
        const ushort u = c.unicode();
        if (u == 0 || u == '\n' || u == '\r')
            return false; // the caller throws
    }
    *out = value;
    return true;
}

HeadersState *headersStateOf(JSContext *ctx, JSValueConst thisVal, const char *method)
{
    Env *env = envOf(ctx);
    if (!env || JS_GetClassID(thisVal) != env->clsHeaders)
        return nullptr;
    return static_cast<HeadersState *>(JS_GetOpaque(thisVal, env->clsHeaders));
}

// The live headers of a request or response: the embedded state until
// this->headers has made the wrapper, the wrapper's heap state after.
HeadersState *headersOfState(HeadersState *embedded, JSValueConst headersObj)
{
    return JS_IsUndefined(headersObj) ? embedded
        : static_cast<HeadersState *>(opaqueOf(headersObj));
}

bool appendHeader(Env *env, HeadersState *h, const QString &name, const QString &value)
{
    if (h->guard == GuardImmutable) {
        throwTypeError(env->ctx, QStringLiteral("Headers are immutable"));
        return false;
    }
    h->list.append({ name, value });
    return true;
}

// "fill" a Headers object from init: a Headers, a sequence of pairs or a
// record.
bool fillHeaders(Env *env, HeadersState *h, JSValueConst init)
{
    JSContext *ctx = env->ctx;
    if (JS_IsUndefined(init) || JS_IsNull(init))
        return true;
    if (JS_GetClassID(init) == env->clsHeaders) {
        const auto *src = static_cast<const HeadersState *>(JS_GetOpaque(init, env->clsHeaders));
        if (!src)
            return true;
        for (const auto &p : src->list)
            if (!appendHeader(env, h, p.first, p.second))
                return false;
        return true;
    }
    if (JS_IsObject(init)) {
        const JSAtom iteratorAtom = JS_ValueToAtom(ctx, env->symbolIterator);
        const JSValue method = JS_GetProperty(ctx, init, iteratorAtom);
        JS_FreeAtom(ctx, iteratorAtom);
        if (JS_IsException(method))
            return false;
        const bool iterable = JS_IsFunction(ctx, method);
        JS_FreeValue(ctx, method);
        if (iterable) {
            return iterateJS(env, init, [&](JSValue pair) {
                int count = 0;
                QString name, value;
                bool ok = true;
                const bool pairOk = iterateJS(env, pair, [&](JSValue item) {
                    if (count == 0)
                        name = byteFromJS(ctx, item, &ok);
                    else if (count == 1)
                        value = byteFromJS(ctx, item, &ok);
                    count++;
                    return ok;
                });
                if (!pairOk)
                    return false;
                QString goodName, goodValue;
                if (count != 2) {
                    throwTypeError(ctx, QStringLiteral("Failed to construct 'Headers': Invalid value"));
                    return false;
                }
                if (!headerName(ctx, strToJS(ctx, name), &goodName) && !JS_HasException(ctx)) {
                    throwTypeError(ctx, QStringLiteral("Headers: '%1' is not a valid HTTP header field name.").arg(name));
                    return false;
                }
                if (!headerValue(ctx, strToJS(ctx, value), &goodValue) && !JS_HasException(ctx)) {
                    throwTypeError(ctx, QStringLiteral("Headers: '%1' is not a valid HTTP header field value.").arg(value));
                    return false;
                }
                if (JS_HasException(ctx))
                    return false;
                return appendHeader(env, h, goodName, goodValue);
            });
        }
        // The record: every own enumerable string key.
        JSPropertyEnum *props = nullptr;
        uint32_t count = 0;
        if (JS_GetOwnPropertyNames(ctx, &props, &count, init, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0)
            return false;
        for (uint32_t i = 0; i < count; ++i) {
            const JSAtom atom = props[i].atom;
            bool ok = true;
            const JSValue keyValue = JS_AtomToValue(ctx, atom);
            const QString rawName = byteFromJS(ctx, keyValue, &ok);
            JS_FreeValue(ctx, keyValue);
            const JSValue item = JS_GetProperty(ctx, init, atom);
            QString name, value;
            const bool nameOk = ok && headerName(ctx, strToJS(ctx, rawName), &name);
            if (!nameOk && !JS_HasException(ctx))
                throwTypeError(ctx, QStringLiteral("Headers: '%1' is not a valid HTTP header field name.").arg(rawName));
            const bool valueOk = nameOk && headerValue(ctx, item, &value);
            JS_FreeValue(ctx, item);
            if (!valueOk && nameOk && !JS_HasException(ctx))
                throwTypeError(ctx, QStringLiteral("Headers: invalid header value"));
            if (!nameOk || !valueOk) {
                for (uint32_t j = i; j < count; ++j)
                    JS_FreeAtom(ctx, props[j].atom);
                js_free_rt(JS_GetRuntime(ctx), props);
                return false;
            }
            if (!appendHeader(env, h, name, value)) {
                for (uint32_t j = i; j < count; ++j)
                    JS_FreeAtom(ctx, props[j].atom);
                js_free_rt(JS_GetRuntime(ctx), props);
                return false;
            }
        }
        for (uint32_t i = 0; i < count; ++i)
            JS_FreeAtom(ctx, props[i].atom);
        js_free_rt(JS_GetRuntime(ctx), props);
        return true;
    }
    throwTypeError(ctx, QStringLiteral("Failed to construct 'Headers': The provided value is not of type '(record<ByteString, ByteString> or sequence<sequence<ByteString>>)'."));
    return false;
}

// --- request and response --------------------------------------------------------

struct BodyState {
    QByteArray bytes; // the body, when it is bytes
    QString contentType; // what an extraction adds, empty for none
    bool null = true; // no body at all
    bool used = false;
};

struct RequestState {
    QString method = QStringLiteral("GET");
    UrlRecord url;
    HeadersState headers;
    BodyState body;
    JSValue signal = JS_UNDEFINED; // the signal the request follows
    JSValue ownSignal = JS_UNDEFINED; // this->signal, made on first read
    JSValue headersObj = JS_UNDEFINED; // this->headers, made on first read
    QString mode = QStringLiteral("cors"), credentials = QStringLiteral("same-origin"),
            cache = QStringLiteral("default"), redirect = QStringLiteral("follow"),
            referrerPolicy, integrity;
    bool keepalive = false;
};

struct ResponseState {
    QString type = QStringLiteral("default");
    QString url;
    bool redirected = false;
    int status = 200;
    QString statusText;
    HeadersState headers;
    BodyState body;
    JSValue headersObj = JS_UNDEFINED; // this->headers, made on first read
};

void finalizeHeaders(JSRuntime *, JSValue v)
{
    auto *state = static_cast<HeadersState *>(opaqueOf(v));
    if (state && state->owned)
        delete state;
}

void finalizeRequest(JSRuntime *rt, JSValue v)
{
    auto *state = static_cast<RequestState *>(opaqueOf(v));
    if (!state)
        return;
    JS_FreeValueRT(rt, state->signal);
    JS_FreeValueRT(rt, state->ownSignal);
    JS_FreeValueRT(rt, state->headersObj);
    state->signal = state->ownSignal = state->headersObj = JS_UNDEFINED;
    delete state;
}

void finalizeResponse(JSRuntime *rt, JSValue v)
{
    auto *state = static_cast<ResponseState *>(opaqueOf(v));
    if (!state)
        return;
    JS_FreeValueRT(rt, state->headersObj);
    state->headersObj = JS_UNDEFINED;
    delete state;
}

void markRequest(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    if (auto *state = static_cast<RequestState *>(opaqueOf(v))) {
        JS_MarkValue(rt, state->signal, mark);
        JS_MarkValue(rt, state->ownSignal, mark);
        JS_MarkValue(rt, state->headersObj, mark);
    }
}

void markResponse(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
    if (auto *state = static_cast<ResponseState *>(opaqueOf(v)))
        JS_MarkValue(rt, state->headersObj, mark);
}

// "extract" a body from a value: a string, an ArrayBuffer or view of one, a
// URLSearchParams, or null. Streams, Blob and FormData bodies are not here.
bool extractBody(Env *env, JSValueConst v, BodyState *out)
{
    JSContext *ctx = env->ctx;
    *out = BodyState();
    if (JS_IsNull(v) || JS_IsUndefined(v))
        return true;
    if (JS_IsString(v)) {
        bool ok = true;
        const QString text = strFromJS(ctx, v, &ok);
        if (!ok)
            return false;
        out->bytes = text.toUtf8();
        out->contentType = QStringLiteral("text/plain;charset=UTF-8");
        out->null = false;
        return true;
    }
    if (JS_IsObject(v)) {
        if (JS_GetClassID(v) == env->clsParams) {
            const auto *state = static_cast<const ParamsState *>(JS_GetOpaque(v, env->clsParams));
            if (state) {
                out->bytes = UrlRecord::formSerialize(state->list).toUtf8();
                out->contentType = QStringLiteral("application/x-www-form-urlencoded;charset=UTF-8");
                out->null = false;
                return true;
            }
        }
        size_t size = 0;
        if (uint8_t *bytes = JS_GetArrayBuffer(ctx, &size, v)) {
            out->bytes = QByteArray(reinterpret_cast<const char *>(bytes), qsizetype(size));
            out->null = false;
            return true;
        }
        JS_FreeValue(ctx, JS_GetException(ctx));
        size_t offset = 0, length = 0, element = 0;
        const JSValue buffer = JS_GetTypedArrayBuffer(ctx, v, &offset, &length, &element);
        if (!JS_IsException(buffer)) {
            size_t total = 0;
            if (uint8_t *bytes = JS_GetArrayBuffer(ctx, &total, buffer)) {
                out->bytes = QByteArray(reinterpret_cast<const char *>(bytes + offset), qsizetype(length));
                out->null = false;
                JS_FreeValue(ctx, buffer);
                return true;
            }
        }
        JS_FreeValue(ctx, buffer);
        JS_FreeValue(ctx, JS_GetException(ctx));
        throwTypeError(ctx, QStringLiteral("A body of this type is not supported"));
        return false;
    }
    bool ok = true;
    const QString text = strFromJS(ctx, v, &ok);
    if (!ok)
        return false;
    out->bytes = text.toUtf8();
    out->contentType = QStringLiteral("text/plain;charset=UTF-8");
    out->null = false;
    return true;
}

// Applies the init dictionary to the request, as the Request constructor's
// steps do. Everything before it (the URL, or the taken-over request) is set.
bool applyRequestInit(Env *env, RequestState *rq, JSValueConst init)
{
    JSContext *ctx = env->ctx;
    if (JS_IsNull(init) || JS_IsUndefined(init))
        return true;
    if (!JS_IsObject(init)) {
        throwTypeError(ctx, QStringLiteral("Failed to construct 'Request': The provided value is not of type 'RequestInit'."));
        return false;
    }
    const auto strMember = [&](const char *name, QString *dst) -> bool {
        JSValue v = JS_GetPropertyStr(ctx, init, name);
        if (JS_IsUndefined(v)) {
            JS_FreeValue(ctx, v);
            return true;
        }
        bool ok = true;
        *dst = strFromJS(ctx, v, &ok);
        JS_FreeValue(ctx, v);
        return ok;
    };
    {
        // The method: a token, uppercased unless it is PATCH.
        JSValue v = JS_GetPropertyStr(ctx, init, "method");
        if (!JS_IsUndefined(v)) {
            bool ok = true;
            const QString method = byteFromJS(ctx, v, &ok);
            JS_FreeValue(ctx, v);
            if (!ok)
                return false;
            if (!isToken(method)) {
                throwTypeError(ctx, QStringLiteral("'%1' is not a valid HTTP method.").arg(method));
                return false;
            }
            const QString upper = method.toUpper();
            if (upper == QLatin1String("CONNECT") || upper == QLatin1String("TRACE") || upper == QLatin1String("TRACK")) {
                throwTypeError(ctx, QStringLiteral("'%1' HTTP method is unsupported.").arg(method));
                return false;
            }
            rq->method = upper == QLatin1String("PATCH") ? method : upper;
        } else {
            JS_FreeValue(ctx, v);
        }
    }
    if (!strMember("mode", &rq->mode) || !strMember("credentials", &rq->credentials)
        || !strMember("cache", &rq->cache) || !strMember("referrerPolicy", &rq->referrerPolicy)
        || !strMember("integrity", &rq->integrity) || !strMember("redirect", &rq->redirect))
        return false;
    if (rq->redirect != QLatin1String("follow") && rq->redirect != QLatin1String("error")
        && rq->redirect != QLatin1String("manual")) {
        throwTypeError(ctx, QStringLiteral("Failed to construct 'Request': The provided value '%1' is not a valid enum value of type RequestRedirect.").arg(rq->redirect));
        return false;
    }
    {
        JSValue v = JS_GetPropertyStr(ctx, init, "keepalive");
        if (!JS_IsUndefined(v))
            rq->keepalive = JS_ToBool(ctx, v) > 0;
        JS_FreeValue(ctx, v);
    }
    {
        JSValue v = JS_GetPropertyStr(ctx, init, "window");
        const bool bad = !JS_IsUndefined(v) && !JS_IsNull(v);
        JS_FreeValue(ctx, v);
        if (bad) {
            throwTypeError(ctx, QStringLiteral("Failed to construct 'Request': 'window' can only be null."));
            return false;
        }
    }
    {
        JSValue v = JS_GetPropertyStr(ctx, init, "signal");
        if (!JS_IsUndefined(v)) {
            if (JS_IsNull(v)) {
                JS_FreeValue(ctx, rq->signal);
                rq->signal = JS_UNDEFINED;
            } else if (signalOf(ctx, v)) {
                JS_FreeValue(ctx, rq->signal);
                rq->signal = JS_DupValue(ctx, v);
                JS_FreeValue(ctx, v);
            } else {
                JS_FreeValue(ctx, v);
                throwTypeError(ctx, QStringLiteral("Failed to construct 'Request': member signal is not of type AbortSignal."));
                return false;
            }
        } else {
            JS_FreeValue(ctx, v);
        }
    }
    {
        JSValue v = JS_GetPropertyStr(ctx, init, "headers");
        if (!JS_IsUndefined(v)) {
            rq->headers = HeadersState();
            rq->headers.guard = GuardRequest;
            const bool filled = fillHeaders(env, &rq->headers, v);
            JS_FreeValue(ctx, v);
            if (!filled)
                return false;
        } else {
            JS_FreeValue(ctx, v);
        }
    }
    {
        JSValue v = JS_GetPropertyStr(ctx, init, "body");
        const bool hasBody = !JS_IsNull(v) && !JS_IsUndefined(v);
        if (hasBody) {
            if (rq->method == QLatin1String("GET") || rq->method == QLatin1String("HEAD")) {
                JS_FreeValue(ctx, v);
                throwTypeError(ctx, QStringLiteral("Request with GET/HEAD method cannot have body."));
                return false;
            }
            const bool extracted = extractBody(env, v, &rq->body);
            JS_FreeValue(ctx, v);
            if (!extracted)
                return false;
            if (!rq->body.contentType.isEmpty() && !rq->headers.has(QStringLiteral("content-type")))
                rq->headers.list.append({ QStringLiteral("content-type"), rq->body.contentType });
        } else {
            // null leaves the request without a body.
            rq->body = BodyState();
            rq->body.null = true;
            JS_FreeValue(ctx, v);
        }
    }
    return true;
}

// The scratch state of a failed request build or fetch: its JS references
// go back while the context lives, or a request's signal would keep a
// refcount the collector never sees.
void freeRequestScratch(JSContext *ctx, RequestState *rq)
{
    JS_FreeValue(ctx, rq->signal);
    JS_FreeValue(ctx, rq->ownSignal);
    JS_FreeValue(ctx, rq->headersObj);
    delete rq;
}

// The shared steps of the Request constructor and fetch(input, init).
bool buildRequest(Env *env, JSValueConst input, JSValueConst init, bool forFetch, RequestState **out)
{
    JSContext *ctx = env->ctx;
    auto *rq = new RequestState;
    *out = rq;
    if (JS_GetClassID(input) == env->clsRequest) {
        // A request taken over: its body must be unused, and the source
        // reports itself used after.
        const auto *src = static_cast<const RequestState *>(JS_GetOpaque(input, env->clsRequest));
        if (!src)
            return false;
        *rq = *src;
        rq->signal = JS_DupValue(ctx, src->signal);
        rq->ownSignal = JS_UNDEFINED;
        // A taken-over request gets its own headers: the live state copies
        // over, and no wrapper of the source's is shared or taken over.
        rq->headersObj = JS_UNDEFINED;
        rq->headers = *headersOfState(&const_cast<RequestState *>(src)->headers, src->headersObj);
        if (!rq->body.null && (src->body.used)) {
            throwTypeError(ctx, QStringLiteral("Cannot construct a Request with a Request object that has already been used."));
            return false;
        }
        // The copy owns the bytes now; the source is used.
        *const_cast<BodyState *>(&src->body) = BodyState { QByteArray(), QString(), false, true };
        const bool applied = applyRequestInit(env, rq, init);
        return applied;
    }
    bool ok = true;
    const QString urlString = strFromJS(ctx, input, &ok);
    if (!ok)
        return false;
    if (!UrlRecord::parse(urlString, nullptr, &rq->url)) {
        throwTypeError(ctx, QStringLiteral("Failed to parse URL from %1").arg(urlString));
        return false;
    }
    if (!rq->url.username.isEmpty() || !rq->url.password.isEmpty()) {
        throwTypeError(ctx, QStringLiteral("Request cannot be constructed from a URL that includes credentials: %1").arg(urlString));
        return false;
    }
    return applyRequestInit(env, rq, init);
}

JSValue requestConstructor(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    if (argc < 1)
        return throwTypeError(ctx, QStringLiteral("Failed to construct 'Request': 1 argument required, but only 0 present."));
    RequestState *rq = nullptr;
    if (!buildRequest(env, argAt(argc, argv, 0), argAt(argc, argv, 1), false, &rq)) {
        freeRequestScratch(ctx, rq);
        return JS_EXCEPTION;
    }
    return newInstanceOf(ctx, env->clsRequest, rq);
}

// --- body consumption ------------------------------------------------------------

enum Consume { ConsumeText = 0, ConsumeJson, ConsumeArrayBuffer, ConsumeBytes };

JSValue consumeBody(Env *env, BodyState *body, int kind)
{
    JSContext *ctx = env->ctx;
    if (body->used) {
        JSValue funcs[2];
        const JSValue promise = newPromise(ctx, funcs);
        if (JS_IsException(promise))
            return JS_EXCEPTION;
        rejectTypeError(ctx, funcs, QStringLiteral("Body is unusable: Body has already been read"));
        return promise;
    }
    body->used = true;
    JSValue funcs[2];
    const JSValue promise = newPromise(ctx, funcs);
    if (JS_IsException(promise))
        return JS_EXCEPTION;
    // A null body reads as the empty body: "" for text, a SyntaxError for
    // json, an empty buffer for the rest.
    QByteArray data = body->null ? QByteArray() : body->bytes;
    if (kind == ConsumeText || kind == ConsumeJson) {
        // UTF-8 decode without BOM: every maximal subpart of an ill-formed
        // sequence is one U+FFFD.
        if (data.size() >= 3 && uchar(data.at(0)) == 0xEF && uchar(data.at(1)) == 0xBB && uchar(data.at(2)) == 0xBF)
            data = data.mid(3);
        if (kind == ConsumeText) {
            settlePromise(ctx, funcs, strToJS(ctx, UrlRecord::utf8Decode(data)), false);
            return promise;
        }
        const JSValue parsed = JS_ParseJSON(ctx, data.constData(), data.size(), "<body>");
        if (JS_IsException(parsed)) {
            const JSValue reason = JS_GetException(ctx);
            settlePromise(ctx, funcs, reason, true);
            return promise;
        }
        settlePromise(ctx, funcs, parsed, false);
        return promise;
    }
    const JSValue buffer = JS_NewArrayBufferCopy(ctx, reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size()));
    if (JS_IsException(buffer)) {
        settlePromise(ctx, funcs, buffer, true);
        return promise;
    }
    if (kind == ConsumeArrayBuffer) {
        settlePromise(ctx, funcs, buffer, false);
        return promise;
    }
    // bytes(): a Uint8Array over its own copy.
    const JSValue view = JS_NewUint8ArrayCopy(ctx, reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size()));
    JS_FreeValue(ctx, buffer);
    settlePromise(ctx, funcs, view, false);
    return promise;
}

JSValue bodyGetter(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
    // Without streams a body is never a stream; the deviation is documented.
    return JS_NULL;
}

JSValue bodyUsedGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    if (JS_GetClassID(thisVal) == env->clsRequest) {
        const auto *rq = static_cast<const RequestState *>(JS_GetOpaque(thisVal, env->clsRequest));
        return JS_NewBool(ctx, rq && rq->body.used);
    }
    const auto *res = static_cast<const ResponseState *>(JS_GetOpaque(thisVal, env->clsResponse));
    return JS_NewBool(ctx, res && res->body.used);
}

JSValue consumeFn(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int kind)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    if (JS_GetClassID(thisVal) == env->clsRequest) {
        auto *rq = static_cast<RequestState *>(JS_GetOpaque(thisVal, env->clsRequest));
        if (!rq)
            return JS_EXCEPTION;
        return consumeBody(env, &rq->body, kind);
    }
    auto *res = static_cast<ResponseState *>(JS_GetOpaque(thisVal, env->clsResponse));
    if (!res)
        return JS_EXCEPTION;
    return consumeBody(env, &res->body, kind);
}

JSValue cloneFn(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    if (JS_GetClassID(thisVal) == env->clsRequest) {
        const auto *rq = static_cast<const RequestState *>(JS_GetOpaque(thisVal, env->clsRequest));
        if (!rq)
            return JS_EXCEPTION;
        if (rq->body.used)
            return throwTypeError(ctx, QStringLiteral("Request.clone: Body has already been consumed."));
        auto *copy = new RequestState(*rq);
        copy->signal = JS_DupValue(ctx, rq->signal);
        copy->ownSignal = JS_UNDEFINED;
        // A clone gets its own headers: the current state copies over, and
        // no wrapper of the original's is shared or taken over.
        copy->headersObj = JS_UNDEFINED;
        copy->headers = *headersOfState(&const_cast<RequestState *>(rq)->headers, rq->headersObj);
        return newInstanceOf(ctx, env->clsRequest, copy);
    }
    const auto *res = static_cast<const ResponseState *>(JS_GetOpaque(thisVal, env->clsResponse));
    if (!res)
        return JS_EXCEPTION;
    if (res->body.used)
        return throwTypeError(ctx, QStringLiteral("Response.clone: Body has already been consumed."));
    auto *copy = new ResponseState(*res);
    copy->headersObj = JS_UNDEFINED;
    copy->headers = *headersOfState(&const_cast<ResponseState *>(res)->headers, res->headersObj);
    return newInstanceOf(ctx, env->clsResponse, copy);
}

// --- Headers ---------------------------------------------------------------------

JSValue headersConstructor(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    auto *state = new HeadersState;
    if (!fillHeaders(env, state, argAt(argc, argv, 0))) {
        delete state;
        return JS_EXCEPTION;
    }
    return newInstanceOf(ctx, env->clsHeaders, state);
}

// The Headers methods, by magic: get, has, append, delete, set, getSetCookie.
JSValue headersFn(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv, int magic)
{
    Env *env = envOf(ctx);
    auto *h = env ? headersStateOf(ctx, thisVal, "Headers method") : nullptr;
    if (!h || !env)
        return JS_EXCEPTION;
    QString name;
    if (magic != 5) {
        const bool ok = headerName(ctx, argv[0], &name);
        if (!ok && !JS_HasException(ctx))
            throwTypeError(ctx, QStringLiteral("Headers: invalid header name"));
        if (!ok)
            return JS_EXCEPTION;
    }
    switch (magic) {
    case 0: { // get
        bool found = false;
        const QString value = h->get(name, &found);
        return found ? strToJS(ctx, value) : JS_NULL;
    }
    case 1: // has
        return h->has(name) ? JS_TRUE : JS_FALSE;
    case 2: { // append
        QString value;
        if (argc < 2) {
            throwTypeError(ctx, QStringLiteral("Failed to execute 'append' on 'Headers': 2 arguments required"));
            return JS_EXCEPTION;
        }
        if (!headerValue(ctx, argv[1], &value) && !JS_HasException(ctx))
            throwTypeError(ctx, QStringLiteral("Headers: invalid header value"));
        if (JS_HasException(ctx))
            return JS_EXCEPTION;
        return appendHeader(env, h, name, value) ? JS_UNDEFINED : JS_EXCEPTION;
    }
    case 3: { // delete
        if (h->guard == GuardImmutable) {
            throwTypeError(ctx, QStringLiteral("Headers are immutable"));
            return JS_EXCEPTION;
        }
        h->list.removeIf([&name](const UrlRecord::FormPair &p) { return p.first == name; });
        return JS_UNDEFINED;
    }
    case 4: { // set
        QString value;
        if (argc < 2) {
            throwTypeError(ctx, QStringLiteral("Failed to execute 'set' on 'Headers': 2 arguments required"));
            return JS_EXCEPTION;
        }
        if (!headerValue(ctx, argv[1], &value) && !JS_HasException(ctx))
            throwTypeError(ctx, QStringLiteral("Headers: invalid header value"));
        if (JS_HasException(ctx))
            return JS_EXCEPTION;
        if (h->guard == GuardImmutable) {
            throwTypeError(ctx, QStringLiteral("Headers are immutable"));
            return JS_EXCEPTION;
        }
        bool found = false;
        QList<UrlRecord::FormPair> kept;
        for (const auto &p : std::as_const(h->list)) {
            if (p.first != name) {
                kept.append(p);
            } else if (!found) {
                found = true;
                kept.append({ name, value });
            }
        }
        if (!found)
            kept.append({ name, value });
        h->list = kept;
        return JS_UNDEFINED;
    }
    default: { // getSetCookie
        const JSValue array = JS_NewArray(ctx);
        uint32_t at = 0;
        for (const auto &p : h->list)
            if (p.first == QLatin1String("set-cookie"))
                JS_SetPropertyUint32(ctx, array, at++, strToJS(ctx, p.second));
        return array;
    }
    }
}

JSValue headersForEach(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    auto *h = env ? headersStateOf(ctx, thisVal, "forEach") : nullptr;
    if (!h || !env)
        return JS_EXCEPTION;
    if (argc < 1 || !JS_IsFunction(ctx, argv[0]))
        return throwTypeError(ctx, QStringLiteral("Failed to execute 'forEach' on 'Headers': The callback provided as parameter 1 is not a function."));
    for (const auto &p : h->sorted()) {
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

JSValue headersIterMethod(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int magic)
{
    Env *env = envOf(ctx);
    auto *h = env ? headersStateOf(ctx, thisVal, "iterator") : nullptr;
    if (!h || !env)
        return JS_EXCEPTION;
    return newPairIterator(env, h->sorted(), magic);
}

// --- Response --------------------------------------------------------------------

bool nullBodyStatus(int status) { return status == 204 || status == 205 || status == 304; }

// "initialize a response" from init and an extracted body.
bool initResponse(Env *env, ResponseState *res, JSValueConst init, const BodyState *body)
{
    JSContext *ctx = env->ctx;
    res->status = 200;
    res->type = QStringLiteral("default");
    if (!JS_IsNull(init) && !JS_IsUndefined(init)) {
        if (!JS_IsObject(init)) {
            throwTypeError(ctx, QStringLiteral("Failed to construct 'Response': The provided value is not of type 'ResponseInit'."));
            return false;
        }
        JSValue v = JS_GetPropertyStr(ctx, init, "status");
        if (!JS_IsUndefined(v)) {
            double n = 0;
            const int conv = JS_ToFloat64(ctx, &n, v);
            JS_FreeValue(ctx, v);
            if (conv < 0)
                return false;
            if (!(n >= 0 && n <= 65535))
                n = 0;
            res->status = int(n);
        } else {
            JS_FreeValue(ctx, v);
        }
        v = JS_GetPropertyStr(ctx, init, "statusText");
        if (!JS_IsUndefined(v)) {
            bool ok = true;
            res->statusText = byteFromJS(ctx, v, &ok);
            JS_FreeValue(ctx, v);
            if (!ok)
                return false;
            for (const QChar c : std::as_const(res->statusText)) {
                const ushort u = c.unicode();
                if (u != '\t' && (u < 0x20 || u == 0x7F)) {
                    throwTypeError(ctx, QStringLiteral("Failed to construct 'Response': Invalid statusText"));
                    return false;
                }
            }
        } else {
            JS_FreeValue(ctx, v);
        }
        v = JS_GetPropertyStr(ctx, init, "headers");
        const bool filled = fillHeaders(env, &res->headers, v);
        JS_FreeValue(ctx, v);
        if (!filled)
            return false;
    }
    if (res->status < 200 || res->status > 599) {
        throwRangeError(ctx, QStringLiteral("Failed to construct 'Response': The status provided (%1) is outside the range [200, 599].").arg(res->status));
        return false;
    }
    if (body) {
        if (nullBodyStatus(res->status)) {
            throwTypeError(ctx, QStringLiteral("Response with null body status cannot have body"));
            return false;
        }
        res->body = *body;
        if (!res->body.contentType.isEmpty() && !res->headers.has(QStringLiteral("content-type")))
            res->headers.list.append({ QStringLiteral("content-type"), res->body.contentType });
    } else {
        res->body = BodyState();
        res->body.null = true;
    }
    return true;
}

JSValue responseConstructor(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    auto *res = new ResponseState;
    BodyState body;
    const bool hasBody = !JS_IsNull(argAt(argc, argv, 0)) && !JS_IsUndefined(argAt(argc, argv, 0));
    if (hasBody && !extractBody(env, argAt(argc, argv, 0), &body)) {
        delete res;
        return JS_EXCEPTION;
    }
    if (!initResponse(env, res, argAt(argc, argv, 1), hasBody ? &body : nullptr)) {
        delete res;
        return JS_EXCEPTION;
    }
    return newInstanceOf(ctx, env->clsResponse, res);
}

JSValue responseErrorStatic(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    auto *res = new ResponseState;
    res->type = QStringLiteral("error");
    res->status = 0;
    res->headers.guard = GuardImmutable;
    return newInstanceOf(ctx, env->clsResponse, res);
}

JSValue responseJsonStatic(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    const JSValue text = JS_JSONStringify(ctx, argv[0], JS_UNDEFINED, JS_UNDEFINED);
    if (JS_IsException(text))
        return JS_EXCEPTION;
    bool ok = true;
    const QString body = strFromJS(ctx, text, &ok);
    JS_FreeValue(ctx, text);
    if (!ok)
        return JS_EXCEPTION;
    auto *res = new ResponseState;
    BodyState parsed;
    parsed.bytes = body.toUtf8();
    parsed.contentType = QStringLiteral("application/json");
    parsed.null = false;
    if (!initResponse(env, res, argAt(argc, argv, 1), &parsed)) {
        delete res;
        return JS_EXCEPTION;
    }
    return newInstanceOf(ctx, env->clsResponse, res);
}

JSValue responseRedirectStatic(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    UrlRecord parsed;
    bool ok = true;
    const QString urlString = strFromJS(ctx, argAt(argc, argv, 0), &ok);
    if (!ok || !UrlRecord::parse(urlString, nullptr, &parsed)) {
        if (JS_HasException(ctx))
            JS_FreeValue(ctx, JS_GetException(ctx));
        throwTypeError(ctx, QStringLiteral("Failed to execute 'redirect' on 'Response': Invalid URL"));
        return JS_EXCEPTION;
    }
    int status = 302;
    if (!JS_IsUndefined(argAt(argc, argv, 1))) {
        double n = 0;
        if (JS_ToFloat64(ctx, &n, argAt(argc, argv, 1)) < 0)
            return JS_EXCEPTION;
        status = int(n);
    }
    if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308) {
        throwRangeError(ctx, QStringLiteral("Failed to execute 'redirect' on 'Response': Invalid status code"));
        return JS_EXCEPTION;
    }
    auto *res = new ResponseState;
    res->status = status;
    res->headers.guard = GuardImmutable;
    res->headers.list.append({ QStringLiteral("location"), parsed.href() });
    res->body.null = true;
    return newInstanceOf(ctx, env->clsResponse, res);
}

// The response getters: type, url, redirected, status, ok, statusText, headers.
enum { ResType = 0, ResUrl, ResRedirected, ResStatus, ResOk, ResStatusText, ResHeaders };

JSValue responseGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int magic)
{
    Env *env = envOf(ctx);
    const auto *res = env ? static_cast<const ResponseState *>(JS_GetOpaque(thisVal, env->clsResponse)) : nullptr;
    if (!res || !env)
        return JS_EXCEPTION;
    switch (magic) {
    case ResType: return strToJS(ctx, res->type);
    case ResUrl: return strToJS(ctx, res->url);
    case ResRedirected: return JS_NewBool(ctx, res->redirected);
    case ResStatus: return JS_NewInt32(ctx, res->status);
    case ResOk: return JS_NewBool(ctx, res->status >= 200 && res->status <= 299);
    case ResStatusText: return strToJS(ctx, res->statusText);
    default: {
        // The headers attribute is one object for the life of the response.
        // The state moves to the heap and the wrapper owns it, so the object
        // stays safe past the response's own death; the response reads the
        // live state back through it.
        if (JS_IsUndefined(res->headersObj)) {
            auto *moved = new HeadersState(std::move(const_cast<ResponseState *>(res)->headers));
            const_cast<ResponseState *>(res)->headers = HeadersState();
            const_cast<ResponseState *>(res)->headersObj =
                newInstanceOf(ctx, env->clsHeaders, moved);
        }
        return JS_DupValue(ctx, res->headersObj);
    }
    }
}

// The request getters: method, url, headers, redirect, signal.
enum { ReqMethod = 0, ReqUrl, ReqHeaders, ReqRedirect, ReqSignal };

JSValue requestGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int magic)
{
    Env *env = envOf(ctx);
    const auto *rq = env ? static_cast<const RequestState *>(JS_GetOpaque(thisVal, env->clsRequest)) : nullptr;
    if (!rq || !env)
        return JS_EXCEPTION;
    switch (magic) {
    case ReqMethod: return strToJS(ctx, rq->method);
    case ReqUrl: return strToJS(ctx, rq->url.href());
    case ReqRedirect: return strToJS(ctx, rq->redirect);
    case ReqSignal: {
        if (!JS_IsUndefined(rq->ownSignal))
            return JS_DupValue(ctx, rq->ownSignal);
        if (!JS_IsUndefined(rq->signal)) {
            // The signal attribute follows the request's signal.
            auto *signal = new SignalState;
            signal->onabort = JS_NULL;
            const JSValue obj = newInstanceOf(ctx, env->clsSignal, signal);
            if (JS_IsException(obj))
                return obj;
            auto *mutableRq = const_cast<RequestState *>(rq);
            mutableRq->ownSignal = JS_DupValue(ctx, obj);
            const SignalState *source = signalOf(ctx, rq->signal);
            if (source) {
                if (source->aborted) {
                    signal->aborted = true;
                    signal->reason = JS_DupValue(ctx, source->reason);
                } else {
                    // The dependent object rides as the algorithm's self, so
                    // the hold is declared to the collector.
                    const_cast<SignalState *>(source)->addAlgorithm([](JSContext *abortCtx, JSValueConst self, JSValue reason) {
                        if (SignalState *state = signalOf(abortCtx, self)) {
                            state->aborted = true;
                            state->reason = JS_DupValue(abortCtx, reason);
                        }
                        return true;
                    }, JS_DupValue(ctx, obj));
                }
            }
            return obj;
        }
        auto *signal = new SignalState;
        signal->onabort = JS_NULL;
        const JSValue obj = newInstanceOf(ctx, env->clsSignal, signal);
        if (JS_IsException(obj))
            return obj;
        const_cast<RequestState *>(rq)->ownSignal = JS_DupValue(ctx, obj);
        return obj;
    }
    default: {
        // One headers object for the life of the request. The state moves to
        // the heap and the wrapper owns it, so the object stays safe past
        // the request's own death; the request reads the live state back
        // through it.
        if (JS_IsUndefined(rq->headersObj)) {
            auto *moved = new HeadersState(std::move(const_cast<RequestState *>(rq)->headers));
            const_cast<RequestState *>(rq)->headers = HeadersState();
            const_cast<RequestState *>(rq)->headersObj =
                newInstanceOf(ctx, env->clsHeaders, moved);
        }
        return JS_DupValue(ctx, rq->headersObj);
    }
    }
}

// --- fetch -----------------------------------------------------------------------

// The hosts fetch may reach: exact names, "*.domain" for the subdomains
// under one, or "*" for anything, all case-insensitive, as AllowHosts does.
bool hostAllowed(const QStringList &allow, const QString &host)
{
    const QString lower = lowerAscii(host);
    bool any = false, matched = false;
    for (const QString &entry : allow) {
        const QString pattern = lowerAscii(entry);
        if (pattern == QLatin1String("*"))
            any = true;
        else if (pattern.startsWith(QLatin1String("*."))) {
            if (lower.endsWith(pattern.mid(1)))
                matched = true;
        } else if (pattern == lower)
            matched = true;
    }
    return any || matched;
}

bool forbiddenRequestHeader(const QString &name)
{
    return name == QLatin1String("host") || name == QLatin1String("connection")
        || name == QLatin1String("content-length") || name == QLatin1String("transfer-encoding")
        || name.startsWith(QLatin1String("proxy-"));
}

// Rejects the fetch's promise with a TypeError of the message.
void fetchFail(FetchJob *job, const QString &message)
{
    throwTypeError(job->env->ctx, message);
    const JSValue reason = JS_GetException(job->env->ctx);
    job->settle(reason, true);
}

// Sends one hop of the fetch. The reply's finished signal runs the rest.
void sendHop(FetchJob *job)
{
    Env *env = job->env;
    QNetworkRequest request;
    QString href = job->url.href();
    const qsizetype hashAt = href.indexOf('#');
    if (hashAt >= 0)
        href.truncate(hashAt);
    request.setUrl(QUrl(href, QUrl::StrictMode));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    bool hasAccept = false;
    for (const auto &h : std::as_const(job->headers)) {
        if (forbiddenRequestHeader(h.first))
            continue;
        if (h.first == QLatin1String("accept"))
            hasAccept = true;
        request.setRawHeader(h.first.toUtf8(), h.second.toUtf8());
    }
    if (!hasAccept)
        request.setRawHeader("Accept", "*/*");
    if (!job->bodyType.isEmpty() && !request.hasRawHeader("Content-Type"))
        request.setRawHeader("Content-Type", job->bodyType.toUtf8());
    // Qt's HTTP/1 writer treats a POST without an upload device and with a
    // query in the URL as form data: it strips the query from the request
    // line, moves it into the body and injects a form Content-Type
    // (QHttpNetworkRequestPrivate::header). A fetch must keep the query in
    // the URL, so every body-ful method goes out with a device, empty or not.
    // Qt injects that form Content-Type (and warns) whenever a POST carries
    // a query or a body and none was set; setting the very value Qt would
    // add keeps the wire identical and silences the warning.
    if (job->method == QLatin1String("POST") && !request.hasRawHeader("Content-Type")
        && (!job->body.isEmpty() || job->url.hasQuery)) {
        request.setRawHeader("Content-Type", "application/x-www-form-urlencoded");
    }
    QBuffer *bodyBuffer = nullptr;
    if (job->method != QLatin1String("GET") && job->method != QLatin1String("HEAD")) {
        bodyBuffer = new QBuffer(&job->body);
        bodyBuffer->open(QIODevice::ReadOnly);
    }
    QNetworkReply *reply = env->manager.sendCustomRequest(request, job->method.toUtf8(), bodyBuffer);
    if (bodyBuffer)
        bodyBuffer->deleteLater();
    if (!reply) {
        fetchFail(job, QStringLiteral("fetch failed"));
        return;
    }
    job->reply = reply;
    QObject::connect(reply, &QNetworkReply::finished, reply, [job] { FetchJob::finished(job); });
}

} // namespace

void FetchJob::stop()
{
    if (reply) {
        // Keep Qt's cancellation channel to the network backend connected.
        QObject::disconnect(reply, &QNetworkReply::finished, reply, nullptr);
        reply->abort();
        reply->deleteLater();
        reply = nullptr;
    }
    done = true;
}

void FetchJob::settle(JSValue arg, bool rejected)
{
    if (done)
        return;
    done = true;
    if (reply) {
        reply->disconnect();
        reply->deleteLater();
        reply = nullptr;
    }
    if (env) {
        env->fetches.remove(this);
        if (!JS_IsUndefined(signal)) {
            if (SignalState *s = signalOf(env->ctx, signal))
                s->removeAlgorithm(abortId);
            JS_FreeValue(env->ctx, signal);
            signal = JS_UNDEFINED;
        }
        QScopedValueRollback<int> scope(env->requestKey, requestKey);
        settlePromise(env->ctx, funcs, arg, rejected);
    } else {
        JS_FreeValue(env->ctx, arg);
    }
}

void FetchJob::fail(FetchJob *job, const QString &message) { fetchFail(job, message); }

void FetchJob::finished(FetchJob *job)
{
    QNetworkReply *reply = job->reply;
    if (!reply || job->done || job->aborting)
        return;
    Env *env = job->env;
    JSContext *ctx = env->ctx;
    job->reply = nullptr;
    reply->deleteLater();
    if (env->shuttingDown)
        return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 0) {
        // No HTTP status: the connection failed before any response.
        fetchFail(job, QStringLiteral("fetch failed"));
        return;
    }
    // Qt does not surface Location through header(); the raw header is the way.
    const QByteArray location = reply->rawHeader("Location");
    const bool redirectStatus = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
    if (redirectStatus && !location.isEmpty()) {
        // The next hop: resolved against this one, checked like the first.
        UrlRecord next;
        const bool parsed = UrlRecord::parse(QString::fromUtf8(location), &job->url, &next);
        const bool schemeOk = parsed && (next.scheme == QLatin1String("http") || next.scheme == QLatin1String("https"));
        if (!schemeOk || !hostAllowed(env->options.allowHosts, next.host)) {
            fetchFail(job, QStringLiteral("fetch failed"));
            return;
        }
        if (++job->redirects > 10) {
            fetchFail(job, QStringLiteral("fetch failed"));
            return;
        }
        if (status == 303 || ((status == 301 || status == 302) && job->method != QLatin1String("HEAD"))) {
            // These switch to GET and drop the body.
            job->method = QStringLiteral("GET");
            job->body.clear();
        }
        job->url = next;
        reply->disconnect();
        sendHop(job);
        return;
    }
    // The response itself.
    auto *res = new ResponseState;
    res->type = QStringLiteral("basic");
    res->status = status;
    res->statusText = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString();
    res->redirected = job->redirects > 0;
    QString href = job->url.href();
    const qsizetype hashAt = href.indexOf('#');
    if (hashAt >= 0)
        href.truncate(hashAt);
    res->url = href;
    res->headers.guard = GuardImmutable;
    const auto rawPairs = reply->rawHeaderPairs();
    for (const auto &pair : rawPairs)
        res->headers.list.append({ lowerAscii(QString::fromLatin1(pair.first)), QString::fromLatin1(pair.second) });
    if (job->method == QLatin1String("HEAD") || nullBodyStatus(status)) {
        res->body.null = true;
    } else {
        const QByteArray body = reply->readAll();
        const qint64 announced = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        if (announced > env->options.maxBodyBytes || body.size() > env->options.maxBodyBytes) {
            delete res;
            fetchFail(job, QStringLiteral("fetch failed"));
            return;
        }
        res->body.bytes = body;
        res->body.null = false;
    }
    const JSValue response = newInstanceOf(ctx, env->clsResponse, res);
    if (JS_IsException(response)) {
        delete res;
        job->settle(response, true);
        return;
    }
    job->settle(response, false);
}

namespace {

JSValue fetchFn(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    JSValue funcs[2];
    const JSValue promise = newPromise(ctx, funcs);
    if (JS_IsException(promise))
        return JS_EXCEPTION;
    RequestState *rq = nullptr;
    if (!buildRequest(env, argAt(argc, argv, 0), argAt(argc, argv, 1), true, &rq)) {
        if (JS_HasException(ctx)) {
            const JSValue reason = JS_GetException(ctx);
            settlePromise(ctx, funcs, reason, true);
        } else {
            rejectTypeError(ctx, funcs, QStringLiteral("fetch failed"));
        }
        freeRequestScratch(ctx, rq);
        return promise;
    }
    // The request taken over: mark it used at once.
    if (JS_GetClassID(argAt(argc, argv, 0)) == env->clsRequest) {
        if (auto *taken = static_cast<RequestState *>(JS_GetOpaque(argAt(argc, argv, 0), env->clsRequest)))
            taken->body.used = true;
    }
    SignalState *signal = JS_IsUndefined(rq->signal) ? nullptr : signalOf(ctx, rq->signal);
    if (signal && signal->aborted) {
        rejectAbort(ctx, funcs, signal->reason);
        freeRequestScratch(ctx, rq);
        return promise;
    }
    if (rq->url.scheme != QLatin1String("http") && rq->url.scheme != QLatin1String("https")) {
        rejectTypeError(ctx, funcs, QStringLiteral("fetch failed"));
        freeRequestScratch(ctx, rq);
        return promise;
    }
    if (!hostAllowed(env->options.allowHosts, rq->url.host)) {
        rejectTypeError(ctx, funcs, QStringLiteral("fetch failed"));
        freeRequestScratch(ctx, rq);
        return promise;
    }
    auto *job = new FetchJob;
    job->requestKey = env->requestKey;
    job->env = env;
    job->funcs[0] = funcs[0];
    job->funcs[1] = funcs[1];
    funcs[0] = funcs[1] = JS_UNDEFINED;
    job->method = rq->method;
    job->url = rq->url;
    job->body = rq->body.bytes;
    job->headers = headersOfState(&rq->headers, rq->headersObj)->list;
    job->bodyType = rq->body.contentType;
    if (!JS_IsUndefined(rq->signal)) {
        job->signal = JS_DupValue(ctx, rq->signal);
        // The abort cancels the hop and rejects with the signal's reason.
        job->abortId = signal->addAlgorithm([job](JSContext *abortCtx, JSValueConst, JSValue reason) {
            job->aborting = true;
            if (job->reply) {
                job->reply->disconnect();
                job->reply->abort();
                job->reply->deleteLater();
                job->reply = nullptr;
            }
            job->settle(JS_IsUndefined(reason) ? JS_UNDEFINED : JS_DupValue(abortCtx, reason), true);
            return true;
        });
    }
    env->fetches.insert(job);
    // The request state was a scratch copy: the job took what it needs, so
    // the state and its references go now.
    freeRequestScratch(ctx, rq);
    sendHop(job);
    return promise;
}

} // namespace

bool installFetchGlobals(Env *env)
{
    JSContext *ctx = env->ctx;
    if (!registerClass(env, &env->clsHeaders, "Headers", finalizeHeaders)
        || !registerClass(env, &env->clsRequest, "Request", finalizeRequest, markRequest)
        || !registerClass(env, &env->clsResponse, "Response", finalizeResponse, markResponse))
        return false;
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue object = JS_GetPropertyStr(ctx, global, "Object");
    JS_FreeValue(ctx, global);
    JSValue objectProto = JS_GetPropertyStr(ctx, object, "prototype");
    JS_FreeValue(ctx, object);
    if (JS_IsException(objectProto))
        return false;

    // Headers.
    JSValue headersCtor = JS_UNDEFINED;
    bool ok = makeClass(env, env->clsHeaders, "Headers", objectProto, headersConstructor, 0, &headersCtor);
    JSValue headersProto = env->protos.value(env->clsHeaders);
    JSAtom symbolAtom = JS_ATOM_NULL;
    const auto headersMethod = [ctx](int magic, int length) -> JSValue {
        return JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int a, JSValueConst *v, int m, JSValueConst *) -> JSValue {
            return headersFn(c, t, a, v, m);
        }, length, magic, 0, nullptr);
    };
    ok = ok && JS_DefinePropertyValueStr(ctx, headersProto, "get", headersMethod(0, 1), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, headersProto, "has", headersMethod(1, 1), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, headersProto, "append", headersMethod(2, 2), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, headersProto, "delete", headersMethod(3, 1), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, headersProto, "set", headersMethod(4, 2), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, headersProto, "getSetCookie", headersMethod(5, 0), JS_PROP_C_W_E) >= 0
        && defineMethod(ctx, headersProto, "forEach", headersForEach, 1);
    if (ok) {
        const auto iter = [ctx](int kind) -> JSValue {
            return JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int a, JSValueConst *v, int m, JSValueConst *) -> JSValue {
                return headersIterMethod(c, t, a, v, m);
            }, 0, kind, 0, nullptr);
        };
        ok = JS_DefinePropertyValueStr(ctx, headersProto, "entries", iter(2), JS_PROP_C_W_E) >= 0
            && JS_DefinePropertyValueStr(ctx, headersProto, "keys", iter(0), JS_PROP_C_W_E) >= 0
            && JS_DefinePropertyValueStr(ctx, headersProto, "values", iter(1), JS_PROP_C_W_E) >= 0
            && (symbolAtom = JS_ValueToAtom(ctx, env->symbolIterator), true)
            && JS_SetProperty(ctx, headersProto, symbolAtom, iter(2)) >= 0
            && (JS_FreeAtom(ctx, symbolAtom), true);
    }
    ok = ok && defineGlobal(env, "Headers", headersCtor, false);
    if (!ok)
        return false;

    // Request.
    JSValue requestCtor = JS_UNDEFINED;
    ok = makeClass(env, env->clsRequest, "Request", objectProto, requestConstructor, 1, &requestCtor);
    JSValue requestProto = env->protos.value(env->clsRequest);
    const auto reqAccessor = [&](const char *name, int magic) {
        JSValue get = JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int, JSValueConst *, int m, JSValueConst *) -> JSValue {
            return requestGetter(c, t, 0, nullptr, m);
        }, 0, magic, 0, nullptr);
        return defineAccessor(ctx, requestProto, name, get, JS_UNDEFINED, JS_PROP_C_W_E | JS_PROP_ENUMERABLE);
    };
    const auto plainGetter = [ctx](JSValueConst proto, const char *name, JSCFunction *get) {
        return defineAccessor(ctx, proto, name, JS_NewCFunction(ctx, get, name, 0), JS_UNDEFINED, JS_PROP_C_W_E | JS_PROP_ENUMERABLE);
    };
    const auto consumeMethod = [ctx](int kind) -> JSValue {
        return JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int a, JSValueConst *v, int m, JSValueConst *) -> JSValue {
            return consumeFn(c, t, a, v, m);
        }, 0, kind, 0, nullptr);
    };
    ok = ok && reqAccessor("method", ReqMethod) && reqAccessor("url", ReqUrl)
        && reqAccessor("headers", ReqHeaders) && reqAccessor("redirect", ReqRedirect)
        && reqAccessor("signal", ReqSignal)
        && plainGetter(requestProto, "body", bodyGetter)
        && plainGetter(requestProto, "bodyUsed", bodyUsedGetter)
        && JS_DefinePropertyValueStr(ctx, requestProto, "arrayBuffer", consumeMethod(ConsumeArrayBuffer), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, requestProto, "bytes", consumeMethod(ConsumeBytes), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, requestProto, "json", consumeMethod(ConsumeJson), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, requestProto, "text", consumeMethod(ConsumeText), JS_PROP_C_W_E) >= 0
        && defineMethod(ctx, requestProto, "clone", cloneFn, 0);
    ok = ok && defineGlobal(env, "Request", requestCtor, false);
    if (!ok)
        return false;

    // Response.
    JSValue responseCtor = JS_UNDEFINED;
    ok = makeClass(env, env->clsResponse, "Response", objectProto, responseConstructor, 0, &responseCtor);
    JSValue responseProto = env->protos.value(env->clsResponse);
    const auto resAccessor = [&](const char *name, int magic) {
        JSValue get = JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int, JSValueConst *, int m, JSValueConst *) -> JSValue {
            return responseGetter(c, t, 0, nullptr, m);
        }, 0, magic, 0, nullptr);
        return defineAccessor(ctx, responseProto, name, get, JS_UNDEFINED, JS_PROP_C_W_E | JS_PROP_ENUMERABLE);
    };
    ok = ok && resAccessor("type", ResType) && resAccessor("url", ResUrl)
        && resAccessor("redirected", ResRedirected) && resAccessor("status", ResStatus)
        && resAccessor("ok", ResOk) && resAccessor("statusText", ResStatusText)
        && resAccessor("headers", ResHeaders)
        && plainGetter(responseProto, "body", bodyGetter)
        && plainGetter(responseProto, "bodyUsed", bodyUsedGetter)
        && JS_DefinePropertyValueStr(ctx, responseProto, "arrayBuffer", consumeMethod(ConsumeArrayBuffer), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, responseProto, "bytes", consumeMethod(ConsumeBytes), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, responseProto, "json", consumeMethod(ConsumeJson), JS_PROP_C_W_E) >= 0
        && JS_DefinePropertyValueStr(ctx, responseProto, "text", consumeMethod(ConsumeText), JS_PROP_C_W_E) >= 0
        && defineMethod(ctx, responseProto, "clone", cloneFn, 0);
    if (ok)
        ok = JS_DefinePropertyValueStr(ctx, responseCtor, "error", JS_NewCFunction(ctx, responseErrorStatic, "error", 0), JS_PROP_C_W_E) >= 0;
    if (ok)
        ok = JS_DefinePropertyValueStr(ctx, responseCtor, "json", JS_NewCFunction(ctx, responseJsonStatic, "json", 1), JS_PROP_C_W_E) >= 0;
    if (ok)
        ok = JS_DefinePropertyValueStr(ctx, responseCtor, "redirect", JS_NewCFunction(ctx, responseRedirectStatic, "redirect", 1), JS_PROP_C_W_E) >= 0;
    ok = ok && defineGlobal(env, "Response", responseCtor, false);
    JS_FreeValue(ctx, objectProto);
    if (!ok)
        return false;

    // fetch.
    return ok && defineGlobal(env, "fetch", JS_NewCFunction(ctx, fetchFn, "fetch", 1), false);
}

} // namespace WebApi
