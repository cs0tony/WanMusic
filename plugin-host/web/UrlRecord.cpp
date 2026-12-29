// SPDX-License-Identifier: Apache-2.0
#include "UrlRecord.h"
#include "Utf8.h"

#include <QUrl>
#include <algorithm>
#include <array>
#include <cstring>

namespace WebApi {
namespace {
constexpr int Eof = -1;

// The percent-encode sets of the standard as bits over ASCII; a code point
// above U+007E is in every set.
enum { C0 = 1, FragmentSet = 2, QuerySet = 4, SpecialQuery = 8, PathSet = 16, Userinfo = 32, Component = 64, Form = 128 };

const int *encodeSets()
{
    static const auto table = [] {
        std::array<int, 128> sets{};
        const auto has = [](const char *set, int c) { return c > 0 && std::strchr(set, char(c)) != nullptr; };
        for (int b = 0; b < 128; ++b) {
            int s = (b < 0x20 || b > 0x7e) ? C0 : 0;
            if (s || has(" \"<>`", b))
                s |= FragmentSet;
            const int q = (s & C0) || has(" \"#<>", b);
            if (q)
                s |= QuerySet;
            if (q || b == '\'')
                s |= SpecialQuery;
            const int p = q || has("?^`{}", b);
            if (p)
                s |= PathSet;
            const int u = p || has("/:;=@[\\]|", b);
            if (u)
                s |= Userinfo;
            const int c = u || has("$%&+,", b);
            if (c)
                s |= Component;
            if (c || has("!'()~", b))
                s |= Form;
            sets[size_t(b)] = s;
        }
        return sets;
    }();
    return table.data();
}

const char *hexDigits = "0123456789ABCDEF";

void appendPercentEncoded(QString *out, uint cp, int set)
{
    if (cp < 0x80) {
        if (encodeSets()[cp] & set) {
            out->append('%');
            out->append(QLatin1Char(hexDigits[cp >> 4]));
            out->append(QLatin1Char(hexDigits[cp & 15]));
        } else {
            out->append(QChar(ushort(cp)));
        }
        return;
    }
    char bytes[4];
    int n;
    if (cp < 0x800) {
        bytes[0] = char(0xC0 | cp >> 6);
        n = 1;
    } else if (cp < 0x10000) {
        bytes[0] = char(0xE0 | cp >> 12);
        bytes[1] = char(0x80 | (cp >> 6 & 0x3F));
        n = 2;
    } else {
        bytes[0] = char(0xF0 | cp >> 18);
        bytes[1] = char(0x80 | (cp >> 12 & 0x3F));
        bytes[2] = char(0x80 | (cp >> 6 & 0x3F));
        n = 3;
    }
    bytes[n] = char(0x80 | (cp & 0x3F));
    for (int i = 0; i <= n; ++i) {
        const auto b = uchar(bytes[i]);
        out->append('%');
        out->append(QLatin1Char(hexDigits[b >> 4]));
        out->append(QLatin1Char(hexDigits[b & 15]));
    }
}

// Walks the code points of s, a lone surrogate read as U+FFFD.
template <typename F> void forEachCodePoint(const QString &s, F f)
{
    for (int i = 0; i < s.size(); ++i) {
        uint c = s.at(i).unicode();
        if (QChar::isHighSurrogate(c) && i + 1 < s.size() && QChar::isLowSurrogate(s.at(i + 1).unicode())) {
            c = QChar::surrogateToUcs4(s.at(i), s.at(i + 1));
            ++i;
        } else if (c >= 0xD800 && c < 0xE000)
            c = 0xFFFD;
        f(c);
    }
}

QString percentEncode(const QString &s, int set)
{
    QString out;
    out.reserve(s.size());
    forEachCodePoint(s, [&](uint c) { appendPercentEncoded(&out, c, set); });
    return out;
}

int unhex(QChar c)
{
    const int v = c.unicode();
    return v >= '0' && v <= '9' ? v - '0' : v >= 'a' && v <= 'f' ? v - 'a' + 10 : v >= 'A' && v <= 'F' ? v - 'A' + 10 : -1;
}

// Percent-decodes s to bytes, the UTF-8 of the rest; '+' is a space with plus.
QByteArray percentDecodeBytes(const QString &s, bool plus)
{
    QByteArray out;
    out.reserve(s.size());
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == '%' && i + 2 < s.size() && unhex(s.at(i + 1)) >= 0 && unhex(s.at(i + 2)) >= 0) {
            out.append(char(unhex(s.at(i + 1)) << 4 | unhex(s.at(i + 2))));
            i += 2;
        } else if (plus && c == '+') {
            out.append(' ');
        } else if (c.unicode() < 0x80) {
            out.append(char(c.unicode()));
        } else {
            uint cp = c.unicode();
            if (QChar::isHighSurrogate(cp) && i + 1 < s.size() && QChar::isLowSurrogate(s.at(i + 1).unicode())) {
                cp = QChar::surrogateToUcs4(c, s.at(i + 1));
                ++i;
            } else if (cp >= 0xD800 && cp < 0xE000)
                cp = 0xFFFD;
            if (cp < 0x800) {
                out.append(char(0xC0 | cp >> 6));
            } else if (cp < 0x10000) {
                out.append(char(0xE0 | cp >> 12));
                out.append(char(0x80 | (cp >> 6 & 0x3F)));
            } else {
                out.append(char(0xF0 | cp >> 18));
                out.append(char(0x80 | (cp >> 12 & 0x3F)));
                out.append(char(0x80 | (cp >> 6 & 0x3F)));
            }
            out.append(char(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

bool isAsciiAlpha(int c) { return c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z'; }
bool isDigit(int c) { return c >= '0' && c <= '9'; }
bool isAsciiDigit(QChar c) { return c.isDigit() && c.unicode() < 0x80; }

QString defaultPort(const QString &scheme)
{
    if (scheme == "http" || scheme == "ws")
        return "80";
    if (scheme == "https" || scheme == "wss")
        return "443";
    if (scheme == "ftp")
        return "21";
    return {};
}

bool isWindowsDriveLetter(const QString &s)
{
    return s.size() == 2 && isAsciiAlpha(s.at(0).unicode()) && (s.at(1) == ':' || s.at(1) == '|');
}

// A Windows drive letter at i: two code points, then its end or a path
// delimiter, as the standard defines "starts with a Windows drive letter".
bool startsWithWindowsDriveLetter(const QString &s, int i)
{
    if (i + 1 >= s.size() || !isWindowsDriveLetter(s.mid(i, 2)))
        return false;
    if (i + 2 == s.size())
        return true;
    const int c = s.at(i + 2).unicode();
    return c == '/' || c == '\\' || c == '?' || c == '#';
}

bool isNormalizedWindowsDriveLetter(const QString &s)
{
    // The letter's case does not matter, only its second code point.
    return s.size() == 2 && isAsciiAlpha(s.at(0).unicode()) && s.at(1) == ':';
}

// --- hosts ----------------------------------------------------------------------

bool parseIPv6(const QString &s, QString *out)
{
    ushort pieces[8] = {};
    int index = 0, compress = -1, p = 0;
    const auto c = [&] { return p < s.size() ? s.at(p).unicode() : Eof; };
    if (c() == ':') {
        if (p + 1 >= s.size() || s.at(p + 1) != ':')
            return false;
        p += 2;
        compress = ++index;
    }
    while (c() != Eof) {
        if (index == 8)
            return false;
        if (c() == ':') {
            if (compress >= 0)
                return false;
            ++p;
            compress = ++index;
            continue;
        }
        uint value = 0;
        int length = 0;
        while (length < 4 && p < s.size() && unhex(s.at(p)) >= 0) {
            value = value << 4 | uint(unhex(s.at(p)));
            ++p;
            ++length;
        }
        if (c() == '.') {
            if (length == 0)
                return false;
            p -= length;
            if (index > 6)
                return false;
            int numbers = 0;
            while (c() != Eof) {
                int ipv4 = -1;
                if (numbers > 0) {
                    if (c() == '.' && numbers < 4)
                        ++p;
                    else
                        return false;
                }
                if (c() < '0' || c() > '9')
                    return false;
                while (c() >= '0' && c() <= '9') {
                    const int number = c() - '0';
                    if (ipv4 == -1)
                        ipv4 = number;
                    else if (ipv4 == 0)
                        return false;
                    else
                        ipv4 = ipv4 * 10 + number;
                    if (ipv4 > 255)
                        return false;
                    ++p;
                }
                pieces[index] = ushort(pieces[index] << 8 | ipv4);
                if (++numbers == 2 || numbers == 4)
                    ++index;
            }
            if (numbers != 4)
                return false;
            break;
        }
        if (c() == ':') {
            ++p;
            if (c() == Eof)
                return false;
        } else if (c() != Eof) {
            return false;
        }
        pieces[index++] = ushort(value);
    }
    if (compress >= 0) {
        const int swaps = index - compress;
        for (int i = 0; i < swaps; ++i) {
            const int from = index - 1 - i;
            const int to = 7 - i;
            pieces[to] = pieces[from];
            pieces[from] = 0;
        }
    } else if (index != 8) {
        return false;
    }
    // RFC 5952 serialization: the longest run of two or more zero groups is
    // compressed, the first when two are equally long.
    int best = -1, bestLength = 1;
    for (int i = 0; i < 8; ++i) {
        if (pieces[i] != 0)
            continue;
        int end = i;
        while (end < 8 && pieces[end] == 0)
            ++end;
        if (end - i > bestLength) {
            best = i;
            bestLength = end - i;
        }
        i = end - 1;
    }
    out->clear();
    for (int i = 0; i < 8; ++i) {
        if (i == best) {
            // The compressed run reads "::": it separates the groups before
            // and after it by itself.
            out->append("::");
            i += bestLength - 1;
        } else {
            out->append(QString::number(pieces[i], 16));
            if (i < 7 && i + 1 != best)
                out->append(':');
        }
    }
    return true;
}

// The IPv4 number parser; false unless s is a number in radix 8, 10 or 16.
bool parseIPv4Number(const QString &s, qulonglong *out)
{
    if (s.isEmpty())
        return false;
    int radix = 10;
    QString digits = s;
    if (s.size() >= 2 && s.at(0) == '0' && (s.at(1) == 'x' || s.at(1) == 'X')) {
        digits = s.mid(2);
        radix = 16;
    } else if (s.size() >= 2 && s.at(0) == '0') {
        digits = s.mid(1);
        radix = 8;
    }
    if (digits.isEmpty()) {
        *out = 0;
        return true;
    }
    qulonglong n = 0;
    for (const QChar c : digits) {
        const int d = isAsciiDigit(c) ? c.unicode() - '0' : radix == 16 && unhex(c) >= 0 ? unhex(c) : -1;
        if (d < 0 || d >= radix)
            return false;
        n = n * radix + uint(d);
        if (n > (qulonglong(1) << 32))
            n = (qulonglong(1) << 32) + 1;
    }
    *out = n;
    return true;
}

bool parseIPv4(QString s, QString *out)
{
    if (s.endsWith('.') && s.size() > 1)
        s.chop(1);
    if (s.count('.') > 3)
        return false;
    const auto parts = s.split('.');
    qulonglong numbers[4] = {};
    for (int i = 0; i < parts.size(); ++i) {
        if (!parseIPv4Number(parts.at(i), &numbers[i]))
            return false;
        if (i + 1 < parts.size() && numbers[i] > 255)
            return false;
    }
    const int n = parts.size();
    if (numbers[n - 1] >= (qulonglong(1) << (8 * (5 - n))))
        return false;
    qulonglong ipv4 = numbers[n - 1];
    for (int i = 0; i + 1 < n; ++i)
        ipv4 += numbers[i] << (8 * (3 - i));
    *out = QString("%1.%2.%3.%4").arg(ipv4 >> 24 & 255).arg(ipv4 >> 16 & 255).arg(ipv4 >> 8 & 255).arg(ipv4 & 255);
    return true;
}

bool endsInNumber(const QString &ascii)
{
    QString s = ascii;
    if (s.endsWith('.'))
        s.chop(1);
    const QString last = s.mid(s.lastIndexOf('.') + 1);
    if (last.isEmpty())
        return false;
    if (std::all_of(last.begin(), last.end(), isAsciiDigit))
        return true;
    qulonglong n = 0;
    return parseIPv4Number(last, &n);
}

bool isForbiddenHostCodePoint(int c)
{
    // '%' is a forbidden domain code point, checked after the domain is
    // decoded; it is legal in an opaque host.
    return c <= 0x20 || c == 0x7F || std::strchr("#/:<>?@[\\]^|", c) != nullptr;
}

// Punycode labels pass through as they are: with the URL Standard's relaxed
// IDNA, an ASCII domain keeps its labels whatever ToASCII thinks of them.
// domain to ASCII: per label, so that empty labels and those around dots
// stay as they are.
bool domainToAscii(const QString &domain, QString *out)
{
    if (domain.isEmpty())
        return false;
    const auto labels = domain.split('.');
    for (const QString &label : labels) {
        const bool ascii = std::all_of(label.begin(), label.end(), [](QChar c) { return c.unicode() < 0x80; });
        if (ascii) {
            for (const QChar c : label)
                if (isForbiddenHostCodePoint(c.unicode()))
                    return false;
            *out += label.toLower();
        } else {
            const QString ace = QString::fromLatin1(QUrl::toAce(label));
            if (ace.isEmpty())
                return false;
            *out += ace;
        }
        out->append('.');
    }
    out->chop(1);
    return true;
}

// The host parser. A special scheme's host is a domain or an IP address;
// any other scheme's is opaque.
bool parseHost(const QString &input, bool opaque, QString *out)
{
    if (input.startsWith('[')) {
        if (!input.endsWith(']') || input.size() < 2)
            return false;
        QString address;
        if (!parseIPv6(input.mid(1, input.size() - 2), &address))
            return false;
        *out = "[" + address + "]";
        return true;
    }
    if (opaque) {
        for (const QChar c : input)
            if (c.unicode() < 0x80 && isForbiddenHostCodePoint(c.unicode()))
                return false;
        *out = percentEncode(input, C0);
        return true;
    }
    const QByteArray bytes = percentDecodeBytes(input, false);
    if (std::any_of(bytes.begin(), bytes.end(), [](char c) { return isForbiddenHostCodePoint(uchar(c)); }))
        return false;
    QString domain;
    if (!Utf8Decoder::strict(bytes, &domain))
        return false;
    QString ascii;
    if (!domainToAscii(domain, &ascii))
        return false;
    if (std::any_of(ascii.begin(), ascii.end(), [](QChar c) { return c.unicode() < 0x20 || c.unicode() == 0x7F || c == '%'; }))
        return false;
    // Nothing is written until the host is known to parse.
    if (endsInNumber(ascii))
        return parseIPv4(ascii, out);
    *out = ascii;
    return true;
}
} // namespace

bool UrlRecord::isSpecial(const QString &scheme)
{
    return scheme == "ftp" || scheme == "file" || scheme == "http" || scheme == "https" || scheme == "ws" || scheme == "wss";
}

QString UrlRecord::percentDecode(const QString &text, bool plusAsSpace)
{
    return Utf8Decoder::lossy(percentDecodeBytes(text, plusAsSpace));
}

QString UrlRecord::utf8Decode(const QByteArray &bytes)
{
    return Utf8Decoder::lossy(bytes);
}

QList<UrlRecord::FormPair> UrlRecord::parseForm(const QString &query)
{
    QList<FormPair> pairs;
    if (query.isEmpty())
        return pairs;
    for (const QString &sequence : query.split('&')) {
        if (sequence.isEmpty())
            continue;
        const int eq = sequence.indexOf('=');
        const QString name = eq < 0 ? sequence : sequence.left(eq);
        const QString value = eq < 0 ? QString() : sequence.mid(eq + 1);
        pairs.append({percentDecode(name, true), percentDecode(value, true)});
    }
    return pairs;
}

QString UrlRecord::formSerialize(const QList<FormPair> &pairs)
{
    QString out;
    for (int i = 0; i < pairs.size(); ++i) {
        if (i > 0)
            out.append('&');
        const auto encode = [&out](const QString &s) {
            forEachCodePoint(s, [&](uint c) {
                if (c == ' ')
                    out.append('+');
                else
                    appendPercentEncoded(&out, c, Form);
            });
        };
        encode(pairs.at(i).first);
        out.append('=');
        encode(pairs.at(i).second);
    }
    return out;
}

QString UrlRecord::href() const
{
    QString out = scheme + ':';
    if (hasHost) {
        out += "//" + username;
        if (!password.isEmpty())
            out += ':' + password;
        if (!username.isEmpty() || !password.isEmpty())
            out += '@';
        out += host;
        if (!port.isEmpty())
            out += ':' + port;
    } else if (!opaquePath && path.startsWith("//")) {
        // A path that starts with "//" would read as a host.
        out += "/.";
    }
    out += path;
    if (hasQuery)
        out += '?' + query;
    if (hasFragment)
        out += '#' + fragment;
    return out;
}

QString UrlRecord::search() const
{
    return query.isEmpty() ? QString() : '?' + query;
}

QString UrlRecord::hash() const
{
    return fragment.isEmpty() ? QString() : '#' + fragment;
}

QString UrlRecord::origin() const
{
    if (scheme == "ftp" || scheme == "http" || scheme == "https" || scheme == "ws" || scheme == "wss")
        return scheme + "://" + host + (port.isEmpty() ? QString() : ':' + port);
    if (scheme == "blob") {
        UrlRecord inner;
        if (parse(path, nullptr, &inner) && (inner.scheme == "http" || inner.scheme == "https"))
            return inner.origin();
    }
    return "null";
}

bool UrlRecord::parse(const QString &raw, const UrlRecord *base, UrlRecord *url, int override)
{
    // A plain parse strips leading and trailing C0 controls and spaces; a
    // setter's does not. Every tab or newline goes in both.
    QString s = raw;
    if (override < 0) {
        int start = 0, end = s.size();
        while (start < end && s.at(start).unicode() <= 0x20)
            ++start;
        while (end > start && s.at(end - 1).unicode() <= 0x20)
            --end;
        s = s.mid(start, end - start);
    }
    for (int i = 0; i < s.size();) {
        if (s.at(i) == '\t' || s.at(i) == '\n' || s.at(i) == '\r')
            s.remove(i, 1);
        else
            ++i;
    }

    if (override < 0)
        *url = UrlRecord{};
    const int n = s.size();
    QString buffer;
    QStringList segments;
    // Only a path start override reads and rewrites the record's path; the
    // other setters must leave it alone.
    const bool usesPath = override < 0 || override == PathStart;
    // Empty segments matter: "/x/" is two segments, one of them empty.
    if (usesPath && !url->opaquePath && !url->path.isEmpty())
        segments = url->path.mid(1).split('/', Qt::KeepEmptyParts);
    bool atSign = false, insideBrackets = false, passwordToken = false;
    const auto special = [&] { return isSpecial(url->scheme); };
    const auto shorten = [&] {
        if (url->scheme == "file" && segments.size() == 1 && isNormalizedWindowsDriveLetter(segments.first()))
            return;
        if (!segments.isEmpty())
            segments.removeLast();
    };
    // The states a setter starts at are State's (FileHost = 18); the rest
    // follow them.
    enum { NoScheme = 8, SpecialRelativeOrAuthority, PathOrAuthority, Relative, RelativeSlash,
           SpecialAuthoritySlashes, SpecialAuthorityIgnoreSlashes, Authority, File, FileSlash = 17,
           Path = 19, OpaquePath = 20 };

    int state = override >= 0 ? override : SchemeStart;
    for (int i = 0;; ++i) {
        const int c = i < n ? s.at(i).unicode() : Eof;
        // Ends a component: the slash of a path, or its equivalent under a special scheme.
        const bool slash = c == '/' || (special() && c == '\\');
        switch (state) {
        case SchemeStart:
            if (isAsciiAlpha(c)) {
                buffer = QChar(ushort(c | 0x20));
                state = Scheme;
            } else if (override < 0) {
                state = NoScheme;
                i = -1;
            } else {
                return false;
            }
            break;
        case Scheme:
            if (isAsciiAlpha(c) || isDigit(c) || c == '+' || c == '-' || c == '.') {
                buffer += QChar(ushort(c | 0x20));
            } else if (c == ':') {
                if (override >= 0) {
                    if (special() != isSpecial(buffer))
                        return false;
                    if ((!url->username.isEmpty() || !url->password.isEmpty() || !url->port.isEmpty())
                        && buffer == "file")
                        return false;
                    if (url->scheme == "file" && url->host.isEmpty())
                        return false;
                    url->scheme = buffer;
                    // The new scheme may retire the port as its default.
                    if (url->port == defaultPort(buffer))
                        url->port.clear();
                    return true;
                }
                url->scheme = buffer;
                buffer.clear();
                if (url->scheme == "file")
                    state = File;
                else if (isSpecial(url->scheme) && base && base->scheme == url->scheme)
                    state = SpecialRelativeOrAuthority;
                else if (isSpecial(url->scheme))
                    state = SpecialAuthoritySlashes;
                else if (i + 1 < n && s.at(i + 1) == '/') {
                    state = PathOrAuthority;
                    ++i;
                } else
                    state = OpaquePath;
            } else if (override < 0) {
                buffer.clear();
                state = NoScheme;
                i = -1;
            } else {
                return false;
            }
            break;
        case NoScheme:
            if (!base || (base->opaquePath && c != '#'))
                return false;
            if (base->opaquePath) {
                // Only a fragment is relative to an opaque path.
                url->scheme = base->scheme;
                url->path = base->path;
                url->opaquePath = true;
                url->query = base->query;
                url->hasQuery = base->hasQuery;
                url->fragment.clear();
                url->hasFragment = true;
                state = Fragment;
            } else {
                state = base->scheme == "file" ? File : Relative;
                --i;
            }
            break;
        case SpecialRelativeOrAuthority:
            if (c == '/' && i + 1 < n && s.at(i + 1) == '/') {
                ++i;
                state = SpecialAuthorityIgnoreSlashes;
            } else {
                state = Relative;
                --i;
            }
            break;
        case PathOrAuthority:
            if (c == '/') {
                state = Authority;
            } else {
                url->hasHost = false;
                url->host.clear();
                state = Path;
                --i;
            }
            break;
        case Relative:
            url->scheme = base->scheme;
            if (c == '/' || (special() && c == '\\')) {
                state = RelativeSlash;
            } else if (url->scheme == "file") {
                state = File;
                --i;
            } else {
                url->username = base->username;
                url->password = base->password;
                url->host = base->host;
                url->hasHost = base->hasHost;
                url->port = base->port;
                url->path = base->path;
                segments = url->path.mid(1).split('/', Qt::KeepEmptyParts);
                url->query = base->query;
                url->hasQuery = base->hasQuery;
                if (c == '?') {
                    url->query.clear();
                    url->hasQuery = true;
                    state = Query;
                } else if (c == '#') {
                    url->fragment.clear();
                    url->hasFragment = true;
                    state = Fragment;
                } else if (c != Eof) {
                    url->query.clear();
                    url->hasQuery = false;
                    if (c != '/')
                        shorten();
                    state = Path;
                    --i;
                }
            }
            break;
        case RelativeSlash:
            if (special() && c == '/') {
                state = SpecialAuthorityIgnoreSlashes;
            } else if (c == '/') {
                state = Authority;
            } else {
                url->username = base->username;
                url->password = base->password;
                url->host = base->host;
                url->hasHost = base->hasHost;
                url->port = base->port;
                state = Path;
                --i;
            }
            break;
        case SpecialAuthoritySlashes:
            if (c == '/' && i + 1 < n && s.at(i + 1) == '/') {
                ++i;
                state = SpecialAuthorityIgnoreSlashes;
            } else {
                state = SpecialAuthorityIgnoreSlashes;
                --i;
            }
            break;
        case SpecialAuthorityIgnoreSlashes:
            if (!slash) {
                state = Authority;
                --i;
            }
            break;
        case Authority:
            if (c == '@') {
                // Credentials accumulate: a second @ encodes itself into
                // what the first one already wrote.
                if (atSign)
                    buffer.prepend("%40");
                atSign = true;
                const int colon = buffer.indexOf(':');
                const QString head = colon < 0 ? buffer : buffer.left(colon);
                if (!passwordToken)
                    url->username += percentEncode(head, Userinfo);
                else
                    url->password += percentEncode(head, Userinfo);
                if (colon >= 0) {
                    passwordToken = true;
                    url->password += percentEncode(buffer.mid(colon + 1), Userinfo);
                }
                buffer.clear();
            } else if (c == Eof || slash || c == '?' || c == '#') {
                // The host state re-reads the buffer from its first code
                // point, where it splits off the port.
                if (atSign && buffer.isEmpty())
                    return false;
                i -= buffer.size() + 1;
                buffer.clear();
                state = Host;
            } else {
                buffer += QChar(ushort(c));
            }
            break;
        case Host:
        case Hostname:
            // A host or hostname setter on a file: URL takes the file host
            // steps, which map localhost to the empty host.
            if (override >= 0 && url->scheme == "file") {
                state = FileHost;
                --i;
                break;
            }
            if (c == ':' && !insideBrackets) {
                QString host;
                if (buffer.isEmpty() || !parseHost(buffer, !special(), &host))
                    return false;
                // A hostname setter stops at the colon; a host setter goes on
                // to the port it names.
                if (override == Hostname)
                    return false;
                url->host = host;
                url->hasHost = true;
                buffer.clear();
                state = Port;
                if (override >= 0)
                    override = Port;
            } else if (c == Eof || slash || c == '?' || c == '#') {
                if (buffer.isEmpty() && special())
                    return false;
                if (buffer.isEmpty() && override >= 0 && (!url->username.isEmpty() || !url->password.isEmpty() || !url->port.isEmpty()))
                    return false;
                QString host;
                if (!parseHost(buffer, !special(), &host))
                    return false;
                url->host = host;
                url->hasHost = true;
                buffer.clear();
                if (override >= 0)
                    return true;
                state = PathStart;
                --i;
            } else {
                insideBrackets = c == '[' || (insideBrackets && c != ']');
                buffer += QChar(ushort(c));
            }
            break;
        case Port:
            if (isDigit(c)) {
                buffer += QChar(ushort(c));
            } else if (c == Eof || slash || c == '?' || c == '#' || override >= 0) {
                if (!buffer.isEmpty()) {
                    bool ok = false;
                    const qulonglong number = buffer.toULongLong(&ok);
                    if (!ok || number > 65535)
                        return false;
                    const QString port = QString::number(number);
                    url->port = port == defaultPort(url->scheme) ? QString() : port;
                    buffer.clear();
                    if (override >= 0)
                        return true;
                } else if (override >= 0) {
                    // A port setter with no digits fails.
                    return false;
                }
                state = PathStart;
                --i;
            } else {
                return false;
            }
            break;
        case File:
            // The scheme is set here too: File is also entered from a file
            // base with the scheme still unset.
            url->scheme = "file";
            url->host.clear();
            url->hasHost = true;
            if (slash) {
                state = FileSlash;
            } else if (base && base->scheme == "file") {
                url->host = base->host;
                url->path = base->path;
                segments = url->path.mid(1).split('/', Qt::KeepEmptyParts);
                url->query = base->query;
                url->hasQuery = base->hasQuery;
                if (c == '?') {
                    url->query.clear();
                    state = Query;
                } else if (c == '#') {
                    url->fragment.clear();
                    url->hasFragment = true;
                    state = Fragment;
                } else if (c != Eof) {
                    url->query.clear();
                    url->hasQuery = false;
                    if (startsWithWindowsDriveLetter(s, i))
                        segments.clear();
                    else
                        shorten();
                    state = Path;
                    --i;
                }
            } else if (startsWithWindowsDriveLetter(s, i)) {
                // The drive letter quirk: the base path goes and the letter
                // starts the path, normalized there.
                segments.clear();
                state = Path;
                --i;
            } else {
                state = Path;
                --i;
            }
            break;
        case FileSlash:
            if (slash) {
                state = FileHost;
            } else {
                if (base && base->scheme == "file") {
                    url->host = base->host;
                    const QString first = base->path.section('/', 1, 1);
                    if (!startsWithWindowsDriveLetter(s, i) && isNormalizedWindowsDriveLetter(first))
                        segments += first;
                }
                state = Path;
                --i;
            }
            break;
        case FileHost:
            if (c == Eof || slash || c == '?' || c == '#') {
                // The drive letter quirk runs in a plain parse only; a host
                // setter parses the buffer as a host.
                if (override < 0 && isWindowsDriveLetter(buffer)) {
                    state = Path;
                    --i;
                } else {
                    QString host;
                    if (!buffer.isEmpty() && !parseHost(buffer, false, &host))
                        return false;
                    if (host == "localhost")
                        host.clear();
                    url->host = host;
                    buffer.clear();
                    if (override >= 0)
                        return true;
                    state = PathStart;
                    --i;
                }
            } else {
                buffer += QChar(ushort(c));
            }
            break;
        case PathStart:
            if (special()) {
                state = Path;
                if (!slash)
                    --i;
            } else if (override < 0 && c == '?') {
                url->query.clear();
                url->hasQuery = true;
                state = Query;
            } else if (override < 0 && c == '#') {
                url->fragment.clear();
                url->hasFragment = true;
                state = Fragment;
            } else if (c != Eof) {
                state = Path;
                if (c != '/')
                    --i;
            }
            break;
        case Path:
            if (c == Eof || slash || (override < 0 && (c == '?' || c == '#'))) {
                const QString lower = buffer.toLower();
                if (lower == ".." || lower == ".%2e" || lower == "%2e." || lower == "%2e%2e") {
                    // A non-special URL whose path is empty already stays
                    // without one: Node serializes "x-y://h/.." as "x-y://h".
                    const bool hadSegment = !segments.isEmpty();
                    shorten();
                    if (!slash && (special() || hadSegment))
                        segments += QString();
                } else if (lower == "." || lower == "%2e") {
                    if (!slash)
                        segments += QString();
                } else {
                    if (url->scheme == "file" && segments.isEmpty() && isWindowsDriveLetter(buffer))
                        buffer = buffer.left(1) + ':';
                    segments += percentEncode(buffer, PathSet);
                }
                buffer.clear();
                if (c == '?') {
                    url->query.clear();
                    url->hasQuery = true;
                    state = Query;
                } else if (c == '#') {
                    url->fragment.clear();
                    url->hasFragment = true;
                    state = Fragment;
                }
            } else {
                buffer += QChar(ushort(c));
            }
            break;
        case OpaquePath:
            url->opaquePath = true;
            if (c == '?') {
                url->query.clear();
                url->hasQuery = true;
                state = Query;
            } else if (c == '#') {
                url->fragment.clear();
                url->hasFragment = true;
                state = Fragment;
            } else if (c != Eof) {
                uint cp = uint(c);
                if (QChar::isHighSurrogate(c) && i + 1 < n && QChar::isLowSurrogate(s.at(i + 1).unicode())) {
                    cp = QChar::surrogateToUcs4(s.at(i), s.at(i + 1));
                    ++i;
                } else if (cp >= 0xD800 && cp < 0xE000) {
                    cp = 0xFFFD;
                }
                appendPercentEncoded(&url->path, cp, C0);
            }
            break;
        case Query:
            if (c == Eof || (override < 0 && c == '#')) {
                url->query += percentEncode(buffer, special() ? SpecialQuery : QuerySet);
                buffer.clear();
                if (override >= 0)
                    return true;
                if (c == '#') {
                    url->fragment.clear();
                    url->hasFragment = true;
                    state = Fragment;
                }
            } else {
                buffer += QChar(ushort(c));
            }
            break;
        case Fragment:
            if (c != Eof)
                buffer += QChar(ushort(c));
            break;
        }
        // A restart moved the pointer back, so the same code point is read again.
        if (c != Eof || i != n)
            continue;
        if (state == Fragment)
            url->fragment += percentEncode(buffer, FragmentSet);
        break;
    }
    if (usesPath && !url->opaquePath)
        url->path = segments.isEmpty() ? QString() : '/' + segments.join('/');
    return true;
}

bool UrlRecord::setProtocol(const QString &value)
{
    // In place, as the standard's setters are: what the parser wrote before
    // a failure stays, which is visible when a host setter's port fails.
    return parse(value + ':', nullptr, this, SchemeStart);
}

void UrlRecord::setUsername(const QString &value)
{
    if (hasHost && !host.isEmpty() && scheme != "file")
        username = percentEncode(value, Userinfo);
}

void UrlRecord::setPassword(const QString &value)
{
    if (hasHost && !host.isEmpty() && scheme != "file")
        password = percentEncode(value, Userinfo);
}

void UrlRecord::setHost(const QString &value)
{
    if (opaquePath)
        return;
    // A file: URL takes its own host steps, which map localhost to "".
    parse(value, nullptr, this, scheme == "file" ? FileHost : Host);
}

void UrlRecord::setHostname(const QString &value)
{
    if (opaquePath)
        return;
    parse(value, nullptr, this, scheme == "file" ? FileHost : Hostname);
}

void UrlRecord::setPort(const QString &value)
{
    if (!hasHost || host.isEmpty() || scheme == "file")
        return;
    if (value.isEmpty()) {
        port.clear();
        return;
    }
    parse(value, nullptr, this, Port);
}

void UrlRecord::setPathname(const QString &value)
{
    if (opaquePath)
        return;
    path.clear();
    parse(value, nullptr, this, PathStart);
}

void UrlRecord::setSearch(const QString &value)
{
    if (value.isEmpty()) {
        query.clear();
        hasQuery = false;
        return;
    }
    query.clear();
    hasQuery = true;
    parse(value.startsWith('?') ? value.mid(1) : value, nullptr, this, Query);
}

void UrlRecord::setHash(const QString &value)
{
    if (value.isEmpty()) {
        fragment.clear();
        hasFragment = false;
        return;
    }
    fragment.clear();
    hasFragment = true;
    parse(value.startsWith('#') ? value.mid(1) : value, nullptr, this, Fragment);
}
} // namespace WebApi
