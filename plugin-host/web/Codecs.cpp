// SPDX-License-Identifier: Apache-2.0
#include "WebApiInternal.h"
#include "Utf8.h"

namespace WebApi {
namespace {

// --- TextEncoder -----------------------------------------------------------------

struct EncoderState {
    // Stateless; the class carries no per-instance data.
};

void finalizeEncoder(JSRuntime *, JSValue) {}

JSValue encoderConstructor(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    return newInstanceOf(ctx, env->clsEncoder, new EncoderState);
}

JSValue encoderEncodingGetter(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
    return strToJS(ctx, QStringLiteral("utf-8"));
}

// The UTF-8 bytes of a USVString, as Encoding Standard's encode does.
QByteArray encodeUtf8(Env *env, JSValueConst value, bool *ok)
{
    const QList<uint> units = unitsFromJS(env->ctx, value, ok);
    if (!*ok)
        return {};
    QByteArray out;
    out.reserve(units.size());
    for (const uint c : units) {
        if (c < 0x80) {
            out.append(char(c));
        } else if (c < 0x800) {
            out.append(char(0xC0 | c >> 6));
            out.append(char(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            out.append(char(0xE0 | c >> 12));
            out.append(char(0x80 | (c >> 6 & 0x3F)));
            out.append(char(0x80 | (c & 0x3F)));
        } else {
            out.append(char(0xF0 | c >> 18));
            out.append(char(0x80 | (c >> 12 & 0x3F)));
            out.append(char(0x80 | (c >> 6 & 0x3F)));
            out.append(char(0x80 | (c & 0x3F)));
        }
    }
    return out;
}

JSValue encoderEncode(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    bool ok = true;
    const QByteArray bytes = encodeUtf8(env, argc >= 1 ? argv[0] : JS_UNDEFINED, &ok);
    if (!ok)
        return JS_EXCEPTION;
    return JS_NewUint8ArrayCopy(ctx, reinterpret_cast<const uint8_t *>(bytes.constData()), size_t(bytes.size()));
}

JSValue encoderEncodeInto(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    if (argc < 2 || JS_GetTypedArrayType(argv[1]) < 0)
        return throwTypeError(ctx, QStringLiteral("TextEncoder.prototype.encodeInto: the destination is not a Uint8Array"));
    bool ok = true;
    const QList<uint> units = unitsFromJS(ctx, argc >= 1 ? argv[0] : JS_UNDEFINED, &ok);
    if (!ok)
        return JS_EXCEPTION;
    size_t size = 0;
    uint8_t *dest = JS_GetUint8Array(ctx, &size, argv[1]);
    if (!dest)
        return throwTypeError(ctx, QStringLiteral("TextEncoder.prototype.encodeInto: the destination is not a Uint8Array"));
    qsizetype read = 0, written = 0;
    for (int i = 0; i < units.size();) {
        uint c = units.at(i);
        int unitCount = 1;
        // A lone surrogate reads as U+FFFD; a pair reads as its code point.
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units.size() && units.at(i + 1) >= 0xDC00 && units.at(i + 1) < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (units.at(i + 1) - 0xDC00);
            unitCount = 2;
        } else if (c >= 0xD800 && c < 0xE000) {
            c = 0xFFFD;
        }
        int length = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        // A character that does not fit whole waits for a larger buffer.
        if (written + length > qsizetype(size))
            break;
        switch (length) {
        case 1:
            dest[written] = uchar(c);
            break;
        case 2:
            dest[written] = uchar(0xC0 | c >> 6);
            dest[written + 1] = uchar(0x80 | (c & 0x3F));
            break;
        case 3:
            dest[written] = uchar(0xE0 | c >> 12);
            dest[written + 1] = uchar(0x80 | (c >> 6 & 0x3F));
            dest[written + 2] = uchar(0x80 | (c & 0x3F));
            break;
        default:
            dest[written] = uchar(0xF0 | c >> 18);
            dest[written + 1] = uchar(0x80 | (c >> 12 & 0x3F));
            dest[written + 2] = uchar(0x80 | (c >> 6 & 0x3F));
            dest[written + 3] = uchar(0x80 | (c & 0x3F));
            break;
        }
        written += length;
        read += unitCount;
        i += unitCount;
    }
    const JSValue result = JS_NewObjectProto(ctx, JS_NULL);
    JS_SetPropertyStr(ctx, result, "read", JS_NewInt32(ctx, int(read)));
    JS_SetPropertyStr(ctx, result, "written", JS_NewInt32(ctx, int(written)));
    return result;
}

// --- TextDecoder -----------------------------------------------------------------

struct DecoderState {
    bool fatal = false;
    bool ignoreBom = false;
    bool bomNeeded = true; // the BOM goes at the start of the stream only
    Utf8Decoder decoder;
};

void finalizeDecoder(JSRuntime *, JSValue v) { delete static_cast<DecoderState *>(opaqueOf(v)); }

// The labels of the UTF-8 encoding, as the Encoding Standard lists them.
bool isUtf8Label(const QString &label)
{
    static const QStringList labels = {
        QStringLiteral("unicode-1-1-utf-8"), QStringLiteral("unicode11utf8"),
        QStringLiteral("unicode20utf8"), QStringLiteral("utf-8"), QStringLiteral("utf8"),
        QStringLiteral("x-unicode20utf8"),
    };
    return labels.contains(label);
}

JSValue decoderConstructor(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    if (!env)
        return JS_EXCEPTION;
    auto *state = new DecoderState;
    QString label = QStringLiteral("utf-8");
    bool ok = true;
    if (argc >= 1 && !JS_IsUndefined(argv[0]))
        label = strFromJS(ctx, argv[0], &ok);
    if (!ok) {
        delete state;
        return JS_EXCEPTION;
    }
    // Trim ASCII whitespace and read the label case-insensitively.
    qsizetype start = 0, end = label.size();
    while (start < end && label.at(start).unicode() <= ' ')
        ++start;
    while (end > start && label.at(end - 1).unicode() <= ' ')
        --end;
    label = label.mid(start, end - start).toLower();
    if (!isUtf8Label(label)) {
        delete state;
        return throwRangeError(ctx, QStringLiteral("The \"%1\" encoding is not supported").arg(label));
    }
    if (argc >= 2 && JS_IsObject(argv[1])) {
        JSValue v = JS_GetPropertyStr(ctx, argv[1], "fatal");
        state->fatal = JS_ToBool(ctx, v) > 0;
        JS_FreeValue(ctx, v);
        v = JS_GetPropertyStr(ctx, argv[1], "ignoreBOM");
        state->ignoreBom = JS_ToBool(ctx, v) > 0;
        JS_FreeValue(ctx, v);
    }
    state->decoder.fatal = state->fatal;
    state->decoder.reset();
    return newInstanceOf(ctx, env->clsDecoder, state);
}

JSValue decoderGetter(JSContext *ctx, JSValueConst thisVal, int, JSValueConst *, int magic)
{
    const auto *state = static_cast<const DecoderState *>(JS_GetOpaque(thisVal, JS_GetClassID(thisVal)));
    if (!state)
        return JS_EXCEPTION;
    if (magic == 0)
        return strToJS(ctx, QStringLiteral("utf-8"));
    if (magic == 1)
        return JS_NewBool(ctx, state->fatal);
    return JS_NewBool(ctx, state->ignoreBom);
}

// The bytes of input, an ArrayBuffer or a view of one; empty for null.
bool decoderInput(JSContext *ctx, JSValueConst v, QByteArray *out)
{
    if (JS_IsNull(v) || JS_IsUndefined(v))
        return true;
    size_t size = 0;
    if (const uint8_t *bytes = JS_GetArrayBuffer(ctx, &size, v)) {
        out->append(reinterpret_cast<const char *>(bytes), qsizetype(size));
        return true;
    }
    JS_FreeValue(ctx, JS_GetException(ctx));
    size_t offset = 0, length = 0, element = 0;
    const JSValue buffer = JS_GetTypedArrayBuffer(ctx, v, &offset, &length, &element);
    if (!JS_IsException(buffer)) {
        size_t total = 0;
        if (const uint8_t *bytes = JS_GetArrayBuffer(ctx, &total, buffer)) {
            out->append(reinterpret_cast<const char *>(bytes + offset), qsizetype(length));
            JS_FreeValue(ctx, buffer);
            return true;
        }
    }
    JS_FreeValue(ctx, buffer);
    JS_FreeValue(ctx, JS_GetException(ctx));
    throwTypeError(ctx, QStringLiteral("The provided value is not an ArrayBuffer or a view of one"));
    return false;
}

JSValue decoderDecode(JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv)
{
    Env *env = envOf(ctx);
    auto *state = env ? static_cast<DecoderState *>(stateOf(ctx, thisVal, env->clsDecoder, "decode")) : nullptr;
    if (!state || !env)
        return JS_EXCEPTION;
    QByteArray bytes;
    if (!decoderInput(ctx, argAt(argc, argv, 0), &bytes))
        return JS_EXCEPTION;
    bool stream = false;
    if (argc >= 2 && JS_IsObject(argv[1])) {
        JSValue v = JS_GetPropertyStr(ctx, argv[1], "stream");
        stream = JS_ToBool(ctx, v) > 0;
        JS_FreeValue(ctx, v);
    }
    if (!stream)
        state->decoder.reset();
    if (!state->ignoreBom && state->bomNeeded && bytes.size() >= 3 && uchar(bytes.at(0)) == 0xEF
        && uchar(bytes.at(1)) == 0xBB && uchar(bytes.at(2)) == 0xBF)
        bytes = bytes.mid(3);
    if (!stream)
        state->bomNeeded = true;
    else
        state->bomNeeded = false;
    QString out;
    const bool ok = state->decoder.decode(bytes.constData(), bytes.size(), stream, &out);
    if (!ok)
        return throwTypeError(ctx, QStringLiteral("The encoded data was not valid for encoding utf-8"));
    return strToJS(ctx, out);
}

} // namespace

bool installCodecGlobals(Env *env)
{
    JSContext *ctx = env->ctx;
    if (!registerClass(env, &env->clsEncoder, "TextEncoder", finalizeEncoder)
        || !registerClass(env, &env->clsDecoder, "TextDecoder", finalizeDecoder))
        return false;
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue object = JS_GetPropertyStr(ctx, global, "Object");
    JS_FreeValue(ctx, global);
    JSValue objectProto = JS_GetPropertyStr(ctx, object, "prototype");
    JS_FreeValue(ctx, object);
    if (JS_IsException(objectProto))
        return false;

    JSValue encoderCtor = JS_UNDEFINED;
    bool ok = makeClass(env, env->clsEncoder, "TextEncoder", objectProto, encoderConstructor, 0, &encoderCtor);
    JSValue encoderProto = env->protos.value(env->clsEncoder);
    ok = ok && defineAccessor(ctx, encoderProto, "encoding", JS_NewCFunction(ctx, encoderEncodingGetter, "get encoding", 0), JS_UNDEFINED,
             JS_PROP_C_W_E | JS_PROP_ENUMERABLE)
        && defineMethod(ctx, encoderProto, "encode", encoderEncode, 0)
        && defineMethod(ctx, encoderProto, "encodeInto", encoderEncodeInto, 2)
        && defineGlobal(env, "TextEncoder", encoderCtor, false);
    if (!ok)
        return false;

    JSValue decoderCtor = JS_UNDEFINED;
    ok = makeClass(env, env->clsDecoder, "TextDecoder", objectProto, decoderConstructor, 0, &decoderCtor);
    JSValue decoderProto = env->protos.value(env->clsDecoder);
    ok = ok && defineAccessor(ctx, decoderProto, "encoding", JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int, JSValueConst *, int, JSValueConst *) -> JSValue {
                 return decoderGetter(c, t, 0, nullptr, 0);
             }, 0, 0, 0, nullptr), JS_UNDEFINED, JS_PROP_C_W_E | JS_PROP_ENUMERABLE)
        && defineAccessor(ctx, decoderProto, "fatal", JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int, JSValueConst *, int, JSValueConst *) -> JSValue {
                 return decoderGetter(c, t, 0, nullptr, 1);
             }, 0, 0, 0, nullptr), JS_UNDEFINED, JS_PROP_C_W_E | JS_PROP_ENUMERABLE)
        && defineAccessor(ctx, decoderProto, "ignoreBOM", JS_NewCFunctionData(ctx, [](JSContext *c, JSValueConst t, int, JSValueConst *, int, JSValueConst *) -> JSValue {
                 return decoderGetter(c, t, 0, nullptr, 2);
             }, 0, 0, 0, nullptr), JS_UNDEFINED, JS_PROP_C_W_E | JS_PROP_ENUMERABLE)
        && defineMethod(ctx, decoderProto, "decode", decoderDecode, 0)
        && defineGlobal(env, "TextDecoder", decoderCtor, false);
    JS_FreeValue(ctx, objectProto);
    return ok;
}

} // namespace WebApi
