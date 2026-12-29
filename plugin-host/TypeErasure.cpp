// SPDX-License-Identifier: Apache-2.0
#include "TypeErasure.h"

#include <QDeadlineTimer>
#include <QFile>
#include <quickjs.h>

#include <cstring>

namespace {
constexpr size_t MemoryLimit = 256 << 20;
constexpr size_t StackLimit = 1024 * 1024;
constexpr int EraseDeadlineMs = 30'000;

// The eraser reports what it can't blank through onError, and goes on. What
// Node's strip-only loader refuses is refused here, each by the name of what
// the plugin wrote.
constexpr char driver[] = R"JS(
import blank from "ts-blank-space";
import ts from "typescript";
const describe = (node) => {
    switch (ts.SyntaxKind[node.kind]) {
        case "EnumDeclaration": return "an enum";
        case "ModuleDeclaration": return "a namespace with values";
        case "PublicKeyword": case "PrivateKeyword": case "ProtectedKeyword": case "ReadonlyKeyword":
            return "a parameter property";
        case "ImportEqualsDeclaration": return "an import alias";
        case "ExportAssignment": return "export =";
        case "AsExpression": case "SatisfiesExpression": return "a type assertion that would change the grouping";
        case "TypeAssertionExpression": return "an angle-bracket type assertion";
        default: return "TypeScript syntax " + ts.SyntaxKind[node.kind];
    }
};
globalThis.erase = (source) => {
    let problem = null;
    const out = blank(source, (node) => {
        if (problem) return;
        // The walk carries no parent pointers, so the node says nothing of its
        // file: its raw span and the text are all there are to name the place.
        // The span opens with the trivia of it, which never counts.
        const span = source.slice(Math.max(0, node.pos), Math.min(source.length, node.end));
        const text = span.replace(/^\s+/, "").slice(0, 60);
        const at = node.pos + span.length - span.replace(/^\s+/, "").length;
        const before = source.slice(0, at);
        const line = (before.match(/\n/g) || []).length + 1;
        const column = at - (before.lastIndexOf("\n") + 1) + 1;
        problem = { what: describe(node), line, column, text };
    });
    return { out, problem };
};
)JS";

QByteArray resource(const char *path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// A runtime of its own for the eraser: the TypeScript parser is far more than
// a plugin needs, so it is gone for good before the plugin's runtime is made.
struct Bootstrap {
    QDeadlineTimer deadline;
    JSRuntime *rt = nullptr;
    JSContext *ctx = nullptr;

    ~Bootstrap()
    {
        if (ctx)
            JS_FreeContext(ctx);
        if (rt)
            JS_FreeRuntime(rt);
    }

    static char *normalize(JSContext *ctx, const char *base, const char *name, void *)
    {
        const QString module = QString::fromUtf8(name);
        QString resolved;
        if (module == "typescript")
            resolved = "ts-erase:typescript.js";
        else if (module == "ts-blank-space" && !strcmp(base, "ts-erase:driver.js"))
            resolved = "ts-erase:index.js";
        else if (module == "./blank-string.js" && !strcmp(base, "ts-erase:index.js"))
            resolved = "ts-erase:blank-string.js";
        else
            JS_ThrowReferenceError(ctx, "the type eraser loads nothing of %s", name);
        return resolved.isEmpty() ? nullptr : js_strdup(ctx, resolved.toUtf8().constData());
    }

    static JSModuleDef *load(JSContext *ctx, const char *name, void *)
    {
        QByteArray source;
        const QString file = QString::fromLatin1(name);
        if (file == "ts-erase:typescript.js") {
            // The parser is a script that leaves itself in ts, to a module's taker.
            source = resource(":/ts-erase/typescript.js");
            source += "\nexport default ts;\n";
        } else if (file == "ts-erase:index.js" || file == "ts-erase:blank-string.js") {
            source = resource((":/ts-erase/" + file.mid(strlen("ts-erase:"))).toUtf8().constData());
        }
        if (source.isEmpty()) {
            JS_ThrowReferenceError(ctx, "the type eraser has no %s", name);
            return nullptr;
        }
        JSValue module = JS_Eval(ctx, source.constData(), source.size(), name,
                                 JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(module))
            return nullptr;
        auto *def = static_cast<JSModuleDef *>(JS_VALUE_GET_PTR(module));
        JS_FreeValue(ctx, module);  // QuickJS retains the module in its module cache.
        return def;
    }

    QString error()
    {
        JSValue reason = JS_GetException(ctx);
        QString text;
        if (JS_IsError(reason)) {
            const JSValue message = JS_GetPropertyStr(ctx, reason, "message");
            const JSValue name = JS_GetPropertyStr(ctx, reason, "name");
            const char *m = JS_ToCString(ctx, message);
            const char *n = JS_ToCString(ctx, name);
            text = QString("%1: %2").arg(QString::fromUtf8(n ? n : ""), QString::fromUtf8(m ? m : ""));
            if (m)
                JS_FreeCString(ctx, m);
            if (n)
                JS_FreeCString(ctx, n);
            JS_FreeValue(ctx, message);
            JS_FreeValue(ctx, name);
        } else {
            const char *s = JS_ToCString(ctx, reason);
            text = QString::fromUtf8(s ? s : "");
            if (s)
                JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, reason);
        return text;
    }

    int number(JSValueConst object, const char *name)
    {
        int32_t n = 0;
        const JSValue value = JS_GetPropertyStr(ctx, object, name);
        JS_ToInt32(ctx, &n, value);
        JS_FreeValue(ctx, value);
        return n;
    }
};
} // namespace

bool TypeErasure::erase(const QString &tsFileName, const QByteArray &source, QByteArray *out, QString *error)
{
    Bootstrap boot;
    boot.deadline = QDeadlineTimer(EraseDeadlineMs);
    boot.rt = JS_NewRuntime();
    if (!boot.rt) {
        *error = "out of memory";
        return false;
    }
    JS_SetMemoryLimit(boot.rt, MemoryLimit);
    JS_SetMaxStackSize(boot.rt, StackLimit);
    JS_SetCanBlock(boot.rt, false);
    JS_SetInterruptHandler(boot.rt, [](JSContext *, void *p) -> int {
        return static_cast<Bootstrap *>(p)->deadline.hasExpired();
    }, &boot);
    JS_SetModuleLoaderFunc(boot.rt, Bootstrap::normalize, Bootstrap::load, nullptr);
    boot.ctx = JS_NewContext(boot.rt);
    if (!boot.ctx) {
        *error = "out of memory";
        return false;
    }
    JSContext *ctx = boot.ctx;
    JSValue module = JS_Eval(ctx, driver, sizeof(driver) - 1, "ts-erase:driver.js",
                             JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(module)) {
        *error = boot.error();
        return false;
    }
    JSValue loaded = JS_EvalFunction(ctx, module);
    JS_FreeValue(ctx, loaded);
    if (JS_IsException(loaded)) {
        *error = boot.error();
        return false;
    }
    const JSValue global = JS_GetGlobalObject(ctx);
    JSValue erase = JS_GetPropertyStr(ctx, global, "erase");
    JS_FreeValue(ctx, global);
    JSValue text = JS_NewStringLen(ctx, source.constData(), source.size());
    JSValue answer = JS_Call(ctx, erase, JS_UNDEFINED, 1, &text);
    JS_FreeValue(ctx, text);
    JS_FreeValue(ctx, erase);
    if (JS_IsException(answer)) {
        *error = boot.error();
        return false;
    }
    JSValue problem = JS_GetPropertyStr(ctx, answer, "problem");
    bool ok = JS_IsNull(problem) || JS_IsUndefined(problem);
    if (!ok) {
        const JSValue what = JS_GetPropertyStr(ctx, problem, "what");
        const JSValue snippet = JS_GetPropertyStr(ctx, problem, "text");
        const char *w = JS_ToCString(ctx, what);
        const char *s = JS_ToCString(ctx, snippet);
        *error = QString("%1:%2:%3: %4 can't be erased to JavaScript: %5")
                     .arg(tsFileName).arg(boot.number(problem, "line")).arg(boot.number(problem, "column"))
                     .arg(QString::fromUtf8(w ? w : "TypeScript"), QString::fromUtf8(s ? s : ""));
        if (w)
            JS_FreeCString(ctx, w);
        if (s)
            JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, what);
        JS_FreeValue(ctx, snippet);
    }
    JS_FreeValue(ctx, problem);
    JSValue erased = ok ? JS_GetPropertyStr(ctx, answer, "out") : JS_UNDEFINED;
    if (ok && JS_IsString(erased)) {
        size_t size = 0;
        const char *s = JS_ToCStringLen(ctx, &size, erased);
        if (s) {
            *out = QByteArray(s, qsizetype(size));
            JS_FreeCString(ctx, s);
        }
    } else if (ok) {
        ok = false;
        *error = "the type eraser answered nothing";
    }
    JS_FreeValue(ctx, erased);
    JS_FreeValue(ctx, answer);
    return ok;
}
