// SPDX-License-Identifier: Apache-2.0
#include "SourceRuntime.h"
#include "Channel.h"
#include "Package.h"
#include "TypeErasure.h"
#include "web/WebApi.h"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <openssl/evp.h>
#include <quickjs.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>
#ifndef Q_OS_WIN
#include <fcntl.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

namespace {
constexpr int TurnMs = 1000; // a runtime that takes on no task in this long is stuck in the plugin's code
constexpr int MaxJobs = 10000;
constexpr int SpawnWaitMs = 5000;
constexpr int MaxPrograms = 32;
constexpr int SignInTimeoutMs = 5 * 60'000;
constexpr qsizetype MaxResultBytes = 4 * 1024 * 1024;
constexpr size_t MemoryLimit = 256 << 20;
constexpr size_t StackLimit = 1024 * 1024;
constexpr char RedirectPage[] = "You're signed in. You can close this page.";

// The request ID remains active during the call. Forward the exception itself
// so the host can distinguish engine limits from errors raised by the plugin.
constexpr char helperBody[] = R"JS(
function report(reason) {
  if (reason === null || typeof reason !== "object")
    return bad("", String(reason), reason);

  function field(key) {
    try {
      return String(reason[key] || "");
    } catch {
      // A plugin can throw even when we read its error properties.
      return "";
    }
  }
  bad(field("code"), field("message"), reason);
}

function deliver(value) {
  ok(value ?? null);
}

try {
  const result = fn(arg);
  Promise.resolve(result).then(deliver, report);
} catch (reason) {
  report(reason);
}
)JS";

constexpr char lockdown[] = R"JS(
for (const f of [function(){}, async function(){}, function*(){}, async function*(){}]) {
    Object.defineProperty(Object.getPrototypeOf(f), "constructor", {value: undefined});
}
delete globalThis.eval;
delete globalThis.Function;
)JS";

JSValue stringValue(JSContext *ctx, const QString &s)
{
    const auto bytes = s.toUtf8();
    return JS_NewStringLen(ctx, bytes.constData(), bytes.size());
}

bool cstring(JSContext *ctx, JSValueConst value, QString *out)
{
    const char *s = JS_ToCString(ctx, value);
    if (!s)
        return false;
    *out = QString::fromUtf8(s);
    JS_FreeCString(ctx, s);
    return true;
}

// What an exception says, as "name: message" for an error.
QString messageOf(JSContext *ctx, JSValueConst reason)
{
    QString text;
    if (JS_IsError(reason)) {
        const JSValue message = JS_GetPropertyStr(ctx, reason, "message");
        const JSValue name = JS_GetPropertyStr(ctx, reason, "name");
        QString m, n;
        cstring(ctx, message, &m);
        cstring(ctx, name, &n);
        text = n + ": " + m;
        JS_FreeValue(ctx, message);
        JS_FreeValue(ctx, name);
    } else if (!cstring(ctx, reason, &text)) {
        text = "the plugin threw a symbol";
    }
    if (JS_HasException(ctx))
        JS_FreeValue(ctx, JS_GetException(ctx));
    return text;
}

JSValue throwError(JSContext *ctx, const QString &message)
{
    JSValue error = JS_NewError(ctx);
    if (JS_IsException(error))
        return error;
    JS_SetPropertyStr(ctx, error, "message", stringValue(ctx, message));
    return JS_Throw(ctx, error);
}

// The same, held instead of thrown: what a rejected promise carries.
JSValue errorHeld(JSContext *ctx, const QString &message)
{
    JSValue error = JS_NewError(ctx);
    if (JS_IsException(error))
        return JS_UNDEFINED;
    JS_SetPropertyStr(ctx, error, "message", stringValue(ctx, message));
    return error;
}

// A string of one value, as the plugin meant it: what String() answers, with a
// symbol, which has no text of its own, said so.
QString stringOf(JSContext *ctx, JSValueConst value)
{
    QString out;
    if (JS_IsSymbol(value)) {
        const JSValue description = JS_GetPropertyStr(ctx, value, "description");
        QString text;
        const bool known = cstring(ctx, description, &text);
        JS_FreeValue(ctx, description);
        if (JS_HasException(ctx))
            JS_FreeValue(ctx, JS_GetException(ctx));
        return known && !text.isEmpty() ? "Symbol(" + text + ")" : "Symbol()";
    }
    if (cstring(ctx, value, &out))
        return out;
    if (JS_HasException(ctx))
        JS_FreeValue(ctx, JS_GetException(ctx));
    return out;
}

// The text of a property the plugin may have left out: none at all, never
// "undefined" as String() would have it.
QString propText(JSContext *ctx, JSValueConst object, const char *name)
{
    const JSValue value = JS_GetPropertyStr(ctx, object, name);
    QString out;
    if (!JS_IsUndefined(value) && !JS_IsNull(value))
        out = stringOf(ctx, value);
    JS_FreeValue(ctx, value);
    if (JS_HasException(ctx))
        JS_FreeValue(ctx, JS_GetException(ctx));
    return out;
}

QVariant jsonVariant(const QJsonValue &value)
{
    // JSON null goes as CBOR null; an absent QVariant would go as undefined.
    return value.isNull() ? QVariant::fromValue(nullptr) : value.toVariant();
}

QVariantMap answered(const QString &id, const QVariant &value)
{
    return {{"type", "result"}, {"id", id}, {"ok", true}, {"value", value}};
}

QVariantMap failed(const QString &id, const QString &code, const QString &message)
{
    return {{"type", "result"}, {"id", id}, {"ok", false}, {"error", code}, {"message", message}};
}

// Replaces a file with another, whole, or fails: a crash leaves the last one.
bool replaceFile(const QString &from, const QString &to)
{
#ifdef Q_OS_WIN
    return MoveFileExW(reinterpret_cast<const wchar_t *>(from.utf16()), reinterpret_cast<const wchar_t *>(to.utf16()),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
    return ::rename(QFile::encodeName(from).constData(), QFile::encodeName(to).constData()) == 0;
#endif
}

enum class Match { No, Yes, Bad };

// filepath.Match of Go, which the patterns of a process permission go by: *
// is a run of characters short of a separator, ? one character, and [seq] a
// class, inverted by a leading ! or ^. The whole name has to match. A budget
// ends the backtracking of a pattern written to take long.
struct Matcher {
    QStringView pattern, name;
    qint64 budget = 100'000;

    static bool separator(QChar c)
    {
        return c == u'/'
#ifdef Q_OS_WIN
            || c == u'\\'
#endif
            ;
    }

    struct Chunk {
        bool star;
        QStringView chunk, rest;
    };

    static Chunk scan(QStringView p)
    {
        int i = 0;
        while (i < p.size() && p[i] == u'*')
            ++i;
        bool inrange = false;
        int j = i;
        for (; j < p.size(); ++j) {
            const QChar c = p[j];
            if (c == u'\\') {
#ifndef Q_OS_WIN
                if (j + 1 < p.size())
                    ++j;
#endif
            } else if (c == u'[') {
                inrange = true;
            } else if (c == u']') {
                inrange = false;
            } else if (c == u'*' && !inrange) {
                break;
            }
        }
        return {i > 0, p.mid(i, j - i), p.mid(j)};
    }

    // One character of s: a surrogate pair is one.
    static uint character(QStringView s, int *width)
    {
        if (s[0].isHighSurrogate() && s.size() > 1 && s[1].isLowSurrogate()) {
            *width = 2;
            return QChar::surrogateToUcs4(s[0], s[1]);
        }
        *width = 1;
        return s[0].unicode();
    }

    static Match escaped(QStringView chunk, uint *c, QStringView *rest)
    {
        if (chunk.isEmpty() || chunk[0] == u'-' || chunk[0] == u']')
            return Match::Bad;
#ifndef Q_OS_WIN
        if (chunk[0] == u'\\') {
            chunk = chunk.mid(1);
            if (chunk.isEmpty())
                return Match::Bad;
        }
#endif
        int width = 0;
        *c = character(chunk, &width);
        *rest = chunk.mid(width);
        return rest->isEmpty() ? Match::Bad : Match::Yes;
    }

    // Whether chunk is the start of s; rest is what's left of s.
    Match chunk(QStringView c, QStringView s, QStringView *rest)
    {
        if (--budget < 0)
            return Match::Bad;
        bool failed = false;
        while (!c.isEmpty()) {
            if (!failed && s.isEmpty())
                failed = true;
            const QChar k = c[0];
            if (k == u'[') {
                uint r = 0;
                if (!failed) {
                    int width = 0;
                    r = character(s, &width);
                    s = s.mid(width);
                }
                c = c.mid(1);
                bool negated = false;
                if (!c.isEmpty() && c[0] == u'^') {
                    negated = true;
                    c = c.mid(1);
                }
                bool in = false;
                for (int ranges = 0;; ++ranges) {
                    if (!c.isEmpty() && c[0] == u']' && ranges > 0) {
                        c = c.mid(1);
                        break;
                    }
                    uint lo = 0, hi = 0;
                    Match m = escaped(c, &lo, &c);
                    if (m != Match::Yes)
                        return m;
                    hi = lo;
                    if (c[0] == u'-') {
                        m = escaped(c.mid(1), &hi, &c);
                        if (m != Match::Yes)
                            return m;
                    }
                    if (lo <= r && r <= hi)
                        in = true;
                }
                if (in == negated)
                    failed = true;
            } else if (k == u'?') {
                if (!failed) {
                    if (separator(s[0]))
                        failed = true;
                    int width = 0;
                    character(s, &width);
                    s = s.mid(width);
                }
                c = c.mid(1);
            } else {
#ifndef Q_OS_WIN
                if (k == u'\\') {
                    c = c.mid(1);
                    if (c.isEmpty())
                        return Match::Bad;
                }
#endif
                if (!failed) {
                    if (c[0] != s[0])
                        failed = true;
                    s = s.mid(1);
                }
                c = c.mid(1);
            }
        }
        if (failed)
            return Match::No;
        *rest = s;
        return Match::Yes;
    }

    Match run(QStringView p, QStringView s)
    {
        while (!p.isEmpty()) {
            const Chunk c = scan(p);
            if (c.star && c.chunk.isEmpty())
                // A trailing * is the rest of the name, as long as none is a separator.
                return std::none_of(s.begin(), s.end(), separator) ? Match::Yes : Match::No;
            QStringView t;
            const Match m = chunk(c.chunk, s, &t);
            bool advanced = false;
            // A last chunk has to end with the name.
            if (m == Match::Yes && (t.isEmpty() || !c.rest.isEmpty())) {
                s = t;
                p = c.rest;
                advanced = true;
            } else if (m == Match::Bad) {
                return m;
            } else if (c.star) {
                // The chunk one character further along, as far as no separator.
                for (int i = 0; i < s.size() && !separator(s[i]); ++i) {
                    const Match again = chunk(c.chunk, s.mid(i + 1), &t);
                    if (again == Match::Bad)
                        return again;
                    if (again == Match::Yes && (c.rest.isEmpty() && !t.isEmpty()))
                        continue;
                    if (again == Match::Yes) {
                        s = t;
                        p = c.rest;
                        advanced = true;
                        break;
                    }
                }
            }
            if (!advanced)
                return Match::No;
        }
        return s.isEmpty() ? Match::Yes : Match::No;
    }
};

// Whether a spawn command sits inside the process permission. command comes
// back set in every case, to the text the host would actually run: the given
// name, cleaned up as a path when it is one.
bool allows(const QStringList &programs, const QString &dir, const QString &given, QString *command)
{
    *command = given;
    // A bare name carries no separator on any platform; anything else is a
    // path and gets cleaned before matching.
    const bool bare = !given.contains(u'/') && !given.contains(u'\\');
    if (!bare)
        *command = QDir::cleanPath(given);

    for (const QString &entry : programs) {
        QString pattern = entry;
        // The lone wildcard passes everything, bare names and paths alike,
        // before patterns turn into paths below. An empty pattern stays in
        // the loop too: it matches only an empty bare name, and nothing else.
        if (pattern == QLatin1String("*"))
            return true;
#ifdef Q_OS_WIN
        pattern.replace(u'/', u'\\');
#endif
        const bool pathPattern = pattern.contains(u'/') || pattern.contains(u'\\');
        // Bare names pair with bare patterns only, paths with path patterns.
        if (pathPattern == bare)
            continue;
        // A relative pattern sits inside the plugin's folder, and only a
        // path-shaped command can reach one.
        if (!bare && !QDir::isAbsolutePath(pattern))
            pattern = QDir::cleanPath(dir + QLatin1Char('/') + pattern);
        QString name = *command;
#ifdef Q_OS_WIN
        pattern = pattern.toLower();
        name = name.toLower();
        // A bare name may say its .exe: when the pattern itself carries no
        // suffix, the name's is dropped, in any capitalization.
        if (bare && QFileInfo(pattern).suffix().isEmpty() && name.size() > 3
            && name.endsWith(QLatin1String("exe"), Qt::CaseInsensitive)
            && name.at(name.size() - 4) == u'.')
            name.chop(4);
#endif
        Matcher matcher;
        // A broken pattern refuses its own entry and leaves the rest to try.
        if (matcher.run(pattern, name) == Match::Yes)
            return true;
    }
    return false;
}

bool isLanguage(const QString &code)
{
    static const QRegularExpression language("^[a-z]{2,3}(-[A-Za-z0-9]{2,8})*$");
    return language.match(code).hasMatch();
}

bool hasControl(const QString &text)
{
    return std::any_of(text.begin(), text.end(), [](QChar c) { return c.unicode() < 0x20 || c.unicode() == 0x7f; });
}

// Allow an exact host, *.domain for subdomains or * for any host.
bool webAllows(const QStringList &hosts, const QString &host)
{
    const QString name = host.toLower();
    for (const QString &pattern : hosts) {
        const QString p = pattern.toLower();
        if (p == u'*' || p == name)
            return true;
        if (p.startsWith(u"*.") && name.endsWith(p.mid(1)))
            return true;
    }
    return false;
}

// OpenSSL AES-ECB with PKCS#7 padding for services that require it.
// The key length selects the AES variant.
QByteArray aesEcb(const QByteArray &key, const QByteArray &text, QString *why)
{
    const EVP_CIPHER *cipher = key.size() == 16 ? EVP_aes_128_ecb()
        : key.size() == 24 ? EVP_aes_192_ecb()
        : key.size() == 32 ? EVP_aes_256_ecb()
        : nullptr;
    if (!cipher) {
        *why = "the AES key must be 16, 24 or 32 bytes";
        return {};
    }
    EVP_CIPHER_CTX *context = EVP_CIPHER_CTX_new();
    if (!context) {
        *why = "AES couldn't be started";
        return {};
    }
    // One block of padding goes in at the end, and a whole one onto empty text.
    QByteArray out(text.size() + 16, Qt::Uninitialized);
    int made = 0, more = 0;
    bool ok = EVP_EncryptInit_ex(context, cipher, nullptr, reinterpret_cast<const unsigned char *>(key.constData()),
                                 nullptr) == 1
        && EVP_CIPHER_CTX_set_padding(context, 1) == 1;
    if (ok && !text.isEmpty())
        ok = EVP_EncryptUpdate(context, reinterpret_cast<unsigned char *>(out.data()), &made,
                               reinterpret_cast<const unsigned char *>(text.constData()), text.size()) == 1;
    if (ok)
        ok = EVP_EncryptFinal_ex(context, reinterpret_cast<unsigned char *>(out.data()) + made, &more) == 1;
    EVP_CIPHER_CTX_free(context);
    if (!ok) {
        *why = "the text couldn't be encrypted";
        return {};
    }
    out.truncate(made + more);
    return out;
}
} // namespace

struct SourceRuntime::Engine {
    enum Wait { OpenURL, Redirect, WebSignIn, Spawn };
    enum Call { Write, CloseStdin, ReadLine, WaitExit, Kill, ErrorOutput };
    enum HostFn {
        HLanguage, HT, HSetting, HOpenURL, HSignInPrompt, HRemoveDataDir,
        HWaitForRedirect, HWebSignIn, HSpawn, HStorageGet, HStorageSet,
        HStorageRemove, HMd5, HAesEcb,
    };
    struct Request {
        QString id;
        QTimer *timer = nullptr;
        bool signIn = false;
    };
    // A promise the plugin awaits, of an answer Core has to give.
    struct Waiting {
        int kind;
        int owner = 0;              // the request it belongs to, 0 for none
        JSValue resolve = JS_UNDEFINED;
        JSValue reject = JS_UNDEFINED;
    };
    struct Program {
        bool ended = false;         // no more output is coming
        bool exited = false;
        int code = 0;
        QString errors;             // the end of stderr, as Core has sent it
        QStringList lines;          // output not read yet
        QList<JSValue> readers, waiters;
    };
    // Set while the plugin's code runs: no other run starts in it, and a wake
    // is kept for when it's over.
    struct Guard {
        Engine &e;
        explicit Guard(Engine &e) : e(e) { ++e.depth; }
        ~Guard()
        {
            if (--e.depth == 0 && e.woke)
                e.pump();
        }
    };

    SourceRuntime *owner;
    Options options;
    Package package;
    QStringList network;                // what fetch may reach, and a sign-in's cookies
    QStringList programsAllowed;        // what spawn may start, as the manifest has it
    QHash<QString, QString> texts;      // the plugin's translations, English to the listener's language
    QJsonObject storage;
    QHash<int, Request> requests;       // in flight, by key
    QHash<QString, Waiting> waiting;    // by the id of the frame that asked
    QHash<int, Program> programs;       // by pid
    JSRuntime *rt = nullptr;
    JSContext *ctx = nullptr;
    JSValue helper = JS_UNDEFINED;
    JSValue ns = JS_UNDEFINED;
    JSValue start = JS_UNDEFINED;       // the top level's promise, until it settles
    bool evaluating = false;            // inside JS_EvalFunction: start is not set yet
    QDeadlineTimer deadline;
    QString current;                    // the request whose code runs, for log frames
    int currentKey = 0;
    int depth = 0;
    int nextKey = 0;
    quint64 sequence = 0;
    bool woke = false;
    bool reported = false;              // started() has gone out, once
    bool interrupted = false;           // the last run was cut off

    Engine(SourceRuntime *owner, const Options &options, const Package &package)
        : owner(owner), options(options), package(package) {}

    ~Engine()
    {
        if (ctx) {
            WebApi::shutdown(ctx);
            // Nothing goes out at the end of things: Core is done with the host.
            for (const Request &r : requests) {
                if (r.timer) {
                    r.timer->stop();
                    r.timer->deleteLater();
                }
            }
            for (const Waiting &w : waiting) {
                JS_FreeValue(ctx, w.resolve);
                JS_FreeValue(ctx, w.reject);
            }
            for (const Program &p : programs) {
                for (const JSValue v : p.readers)
                    JS_FreeValue(ctx, v);
                for (const JSValue v : p.waiters)
                    JS_FreeValue(ctx, v);
            }
            for (JSValue v : {helper, ns, start})
                JS_FreeValue(ctx, v);
            JS_FreeContext(ctx);
        }
        if (rt)
            JS_FreeRuntime(rt);
    }

    static Engine *self(JSContext *ctx) { return static_cast<Engine *>(JS_GetContextOpaque(ctx)); }

    // Where the plugin's own words end and the engine's begin: an error of one
    // of the limits it holds, which the plugin can catch but didn't mean.
    bool engineLimit(JSValueConst thrown) const
    {
        if (!JS_IsError(thrown))
            return false;
        const JSValue message = JS_GetPropertyStr(ctx, thrown, "message");
        QString text;
        const bool known = cstring(ctx, message, &text);
        JS_FreeValue(ctx, message);
        if (JS_HasException(ctx))
            JS_FreeValue(ctx, JS_GetException(ctx));
        return known && (text == "out of memory" || text == "Maximum call stack size exceeded");
    }

    // --- starting ---

    JSValue compile() const
    {
        const auto name = package.entry.toUtf8();
        return JS_Eval(ctx, package.source.constData(), package.source.size(), name.constData(),
                       JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    }

    // One file: an import has nothing to come from.
    static char *normalize(JSContext *ctx, const char *, const char *name, void *)
    {
        JS_ThrowReferenceError(ctx, "a plugin is a single file; it can't import %s", name);
        return nullptr;
    }

    static JSModuleDef *load(JSContext *ctx, const char *name, void *)
    {
        JS_ThrowReferenceError(ctx, "a plugin is a single file; it can't import %s", name);
        return nullptr;
    }

    static int interruptCb(JSContext *, void *p) { return static_cast<Engine *>(p)->deadline.hasExpired(); }

    // A rejection nobody took: it goes, and the engine stays.
    static void rejectionCb(JSContext *, JSValueConst, JSValueConst, bool, void *) {}

    void loadTexts(const QString &code, QString *error)
    {
        texts.clear();
        options.language = code;
        if (!isLanguage(code))
            return;
        const auto bytes = ::Package::read(options.directory, "locales/" + code + ".json", ::Package::MaxLocaleBytes);
        if (bytes.isEmpty())
            return;
        const auto doc = QJsonDocument::fromJson(bytes);
        if (!doc.isObject()) {
            if (error)
                *error = QStringLiteral("locales/%1.json isn't a table of text").arg(code);
            return;
        }
        if (error)
            *error = QString();
        const auto table = doc.object();
        for (auto it = table.cbegin(); it != table.cend(); ++it)
            texts.insert(it.key(), it.value().toString());
    }

    void loadStorage()
    {
        QFile file(options.dataDir + QStringLiteral("/storage.json"));
        if (file.open(QIODevice::ReadOnly))
            storage = QJsonDocument::fromJson(file.readAll()).object();
    }

    // The functions of the console, the host, and a request's answer, which
    // the globals below are made of; a program's, of the object spawn gives.
    static JSValue consoleFn(JSContext *, JSValueConst, int, JSValueConst *, int);
    static JSValue hostFn(JSContext *, JSValueConst, int, JSValueConst *, int);
    static JSValue okFn(JSContext *, JSValueConst, int, JSValueConst *, int, JSValueConst *);
    static JSValue badFn(JSContext *, JSValueConst, int, JSValueConst *, int, JSValueConst *);
    static JSValue programFn(JSContext *, JSValueConst, int, JSValueConst *, int, JSValueConst *);
    static QString platformName();
    static QString archName();

    // One value of Core's, as the plugin sees it: an absent one is undefined,
    // and CBOR's null is JavaScript's.
    JSValue jsFromVariant(const QVariant &value)
    {
        if (!value.isValid() || value.metaType() == QMetaType::fromType<std::nullptr_t>())
            return JS_NULL;
        switch (value.metaType().id()) {
        case QMetaType::Bool:
            return JS_NewBool(ctx, value.toBool());
        case QMetaType::Int:
        case QMetaType::LongLong:
            return JS_NewInt64(ctx, value.toLongLong());
        case QMetaType::UInt:
        case QMetaType::ULongLong: {
            const qulonglong number = value.toULongLong();
            return number <= quint64(std::numeric_limits<qlonglong>::max())
                ? JS_NewInt64(ctx, qlonglong(number)) : JS_NewFloat64(ctx, double(number));
        }
        case QMetaType::Double:
        case QMetaType::Float:
            return JS_NewFloat64(ctx, value.toDouble());
        case QMetaType::QString:
            return stringValue(ctx, value.toString());
        case QMetaType::QVariantMap: {
            JSValue object = JS_NewObjectProto(ctx, JS_NULL);
            if (JS_IsException(object))
                return object;
            const auto map = value.toMap();
            for (auto it = map.cbegin(); it != map.cend(); ++it) {
                if (JS_SetPropertyStr(ctx, object, it.key().toUtf8().constData(), jsFromVariant(it.value())) < 0) {
                    JS_FreeValue(ctx, object);
                    return JS_EXCEPTION;
                }
            }
            return object;
        }
        case QMetaType::QVariantList: {
            JSValue array = JS_NewArray(ctx);
            if (JS_IsException(array))
                return array;
            const auto list = value.toList();
            for (qsizetype i = 0; i < list.size(); ++i) {
                if (JS_SetPropertyUint32(ctx, array, uint32_t(i), jsFromVariant(list.at(i))) < 0) {
                    JS_FreeValue(ctx, array);
                    return JS_EXCEPTION;
                }
            }
            return array;
        }
        default:
            return JS_UNDEFINED;
        }
    }

    // The JSON value of one of the plugin's answers, within what a frame holds.
    // False, with the engine's word of it pending, for what has none.
    QJsonValue jsonOf(JSValueConst value, bool *good)
    {
        *good = false;
        const JSValue text = JS_JSONStringify(ctx, value, JS_UNDEFINED, JS_UNDEFINED);
        if (JS_IsException(text))
            return {};
        if (!JS_IsString(text)) {
            JS_FreeValue(ctx, text);
            return {};
        }
        size_t size = 0;
        const char *raw = JS_ToCStringLen(ctx, &size, text);
        JS_FreeValue(ctx, text);
        if (!raw)
            return {};
        const QByteArray bytes(raw, qsizetype(size));
        JS_FreeCString(ctx, raw);
        if (bytes.size() > MaxResultBytes)
            return {};
        // Qt's reader takes an object or an array at the top, so a bare value
        // goes in an array to come back out of one.
        const auto doc = QJsonDocument::fromJson(QByteArrayLiteral("[") + bytes + QByteArrayLiteral("]"));
        if (!doc.isArray() || doc.array().size() != 1)
            return {};
        *good = true;
        return doc.array().first();
    }

    // The storage, whole, or nothing: a crash leaves the last file of it.
    JSValue storageWrite()
    {
        QDir().mkpath(options.dataDir);
        QFile part(options.dataDir + QStringLiteral("/storage.json.part"));
        part.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
        if (!part.open(QIODevice::WriteOnly | QIODevice::Truncate)
            || part.write(QJsonDocument(storage).toJson(QJsonDocument::Compact)) < 0 || !part.flush()) {
            return throwError(ctx, "the plugin's storage couldn't be written");
        }
        part.close();
        if (!replaceFile(part.fileName(), options.dataDir + QStringLiteral("/storage.json")))
            return throwError(ctx, "the plugin's storage couldn't be written");
        return JS_UNDEFINED;
    }

    bool installGlobals()
    {
        static const JSCFunctionListEntry consoleEntries[] = {
            JS_CFUNC_MAGIC_DEF("log", 1, consoleFn, 0),
            JS_CFUNC_MAGIC_DEF("info", 1, consoleFn, 0),
            JS_CFUNC_MAGIC_DEF("warn", 1, consoleFn, 1),
            JS_CFUNC_MAGIC_DEF("error", 1, consoleFn, 2),
        };
        static const JSCFunctionListEntry hostEntries[] = {
            JS_CFUNC_MAGIC_DEF("language", 0, hostFn, HLanguage),
            JS_CFUNC_MAGIC_DEF("t", 1, hostFn, HT),
            JS_CFUNC_MAGIC_DEF("setting", 1, hostFn, HSetting),
            JS_CFUNC_MAGIC_DEF("openURL", 1, hostFn, HOpenURL),
            JS_CFUNC_MAGIC_DEF("signInPrompt", 1, hostFn, HSignInPrompt),
            JS_CFUNC_MAGIC_DEF("removeDataDir", 1, hostFn, HRemoveDataDir),
            JS_CFUNC_MAGIC_DEF("waitForRedirect", 1, hostFn, HWaitForRedirect),
            JS_CFUNC_MAGIC_DEF("webSignIn", 1, hostFn, HWebSignIn),
            JS_CFUNC_MAGIC_DEF("spawn", 2, hostFn, HSpawn),
        };
        static const JSCFunctionListEntry cryptoEntries[] = {
            JS_CFUNC_MAGIC_DEF("md5", 1, hostFn, HMd5),
            JS_CFUNC_MAGIC_DEF("aesEcbEncrypt", 2, hostFn, HAesEcb),
        };
        static const JSCFunctionListEntry storageEntries[] = {
            JS_CFUNC_MAGIC_DEF("get", 1, hostFn, HStorageGet),
            JS_CFUNC_MAGIC_DEF("set", 2, hostFn, HStorageSet),
            JS_CFUNC_MAGIC_DEF("remove", 1, hostFn, HStorageRemove),
        };
        const JSValue global = JS_GetGlobalObject(ctx);
        JSValue console = JS_NewObjectProto(ctx, JS_NULL);
        JSValue host = JS_NewObjectProto(ctx, JS_NULL);
        JSValue crypto = JS_NewObjectProto(ctx, JS_NULL);
        JSValue store = JS_NewObjectProto(ctx, JS_NULL);
        // A property set answers 1 when it went, and -1 when it didn't; a
        // function list, 0 when it went.
        const bool ok = !JS_IsException(console) && !JS_IsException(host) && !JS_IsException(crypto)
            && !JS_IsException(store)
            && JS_SetPropertyFunctionList(ctx, console, consoleEntries, 4) == 0
            && JS_SetPropertyFunctionList(ctx, host, hostEntries, 9) == 0
            && JS_SetPropertyFunctionList(ctx, crypto, cryptoEntries, 2) == 0
            && JS_SetPropertyFunctionList(ctx, store, storageEntries, 3) == 0
            && JS_SetPropertyStr(ctx, host, "platform", stringValue(ctx, platformName())) >= 0
            && JS_SetPropertyStr(ctx, host, "arch", stringValue(ctx, archName())) >= 0
            && JS_SetPropertyStr(ctx, host, "dir", stringValue(ctx, options.directory)) >= 0
            && JS_SetPropertyStr(ctx, host, "dataDir", stringValue(ctx, options.dataDir)) >= 0
            && JS_SetPropertyStr(ctx, host, "crypto", crypto) >= 0
            && JS_SetPropertyStr(ctx, host, "storage", store) >= 0
            && JS_SetPropertyStr(ctx, global, "console", console) >= 0
            && JS_SetPropertyStr(ctx, global, "host", host) >= 0;
        JS_FreeValue(ctx, global);
        return ok;
    }

    // --- starting ---

    bool begin(QString *error)
    {
        *error = QString();
        // What the manifest permits, as the web API and spawn read it.
        const auto permissions = package.manifest.value(QStringLiteral("permissions")).toMap();
        network = permissions.value(QStringLiteral("network")).toStringList();
        const QVariant process = permissions.value(QStringLiteral("process"));
        programsAllowed = process.toStringList();
        if (process.metaType() == QMetaType::fromType<bool>() && process.toBool())
            programsAllowed = QStringList{QStringLiteral("*")};

        rt = JS_NewRuntime();
        if (!rt) {
            *error = QStringLiteral("out of memory");
            return false;
        }
        JS_SetMemoryLimit(rt, MemoryLimit);
        JS_SetMaxStackSize(rt, StackLimit);
        JS_SetCanBlock(rt, false);
        JS_SetModuleLoaderFunc(rt, normalize, load, nullptr);
        JS_SetInterruptHandler(rt, interruptCb, this);
        JS_SetHostPromiseRejectionTracker(rt, rejectionCb, nullptr);
        deadline = QDeadlineTimer(TurnMs);
        ctx = JS_NewContext(rt);
        if (!ctx) {
            *error = QStringLiteral("out of memory");
            return false;
        }
        JS_SetContextOpaque(ctx, this);
        // The web API holds what console and host stand on; it goes first.
        WebApi::Options web;
        web.allowHosts = network;
        if (!programsAllowed.isEmpty() && options.granted)
            web.allowHosts << QStringLiteral("127.0.0.1") << QStringLiteral("localhost");
        if (!WebApi::install(ctx, web)) {
            *error = QStringLiteral("the web API couldn't be made");
            return false;
        }
        WebApi::setWake(ctx, [this] { wake(); });
        loadTexts(options.language, error);
        if (!error->isEmpty())
            return false;
        loadStorage();
        if (!installGlobals()) {
            *error = QStringLiteral("the host couldn't be made");
            return false;
        }
        static const char lockdownName[] = "<lockdown>";
        const JSValue locked = JS_Eval(ctx, lockdown, sizeof(lockdown) - 1, lockdownName, JS_EVAL_TYPE_GLOBAL);
        JS_FreeValue(ctx, locked);
        if (JS_IsException(locked)) {
            JSValue reason = JS_GetException(ctx);
            *error = messageOf(ctx, reason);
            JS_FreeValue(ctx, reason);
            return false;
        }
        // Bind the export, argument and completion callbacks to helperBody.
        const QByteArray helperSource
            = QByteArrayLiteral("(function (fn, arg, ok, bad) {") + QByteArray(helperBody) + "})";
        helper = JS_Eval(ctx, helperSource.constData(), helperSource.size(), "<host-call>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(helper)) {
            JSValue reason = JS_GetException(ctx);
            *error = messageOf(ctx, reason);
            JS_FreeValue(ctx, reason);
            return false;
        }
        JSValue module = compile();
        if (JS_IsException(module)) {
            JSValue reason = JS_GetException(ctx);
            *error = QStringLiteral("the plugin's code can't be compiled: ") + messageOf(ctx, reason);
            JS_FreeValue(ctx, reason);
            return false;
        }
        // The module value is consumed by the evaluation: a second of it stays
        // for the namespace, which holds what the plugin exported.
        evaluating = true;
        JSValue evaluated = JS_EvalFunction(ctx, JS_DupValue(ctx, module));
        evaluating = false;
        if (JS_IsException(evaluated)) {
            JSValue reason = JS_GetException(ctx);
            *error = messageOf(ctx, reason);
            JS_FreeValue(ctx, reason);
            JS_FreeValue(ctx, module);
            return false;
        }
        ns = JS_GetModuleNamespace(ctx, static_cast<JSModuleDef *>(JS_VALUE_GET_PTR(module)));
        JS_FreeValue(ctx, module);
        if (JS_IsException(ns)) {
            JSValue reason = JS_GetException(ctx);
            *error = messageOf(ctx, reason);
            JS_FreeValue(ctx, reason);
            JS_FreeValue(ctx, evaluated);
            return false;
        }
        start = evaluated;
        pump();
        if (interrupted) {
            // A plugin stuck from the start has nothing to answer with.
            *error = QStringLiteral("the plugin's top level was stuck in its code");
            return false;
        }
        return true;
    }

    // --- the turn ---

    void wake()
    {
        if (!ctx) {
            // The engine isn't up yet; start() pumps what is queued.
            woke = true;
            return;
        }
        if (depth > 0) {
            woke = true; // kept for when the run is over
            return;
        }
        pump();
    }

    void pump()
    {
        if (!ctx || !rt)
            return;
        // The pump is a run as much as any: while it goes, no frame of Core's
        // is dispatched into the middle of the plugin's code.
        Guard guard(*this);
        woke = false;
        interrupted = false;
        deadline = QDeadlineTimer(TurnMs);
        int count = 0;
        bool cut = false;
        while (JS_IsJobPending(rt)) {
            if (deadline.hasExpired()) {
                cut = true;
                break;
            }
            if (count >= MaxJobs)
                break;
            JSContext *job = nullptr;
            if (JS_ExecutePendingJob(rt, &job) < 0) {
                // What a job threw on its own was no request's answer: those
                // the helper reports through bad. Whatever it was, it goes.
                cut = deadline.hasExpired();
                JS_FreeValue(ctx, JS_GetException(ctx));
                ++count;
                if (cut)
                    break;
            } else {
                ++count;
            }
        }
        if (cut) {
            interruptAll();
            return;
        }
        checkStarted();
        if (JS_IsJobPending(rt))
            // The bound cut the batch short: the rest goes over the event
            // loop, which keeps timers and Core's frames moving meanwhile.
            QMetaObject::invokeMethod(owner, [this] { wake(); }, Qt::QueuedConnection);
    }

    void interruptAll()
    {
        // The engine was stuck in the plugin's code: every request on it ends,
        // and the engine stays for the next one.
        interrupted = true;
        const auto keys = requests.keys();
        for (const int key : keys)
            fail(key, "interrupt", "the plugin was stuck in its code");
        if (JS_HasException(ctx))
            JS_FreeValue(ctx, JS_GetException(ctx));
        woke = false;
    }

    void checkStarted()
    {
        // Until JS_EvalFunction returns, start is unset although a top-level
        // await may be pending: a wake from the plugin's own first setTimeout
        // must not read that as a module without a top-level await.
        if (reported || evaluating)
            return;
        const auto state = JS_IsUndefined(start) ? JS_PROMISE_FULFILLED : JS_PromiseState(ctx, start);
        
        fflush(stderr);
        if (state == JS_PROMISE_PENDING)
            return;
        reported = true;
        if (state == JS_PROMISE_FULFILLED || state == JS_PROMISE_REJECTED) {
            // A rejection of the top level is like any other: it goes, and the
            // plugin answers with what it has.
            JS_FreeValue(ctx, JS_PromiseResult(ctx, start));
        } else if (JS_HasException(ctx)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
        }
        JS_FreeValue(ctx, start);
        start = JS_UNDEFINED;
        emit owner->started(true, {});
    }

    // --- frames out ---

    void finish(int key, const QVariantMap &result)
    {
        const Request r = requests.take(key);
        if (r.signIn && !result.value("ok").toBool())
            WebApi::cancelRequest(ctx, key);
        if (r.timer) {
            r.timer->stop();
            r.timer->deleteLater();
        }
        releaseWaitings(key);
        if (currentKey == key) {
            current.clear();
            currentKey = 0;
        }
        emit owner->frame(result);
    }

    void fail(int key, const QString &code, const QString &message)
    {
        const QString id = requests.value(key).id;
        finish(key, failed(id, code, message));
    }

    bool failById(const QString &id, const QString &code, const QString &message)
    {
        for (auto it = requests.cbegin(), end = requests.cend(); it != end; ++it) {
            if (it->id == id) {
                fail(it.key(), code, message);
                return true;
            }
        }
        return false;
    }

    void releaseWaitings(int ownerKey)
    {
        for (auto it = waiting.begin(); it != waiting.end();) {
            if (it->owner == ownerKey) {
                JS_FreeValue(ctx, it->resolve);
                JS_FreeValue(ctx, it->reject);
                it = waiting.erase(it);
            } else {
                ++it;
            }
        }
    }

    // A service of Core's, asked with a frame: the promise goes to the plugin,
    // and the id of the frame carries the answer back.
    JSValue awaitCore(int kind, QVariantMap frame)
    {
        JSValue funcs[2];
        const JSValue promise = JS_NewPromiseCapability(ctx, funcs);
        if (JS_IsException(promise))
            return promise;
        const QString id = QString::number(++sequence);
        frame.insert(QStringLiteral("id"), id);
        const int request = currentKey ? currentKey : WebApi::requestKey(ctx);
        waiting.insert(id, Waiting{kind, request, funcs[0], funcs[1]});
        emit owner->frame(frame);
        emit owner->stirred();
        return promise;
    }

    void settle(const QString &id, bool rejected, JSValue value)
    {
        const Waiting w = waiting.take(id);
        const JSValue ret = JS_Call(ctx, rejected ? w.reject : w.resolve, JS_UNDEFINED, 1, &value);
        JS_FreeValue(ctx, value);
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, w.resolve);
        JS_FreeValue(ctx, w.reject);
        if (JS_HasException(ctx))
            JS_FreeValue(ctx, JS_GetException(ctx));
    }

    // --- what Core asks ---

    void request(const QVariantMap &frame)
    {
        const QString id = frame.value(QStringLiteral("id")).toString();
        const QString method = frame.value(QStringLiteral("method")).toString();
        // The request is on the books before anything of it runs: whatever
        // turns it away answers through its key, never by a lost frame.
        const int key = ++nextKey;
        auto *timer = new QTimer(owner);
        timer->setSingleShot(true);
        connect(timer, &QTimer::timeout, owner, [this, key] { fail(key, "timeout", "the request took too long"); });
        const bool signIn = method == QLatin1String("signIn");
        requests.insert(key, Request{id, timer, signIn});
        timer->start(qBound(1, frame.value(QStringLiteral("timeoutMs"), PluginChannel::DefaultDurationMs).toInt(),
                            PluginChannel::MaxDurationMs));
        if (!reported) {
            // Core never asks before the hello; a frame that slips in ahead
            // still gets its answer, so no request is left hanging.
            fail(key, "unsupported", "the plugin isn't ready");
            return;
        }
        // The export, read off the module's namespace.
        JSValue fn = JS_GetPropertyStr(ctx, ns, method.toUtf8().constData());
        if (JS_IsException(fn)) {
            JSValue reason = JS_GetException(ctx);
            fail(key, "engine", messageOf(ctx, reason));
            JS_FreeValue(ctx, reason);
            return;
        }
        if (!JS_IsFunction(ctx, fn)) {
            JS_FreeValue(ctx, fn);
            fail(key, "unsupported", "the plugin has no " + method);
            return;
        }
        JSValue arg = JS_UNDEFINED;
        if (frame.contains(QStringLiteral("args")))
            arg = jsFromVariant(frame.value(QStringLiteral("args")));
        JSValue token = JS_NewInt32(ctx, key);
        JSValue ok = JS_NewCFunctionData(ctx, okFn, 1, 0, 1, &token);
        JSValue bad = JS_NewCFunctionData(ctx, badFn, 2, 0, 1, &token);
        JSValue call[] = {fn, arg, ok, bad};
        Guard guard(*this);
        deadline = QDeadlineTimer(TurnMs);
        QScopedValueRollback<int> scope(WebApi::requestKey(ctx), signIn ? key : 0);
        current = id;
        currentKey = key;
        const JSValue answer = JS_IsException(arg) || JS_IsException(ok) || JS_IsException(bad)
            ? JS_EXCEPTION
            : JS_Call(ctx, helper, JS_UNDEFINED, 4, call);
        current.clear();
        currentKey = 0;
        if (JS_IsException(answer)) {
            // Nothing of the plugin's gets out of the helper: what does is the
            // engine's own, cut off or out of what it may hold.
            if (deadline.hasExpired()) {
                interruptAll();
            } else {
                JSValue reason = JS_GetException(ctx);
                fail(key, "engine", messageOf(ctx, reason));
                JS_FreeValue(ctx, reason);
            }
        }
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, arg);
        JS_FreeValue(ctx, ok);
        JS_FreeValue(ctx, bad);
        JS_FreeValue(ctx, token);
        JS_FreeValue(ctx, answer);
        if (interrupted)
            return; // every request is over; nothing of the plugin's runs on
        pump();
    }

    void configure(const QVariantMap &frame)
    {
        // Each that's there replaces what was; the rest stays as it was.
        if (frame.contains(QStringLiteral("settings")))
            options.settings = frame.value(QStringLiteral("settings")).toMap();
        const QString language = frame.value(QStringLiteral("language")).toString();
        if (!language.isEmpty())
            loadTexts(language, nullptr);
        if (frame.contains(QStringLiteral("granted")))
            options.granted = frame.value(QStringLiteral("granted")).toBool();
    }

    void serviceResult(const QVariantMap &frame)
    {
        Guard guard(*this);
        deadline = QDeadlineTimer(TurnMs);
        const QString type = frame.value(QStringLiteral("type")).toString();
        const int key = waiting.value(frame.value(QStringLiteral("id")).toString()).owner;
        QScopedValueRollback<int> scope(WebApi::requestKey(ctx), requests.value(key).signIn ? key : 0);
        // A program's doings come by pid, not by the id of a frame asked for.
        if (type == QStringLiteral("spawnLine")) {
            const auto it = programs.find(frame.value(QStringLiteral("pid")).toInt());
            if (it != programs.end()) {
                const auto line = frame.value(QStringLiteral("line"));
                if (!line.isValid() || line.isNull()) {
                    // The last one: nothing more comes, whoever waits gets null.
                    it->ended = true;
                    for (const JSValue reader : std::exchange(it->readers, {})) {
                        JSValue none = JS_NULL;
                        const JSValue ret = JS_Call(ctx, reader, JS_UNDEFINED, 1, &none);
                        JS_FreeValue(ctx, reader);
                        JS_FreeValue(ctx, ret);
                    }
                } else if (!it->readers.isEmpty()) {
                    JSValue text = stringValue(ctx, line.toString());
                    const JSValue reader = it->readers.takeFirst();
                    const JSValue ret = JS_Call(ctx, reader, JS_UNDEFINED, 1, &text);
                    JS_FreeValue(ctx, text);
                    JS_FreeValue(ctx, reader);
                    JS_FreeValue(ctx, ret);
                } else {
                    it->lines << line.toString();
                }
            }
        } else if (type == QStringLiteral("spawnExit")) {
            const auto it = programs.find(frame.value(QStringLiteral("pid")).toInt());
            if (it != programs.end()) {
                it->exited = true;
                it->ended = true;
                it->code = frame.value(QStringLiteral("code")).toInt();
                for (const JSValue waiter : std::exchange(it->waiters, {})) {
                    JSValue code = JS_NewInt32(ctx, it->code);
                    const JSValue ret = JS_Call(ctx, waiter, JS_UNDEFINED, 1, &code);
                    JS_FreeValue(ctx, code);
                    JS_FreeValue(ctx, waiter);
                    JS_FreeValue(ctx, ret);
                }
                for (const JSValue reader : std::exchange(it->readers, {})) {
                    JSValue none = JS_NULL;
                    const JSValue ret = JS_Call(ctx, reader, JS_UNDEFINED, 1, &none);
                    JS_FreeValue(ctx, reader);
                    JS_FreeValue(ctx, ret);
                }
            }
        } else if (type == QStringLiteral("spawnStderr")) {
            const auto it = programs.find(frame.value(QStringLiteral("pid")).toInt());
            if (it != programs.end())
                it->errors = frame.value(QStringLiteral("tail")).toString();
        } else {
            const QString id = frame.value(QStringLiteral("id")).toString();
            if (!waiting.contains(id))
                return;
            switch (waiting.value(id).kind) {
            case OpenURL: // urlResult {id, ok, message?}
                if (frame.value(QStringLiteral("ok")).toBool())
                    settle(id, false, JS_UNDEFINED);
                else
                    settle(id, true, errorHeld(ctx, frame.value(QStringLiteral("message")).toString()));
                break;
            case WebSignIn: // webSignInResult {id, cookie} or {id, error}
                if (frame.contains(QStringLiteral("error")))
                    settle(id, true, errorHeld(ctx, frame.value(QStringLiteral("error")).toString()));
                else
                    settle(id, false,
                           jsFromVariant(QVariantMap{{QStringLiteral("cookie"), frame.value(QStringLiteral("cookie"))}}));
                break;
            case Redirect: // redirectResult {id, query} or {id, error}
                if (frame.contains(QStringLiteral("error")))
                    settle(id, true, errorHeld(ctx, frame.value(QStringLiteral("error")).toString()));
                else
                    settle(id, false, jsFromVariant(frame.value(QStringLiteral("query"))));
                break;
            case Spawn: // spawnResult {id, ok:true, pid} or {id, ok:false, message}
                if (frame.value(QStringLiteral("ok")).toBool())
                    settle(id, false, makeProgram(frame.value(QStringLiteral("pid")).toInt()));
                else
                    settle(id, true, errorHeld(ctx, frame.value(QStringLiteral("message")).toString()));
                break;
            }
        }
        pump();
    }

    JSValue makeProgram(int pid)
    {
        // The program's side of the channel holds its state by pid from now on.
        programs.insert(pid, Program{});
        JSValue object = JS_NewObjectProto(ctx, JS_NULL);
        if (JS_IsException(object))
            return object;
        JSValue token = JS_NewInt32(ctx, pid);
        const auto bind = [this, &object, &token](const char *name, int op, int arity) {
            return JS_SetPropertyStr(ctx, object, name, JS_NewCFunctionData(ctx, programFn, arity, op, 1, &token)) >= 0;
        };
        const bool ok = JS_SetPropertyStr(ctx, object, "pid", JS_NewInt32(ctx, pid)) >= 0 && bind("write", Write, 1)
            && bind("closeStdin", CloseStdin, 0) && bind("readLine", ReadLine, 0) && bind("wait", WaitExit, 0)
            && bind("kill", Kill, 0) && bind("errorOutput", ErrorOutput, 0);
        JS_FreeValue(ctx, token);
        if (!ok) {
            JS_FreeValue(ctx, object);
            return JS_EXCEPTION;
        }
        return object;
    }

    QStringList exports() const
    {
        QStringList out;
        if (!ctx || JS_IsUndefined(ns))
            return out;
        JSPropertyEnum *tab = nullptr;
        uint32_t count = 0;
        if (JS_GetOwnPropertyNames(ctx, &tab, &count, ns, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
            if (JS_HasException(ctx))
                JS_FreeValue(ctx, JS_GetException(ctx));
            return out;
        }
        for (uint32_t i = 0; i < count; ++i) {
            const char *name = JS_AtomToCString(ctx, tab[i].atom);
            if (name && strcmp(name, "default") != 0)
                out << QString::fromUtf8(name);
            if (name)
                JS_FreeCString(ctx, name);
            JS_FreeAtom(ctx, tab[i].atom);
        }
        js_free(ctx, tab);
        std::sort(out.begin(), out.end());
        return out;
    }
};

// --- console ---

// What was logged stays in the host: only that it was, at what level, and by
// which request. The text itself never goes over the channel.
JSValue SourceRuntime::Engine::consoleFn(JSContext *ctx, JSValueConst, int, JSValueConst *, int magic)
{
    auto *e = self(ctx);
    emit e->owner->frame(QVariantMap{{"type", "log"},
                                     {"id", QString::number(++e->sequence)},
                                     {"requestId", e->current},
                                     {"level", magic}});
    return JS_UNDEFINED;
}

// --- the answers of a request ---

JSValue SourceRuntime::Engine::okFn(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv, int, JSValueConst *data)
{
    auto *e = self(ctx);
    const int key = JS_VALUE_GET_INT(data[0]);
    const auto it = e->requests.constFind(key);
    if (it == e->requests.cend())
        return JS_UNDEFINED; // the request was ended; what it answers goes
    bool good = false;
    const QJsonValue value = e->jsonOf(argc > 0 ? argv[0] : JS_UNDEFINED, &good);
    if (!good) {
        const QString message = JS_HasException(ctx) ? QString() : QStringLiteral("the answer can't be a JSON value");
        QString why = message;
        if (why.isEmpty()) {
            JSValue reason = JS_GetException(ctx);
            why = messageOf(ctx, reason);
            JS_FreeValue(ctx, reason);
        }
        e->fail(key, "engine", why);
        return JS_UNDEFINED;
    }
    e->finish(key, answered(it->id, jsonVariant(value)));
    return JS_UNDEFINED;
}

JSValue SourceRuntime::Engine::badFn(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv, int, JSValueConst *data)
{
    auto *e = self(ctx);
    const int key = JS_VALUE_GET_INT(data[0]);
    if (!e->requests.contains(key))
        return JS_UNDEFINED;
    QString code = argc > 0 ? stringOf(ctx, argv[0]) : QString();
    QString message = argc > 1 ? stringOf(ctx, argv[1]) : QString();
    // The error once more, as a third argument: a limit of the engine's, which
    // the plugin caught, is not the plugin's saying.
    if (argc > 2 && e->engineLimit(argv[2]))
        code = QStringLiteral("engine");
    e->finish(key, failed(e->requests.value(key).id, code, message));
    return JS_UNDEFINED;
}

// --- the host global ---

JSValue SourceRuntime::Engine::hostFn(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv, int magic)
{
    auto *e = self(ctx);
    switch (magic) {
    case HLanguage:
        return stringValue(ctx, e->options.language);
    case HT: {
        const QString text = argc > 0 ? stringOf(ctx, argv[0]) : QString();
        const QString translated = e->texts.value(text);
        return stringValue(ctx, translated.isEmpty() ? text : translated);
    }
    case HSetting: {
        const QString key = argc > 0 ? stringOf(ctx, argv[0]) : QString();
        return stringValue(ctx, e->options.settings.value(key).toString());
    }
    case HOpenURL: {
        const QString address = argc > 0 ? stringOf(ctx, argv[0]) : QString();
        // Only pages: a plugin can't have the system open just anything.
        const QUrl url(address, QUrl::StrictMode);
        if (!url.isValid() || (url.scheme() != u"https" && url.scheme() != u"http"))
            return throwError(ctx, "not a web address: " + address);
        return e->awaitCore(OpenURL, QVariantMap{{"type", "openURL"}, {"url", address}});
    }
    case HSignInPrompt: {
        if (argc < 1 || !JS_IsObject(argv[0]))
            return JS_ThrowTypeError(ctx, "signInPrompt needs an object of qr and text");
        const QString qr = propText(ctx, argv[0], "qr");
        const QString text = propText(ctx, argv[0], "text");
        QVariantMap frame{{"type", "signInPrompt"}, {"prompt", QVariantMap{{"qr", qr}, {"text", text}}}};
        if (const int key = WebApi::requestKey(ctx)) {
            if (!e->requests.contains(key))
                return JS_UNDEFINED;
            frame.insert("requestId", e->requests.value(key).id);
        }
        emit e->owner->frame(frame);
        emit e->owner->stirred();
        return JS_UNDEFINED;
    }
    case HRemoveDataDir: {
        const QString name = argc > 0 ? stringOf(ctx, argv[0]) : QString();
        const QString wrong = QStringLiteral("not a folder of the plugin's data: ") + name;
        // Only something within its own data, and not all of it, which holds ours.
        if (name.isEmpty() || QDir::isAbsolutePath(name) || QDir::cleanPath(name) == u"."
#ifdef Q_OS_WIN
            || name.contains(u':')
#endif
        )
            return throwError(ctx, wrong);
        int depth = 0;
        for (const auto &part : name.split(u'/', Qt::SkipEmptyParts)) {
            if (part == u"..") {
                if (--depth < 0)
                    return throwError(ctx, wrong);
            } else if (part != u".") {
                ++depth;
            }
        }
        const QString target = QDir::cleanPath(e->options.dataDir + u'/' + name);
        if (!target.startsWith(e->options.dataDir + u'/'))
            return throwError(ctx, wrong);
        return QDir(target).removeRecursively() ? JS_UNDEFINED
                                                : throwError(ctx, "the folder couldn't be removed");
    }
    case HWaitForRedirect: {
        if (e->network.isEmpty())
            return throwError(ctx, "waitForRedirect needs the network permission");
        if (argc < 1 || !JS_IsObject(argv[0]))
            return JS_ThrowTypeError(ctx, "waitForRedirect needs an object");
        const JSValue portValue = JS_GetPropertyStr(ctx, argv[0], "port");
        int32_t port = 0;
        JS_ToInt32(ctx, &port, portValue);
        JS_FreeValue(ctx, portValue);
        const JSValue timeoutValue = JS_GetPropertyStr(ctx, argv[0], "timeout");
        double timeout = 0;
        JS_ToFloat64(ctx, &timeout, timeoutValue);
        JS_FreeValue(ctx, timeoutValue);
        if (JS_HasException(ctx))
            JS_FreeValue(ctx, JS_GetException(ctx));
        QString page = propText(ctx, argv[0], "page");
        if (page.isEmpty())
            page = QString::fromLatin1(RedirectPage);
        // A sign-in waits on the listener; without a say, five minutes.
        const qint64 wait = timeout > 0 ? qint64(timeout) : SignInTimeoutMs;
        return e->awaitCore(Redirect, QVariantMap{{"type", "waitForRedirect"},
                                                  {"port", port},
                                                  {"path", propText(ctx, argv[0], "path")},
                                                  {"timeout", wait},
                                                  {"page", page}});
    }
    case HWebSignIn: {
        if (e->network.isEmpty())
            return throwError(ctx, "webSignIn needs the network permission");
        if (argc < 1 || !JS_IsObject(argv[0]))
            return JS_ThrowTypeError(ctx, "webSignIn needs an object");
        const QString url = propText(ctx, argv[0], "url");
        const QString cookiesOf = propText(ctx, argv[0], "cookiesOf");
        const QString userAgent = propText(ctx, argv[0], "userAgent");
        const JSValue untilValue = JS_GetPropertyStr(ctx, argv[0], "until");
        QStringList until;
        if (JS_IsArray(untilValue)) {
            int32_t count = 0;
            const JSValue length = JS_GetPropertyStr(ctx, untilValue, "length");
            JS_ToInt32(ctx, &count, length);
            JS_FreeValue(ctx, length);
            for (int32_t i = 0; i < count; ++i) {
                const JSValue item = JS_GetPropertyUint32(ctx, untilValue, uint32_t(i));
                until << stringOf(ctx, item);
                JS_FreeValue(ctx, item);
            }
        }
        JS_FreeValue(ctx, untilValue);
        if (JS_HasException(ctx))
            JS_FreeValue(ctx, JS_GetException(ctx));
        const QUrl page(url, QUrl::StrictMode);
        if (!page.isValid() || page.scheme() != u"https" || page.host().isEmpty())
            return throwError(ctx, "not a secure web address to sign in on: " + url);
        const QUrl where(cookiesOf, QUrl::StrictMode);
        if (!where.isValid() || where.scheme() != u"https" || where.host().isEmpty())
            return throwError(ctx, "cookiesOf isn't a secure web address: " + cookiesOf);
        if (!webAllows(e->network, where.host()))
            return throwError(ctx, "the plugin can't reach " + where.host() + ", so it can't have its cookies");
        if (until.isEmpty())
            return throwError(ctx, "webSignIn needs the names of the cookies that say it's done, as until");
        return e->awaitCore(WebSignIn, QVariantMap{{"type", "webSignIn"},
                                                   {"url", url},
                                                   {"cookiesOf", cookiesOf},
                                                   {"until", until},
                                                   {"userAgent", userAgent}});
    }
    case HSpawn: {
        if (e->programsAllowed.isEmpty())
            return throwError(ctx, "spawn needs the process permission");
        if (!e->options.granted)
            return throwError(ctx, "the listener hasn't allowed this plugin to start programs");
        if (e->programs.size() >= MaxPrograms)
            return throwError(ctx, "the plugin has too many programs running");
        const QString given = argc > 0 ? stringOf(ctx, argv[0]) : QString();
        QStringList args;
        if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
            if (!JS_IsArray(argv[1]))
                return JS_ThrowTypeError(ctx, "the arguments of a program are a list of strings");
            int32_t count = 0;
            const JSValue length = JS_GetPropertyStr(ctx, argv[1], "length");
            JS_ToInt32(ctx, &count, length);
            JS_FreeValue(ctx, length);
            if (JS_HasException(ctx))
                JS_FreeValue(ctx, JS_GetException(ctx));
            for (int32_t i = 0; i < count; ++i) {
                const JSValue item = JS_GetPropertyUint32(ctx, argv[1], uint32_t(i));
                args << stringOf(ctx, item);
                JS_FreeValue(ctx, item);
            }
            if (JS_HasException(ctx))
                JS_FreeValue(ctx, JS_GetException(ctx));
        }
        QString command = given;
        // A path with a separator, given relatively, comes out of its folder.
        if (!QDir::isAbsolutePath(command) && (command.contains(u'/') || command.contains(u'\\')))
            command = QDir::cleanPath(e->options.directory + u'/' + command);
        if (!allows(e->programsAllowed, e->options.directory, command, &command))
            return throwError(ctx, given + " isn't one of the programs in the plugin's process permission");
        return e->awaitCore(Spawn, QVariantMap{{"type", "spawn"}, {"command", command}, {"args", args}});
    }
    case HMd5: {
        const QString text = argc > 0 ? stringOf(ctx, argv[0]) : QString();
        return stringValue(ctx, QString::fromLatin1(
                                    QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Md5).toHex()));
    }
    case HAesEcb: {
        // host.crypto.aesEcbEncrypt takes the key first.
        const QString key = argc > 0 ? stringOf(ctx, argv[0]) : QString();
        const QString text = argc > 1 ? stringOf(ctx, argv[1]) : QString();
        QString why;
        const QByteArray out = aesEcb(key.toUtf8(), text.toUtf8(), &why);
        if (out.isEmpty() && !why.isEmpty())
            return throwError(ctx, why);
        return stringValue(ctx, QString::fromLatin1(out.toHex()));
    }
    case HStorageGet: {
        const QString key = argc > 0 ? stringOf(ctx, argv[0]) : QString();
        if (!e->storage.contains(key))
            return JS_UNDEFINED;
        return e->jsFromVariant(e->storage.value(key).toVariant());
    }
    case HStorageSet: {
        const QString key = argc > 0 ? stringOf(ctx, argv[0]) : QString();
        bool good = false;
        const QJsonValue value = e->jsonOf(argc > 1 ? argv[1] : JS_UNDEFINED, &good);
        if (!good) {
            // What JSON couldn't take is the engine's word of it, still pending.
            if (JS_HasException(ctx))
                return JS_EXCEPTION;
            return JS_ThrowTypeError(ctx, "the value can't be kept in storage");
        }
        e->storage.insert(key, value);
        return e->storageWrite();
    }
    case HStorageRemove: {
        const QString key = argc > 0 ? stringOf(ctx, argv[0]) : QString();
        e->storage.remove(key);
        return e->storageWrite();
    }
    }
    return JS_UNDEFINED;
}

// --- a program the plugin started ---

JSValue SourceRuntime::Engine::programFn(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv, int magic,
                                         JSValueConst *data)
{
    auto *e = self(ctx);
    const int pid = JS_VALUE_GET_INT(data[0]);
    const auto it = e->programs.find(pid);
    if (it == e->programs.end())
        return JS_UNDEFINED;
    switch (magic) {
    case Write:
        if (argc > 0) {
            emit e->owner->frame(QVariantMap{{"type", "spawnWrite"}, {"pid", pid}, {"text", stringOf(ctx, argv[0])}});
            emit e->owner->stirred();
        }
        return JS_UNDEFINED;
    case CloseStdin:
        emit e->owner->frame(QVariantMap{{"type", "spawnClose"}, {"pid", pid}});
        emit e->owner->stirred();
        return JS_UNDEFINED;
    case Kill:
        emit e->owner->frame(QVariantMap{{"type", "spawnKill"}, {"pid", pid}});
        emit e->owner->stirred();
        return JS_UNDEFINED;
    case ErrorOutput:
        return stringValue(ctx, it->errors);
    case ReadLine: {
        // Its next line of output, or null once it's done.
        JSValue funcs[2];
        const JSValue promise = JS_NewPromiseCapability(ctx, funcs);
        if (JS_IsException(promise))
            return promise;
        if (!it->lines.isEmpty()) {
            JSValue line = stringValue(ctx, it->lines.takeFirst());
            JS_Call(ctx, funcs[0], JS_UNDEFINED, 1, &line);
            JS_FreeValue(ctx, line);
            JS_FreeValue(ctx, funcs[0]);
            JS_FreeValue(ctx, funcs[1]);
        } else if (it->ended) {
            JSValue none = JS_NULL;
            JS_Call(ctx, funcs[0], JS_UNDEFINED, 1, &none);
            JS_FreeValue(ctx, funcs[0]);
            JS_FreeValue(ctx, funcs[1]);
        } else {
            it->readers << funcs[0];
            JS_FreeValue(ctx, funcs[1]);
        }
        return promise;
    }
    case WaitExit: {
        // Its exit code, once it stopped.
        JSValue funcs[2];
        const JSValue promise = JS_NewPromiseCapability(ctx, funcs);
        if (JS_IsException(promise))
            return promise;
        if (it->exited) {
            JSValue code = JS_NewInt32(ctx, it->code);
            JS_Call(ctx, funcs[0], JS_UNDEFINED, 1, &code);
            JS_FreeValue(ctx, code);
            JS_FreeValue(ctx, funcs[0]);
            JS_FreeValue(ctx, funcs[1]);
        } else {
            it->waiters << funcs[0];
            JS_FreeValue(ctx, funcs[1]);
        }
        return promise;
    }
    }
    return JS_UNDEFINED;
}

// --- where the host is ---

QString SourceRuntime::Engine::platformName()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("darwin");
#elif defined(Q_OS_WIN)
    return QStringLiteral("windows");
#else
    return QStringLiteral("linux");
#endif
}

QString SourceRuntime::Engine::archName()
{
#if defined(Q_PROCESSOR_ARM_64)
    return QStringLiteral("arm64");
#elif defined(Q_PROCESSOR_X86_64)
    return QStringLiteral("amd64");
#elif defined(Q_PROCESSOR_X86_32)
    return QStringLiteral("386");
#elif defined(Q_PROCESSOR_ARM)
    return QStringLiteral("arm");
#else
    return QString();
#endif
}

// --- the runtime ---

SourceRuntime::SourceRuntime(Options options, Package package, QObject *parent)
    : QObject(parent), m_engine(std::make_unique<Engine>(this, std::move(options), std::move(package)))
{
    connect(this, &SourceRuntime::started, this, [this](bool ok) { m_loaded = ok; });
}

SourceRuntime::~SourceRuntime() = default;

// Reads plugin.json and the entry, erasing a TypeScript entry. Nothing of the
// plugin runs: what it says is all there is, until start().
bool SourceRuntime::prepare(const Options &options, Package *package, QString *error)
{
    *error = QString();
    const QString root = QDir(options.directory).canonicalPath();
    if (root.isEmpty()) {
        *error = QStringLiteral("the plugin's folder can't be read");
        return false;
    }
    const auto bytes = ::Package::read(root, QStringLiteral("plugin.json"), ::Package::MaxManifestBytes);
    if (bytes.isEmpty()) {
        *error = QStringLiteral("plugin.json is missing or unreadable");
        return false;
    }
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(bytes, &parse);
    if (!doc.isObject()) {
        *error = QStringLiteral("plugin.json isn't a JSON object: ") + parse.errorString();
        return false;
    }
    package->manifest = doc.object().toVariantMap();
    package->id = package->manifest.value(QStringLiteral("id")).toString();
    static const QRegularExpression name(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.-]*$"));
    if (package->id.isEmpty() || !name.match(package->id).hasMatch()) {
        *error = QStringLiteral("plugin.json needs an id of letters, digits, dots, dashes or underscores");
        return false;
    }
    QString main = package->manifest.value(QStringLiteral("main")).toString();
    if (main.isEmpty())
        main = QStringLiteral("index.js");
    if (::Package::file(root, main).isEmpty()) {
        *error = QStringLiteral("main must be a file in the plugin's folder: ") + main;
        return false;
    }
    package->playback = package->manifest.value(QStringLiteral("playback")).toString();
    if (package->playback.isEmpty())
        package->playback = QStringLiteral("stream");
    auto source = ::Package::read(root, main, ::Package::MaxSourceBytes);
    if (source.isEmpty()) {
        *error = main + QStringLiteral(" is missing or unreadable");
        return false;
    }
    if (source.contains(u'\0') || !source.isValidUtf8()) {
        *error = main + QStringLiteral(" isn't UTF-8 text");
        return false;
    }
    if (main.endsWith(u".ts")) {
        // A TypeScript entry: what Core erased in its own turn, or erased here.
        if (!options.erasedFile.isEmpty()) {
            QFile erased(options.erasedFile);
            if (!erased.open(QIODevice::ReadOnly) || (source = erased.read(::Package::MaxSourceBytes + 1)).isEmpty()
                || source.size() > ::Package::MaxSourceBytes || source.contains(u'\0') || !source.isValidUtf8()) {
                *error = QStringLiteral("the erased file isn't JavaScript text");
                return false;
            }
        } else {
            QByteArray out;
            if (!TypeErasure::erase(main, source, &out, error)) {
                if (error->isEmpty())
                    *error = QStringLiteral("the plugin's TypeScript can't be erased");
                return false;
            }
            source = out;
        }
    }
    package->entry = main;
    package->source = source;
    return true;
}

bool SourceRuntime::start(QString *error)
{
    return m_engine->begin(error);
}

bool SourceRuntime::busy() const
{
    return m_engine && m_engine->depth > 0;
}

QStringList SourceRuntime::exports() const
{
    return m_engine->exports();
}

void SourceRuntime::request(const QVariantMap &frame)
{
    m_engine->request(frame);
}

bool SourceRuntime::abort(const QString &id, const QString &code, const QString &message)
{
    return m_engine->failById(id, code, message);
}

void SourceRuntime::serviceResult(const QVariantMap &frame)
{
    m_engine->serviceResult(frame);
}

void SourceRuntime::configure(const QVariantMap &frame)
{
    m_engine->configure(frame);
}

void SourceRuntime::wake()
{
    m_engine->wake();
}

// Core is done with the host: whatever the plugin has queued, it runs now.
void SourceRuntime::poke()
{
    m_engine->wake();
}

