#include "genaimetadata.h"

#include "miniz.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>
#include <QtEndian>

#include <algorithm>
#include <cmath>

// Independent C++ implementation of the embedded metadata formats
// documented by sd-metadata (MIT, https://github.com/enslo/sd-metadata).
// No TypeScript code is copied; only the documented layout and the public
// format specifications are followed.

namespace GenAi {
namespace {

quint16 readBe16(const char *p) {
    return static_cast<quint16>((static_cast<quint8>(p[0]) << 8) |
                                static_cast<quint8>(p[1]));
}
quint32 readBe32(const char *p) {
    return (static_cast<quint32>(static_cast<quint8>(p[0])) << 24) |
           (static_cast<quint32>(static_cast<quint8>(p[1])) << 16) |
           (static_cast<quint32>(static_cast<quint8>(p[2])) << 8) |
           static_cast<quint8>(p[3]);
}
quint16 readLe16(const char *p) {
    return static_cast<quint16>(static_cast<quint8>(p[0]) |
                                (static_cast<quint8>(p[1]) << 8));
}
quint32 readLe32(const char *p) {
    return static_cast<quint32>(static_cast<quint8>(p[0])) |
           (static_cast<quint32>(static_cast<quint8>(p[1])) << 8) |
           (static_cast<quint32>(static_cast<quint8>(p[2])) << 16) |
           (static_cast<quint32>(static_cast<quint8>(p[3])) << 24);
}

// UTF-8 when the bytes are valid, Latin-1 otherwise (PNG tEXt is Latin-1,
// most tools write UTF-8 anyway).
QString decodeText(const QByteArray &raw) {
    QByteArray d = raw;
    while (d.endsWith('\0'))
        d.chop(1);
    const QString utf8 = QString::fromUtf8(d);
    if (utf8.contains(QChar(0xFFFD)) && !d.isEmpty())
        return QString::fromLatin1(d);
    return utf8;
}

QByteArray inflateText(const QByteArray &raw) {
    if (raw.isEmpty())
        return {};
    auto inflate = [&raw](int flags) -> QByteArray {
        size_t outLen = 0;
        void *out = tinfl_decompress_mem_to_heap(
            reinterpret_cast<const mz_uint8 *>(raw.constData()),
            static_cast<size_t>(raw.size()), &outLen, flags);
        if (!out)
            return {};
        // Bound hostile/metadata bombs; real prompt chunks are tiny.
        if (outLen > 64u * 1024u * 1024u) {
            mz_free(out);
            return {};
        }
        QByteArray res(static_cast<const char *>(out),
                       static_cast<int>(outLen));
        mz_free(out);
        return res;
    };
    // PNG zTXt/iTXt carry a zlib stream; tolerate raw deflate too.
    QByteArray out = inflate(TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (out.isEmpty())
        out = inflate(0);
    return out;
}

struct EntryMap {
    QMap<QString, QString> text; // lowercase key -> value
    QString format;
    int width = 0;
    int height = 0;

    void put(const QString &key, const QString &value) {
        const QString k = key.trimmed().toLower();
        if (!k.isEmpty() && !value.isEmpty())
            text.insert(k, value);
    }
    QString get(std::initializer_list<const char *> keys) const {
        for (const char *k : keys) {
            const auto it = text.constFind(QString::fromLatin1(k));
            if (it != text.constEnd() && !it.value().isEmpty())
                return it.value();
        }
        return {};
    }
    bool has(const char *key) const {
        const auto it = text.constFind(QString::fromLatin1(key));
        return it != text.constEnd() && !it.value().isEmpty();
    }
};

// ── EXIF / TIFF ─────────────────────────────────────────────────────

QString decodeAsciiComment(const QByteArray &raw) {
    QByteArray d = raw;
    const qsizetype nul = d.indexOf('\0');
    if (nul >= 0)
        d.truncate(nul);
    if (d.isEmpty())
        return {};
    for (const char c : d) {
        if (static_cast<quint8>(c) > 0x7f) {
            const QString utf8 = QString::fromUtf8(d);
            if (!utf8.contains(QChar(0xFFFD)))
                return utf8;
            return QString::fromLatin1(d);
        }
    }
    return QString::fromLatin1(d);
}

QString decodeUtf16(const QByteArray &raw, bool little) {
    if (raw.size() < 2)
        return {};
    int start = 0;
    bool le = little;
    const quint8 b0 = static_cast<quint8>(raw[0]);
    const quint8 b1 = static_cast<quint8>(raw[1]);
    if (b0 == 0xFF && b1 == 0xFE) {
        le = true;
        start = 2;
    } else if (b0 == 0xFE && b1 == 0xFF) {
        le = false;
        start = 2;
    }
    auto decode = [&](bool order) {
        QString out;
        out.reserve((raw.size() - start) / 2);
        for (qsizetype i = start; i + 1 < raw.size(); i += 2) {
            const quint16 u =
                order ? static_cast<quint16>(static_cast<quint8>(raw[i]) |
                                             (static_cast<quint8>(raw[i + 1]) << 8))
                      : static_cast<quint16>((static_cast<quint8>(raw[i]) << 8) |
                                             static_cast<quint8>(raw[i + 1]));
            if (u == 0)
                break;
            out.append(QChar(u));
        }
        return out;
    };
    const QString expected = decode(le);
    const QString swapped = decode(!le);
    auto asciiCount = [](const QString &s) {
        int n = 0;
        for (const QChar c : s) {
            const ushort u = c.unicode();
            if ((u >= 0x20 && u <= 0x7e) || u == '\n' || u == '\r' ||
                u == '\t')
                ++n;
        }
        return n;
    };
    const int a = asciiCount(expected);
    const int b = asciiCount(swapped);
    if (b > a * 2 && b * 2 > swapped.size())
        return swapped;
    return expected;
}

QString decodeUserComment(const QByteArray &raw, bool little) {
    if (raw.size() < 8)
        return decodeAsciiComment(raw);
    if (raw.startsWith(QByteArray("ASCII\0\0\0", 8)))
        return decodeAsciiComment(raw.mid(8));
    if (raw.startsWith(QByteArray("UNICODE\0", 8)))
        return decodeUtf16(raw.mid(8), little);
    if (raw.startsWith(QByteArray("JIS\0\0\0\0\0\0", 8)))
        return decodeAsciiComment(raw.mid(8));
    // No encoding prefix: most tools write UTF-8 JSON.
    return decodeAsciiComment(raw);
}

void putIfdText(EntryMap &e, const QString &key, const QString &value) {
    if (value.trimmed().isEmpty())
        return;
    e.put(key, value);
    // EXIF tags are also used as generic carriers by ComfyUI/Save Image
    // Extended: "Prompt: {...}", "workflow:{...}", "Workflow: {...}".
    static const QRegularExpression labelled(
        QStringLiteral("^([A-Za-z]+): ?(?=\\{)"));
    const auto m = labelled.match(value);
    if (m.hasMatch()) {
        const QString label = m.captured(1).toLower();
        e.put(label, value.mid(m.capturedLength()));
    }
}

int tiffTypeSize(quint16 type) {
    switch (type) {
    case 1: // BYTE
    case 2: // ASCII
    case 6: // SBYTE
    case 7: // UNDEFINED
        return 1;
    case 3: // SHORT
    case 8: // SSHORT
        return 2;
    case 4: // LONG
    case 9: // SLONG
    case 11: // FLOAT
        return 4;
    case 5:  // RATIONAL
    case 10: // SRATIONAL
    case 12: // DOUBLE
        return 8;
    default:
        return 1;
    }
}

class TiffReader {
public:
    explicit TiffReader(const QByteArray &data) : d(data) {}

    void read(EntryMap &e) {
        if (d.size() < 8)
            return;
        const quint8 b0 = static_cast<quint8>(d[0]);
        const quint8 b1 = static_cast<quint8>(d[1]);
        if (b0 == 'I' && b1 == 'I')
            little = true;
        else if (b0 == 'M' && b1 == 'M')
            little = false;
        else
            return;
        if (u16(2) != 42)
            return;
        const quint32 ifd0 = u32(4);
        readIfd(static_cast<int>(ifd0), e);
    }

private:
    quint16 u16(int off) const {
        if (off < 0 || off + 2 > d.size())
            return 0;
        return little ? readLe16(d.constData() + off)
                      : readBe16(d.constData() + off);
    }
    quint32 u32(int off) const {
        if (off < 0 || off + 4 > d.size())
            return 0;
        return little ? readLe32(d.constData() + off)
                      : readBe32(d.constData() + off);
    }

    void readIfd(int off, EntryMap &e) {
        if (off <= 0 || off + 2 > d.size())
            return;
        const int count = u16(off);
        if (count < 0 || count > 10000)
            return;
        int pos = off + 2;
        int exifIfd = -1;
        for (int i = 0; i < count; ++i) {
            if (pos + 12 > d.size())
                return;
            const quint16 tag = u16(pos);
            const quint16 type = u16(pos + 2);
            const quint32 n = u32(pos + 4);
            const int size = tiffTypeSize(type);
            const quint64 bytes = static_cast<quint64>(n) * size;
            if (bytes > static_cast<quint64>(d.size())) {
                pos += 12;
                continue;
            }
            int valueOff = 0;
            if (bytes <= 4) {
                valueOff = pos + 8;
            } else {
                valueOff = static_cast<int>(u32(pos + 8));
            }
            if (valueOff < 0 || valueOff + static_cast<int>(bytes) > d.size()) {
                pos += 12;
                continue;
            }
            const QByteArray value = d.mid(valueOff, static_cast<int>(bytes));
            if (tag == 0x8769) {
                exifIfd = static_cast<int>(u32(pos + 8));
            } else if (tag == 0x010D) {
                putIfdText(e, QStringLiteral("documentname"), decodeText(value));
            } else if (tag == 0x010E) {
                putIfdText(e, QStringLiteral("imagedescription"),
                           decodeText(value));
            } else if (tag == 0x010F) {
                putIfdText(e, QStringLiteral("make"), decodeText(value));
            } else if (tag == 0x0110) {
                putIfdText(e, QStringLiteral("model"), decodeText(value));
            } else if (tag == 0x0131) {
                putIfdText(e, QStringLiteral("software"), decodeText(value));
            } else if (tag == 0x9286) {
                const QString comment = decodeUserComment(value, little);
                if (!comment.isEmpty())
                    e.put(QStringLiteral("usercomment"), comment);
            }
            pos += 12;
        }
        if (exifIfd > 0) {
            // Read the Exif IFD for UserComment; guard against a self-loop.
            if (exifIfd != off) {
                const int save = off;
                Q_UNUSED(save);
                readExifIfd(exifIfd, e);
            }
        }
    }

    void readExifIfd(int off, EntryMap &e) {
        if (off <= 0 || off + 2 > d.size())
            return;
        const int count = u16(off);
        if (count < 0 || count > 10000)
            return;
        int pos = off + 2;
        for (int i = 0; i < count; ++i) {
            if (pos + 12 > d.size())
                return;
            const quint16 tag = u16(pos);
            const quint16 type = u16(pos + 2);
            const quint32 n = u32(pos + 4);
            const int size = tiffTypeSize(type);
            const quint64 bytes = static_cast<quint64>(n) * size;
            if (bytes > static_cast<quint64>(d.size())) {
                pos += 12;
                continue;
            }
            int valueOff = bytes <= 4 ? pos + 8
                                      : static_cast<int>(u32(pos + 8));
            if (valueOff < 0 || valueOff + static_cast<int>(bytes) > d.size()) {
                pos += 12;
                continue;
            }
            if (tag == 0x9286) {
                const QByteArray value = d.mid(valueOff, static_cast<int>(bytes));
                const QString comment = decodeUserComment(value, little);
                if (!comment.isEmpty())
                    e.put(QStringLiteral("usercomment"), comment);
            }
            pos += 12;
        }
    }

    const QByteArray &d;
    bool little = true;
};

void parseExif(const QByteArray &raw, EntryMap &e) {
    QByteArray d = raw;
    if (d.startsWith(QByteArray("Exif\0\0", 6)))
        d = d.mid(6);
    TiffReader reader(d);
    reader.read(e);
}

// ── PNG ──────────────────────────────────────────────────────────────

bool readPng(const QByteArray &data, EntryMap &e) {
    static const char sig[] = "\x89PNG\r\n\x1a\n";
    if (!data.startsWith(QByteArray::fromRawData(sig, 8)))
        return false;
    int pos = 8;
    while (pos + 12 <= data.size()) {
        const quint32 len = readBe32(data.constData() + pos);
        const QByteArray type = data.mid(pos + 4, 4);
        if (len > static_cast<quint32>(data.size() - pos - 12))
            break;
        const QByteArray chunk = data.mid(pos + 8, static_cast<int>(len));
        pos += 12 + static_cast<int>(len);
        if (type == "IHDR" && chunk.size() >= 8) {
            e.width = static_cast<int>(readBe32(chunk.constData()));
            e.height = static_cast<int>(readBe32(chunk.constData() + 4));
        } else if (type == "tEXt") {
            const qsizetype nul = chunk.indexOf('\0');
            if (nul > 0)
                e.put(QString::fromLatin1(chunk.left(nul)),
                      decodeText(chunk.mid(nul + 1)));
        } else if (type == "zTXt") {
            const qsizetype nul = chunk.indexOf('\0');
            if (nul > 0 && nul + 2 <= chunk.size()) {
                const QByteArray inflated = inflateText(chunk.mid(nul + 2));
                if (!inflated.isEmpty())
                    e.put(QString::fromLatin1(chunk.left(nul)),
                          decodeText(inflated));
            }
        } else if (type == "iTXt") {
            const qsizetype nul = chunk.indexOf('\0');
            if (nul <= 0 || nul + 3 > chunk.size())
                continue;
            const int flag = static_cast<quint8>(chunk[nul + 1]);
            const int method = static_cast<quint8>(chunk[nul + 2]);
            int p = nul + 3;
            const qsizetype langEnd = chunk.indexOf('\0', p);
            if (langEnd < 0)
                continue;
            p = langEnd + 1;
            const qsizetype transEnd = chunk.indexOf('\0', p);
            if (transEnd < 0)
                continue;
            QByteArray body = chunk.mid(transEnd + 1);
            if (flag == 1 && method == 0)
                body = inflateText(body);
            e.put(QString::fromLatin1(chunk.left(nul)), decodeText(body));
        } else if (type == "eXIf") {
            parseExif(chunk, e);
        } else if (type == "IEND") {
            break;
        }
    }
    e.format = QStringLiteral("png");
    return true;
}

// ── JPEG ─────────────────────────────────────────────────────────────

bool isJpegSof(quint8 marker) {
    return (marker >= 0xC0 && marker <= 0xC3) ||
           (marker >= 0xC5 && marker <= 0xC7) ||
           (marker >= 0xC9 && marker <= 0xCB) ||
           (marker >= 0xCD && marker <= 0xCF);
}

bool readJpeg(const QByteArray &data, EntryMap &e) {
    if (data.size() < 2 || static_cast<quint8>(data[0]) != 0xFF ||
        static_cast<quint8>(data[1]) != 0xD8)
        return false;
    int pos = 2;
    QString comments;
    while (pos + 1 < data.size()) {
        if (static_cast<quint8>(data[pos]) != 0xFF) {
            ++pos;
            continue;
        }
        while (pos < data.size() && static_cast<quint8>(data[pos]) == 0xFF)
            ++pos;
        if (pos >= data.size())
            break;
        const quint8 marker = static_cast<quint8>(data[pos++]);
        if (marker == 0xD9 || marker == 0xDA) // EOI / SOS
            break;
        if ((marker >= 0xD0 && marker <= 0xD7) || marker == 0x01)
            continue;
        if (pos + 2 > data.size())
            break;
        const int len = readBe16(data.constData() + pos);
        if (len < 2 || pos + len > data.size())
            break;
        const QByteArray seg = data.mid(pos + 2, len - 2);
        pos += len;
        if (marker == 0xE1 && seg.startsWith(QByteArray("Exif\0\0", 6))) {
            parseExif(seg, e);
        } else if (marker == 0xE1 &&
                   seg.startsWith(QByteArray(
                       "http://ns.adobe.com/xap/1.0/\0", 29))) {
            const qsizetype nul = seg.indexOf('\0');
            if (nul >= 0)
                e.put(QStringLiteral("xmp"), decodeText(seg.mid(nul + 1)));
        } else if (marker == 0xFE) { // COM
            if (!comments.isEmpty())
                comments += u'\n';
            comments += decodeText(seg);
        } else if (isJpegSof(marker) && seg.size() >= 5) {
            e.height = readBe16(seg.constData() + 1);
            e.width = readBe16(seg.constData() + 3);
        }
    }
    if (!comments.isEmpty())
        e.put(QStringLiteral("comment"), comments);
    e.format = QStringLiteral("jpeg");
    return true;
}

// ── WebP ─────────────────────────────────────────────────────────────

bool readWebp(const QByteArray &data, EntryMap &e) {
    if (data.size() < 12 || !data.startsWith("RIFF") ||
        data.mid(8, 4) != "WEBP")
        return false;
    int pos = 12;
    while (pos + 8 <= data.size()) {
        const QByteArray fourcc = data.mid(pos, 4);
        const quint32 size =
            static_cast<quint32>(readLe32(data.constData() + pos + 4));
        if (size > static_cast<quint32>(data.size() - pos - 8))
            break;
        const QByteArray chunk = data.mid(pos + 8, static_cast<int>(size));
        pos += 8 + static_cast<int>(size) + (static_cast<int>(size) & 1);
        if (fourcc == "VP8X" && chunk.size() >= 10) {
            e.width = 1 + (static_cast<int>(static_cast<quint8>(chunk[4])) |
                           (static_cast<int>(static_cast<quint8>(chunk[5]))
                            << 8) |
                           (static_cast<int>(static_cast<quint8>(chunk[6]))
                            << 16));
            e.height = 1 + (static_cast<int>(static_cast<quint8>(chunk[7])) |
                            (static_cast<int>(static_cast<quint8>(chunk[8]))
                             << 8) |
                            (static_cast<int>(static_cast<quint8>(chunk[9]))
                             << 16));
        } else if (fourcc == "VP8 " && chunk.size() >= 10) {
            if (static_cast<quint8>(chunk[3]) == 0x9D &&
                static_cast<quint8>(chunk[4]) == 0x01 &&
                static_cast<quint8>(chunk[5]) == 0x2A) {
                e.width = readLe16(chunk.constData() + 6) & 0x3FFF;
                e.height = readLe16(chunk.constData() + 8) & 0x3FFF;
            }
        } else if (fourcc == "VP8L" && chunk.size() >= 5 &&
                   static_cast<quint8>(chunk[0]) == 0x2F) {
            const quint32 bits = readLe32(chunk.constData() + 1);
            e.width = static_cast<int>(bits & 0x3FFF) + 1;
            e.height = static_cast<int>((bits >> 14) & 0x3FFF) + 1;
        } else if (fourcc == "EXIF") {
            parseExif(chunk, e);
        } else if (fourcc == "XMP ") {
            e.put(QStringLiteral("xmp"), decodeText(chunk));
        }
    }
    e.format = QStringLiteral("webp");
    return true;
}

// ── A1111 text ───────────────────────────────────────────────────────

QString unquoteJsonString(const QString &raw) {
    QString s = raw.trimmed();
    if (s.size() >= 2 && s.startsWith(u'"') && s.endsWith(u'"')) {
        s = s.mid(1, s.size() - 2);
        s.replace(QStringLiteral("\\\""), QStringLiteral("\""));
        s.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
    }
    return s;
}

int scanQuoted(const QString &s, int start) {
    for (int i = start + 1; i < s.size(); ++i) {
        if (s[i] == u'\\')
            ++i;
        else if (s[i] == u'"')
            return i + 1;
    }
    return s.size();
}

int scanJson(const QString &s, int start) {
    int depth = 0;
    for (int i = start; i < s.size(); ++i) {
        if (s[i] == u'"') {
            i = scanQuoted(s, i) - 1;
        } else if (s[i] == u'[' || s[i] == u'{') {
            ++depth;
        } else if (s[i] == u']' || s[i] == u'}') {
            --depth;
            if (depth == 0)
                return i + 1;
        }
    }
    return s.size();
}

void parseSettingsLine(const QString &s, QMap<QString, QString> &out) {
    int pos = 0;
    while (pos < s.size()) {
        int i = pos;
        while (i < s.size() && s[i].isSpace())
            ++i;
        const int keyStart = i;
        if (i >= s.size() || !s[i].isLetter()) {
            const int comma = s.indexOf(u',', pos);
            if (comma < 0)
                break;
            pos = comma + 1;
            continue;
        }
        while (i < s.size() &&
               (s[i].isLetterOrNumber() || s[i] == u' ' || s[i] == u'_' ||
                s[i] == u'-' || s[i] == u'/'))
            ++i;
        int keyEnd = i;
        while (keyEnd > keyStart && s[keyEnd - 1].isSpace())
            --keyEnd;
        if (keyEnd == keyStart || i >= s.size() || s[i] != u':') {
            const int comma = s.indexOf(u',', pos);
            if (comma < 0)
                break;
            pos = comma + 1;
            continue;
        }
        const QString key = s.mid(keyStart, keyEnd - keyStart);
        ++i; // ':'
        while (i < s.size() && s[i].isSpace())
            ++i;
        QString value;
        if (i < s.size() && s[i] == u'"') {
            const int end = scanQuoted(s, i);
            value = unquoteJsonString(s.mid(i, end - i));
            i = end;
        } else if (i < s.size() && (s[i] == u'[' || s[i] == u'{')) {
            const int end = scanJson(s, i);
            value = s.mid(i, end - i).trimmed();
            i = end;
        } else {
            const int comma = s.indexOf(u',', i);
            value = comma < 0 ? s.mid(i).trimmed()
                              : s.mid(i, comma - i).trimmed();
            i = comma < 0 ? s.size() : comma;
        }
        if (!key.isEmpty())
            out.insert(key, value);
        const int comma = s.indexOf(u',', i);
        if (comma < 0)
            break;
        pos = comma + 1;
    }
}

struct Sections {
    QString prompt;
    QString negative;
    QString settings;
};

QString stripTemplates(const QString &text) {
    static const QRegularExpression re(
        QStringLiteral("(?:^|\\n)(?:Template|Negative template): "));
    const auto m = re.match(text);
    return m.hasMatch() ? text.left(m.capturedStart()).trimmed()
                        : text.trimmed();
}

int findSettingsStart(const QString &text) {
    const int lastLineStart = text.lastIndexOf(u'\n') + 1;
    if (text.indexOf(QStringLiteral("Steps:"), lastLineStart) >= 0)
        return lastLineStart;
    const int steps = text.indexOf(QStringLiteral("Steps:"));
    if (steps < 0)
        return -1;
    return text.lastIndexOf(u'\n', steps) + 1;
}

Sections splitSections(const QString &text) {
    Sections out;
    const int negativeIndex = text.indexOf(QStringLiteral("Negative prompt:"));
    const int settingsStart = findSettingsStart(text);
    if (negativeIndex < 0 && settingsStart < 0) {
        out.prompt = text.trimmed();
        return out;
    }
    if (negativeIndex < 0) {
        out.prompt = text.left(settingsStart).trimmed();
        out.settings = text.mid(settingsStart).trimmed();
        return out;
    }
    if (settingsStart < 0) {
        out.prompt = text.left(negativeIndex).trimmed();
        out.negative =
            text.mid(negativeIndex + 16).trimmed(); // "Negative prompt:"
        return out;
    }
    out.prompt = text.left(negativeIndex).trimmed();
    out.negative = text.mid(negativeIndex + 16, settingsStart - negativeIndex - 16)
                       .trimmed();
    out.settings = text.mid(settingsStart).trimmed();
    return out;
}

int toInt(const QString &s, int def = 0) {
    bool ok = false;
    const int v = s.trimmed().toInt(&ok);
    return ok ? v : def;
}
double toDouble(const QString &s, double def = 0) {
    bool ok = false;
    const double v = s.trimmed().toDouble(&ok);
    return ok ? v : def;
}

QString settingsValue(const QMap<QString, QString> &s,
                      std::initializer_list<const char *> keys) {
    for (const char *k : keys) {
        const auto it = s.constFind(QString::fromLatin1(k));
        if (it != s.constEnd() && !it.value().isEmpty())
            return it.value();
    }
    return {};
}

void parseSize(const QString &text, int &w, int &h) {
    static const QRegularExpression re(QStringLiteral("^\\s*(\\d+)\\s*[xX]\\s*(\\d+)"));
    const auto m = re.match(text);
    if (m.hasMatch()) {
        w = m.captured(1).toInt();
        h = m.captured(2).toInt();
    }
}

QString detectA1111Software(const QString &text,
                            const QMap<QString, QString> &settings) {
    const QString version = settingsValue(settings, {"Version"});
    if (version == QStringLiteral("classic"))
        return QStringLiteral("forge-classic");
    if (version.startsWith(QStringLiteral("neo")))
        return QStringLiteral("forge-neo");
    if (version.startsWith(QStringLiteral("Fooocus")))
        return QStringLiteral("fooocus");
    if (version == QStringLiteral("ComfyUI"))
        return QStringLiteral("comfyui");
    if (version.size() >= 2 && version[0] == u'v' && version[1].isDigit())
        return QStringLiteral("sd-webui");
    if (version.startsWith(u'f') && version.size() >= 2 &&
        version[1].isDigit()) {
        static const QRegularExpression easy(
            QStringLiteral("^f\\d+\\.\\d+(\\.\\d+)?-v"));
        static const QRegularExpression reforge(
            QStringLiteral("^f\\d+\\.\\d+(\\.\\d+)?v\\d+-v"));
        if (easy.match(version).hasMatch())
            return QStringLiteral("easy-reforge");
        if (reforge.match(version).hasMatch())
            return QStringLiteral("reforge");
        return QStringLiteral("forge");
    }
    if (text.contains(QStringLiteral("App: SD.Next")) ||
        text.contains(QStringLiteral("App:SD.Next")))
        return QStringLiteral("sd-next");
    if (text.contains(QStringLiteral("Civitai resources:")))
        return QStringLiteral("civitai");
    return QStringLiteral("sd-webui");
}

QList<Lora> parseLoraTags(const QString &prompt) {
    QList<Lora> out;
    static const QRegularExpression re(
        QStringLiteral("<\\s*lora\\s*:\\s*([^:>]+?)(?:\\s*:\\s*([-+0-9.eE]+))?\\s*>"),
        QRegularExpression::CaseInsensitiveOption);
    auto it = re.globalMatch(prompt);
    while (it.hasNext()) {
        const auto m = it.next();
        Lora l;
        l.name = m.captured(1).trimmed();
        if (l.name.isEmpty())
            continue;
        if (!m.captured(2).isEmpty()) {
            l.weight = toDouble(m.captured(2), 0);
            l.hasWeight = true;
        }
        out.append(l);
    }
    return out;
}

Result parseA1111(const EntryMap &e, const QString &text) {
    Result r;
    r.status = Status::Success;
    Metadata &m = r.metadata;
    const Sections s = splitSections(text);
    m.prompt = stripTemplates(s.prompt);
    m.negativePrompt = stripTemplates(s.negative);

    QMap<QString, QString> settings;
    parseSettingsLine(s.settings, settings);
    m.extraSettings = settings;

    m.software = detectA1111Software(text, settings);
    m.modelName = settingsValue(settings, {"Model"});
    m.modelHash = settingsValue(settings, {"Model hash"});
    m.sampler = settingsValue(settings, {"Sampler"});
    m.scheduler = settingsValue(settings, {"Schedule type", "Scheduler"});
    m.steps = toInt(settingsValue(settings, {"Steps"}));
    m.cfg = toDouble(settingsValue(settings, {"CFG scale", "CFG Scale"}));
    m.seed = settingsValue(settings, {"Seed"});
    m.clipSkip = toDouble(settingsValue(settings, {"Clip skip"}));
    parseSize(settingsValue(settings, {"Size"}), m.width, m.height);

    const QString hiresScale = settingsValue(settings, {"Hires upscale"});
    const QString upscaler = settingsValue(settings, {"Hires upscaler"});
    const QString hiresSteps = settingsValue(settings, {"Hires steps"});
    const QString hiresSize = settingsValue(settings, {"Hires size"});
    const QString denoise = settingsValue(settings, {"Denoising strength"});
    int hiresW = 0;
    int hiresH = 0;
    parseSize(hiresSize, hiresW, hiresH);
    const bool hasHires = !hiresScale.isEmpty() || !upscaler.isEmpty() ||
                          !hiresSteps.isEmpty() || !hiresSize.isEmpty();
    m.hiresScale = !hiresScale.isEmpty()
                       ? toDouble(hiresScale)
                       : (hiresW > 0 && m.width > 0
                              ? static_cast<double>(hiresW) / m.width
                              : 0);
    m.upscaler = upscaler;
    m.hiresSteps = toInt(hiresSteps);
    m.denoise = hasHires ? 0 : toDouble(denoise);
    if (hasHires)
        m.extraSettings.insert(QStringLiteral("Hires denoising strength"),
                               denoise);
    m.loras = parseLoraTags(m.prompt);

    QJsonObject raw;
    raw.insert(QStringLiteral("format"), e.format);
    raw.insert(QStringLiteral("text"), text);
    QJsonObject js;
    for (auto it = settings.begin(); it != settings.end(); ++it)
        js.insert(it.key(), it.value());
    raw.insert(QStringLiteral("settings"), js);
    r.raw = raw;
    return r;
}

// ── NovelAI ──────────────────────────────────────────────────────────

Result parseNovelAI(const EntryMap &e) {
    Result r;
    const QString text = e.get({"usercomment", "comment"});
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid NovelAI JSON");
        r.raw.insert(QStringLiteral("format"), e.format);
        r.raw.insert(QStringLiteral("text"), text);
        return r;
    }
    const QJsonObject root = doc.object();
    Metadata &m = r.metadata;
    m.software = QStringLiteral("novelai");

    auto num = [&root](const char *key) {
        const QJsonValue v = root.value(QLatin1String(key));
        return v.isDouble() ? v.toDouble() : 0.0;
    };
    m.width = static_cast<int>(num("width"));
    m.height = static_cast<int>(num("height"));
    m.steps = static_cast<int>(num("steps"));
    m.cfg = num("scale");
    m.denoise = num("strength");
    m.sampler = root.value(QStringLiteral("sampler")).toString();
    m.scheduler = root.value(QStringLiteral("noise_schedule")).toString();
    const QJsonValue seed = root.value(QStringLiteral("seed"));
    if (seed.isDouble())
        m.seed = QString::number(static_cast<qint64>(seed.toDouble()));
    else if (seed.isString())
        m.seed = seed.toString();

    const QJsonObject v4 = root.value(QStringLiteral("v4_prompt")).toObject();
    const QJsonObject v4neg =
        root.value(QStringLiteral("v4_negative_prompt")).toObject();
    const QJsonObject cap = v4.value(QStringLiteral("caption")).toObject();
    const QJsonObject negCap =
        v4neg.value(QStringLiteral("caption")).toObject();
    m.prompt = cap.value(QStringLiteral("base_caption")).toString();
    if (m.prompt.isEmpty())
        m.prompt = root.value(QStringLiteral("prompt")).toString();
    m.negativePrompt = negCap.value(QStringLiteral("base_caption")).toString();
    if (m.negativePrompt.isEmpty())
        m.negativePrompt = root.value(QStringLiteral("uc")).toString();

    const QJsonArray chars =
        cap.value(QStringLiteral("char_captions")).toArray();
    for (const QJsonValue &v : chars) {
        const QJsonObject c = v.toObject();
        const QString p = c.value(QStringLiteral("char_caption")).toString();
        if (p.isEmpty())
            continue;
        CharacterPrompt cp;
        cp.prompt = p;
        const QJsonArray centers = c.value(QStringLiteral("centers")).toArray();
        if (!centers.isEmpty()) {
            const QJsonObject center = centers.first().toObject();
            cp.x = center.value(QStringLiteral("x")).toDouble();
            cp.y = center.value(QStringLiteral("y")).toDouble();
            cp.hasCenter = true;
        }
        m.characterPrompts.append(cp);
    }

    QString source = e.get({"source"});
    if (source.isEmpty()) {
        const QString sw = e.get({"software"});
        if (sw.compare(QStringLiteral("NovelAI"), Qt::CaseInsensitive) != 0)
            source = sw;
    }
    if (!source.isEmpty()) {
        static const QRegularExpression re(
            QStringLiteral("^(.+) ([0-9A-Fa-f]{8})$"));
        const auto match = re.match(source);
        if (match.hasMatch()) {
            m.modelName = match.captured(1).trimmed();
            m.modelHash = match.captured(2);
        } else {
            m.modelName = source.trimmed();
        }
    }

    QJsonObject raw = root;
    raw.insert(QStringLiteral("format"), e.format);
    r.raw = raw;
    r.status = Status::Success;
    return r;
}

QString seedString(const QJsonValue &v) {
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (std::floor(d) == d && std::abs(d) < 9.0e15)
            return QString::number(static_cast<qint64>(d));
        return QString::number(d, 'g', 17);
    }
    if (v.isString())
        return v.toString();
    return {};
}

// ── HuggingFace Space ────────────────────────────────────────────────

Result parseHfSpace(const EntryMap &e, const QString &text) {
    Result r;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid HuggingFace Space JSON");
        r.raw.insert(QStringLiteral("format"), e.format);
        r.raw.insert(QStringLiteral("text"), text);
        return r;
    }
    const QJsonObject root = doc.object();
    Metadata &m = r.metadata;
    m.software = QStringLiteral("hf-space");
    m.prompt = root.value(QStringLiteral("prompt")).toString();
    m.negativePrompt = root.value(QStringLiteral("negative_prompt")).toString();
    parseSize(root.value(QStringLiteral("resolution")).toString(), m.width,
              m.height);
    m.modelName = root.value(QStringLiteral("Model")).toString();
    m.modelHash = root.value(QStringLiteral("Model hash")).toString();
    m.sampler = root.value(QStringLiteral("sampler")).toString();
    m.steps = static_cast<int>(
        root.value(QStringLiteral("num_inference_steps")).toDouble());
    m.cfg = root.value(QStringLiteral("guidance_scale")).toDouble();
    m.seed = seedString(root.value(QStringLiteral("seed")));

    // Optional upscale pass. `use_upscaler` is null when it was skipped.
    const QJsonValue upscaler = root.value(QStringLiteral("use_upscaler"));
    if (upscaler.isObject()) {
        const QJsonObject u = upscaler.toObject();
        m.upscaler = u.value(QStringLiteral("upscale_method")).toString();
        m.denoise = u.value(QStringLiteral("upscaler_strength")).toDouble();
        m.hiresScale = u.value(QStringLiteral("upscale_by")).toDouble();
        m.hiresSteps =
            static_cast<int>(u.value(QStringLiteral("upscale_steps")).toDouble());
        const QString newResolution =
            u.value(QStringLiteral("new_resolution")).toString();
        if (!newResolution.isEmpty())
            m.extraSettings.insert(QStringLiteral("new_resolution"),
                                   newResolution);
    }
    const QString style = root.value(QStringLiteral("style_preset")).toString();
    if (!style.isEmpty())
        m.extraSettings.insert(QStringLiteral("style_preset"), style);

    QJsonObject raw = root;
    raw.insert(QStringLiteral("format"), e.format);
    r.raw = raw;
    r.status = Status::Success;
    return r;
}

// ── ComfyUI ──────────────────────────────────────────────────────────

QString resolveString(const QJsonObject &nodes, const QJsonValue &v,
                      int depth, QSet<QString> &seen) {
    if (depth > 32)
        return {};
    if (v.isString())
        return v.toString();
    if (v.isDouble())
        return QString::number(v.toDouble(), 'g', 17);
    if (v.isArray()) {
        const QJsonArray a = v.toArray();
        if (a.isEmpty())
            return {};
        const QString id = a.first().toVariant().toString();
        if (id.isEmpty() || seen.contains(id))
            return {};
        seen.insert(id);
        const QJsonObject node = nodes.value(id).toObject();
        const QJsonObject inputs = node.value(QStringLiteral("inputs")).toObject();
        return resolveString(nodes, inputs.value(QStringLiteral("text")),
                             depth + 1, seen);
    }
    return {};
}

QStringList textFromConditioning(const QJsonObject &nodes,
                                 const QJsonValue &v, int depth,
                                 QSet<QString> &seen);

QStringList textFromNode(const QJsonObject &nodes, const QString &id,
                         int depth, QSet<QString> &seen) {
    if (depth > 32 || id.isEmpty() || seen.contains(id))
        return {};
    seen.insert(id);
    const QJsonObject node = nodes.value(id).toObject();
    const QString cls = node.value(QStringLiteral("class_type")).toString();
    const QJsonObject inputs = node.value(QStringLiteral("inputs")).toObject();

    if (cls.startsWith(QStringLiteral("CLIPTextEncode"))) {
        QStringList out;
        const QString text = resolveString(nodes, inputs.value(QStringLiteral("text")),
                                           depth + 1, seen);
        if (!text.isEmpty())
            out << text;
        // SDXL text encoders split the prompt into g/l.
        for (const char *key : {"text_g", "text_l"}) {
            const QString part =
                resolveString(nodes, inputs.value(QLatin1String(key)),
                              depth + 1, seen);
            if (!part.isEmpty() && !out.contains(part))
                out << part;
        }
        return out;
    }

    // Pass-through conditioning nodes.
    for (const char *key : {"conditioning", "conditioning_1", "conditioning_2",
                            "conditioning_to", "conditioning_from",
                            "positive", "negative"}) {
        const QJsonValue in = inputs.value(QLatin1String(key));
        if (!in.isUndefined()) {
            const QStringList out =
                textFromConditioning(nodes, in, depth + 1, seen);
            if (!out.isEmpty())
                return out;
        }
    }
    return {};
}

QStringList textFromConditioning(const QJsonObject &nodes,
                                 const QJsonValue &v, int depth,
                                 QSet<QString> &seen) {
    if (depth > 32)
        return {};
    if (v.isString()) {
        const QString s = v.toString();
        return s.isEmpty() ? QStringList{} : QStringList{s};
    }
    if (v.isArray()) {
        const QJsonArray a = v.toArray();
        if (a.isEmpty())
            return {};
        const QString id = a.first().toVariant().toString();
        QSet<QString> local = seen;
        return textFromNode(nodes, id, depth + 1, local);
    }
    return {};
}

QString followModel(const QJsonObject &nodes, const QJsonValue &v, int depth,
                    QSet<QString> &seen, QList<Lora> &loras) {
    if (depth > 32)
        return {};
    if (!v.isArray())
        return {};
    const QJsonArray a = v.toArray();
    if (a.isEmpty())
        return {};
    const QString id = a.first().toVariant().toString();
    if (id.isEmpty() || seen.contains(id))
        return {};
    seen.insert(id);
    const QJsonObject node = nodes.value(id).toObject();
    const QString cls = node.value(QStringLiteral("class_type")).toString();
    const QJsonObject inputs = node.value(QStringLiteral("inputs")).toObject();

    if (cls == QStringLiteral("CheckpointLoaderSimple") ||
        cls == QStringLiteral("CheckpointLoader") ||
        cls == QStringLiteral("ImageOnlyCheckpointLoader")) {
        return inputs.value(QStringLiteral("ckpt_name")).toString();
    }
    if (cls == QStringLiteral("UNETLoader")) {
        return inputs.value(QStringLiteral("unet_name")).toString();
    }
    if (cls.contains(QStringLiteral("LoraLoader"))) {
        Lora l;
        l.name = inputs.value(QStringLiteral("lora_name")).toString();
        const QJsonValue wm = inputs.value(QStringLiteral("strength_model"));
        const QJsonValue wc = inputs.value(QStringLiteral("strength_clip"));
        if (wm.isDouble()) {
            l.weight = wm.toDouble();
            l.hasWeight = true;
        }
        if (wc.isDouble()) {
            l.clipWeight = wc.toDouble();
            l.hasClipWeight = true;
        }
        if (!l.name.isEmpty())
            loras.append(l);
        return followModel(nodes, inputs.value(QStringLiteral("model")),
                           depth + 1, seen, loras);
    }
    for (const char *key : {"model", "input", "samples"}) {
        const QJsonValue in = inputs.value(QLatin1String(key));
        if (in.isArray()) {
            const QString res = followModel(nodes, in, depth + 1, seen, loras);
            if (!res.isEmpty())
                return res;
        }
    }
    return {};
}

void latentSize(const QJsonObject &nodes, const QJsonValue &v, int depth,
                QSet<QString> &seen, int &w, int &h) {
    if (depth > 32 || !v.isArray())
        return;
    const QJsonArray a = v.toArray();
    if (a.isEmpty())
        return;
    const QString id = a.first().toVariant().toString();
    if (id.isEmpty() || seen.contains(id))
        return;
    seen.insert(id);
    const QJsonObject node = nodes.value(id).toObject();
    const QString cls = node.value(QStringLiteral("class_type")).toString();
    const QJsonObject inputs = node.value(QStringLiteral("inputs")).toObject();
    if (cls.startsWith(QStringLiteral("EmptyLatentImage")) ||
        cls.startsWith(QStringLiteral("EmptySD3LatentImage"))) {
        w = static_cast<int>(inputs.value(QStringLiteral("width")).toDouble());
        h = static_cast<int>(inputs.value(QStringLiteral("height")).toDouble());
        return;
    }
    for (const char *key : {"latent_image", "samples", "input"}) {
        const QJsonValue in = inputs.value(QLatin1String(key));
        if (in.isArray()) {
            latentSize(nodes, in, depth + 1, seen, w, h);
            if (w > 0 && h > 0)
                return;
        }
    }
}

Result parseComfyUI(const EntryMap &e) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    QString promptText = e.get({"prompt"});
    // A ComfyUI WebP stores the graph under "Make"/"Model" labels; the EXIF
    // reader copies labelled JSON to the label key, so `prompt` is already
    // populated above. Fall back to `workflow` only when it is the API graph.
    if (promptText.isEmpty())
        promptText = e.get({"workflow"});
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(promptText.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid ComfyUI JSON");
        r.raw.insert(QStringLiteral("text"), promptText);
        return r;
    }
    const QJsonObject nodes = doc.object();
    Metadata &m = r.metadata;
    m.software = QStringLiteral("comfyui");

    QString samplerId;
    QJsonObject sampler;
    for (auto it = nodes.begin(); it != nodes.end(); ++it) {
        const QJsonObject node = it.value().toObject();
        const QString cls = node.value(QStringLiteral("class_type")).toString();
        const QJsonObject inputs =
            node.value(QStringLiteral("inputs")).toObject();
        const bool hasSteps = inputs.contains(QStringLiteral("steps"));
        const bool hasCfg = inputs.contains(QStringLiteral("cfg"));
        const bool hasSampler =
            inputs.contains(QStringLiteral("sampler_name")) ||
            inputs.contains(QStringLiteral("seed")) ||
            inputs.contains(QStringLiteral("noise_seed"));
        if (cls.contains(QStringLiteral("KSampler")) ||
            (hasSteps && hasCfg && hasSampler)) {
            samplerId = it.key();
            sampler = node;
            if (cls.contains(QStringLiteral("KSampler")))
                break;
        }
    }
    if (sampler.isEmpty()) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("No ComfyUI sampler node");
        r.raw.insert(QStringLiteral("prompt"), nodes);
        return r;
    }
    const QJsonObject in = sampler.value(QStringLiteral("inputs")).toObject();
    m.steps = static_cast<int>(in.value(QStringLiteral("steps")).toDouble());
    m.cfg = in.value(QStringLiteral("cfg")).toDouble();
    m.sampler = in.value(QStringLiteral("sampler_name")).toString();
    m.scheduler = in.value(QStringLiteral("scheduler")).toString();
    m.seed = seedString(in.value(QStringLiteral("seed")));
    if (m.seed.isEmpty())
        m.seed = seedString(in.value(QStringLiteral("noise_seed")));
    const QJsonValue dn = in.value(QStringLiteral("denoise"));
    if (dn.isDouble())
        m.denoise = dn.toDouble();

    {
        QSet<QString> seen;
        const QStringList pos = textFromConditioning(
            nodes, in.value(QStringLiteral("positive")), 0, seen);
        m.prompt = pos.join(u'\n');
    }
    {
        QSet<QString> seen;
        const QStringList neg = textFromConditioning(
            nodes, in.value(QStringLiteral("negative")), 0, seen);
        m.negativePrompt = neg.join(u'\n');
    }
    {
        QSet<QString> seen;
        QList<Lora> loras;
        m.modelName = followModel(nodes, in.value(QStringLiteral("model")), 0,
                                  seen, loras);
        std::reverse(loras.begin(), loras.end());
        m.loras = loras;
    }
    {
        QSet<QString> seen;
        latentSize(nodes, in.value(QStringLiteral("latent_image")), 0, seen,
                   m.width, m.height);
    }
    for (auto it = in.begin(); it != in.end(); ++it) {
        if (it.value().isString() || it.value().isDouble())
            m.extraSettings.insert(it.key(), it.value().toVariant().toString());
    }

    r.raw.insert(QStringLiteral("prompt"), nodes);
    r.raw.insert(QStringLiteral("sampler"), samplerId);
    r.status = Status::Success;
    return r;
}

// ── Detection ────────────────────────────────────────────────────────

bool looksLikeA1111(const QString &text) {
    return text.contains(QStringLiteral("Negative prompt:")) ||
           text.contains(QStringLiteral("Steps:")) ||
           text.contains(QStringLiteral("Sampler:"));
}

// HuggingFace Spaces built on Gradio + Diffusers write a JSON object to the
// `parameters` text chunk (or UserComment after a JPEG/WebP conversion).
// The capitalised `Model` key next to `resolution` is the discriminator.
bool looksLikeHfSpace(const QString &text) {
    return text.contains(QStringLiteral("\"Model\"")) &&
           text.contains(QStringLiteral("\"resolution\""));
}

Result parseEntries(const EntryMap &e) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    QJsonObject entries;
    for (auto it = e.text.begin(); it != e.text.end(); ++it)
        entries.insert(it.key(), it.value());
    r.raw.insert(QStringLiteral("entries"), entries);
    if (e.width > 0)
        r.raw.insert(QStringLiteral("width"), e.width);
    if (e.height > 0)
        r.raw.insert(QStringLiteral("height"), e.height);

    const QString parameters = e.get({"parameters"});
    const QString userComment = e.get({"usercomment"});
    const QString comment = e.get({"comment"});
    const QString text = !parameters.isEmpty() ? parameters
                         : !userComment.isEmpty() ? userComment
                                                  : comment;
    const QString softwareEntry = e.get({"software"});
    const QString promptEntry = e.get({"prompt"});

    // NovelAI PNG: Software says NovelAI and Comment holds the JSON.
    if (softwareEntry.startsWith(QStringLiteral("NovelAI"),
                                 Qt::CaseInsensitive) &&
        (!userComment.isEmpty() || !comment.isEmpty()))
        return parseNovelAI(e);

    // ComfyUI: prompt + workflow chunks, or a prompt chunk holding a graph.
    if ((!promptEntry.isEmpty() && e.has("workflow")) ||
        promptEntry.contains(QStringLiteral("\"class_type\"")) ||
        e.get({"workflow"}).contains(QStringLiteral("\"class_type\"")))
        return parseComfyUI(e);

    // JSON stored in Comment/UserComment/parameters (converted images).
    if (text.trimmed().startsWith(u'{')) {
        if (text.contains(QStringLiteral("v4_prompt")) ||
            text.contains(QStringLiteral("noise_schedule")) ||
            text.contains(QStringLiteral("\"Software\":\"NovelAI\"")))
            return parseNovelAI(e);
        if (looksLikeHfSpace(text))
            return parseHfSpace(e, text);
        if (text.contains(QStringLiteral("class_type")))
            return parseComfyUI(e);
    }

    if (looksLikeA1111(text))
        return parseA1111(e, text);

    if (!text.trimmed().isEmpty() || !e.text.isEmpty()) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Unrecognised generation metadata");
        if (!text.isEmpty())
            r.raw.insert(QStringLiteral("text"), text);
        return r;
    }
    r.status = Status::Empty;
    return r;
}

Result failInvalid(const QString &message) {
    Result r;
    r.status = Status::Invalid;
    r.message = message;
    return r;
}

} // namespace

Result parseBytes(const QByteArray &data) {
    if (data.isEmpty())
        return failInvalid(QStringLiteral("Empty file"));
    EntryMap e;
    bool ok = false;
    if (data.startsWith(QByteArray::fromRawData("\x89PNG\r\n\x1a\n", 8)))
        ok = readPng(data, e);
    else if (data.size() >= 2 && static_cast<quint8>(data[0]) == 0xFF &&
             static_cast<quint8>(data[1]) == 0xD8)
        ok = readJpeg(data, e);
    else if (data.startsWith("RIFF") && data.mid(8, 4) == "WEBP")
        ok = readWebp(data, e);
    if (!ok)
        return failInvalid(QStringLiteral("Unsupported image format"));
    Result r = parseEntries(e);
    if (r.status == Status::Success) {
        if (r.metadata.width == 0)
            r.metadata.width = e.width;
        if (r.metadata.height == 0)
            r.metadata.height = e.height;
    }
    return r;
}

Result parseFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return failInvalid(QStringLiteral("Cannot read file"));
    const QByteArray data = f.readAll();
    if (data.isEmpty())
        return failInvalid(QStringLiteral("Empty file"));
    return parseBytes(data);
}

QString softwareLabel(const QString &key) {
    const QString k = key.trimmed().toLower();
    if (k == QStringLiteral("sd-webui"))
        return QStringLiteral("Stable Diffusion WebUI");
    if (k == QStringLiteral("forge"))
        return QStringLiteral("Forge");
    if (k == QStringLiteral("forge-classic"))
        return QStringLiteral("Forge Classic");
    if (k == QStringLiteral("forge-neo"))
        return QStringLiteral("Forge Neo");
    if (k == QStringLiteral("reforge"))
        return QStringLiteral("reForge");
    if (k == QStringLiteral("easy-reforge"))
        return QStringLiteral("EasyReforge");
    if (k == QStringLiteral("sd-next"))
        return QStringLiteral("SD.Next");
    if (k == QStringLiteral("fooocus"))
        return QStringLiteral("Fooocus");
    if (k == QStringLiteral("civitai"))
        return QStringLiteral("Civitai");
    if (k == QStringLiteral("novelai"))
        return QStringLiteral("NovelAI");
    if (k == QStringLiteral("comfyui"))
        return QStringLiteral("ComfyUI");
    if (k == QStringLiteral("hf-space"))
        return QStringLiteral("HuggingFace Space");
    return key;
}

bool hasGenerationData(const Metadata &m) {
    return !m.prompt.trimmed().isEmpty() ||
           !m.negativePrompt.trimmed().isEmpty() ||
           !m.modelName.trimmed().isEmpty() || !m.sampler.trimmed().isEmpty() ||
           m.steps > 0 || m.cfg > 0 || !m.seed.isEmpty() || !m.loras.isEmpty();
}

QJsonObject metadataToJson(const Metadata &m) {
    QJsonObject o;
    o.insert(QStringLiteral("software"), m.software);
    o.insert(QStringLiteral("softwareLabel"), softwareLabel(m.software));
    o.insert(QStringLiteral("prompt"), m.prompt);
    o.insert(QStringLiteral("negativePrompt"), m.negativePrompt);
    o.insert(QStringLiteral("width"), m.width);
    o.insert(QStringLiteral("height"), m.height);
    o.insert(QStringLiteral("model"), m.modelName);
    o.insert(QStringLiteral("modelHash"), m.modelHash);
    o.insert(QStringLiteral("sampler"), m.sampler);
    o.insert(QStringLiteral("scheduler"), m.scheduler);
    o.insert(QStringLiteral("steps"), m.steps);
    o.insert(QStringLiteral("cfg"), m.cfg);
    o.insert(QStringLiteral("seed"), m.seed);
    o.insert(QStringLiteral("denoise"), m.denoise);
    o.insert(QStringLiteral("clipSkip"), m.clipSkip);
    o.insert(QStringLiteral("hiresScale"), m.hiresScale);
    o.insert(QStringLiteral("upscaler"), m.upscaler);
    o.insert(QStringLiteral("hiresSteps"), m.hiresSteps);
    QJsonArray loras;
    for (const Lora &l : m.loras) {
        QJsonObject lo;
        lo.insert(QStringLiteral("name"), l.name);
        if (!l.hash.isEmpty())
            lo.insert(QStringLiteral("hash"), l.hash);
        if (l.hasWeight)
            lo.insert(QStringLiteral("weight"), l.weight);
        if (l.hasClipWeight)
            lo.insert(QStringLiteral("clipWeight"), l.clipWeight);
        loras.append(lo);
    }
    o.insert(QStringLiteral("loras"), loras);
    QJsonArray chars;
    for (const CharacterPrompt &c : m.characterPrompts) {
        QJsonObject co;
        co.insert(QStringLiteral("prompt"), c.prompt);
        if (c.hasCenter) {
            co.insert(QStringLiteral("x"), c.x);
            co.insert(QStringLiteral("y"), c.y);
        }
        chars.append(co);
    }
    o.insert(QStringLiteral("characterPrompts"), chars);
    QJsonObject extras;
    for (auto it = m.extraSettings.begin(); it != m.extraSettings.end(); ++it)
        extras.insert(it.key(), it.value());
    o.insert(QStringLiteral("settings"), extras);
    return o;
}

} // namespace GenAi
