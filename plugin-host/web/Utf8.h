// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <QByteArray>
#include <QString>

namespace WebApi {
// The Encoding Standard's UTF-8 decoder as an incremental state machine: each
// maximal subpart of an ill-formed sequence becomes one U+FFFD, or fails.
struct Utf8Decoder {
    bool fatal = false;

    void reset()
    {
        needed = seen = 0;
        lower = 0x80;
        upper = 0xBF;
    }

    // Appends the decoding of bytes to out. With stream, a sequence left
    // incomplete at the end waits for the next call. False when fatal stopped
    // it at ill-formed input; the state is reset either way at a failure.
    bool decode(const char *data, qsizetype size, bool stream, QString *out)
    {
        for (qsizetype i = 0; i < size;) {
            const uchar b = uchar(data[i]);
            if (needed == 0) {
                if (b < 0x80) {
                    out->append(QChar(ushort(b)));
                    i++;
                } else if (b >= 0xC2 && b <= 0xDF) {
                    needed = 1;
                    cp = b & 0x1F;
                    i++;
                } else if (b >= 0xE0 && b <= 0xEF) {
                    needed = 2;
                    cp = b & 0x0F;
                    lower = b == 0xE0 ? 0xA0 : 0x80;
                    upper = b == 0xED ? 0x9F : 0xBF;
                    i++;
                } else if (b >= 0xF0 && b <= 0xF4) {
                    needed = 3;
                    cp = b & 0x07;
                    lower = b == 0xF0 ? 0x90 : 0x80;
                    upper = b == 0xF4 ? 0x8F : 0xBF;
                    i++;
                } else {
                    if (!fail(out))
                        return false;
                    i++;
                }
                continue;
            }
            if (b < lower || b > upper) {
                // The byte starts a sequence of its own.
                if (!fail(out))
                    return false;
                continue;
            }
            cp = cp << 6 | (b & 0x3F);
            lower = 0x80;
            upper = 0xBF;
            if (++seen == needed) {
                appendCodePoint(cp, out);
                reset();
            }
            i++;
        }
        if (needed != 0 && !stream && !fail(out))
            return false;
        return true;
    }

    static void appendCodePoint(uint cp, QString *out)
    {
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out->append(QChar(ushort(0xD800 | (cp >> 10))));
            out->append(QChar(ushort(0xDC00 | (cp & 0x3FF))));
        } else {
            out->append(QChar(ushort(cp)));
        }
    }

    // A strict decode: false when bytes are not well-formed UTF-8.
    static bool strict(const QByteArray &bytes, QString *out)
    {
        Utf8Decoder d;
        d.fatal = true;
        out->clear();
        return d.decode(bytes.constData(), bytes.size(), false, out);
    }

    static QString lossy(const QByteArray &bytes)
    {
        QString out;
        Utf8Decoder d;
        d.decode(bytes.constData(), bytes.size(), false, &out);
        return out;
    }

private:
    int needed = 0, seen = 0;
    uchar lower = 0x80, upper = 0xBF;
    uint cp = 0;

    // Emits the error and starts the state over, as the decoder's error
    // handler does before the offending byte is reprocessed.
    bool fail(QString *out)
    {
        reset();
        if (fatal)
            return false;
        out->append(QChar(0xFFFD));
        return true;
    }
};
} // namespace WebApi
