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
    QString get(const QString &key) const {
        const auto it = text.constFind(key.toLower());
        return it != text.constEnd() ? it.value() : QString();
    }
    bool has(const char *key) const {
        const auto it = text.constFind(QString::fromLatin1(key));
        return it != text.constEnd() && !it.value().isEmpty();
    }
    bool has(const QString &key) const {
        const auto it = text.constFind(key.toLower());
        return it != text.constEnd() && !it.value().isEmpty();
    }
};

// ── XMP ──────────────────────────────────────────────────────────────

QString decodeXmlEntities(QString text) {
    static const QRegularExpression hex(
        QStringLiteral("&#x([0-9a-fA-F]+);"));
    static const QRegularExpression dec(QStringLiteral("&#(\\d+);"));
    auto replaceCodepoints = [](QString &s, const QRegularExpression &re,
                                int base) {
        QString out;
        int last = 0;
        auto it = re.globalMatch(s);
        while (it.hasNext()) {
            const auto m = it.next();
            out += s.mid(last, m.capturedStart() - last);
            bool ok = false;
            const char32_t cp =
                static_cast<char32_t>(m.captured(1).toUInt(&ok, base));
            out += ok ? QString::fromUcs4(&cp, 1) : m.captured(0);
            last = m.capturedEnd();
        }
        out += s.mid(last);
        s = out;
    };
    replaceCodepoints(text, hex, 16);
    replaceCodepoints(text, dec, 10);
    text.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    text.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    text.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    text.replace(QStringLiteral("&apos;"), QStringLiteral("'"));
    text.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    return text;
}

QString xmpSimpleElement(const QString &xmp, const QString &ns,
                         const QString &field) {
    QRegularExpression pattern(
        QStringLiteral("<%1:%2>([^<]*)</%1:%2>").arg(ns, field));
    const auto m = pattern.match(xmp);
    return m.hasMatch() ? decodeXmlEntities(m.captured(1)) : QString();
}

QString xmpAltElement(const QString &xmp, const QString &ns,
                      const QString &field) {
    QRegularExpression pattern(QStringLiteral(
        "<%1:%2>[\\s\\S]*?<rdf:li[^>]*>([\\s\\S]*?)</rdf:li>")
                                   .arg(ns, field));
    const auto m = pattern.match(xmp);
    return m.hasMatch() ? decodeXmlEntities(m.captured(1)) : QString();
}

// Expand an XMP packet into the same flat entries the native metadata
// readers produce. Draw Things (and some converted JPEG/WebP files) keep
// everything inside XMP: CreatorTool names the tool, exif:UserComment holds
// the JSON and dc:description holds an A1111-like text fallback.
void expandXmp(EntryMap &e) {
    QString xmp = e.get(QStringLiteral("xmp"));
    if (xmp.isEmpty())
        xmp = e.get(QStringLiteral("xml:com.adobe.xmp"));
    // Bound regex work on hostile packets, like sd-metadata.
    if (xmp.isEmpty() || xmp.size() > 65535)
        return;
    const QString creator = xmpSimpleElement(xmp, "xmp", "CreatorTool");
    if (!creator.isEmpty() && !e.has(QStringLiteral("creatortool")))
        e.put(QStringLiteral("CreatorTool"), creator);
    const QString comment = xmpAltElement(xmp, "exif", "UserComment");
    if (!comment.isEmpty() && !e.has(QStringLiteral("usercomment")))
        e.put(QStringLiteral("UserComment"), comment);
    const QString description = xmpAltElement(xmp, "dc", "description");
    if (!description.isEmpty() && !e.has(QStringLiteral("parameters")))
        e.put(QStringLiteral("parameters"), description);
}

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

QJsonObject parseJsonObject(const QString &text, bool *ok = nullptr) {
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &err);
    const bool good = err.error == QJsonParseError::NoError && doc.isObject();
    if (ok)
        *ok = good;
    return good ? doc.object() : QJsonObject();
}

QString jsonString(const QJsonValue &v) {
    if (v.isString())
        return v.toString();
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (std::floor(d) == d && std::abs(d) < 9.0e15)
            return QString::number(static_cast<qint64>(d));
        return QString::number(d, 'g', 17);
    }
    if (v.isBool())
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    return {};
}

double jsonDouble(const QJsonValue &v, double def = 0) {
    if (v.isDouble())
        return v.toDouble();
    if (v.isString()) {
        bool ok = false;
        const double d = v.toString().trimmed().toDouble(&ok);
        return ok ? d : def;
    }
    return def;
}

int jsonInt(const QJsonValue &v, int def = 0) {
    return static_cast<int>(jsonDouble(v, def));
}

QString compactJson(const QJsonValue &v) {
    if (v.isObject())
        return QString::fromUtf8(
            QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact));
    if (v.isArray())
        return QString::fromUtf8(
            QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact));
    return {};
}

// Pull a field out of the UserComment/Comment JSON wrapper written by the
// library's own JPEG/WebP converters (`{"generation_data": ..., ...}`).
QString commentJsonText(const EntryMap &e, const QString &key) {
    for (const char *entry : {"usercomment", "comment"}) {
        const QString text = e.get(entry).trimmed();
        if (!text.startsWith(u'{'))
            continue;
        bool ok = false;
        const QJsonObject root = parseJsonObject(text, &ok);
        if (!ok)
            continue;
        const auto it = root.constFind(key);
        if (it == root.constEnd())
            continue;
        if (it->isString())
            return it->toString();
        return compactJson(*it);
    }
    return {};
}

bool commentJsonHas(const EntryMap &e, const char *key) {
    for (const char *entry : {"usercomment", "comment"}) {
        const QString text = e.get(entry).trimmed();
        if (!text.startsWith(u'{'))
            continue;
        bool ok = false;
        const QJsonObject root = parseJsonObject(text, &ok);
        if (ok && root.contains(QLatin1String(key)))
            return true;
    }
    return false;
}

// Parse the flat Python list repr Easy Diffusion writes into PNG chunks,
// e.g. "['a', \"it's\", -0.72, None]".
QStringList pythonListStrings(const QString &text) {
    const QString body = text.trimmed();
    if (!body.startsWith(u'[') || !body.endsWith(u']'))
        return {};
    QStringList out;
    const int end = body.size() - 1;
    int i = 1;
    while (i < end) {
        const QChar ch = body[i];
        if (ch == u' ' || ch == u',') {
            ++i;
            continue;
        }
        if (ch == u'\'' || ch == u'"') {
            const QChar quote = ch;
            QString value;
            ++i;
            while (i < end && body[i] != quote) {
                if (body[i] == u'\\' && i + 1 < end) {
                    const QChar esc = body[i + 1];
                    if (esc == u'n')
                        value += u'\n';
                    else if (esc == u't')
                        value += u'\t';
                    else if (esc == u'r')
                        value += u'\r';
                    else
                        value += esc;
                    i += 2;
                } else {
                    value += body[i++];
                }
            }
            ++i; // closing quote
            out << value;
        } else {
            const int comma = body.indexOf(u',', i);
            const int next = (comma < 0 || comma > end) ? end : comma;
            out << body.mid(i, next - i).trimmed();
            i = next;
        }
    }
    return out;
}

bool isUnsetValue(const QJsonValue &v) {
    if (v.isNull() || v.isUndefined())
        return true;
    if (v.isString()) {
        const QString s = v.toString().trimmed();
        return s.isEmpty() || s == QStringLiteral("None") ||
               s == QStringLiteral("null");
    }
    return false;
}

QStringList jsonListStrings(const QJsonValue &v) {
    if (v.isArray()) {
        QStringList out;
        for (const QJsonValue &item : v.toArray()) {
            if (isUnsetValue(item))
                continue;
            const QString s = jsonString(item);
            if (!s.isEmpty())
                out << s;
        }
        return out;
    }
    if (v.isString()) {
        if (isUnsetValue(v))
            return {};
        if (v.toString().trimmed().startsWith(u'['))
            return pythonListStrings(v.toString());
    }
    if (isUnsetValue(v))
        return {};
    return {jsonString(v)};
}

// Single-precision value widened to a double by the writer: recover the
// shortest decimal that round-trips through float32 (1.3999999761581421
// becomes 1.4).
double fromFloat32(double value) {
    if (!std::isfinite(value) ||
        static_cast<double>(static_cast<float>(value)) != value)
        return value;
    for (int digits = 1; digits <= 9; ++digits) {
        const double rounded = QString::number(value, 'g', digits).toDouble();
        if (static_cast<double>(static_cast<float>(rounded)) == value)
            return rounded;
    }
    return value;
}

QString baseNameOfPath(QString path) {
    path = path.trimmed();
    path.replace(u'\\', u'/');
    const qsizetype slash = path.lastIndexOf(u'/');
    return slash >= 0 ? path.mid(slash + 1) : path;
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

Result parseComfyUIGraph(const EntryMap &e, const QString &graphText,
                         const QString &software) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    QString promptText = graphText;
    if (promptText.isEmpty())
        promptText = e.get({"prompt"});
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
    m.software = software;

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

Result parseComfyUI(const EntryMap &e) {
    return parseComfyUIGraph(e, QString(), QStringLiteral("comfyui"));
}

// ── InvokeAI ─────────────────────────────────────────────────────────

Result parseInvokeAI(const EntryMap &e, const QString &text) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    bool ok = false;
    const QJsonObject root = parseJsonObject(text, &ok);
    if (!ok) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid InvokeAI JSON");
        r.raw.insert(QStringLiteral("text"), text);
        return r;
    }
    Metadata &m = r.metadata;
    m.software = QStringLiteral("invokeai");
    m.prompt = root.value(QStringLiteral("positive_prompt")).toString();
    m.negativePrompt = root.value(QStringLiteral("negative_prompt")).toString();
    m.width = jsonInt(root.value(QStringLiteral("width")));
    m.height = jsonInt(root.value(QStringLiteral("height")));
    m.seed = seedString(root.value(QStringLiteral("seed")));
    m.steps = jsonInt(root.value(QStringLiteral("steps")));
    m.cfg = jsonDouble(root.value(QStringLiteral("cfg_scale")));
    m.sampler = root.value(QStringLiteral("scheduler")).toString();

    const QJsonObject model = root.value(QStringLiteral("model")).toObject();
    m.modelName = model.value(QStringLiteral("name")).toString();
    m.modelHash = model.value(QStringLiteral("hash")).toString();

    for (const QJsonValue &v : root.value(QStringLiteral("loras")).toArray()) {
        const QJsonObject lo = v.toObject();
        const QJsonObject lm = lo.value(QStringLiteral("model")).toObject();
        const QString name = lm.value(QStringLiteral("name")).toString();
        if (name.isEmpty())
            continue;
        Lora l;
        l.name = name;
        l.hash = lm.value(QStringLiteral("hash")).toString();
        const QJsonValue w = lo.value(QStringLiteral("weight"));
        if (w.isDouble() || (w.isString() && !w.toString().trimmed().isEmpty())) {
            l.weight = jsonDouble(w);
            l.hasWeight = true;
        }
        m.loras.append(l);
    }

    const QJsonObject upscaleModel =
        root.value(QStringLiteral("upscale_model")).toObject();
    const QString upscaler = upscaleModel.value(QStringLiteral("name")).toString();
    const double scale = jsonDouble(root.value(QStringLiteral("upscale_scale")));
    if (!upscaler.isEmpty())
        m.extraSettings.insert(QStringLiteral("upscale_model"), upscaler);
    if (scale > 0)
        m.extraSettings.insert(QStringLiteral("upscale_scale"),
                               QString::number(scale, 'g', 8));

    r.raw = root;
    r.raw.insert(QStringLiteral("format"), e.format);
    r.status = Status::Success;
    return r;
}

// ── SwarmUI ──────────────────────────────────────────────────────────

QString stripExtension(QString name) {
    const qsizetype dot = name.lastIndexOf(u'.');
    return dot > 0 ? name.left(dot) : name;
}

Result parseSwarmUI(const EntryMap &e, const QString &text) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    bool ok = false;
    QJsonObject root = parseJsonObject(text, &ok);
    if (!ok) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid SwarmUI JSON");
        r.raw.insert(QStringLiteral("text"), text);
        return r;
    }
    QJsonObject params = root.value(QStringLiteral("sui_image_params")).toObject();
    if (params.isEmpty() && root.contains(QStringLiteral("prompt")))
        params = root;
    if (params.isEmpty()) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("No SwarmUI parameters");
        return r;
    }
    Metadata &m = r.metadata;
    m.software = QStringLiteral("swarmui");
    m.prompt = params.value(QStringLiteral("prompt")).toString();
    m.negativePrompt = params.value(QStringLiteral("negativeprompt")).toString();
    m.width = jsonInt(params.value(QStringLiteral("width")));
    m.height = jsonInt(params.value(QStringLiteral("height")));
    m.modelName = params.value(QStringLiteral("model")).toString();
    m.seed = seedString(params.value(QStringLiteral("seed")));
    m.steps = jsonInt(params.value(QStringLiteral("steps")));
    m.cfg = jsonDouble(params.value(QStringLiteral("cfgscale")));
    m.sampler = params.value(QStringLiteral("sampler")).toString();
    m.scheduler = params.value(QStringLiteral("scheduler")).toString();
    m.hiresScale = jsonDouble(params.value(QStringLiteral("refinerupscale")));
    m.upscaler =
        params.value(QStringLiteral("refinerupscalemethod")).toString();
    m.denoise =
        jsonDouble(params.value(QStringLiteral("refinercontrolpercentage")));

    // loras[i] and loraweights[i] are parallel; sui_models carries the hash
    // under param "loras", named with its extension.
    QMap<QString, QString> hashes;
    for (const QJsonValue &v : root.value(QStringLiteral("sui_models")).toArray()) {
        const QJsonObject model = v.toObject();
        if (model.value(QStringLiteral("param")).toString() !=
            QStringLiteral("loras"))
            continue;
        const QString name = model.value(QStringLiteral("name")).toString();
        const QString hash = model.value(QStringLiteral("hash")).toString();
        if (!name.isEmpty() && !hash.isEmpty())
            hashes.insert(stripExtension(name), hash);
    }
    const QJsonArray names = params.value(QStringLiteral("loras")).toArray();
    const QJsonArray weights =
        params.value(QStringLiteral("loraweights")).toArray();
    for (qsizetype i = 0; i < names.size(); ++i) {
        const QString name = names.at(i).toString();
        if (name.isEmpty())
            continue;
        Lora l;
        l.name = name;
        if (weights.size() > i) {
            l.weight = jsonDouble(weights.at(i));
            l.hasWeight = true;
        }
        l.hash = hashes.value(name);
        m.loras.append(l);
    }

    r.raw = root;
    r.raw.insert(QStringLiteral("format"), e.format);
    r.status = Status::Success;
    return r;
}

// ── TensorArt ────────────────────────────────────────────────────────

Result parseTensorArt(const EntryMap &e, const QString &dataText,
                      const QString &graphText) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    bool ok = false;
    const QJsonObject data = parseJsonObject(dataText, &ok);
    if (!ok) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid TensorArt JSON");
        r.raw.insert(QStringLiteral("text"), dataText);
        return r;
    }
    Result comfy;
    if (!graphText.trimmed().isEmpty())
        comfy = parseComfyUIGraph(e, graphText, QStringLiteral("comfyui"));
    Metadata &m = r.metadata;
    m = comfy.metadata;
    m.software = QStringLiteral("tensorart");
    m.prompt = data.value(QStringLiteral("prompt")).toString();
    if (m.prompt.isEmpty())
        m.prompt = comfy.metadata.prompt;
    m.negativePrompt = data.value(QStringLiteral("negativePrompt")).toString();
    if (m.negativePrompt.isEmpty())
        m.negativePrompt = comfy.metadata.negativePrompt;
    const QJsonObject baseModel =
        data.value(QStringLiteral("baseModel")).toObject();
    m.modelName =
        baseModel.value(QStringLiteral("modelFileName")).toString();
    m.modelHash = baseModel.value(QStringLiteral("hash")).toString();
    if (m.width == 0)
        m.width = jsonInt(data.value(QStringLiteral("width")));
    if (m.height == 0)
        m.height = jsonInt(data.value(QStringLiteral("height")));
    if (m.steps == 0)
        m.steps = jsonInt(data.value(QStringLiteral("steps")));
    if (m.cfg == 0)
        m.cfg = jsonDouble(data.value(QStringLiteral("cfgScale")));
    if (m.seed.isEmpty() || m.seed == QStringLiteral("-1"))
        m.seed = seedString(data.value(QStringLiteral("seed")));
    if (m.sampler.isEmpty())
        m.sampler = data.value(QStringLiteral("ksamplerName")).toString();
    if (m.scheduler.isEmpty())
        m.scheduler = data.value(QStringLiteral("schedule")).toString();

    m.loras.clear();
    for (const QJsonValue &v : data.value(QStringLiteral("models")).toArray()) {
        const QJsonObject lo = v.toObject();
        if (lo.value(QStringLiteral("type")).toString().compare(
                QStringLiteral("LORA"), Qt::CaseInsensitive) != 0)
            continue;
        const QString name =
            lo.value(QStringLiteral("modelFileName")).toString();
        if (name.isEmpty())
            continue;
        Lora l;
        l.name = name;
        l.hash = lo.value(QStringLiteral("hash")).toString();
        const QJsonValue w = lo.value(QStringLiteral("weight"));
        if (w.isDouble() || w.isString()) {
            l.weight = jsonDouble(w);
            l.hasWeight = true;
        }
        m.loras.append(l);
    }
    if (m.loras.isEmpty())
        m.loras = comfy.metadata.loras;

    r.raw = data;
    r.raw.insert(QStringLiteral("format"), e.format);
    if (comfy.raw.contains(QStringLiteral("prompt")))
        r.raw.insert(QStringLiteral("prompt"),
                     comfy.raw.value(QStringLiteral("prompt")));
    r.status = Status::Success;
    return r;
}

// ── Stability Matrix ─────────────────────────────────────────────────

Result parseStabilityMatrix(const EntryMap &e) {
    QString graphText = e.get({"prompt"});
    if (graphText.isEmpty())
        graphText = commentJsonText(e, QStringLiteral("prompt"));
    Result r = parseComfyUIGraph(e, graphText, QStringLiteral("comfyui"));
    r.metadata.software = QStringLiteral("stability-matrix");
    const QString jsonText = !e.get(QStringLiteral("parameters-json")).isEmpty()
                                 ? e.get(QStringLiteral("parameters-json"))
                                 : commentJsonText(e, QStringLiteral("parameters-json"));
    bool ok = false;
    const QJsonObject data = parseJsonObject(jsonText, &ok);
    if (ok) {
        Metadata &m = r.metadata;
        const QString prompt =
            data.value(QStringLiteral("PositivePrompt")).toString();
        const QString negative =
            data.value(QStringLiteral("NegativePrompt")).toString();
        if (!prompt.isEmpty())
            m.prompt = prompt;
        if (!negative.isEmpty())
            m.negativePrompt = negative;
        const QString modelName =
            data.value(QStringLiteral("ModelName")).toString();
        const QString modelHash =
            data.value(QStringLiteral("ModelHash")).toString();
        if (!modelName.isEmpty())
            m.modelName = modelName;
        if (!modelHash.isEmpty())
            m.modelHash = modelHash;
        if (m.width == 0)
            m.width = jsonInt(data.value(QStringLiteral("Width")));
        if (m.height == 0)
            m.height = jsonInt(data.value(QStringLiteral("Height")));
        if (m.steps == 0)
            m.steps = jsonInt(data.value(QStringLiteral("Steps")));
        if (m.cfg == 0)
            m.cfg = jsonDouble(data.value(QStringLiteral("CfgScale")));
        if (m.seed.isEmpty())
            m.seed = seedString(data.value(QStringLiteral("Seed")));
        if (m.sampler.isEmpty())
            m.sampler = data.value(QStringLiteral("Sampler")).toString();
        r.raw.insert(QStringLiteral("parameters-json"), data);
    }
    if (r.status != Status::Success)
        r.status = Status::Success;
    return r;
}

// ── Fooocus ──────────────────────────────────────────────────────────

QString joinPromptParts(const QJsonValue &v) {
    if (!v.isArray())
        return {};
    QStringList parts;
    for (const QJsonValue &item : v.toArray()) {
        if (!item.isString())
            continue;
        const QString text = item.toString().trimmed();
        if (!text.isEmpty())
            parts << text;
    }
    return parts.join(QStringLiteral(", "));
}

Result parseFooocus(const EntryMap &e, const QString &text) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    bool ok = false;
    const QJsonObject root = parseJsonObject(text, &ok);
    if (!ok) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid Fooocus JSON");
        r.raw.insert(QStringLiteral("text"), text);
        return r;
    }
    Metadata &m = r.metadata;
    m.software = QStringLiteral("fooocus");
    m.prompt = joinPromptParts(root.value(QStringLiteral("full_prompt")));
    if (m.prompt.isEmpty())
        m.prompt = root.value(QStringLiteral("prompt")).toString().trimmed();
    m.negativePrompt =
        joinPromptParts(root.value(QStringLiteral("full_negative_prompt")));
    if (m.negativePrompt.isEmpty())
        m.negativePrompt =
            root.value(QStringLiteral("negative_prompt")).toString().trimmed();

    static const QRegularExpression resolution(
        QStringLiteral("\\(\\s*(\\d+)\\s*,\\s*(\\d+)\\s*\\)"));
    const auto rm =
        resolution.match(root.value(QStringLiteral("resolution")).toString());
    if (rm.hasMatch()) {
        m.width = rm.captured(1).toInt();
        m.height = rm.captured(2).toInt();
    }
    m.modelName = root.value(QStringLiteral("base_model")).toString();
    m.modelHash = root.value(QStringLiteral("base_model_hash")).toString();
    m.sampler = root.value(QStringLiteral("sampler")).toString();
    m.scheduler = root.value(QStringLiteral("scheduler")).toString();
    m.steps = jsonInt(root.value(QStringLiteral("steps")));
    m.cfg = jsonDouble(root.value(QStringLiteral("guidance_scale")));
    m.seed = seedString(root.value(QStringLiteral("seed")));
    m.clipSkip = jsonDouble(root.value(QStringLiteral("clip_skip")));
    const QString vae = root.value(QStringLiteral("vae")).toString();
    if (!vae.isEmpty())
        m.extraSettings.insert(QStringLiteral("vae"), vae);

    for (const QJsonValue &v : root.value(QStringLiteral("loras")).toArray()) {
        const QJsonArray lo = v.toArray();
        if (lo.isEmpty())
            continue;
        const QString name = lo.at(0).toString();
        if (name.isEmpty() || name == QStringLiteral("None"))
            continue;
        Lora l;
        l.name = name;
        if (lo.size() > 1 && !lo.at(1).isNull()) {
            l.weight = jsonDouble(lo.at(1));
            l.hasWeight = true;
        }
        if (lo.size() > 2 && lo.at(2).isString())
            l.hash = lo.at(2).toString();
        m.loras.append(l);
    }

    r.raw = root;
    r.raw.insert(QStringLiteral("format"), e.format);
    r.status = Status::Success;
    return r;
}

// ── Easy Diffusion ───────────────────────────────────────────────────

Result parseEasyDiffusion(const EntryMap &e, const QString &jsonText) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    bool ok = true;
    QJsonObject data;
    if (jsonText.trimmed().startsWith(u'{')) {
        data = parseJsonObject(jsonText, &ok);
    } else {
        for (auto it = e.text.begin(); it != e.text.end(); ++it)
            data.insert(it.key(), it.value());
    }
    if (!ok) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid Easy Diffusion JSON");
        r.raw.insert(QStringLiteral("text"), jsonText);
        return r;
    }

    auto str = [&data](const char *key) {
        return data.value(QLatin1String(key)).toString();
    };
    auto opt = [&data](const char *key) {
        const QJsonValue v = data.value(QLatin1String(key));
        return isUnsetValue(v) ? QString() : jsonString(v);
    };
    auto num = [&data](const char *key) {
        const QJsonValue v = data.value(QLatin1String(key));
        if (isUnsetValue(v))
            return 0.0;
        return jsonDouble(v);
    };

    Metadata &m = r.metadata;
    m.software = QStringLiteral("easydiffusion");
    m.prompt = str("prompt").trimmed();
    m.negativePrompt = str("negative_prompt").trimmed();
    m.width = static_cast<int>(num("width"));
    m.height = static_cast<int>(num("height"));
    m.modelName = baseNameOfPath(opt("use_stable_diffusion_model"));
    m.sampler = opt("sampler_name");
    m.scheduler = opt("scheduler_name");
    m.steps = static_cast<int>(num("num_inference_steps"));
    m.cfg = num("guidance_scale");
    m.denoise = num("prompt_strength");
    const QJsonValue clip = data.value(QStringLiteral("clip_skip"));
    if (clip.isBool())
        m.clipSkip = clip.toBool() ? 2 : 0;
    else if (clip.isString() && clip.toString() == QStringLiteral("True"))
        m.clipSkip = 2;
    else
        m.clipSkip = jsonDouble(clip);
    if (num("seed") != 0)
        m.seed = seedString(data.value(QStringLiteral("seed")));
    const QString vae = opt("use_vae_model");
    if (!vae.isEmpty())
        m.extraSettings.insert(QStringLiteral("vae"), vae);

    const QString upscaler = opt("use_upscale");
    if (upscaler == QStringLiteral("latent_upscaler")) {
        m.upscaler = upscaler;
        m.hiresScale = num("upscale_amount");
        m.hiresSteps = static_cast<int>(num("latent_upscaler_steps"));
    } else if (!upscaler.isEmpty()) {
        m.extraSettings.insert(QStringLiteral("upscale"), upscaler);
        m.extraSettings.insert(QStringLiteral("upscale_amount"),
                               QString::number(num("upscale_amount"), 'g', 8));
    }

    const QStringList names =
        jsonListStrings(data.value(QStringLiteral("use_lora_model")));
    const QStringList weights =
        jsonListStrings(data.value(QStringLiteral("lora_alpha")));
    for (qsizetype i = 0; i < names.size(); ++i) {
        if (names[i].isEmpty())
            continue;
        Lora l;
        l.name = names[i];
        if (i < weights.size()) {
            bool wok = false;
            const double w = weights[i].toDouble(&wok);
            if (wok) {
                l.weight = w;
                l.hasWeight = true;
            }
        }
        m.loras.append(l);
    }

    r.raw = data;
    r.raw.insert(QStringLiteral("format"), e.format);
    r.status = Status::Success;
    return r;
}

// ── Draw Things ──────────────────────────────────────────────────────

Result parseDrawThings(const EntryMap &e, const QString &text) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    bool ok = false;
    const QJsonObject root = parseJsonObject(text, &ok);
    if (!ok) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid Draw Things JSON");
        r.raw.insert(QStringLiteral("text"), text);
        return r;
    }
    Metadata &m = r.metadata;
    m.software = QStringLiteral("draw-things");
    m.prompt = root.value(QStringLiteral("c")).toString().trimmed();
    m.negativePrompt = root.value(QStringLiteral("uc")).toString().trimmed();
    m.modelName = root.value(QStringLiteral("model")).toString();
    m.sampler = root.value(QStringLiteral("sampler")).toString();
    m.steps = jsonInt(root.value(QStringLiteral("steps")));
    m.cfg = fromFloat32(jsonDouble(root.value(QStringLiteral("scale"))));
    m.denoise = fromFloat32(jsonDouble(root.value(QStringLiteral("strength"))));
    if (jsonDouble(root.value(QStringLiteral("seed"))) != 0)
        m.seed = seedString(root.value(QStringLiteral("seed")));
    parseSize(root.value(QStringLiteral("size")).toString(), m.width, m.height);

    const QJsonObject v2 = root.value(QStringLiteral("v2")).toObject();
    const QJsonArray loras = v2.value(QStringLiteral("loras")).toArray();
    if (!loras.isEmpty()) {
        for (const QJsonValue &v : loras) {
            const QJsonObject lo = v.toObject();
            const QString name = lo.value(QStringLiteral("file")).toString();
            if (name.isEmpty())
                continue;
            Lora l;
            l.name = name;
            l.weight = fromFloat32(jsonDouble(lo.value(QStringLiteral("weight"))));
            l.hasWeight = true;
            m.loras.append(l);
        }
    } else {
        static const QRegularExpression re(QStringLiteral(
            "LoRA (\\d+) Model: ([^,]+), LoRA \\1 Weight: ([^,]+)"));
        auto it = re.globalMatch(e.get(QStringLiteral("parameters")));
        while (it.hasNext()) {
            const auto match = it.next();
            Lora l;
            l.name = match.captured(2).trimmed();
            l.weight = match.captured(3).trimmed().toDouble();
            l.hasWeight = true;
            m.loras.append(l);
        }
    }

    r.raw = root;
    r.raw.insert(QStringLiteral("format"), e.format);
    r.status = Status::Success;
    return r;
}

// ── Ruined Fooocus ───────────────────────────────────────────────────

Result parseRuinedFooocus(const EntryMap &e, const QString &text) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    bool ok = false;
    const QJsonObject root = parseJsonObject(text, &ok);
    if (!ok) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid Ruined Fooocus JSON");
        r.raw.insert(QStringLiteral("text"), text);
        return r;
    }
    Metadata &m = r.metadata;
    m.software = QStringLiteral("ruined-fooocus");
    m.prompt = root.value(QStringLiteral("Prompt")).toString().trimmed();
    m.negativePrompt = root.value(QStringLiteral("Negative")).toString().trimmed();
    m.width = jsonInt(root.value(QStringLiteral("width")));
    m.height = jsonInt(root.value(QStringLiteral("height")));
    m.modelName = root.value(QStringLiteral("base_model_name")).toString();
    m.modelHash = root.value(QStringLiteral("base_model_hash")).toString();
    m.sampler = root.value(QStringLiteral("sampler_name")).toString();
    m.scheduler = root.value(QStringLiteral("scheduler")).toString();
    m.steps = jsonInt(root.value(QStringLiteral("steps")));
    m.cfg = jsonDouble(root.value(QStringLiteral("cfg")));
    m.seed = seedString(root.value(QStringLiteral("seed")));
    m.clipSkip = jsonDouble(root.value(QStringLiteral("clip_skip")));

    for (const QJsonValue &v : root.value(QStringLiteral("loras")).toArray()) {
        const QJsonArray lo = v.toArray();
        if (lo.size() < 2)
            continue;
        const QString hash = lo.at(0).toString();
        const QString text = lo.at(1).toString();
        const qsizetype sep = text.indexOf(QStringLiteral(" - "));
        Lora l;
        l.name = (sep < 0 ? text : text.mid(sep + 3)).trimmed();
        if (l.name.isEmpty())
            continue;
        if (sep >= 0) {
            l.weight = text.left(sep).trimmed().toDouble();
            l.hasWeight = true;
        }
        if (!hash.isEmpty())
            l.hash = hash;
        m.loras.append(l);
    }

    r.raw = root;
    r.raw.insert(QStringLiteral("format"), e.format);
    r.status = Status::Success;
    return r;
}

// ── KusArt ───────────────────────────────────────────────────────────

Result parseKusArt(const EntryMap &e, const QString &text) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    bool ok = false;
    const QJsonObject root = parseJsonObject(text, &ok);
    if (!ok) {
        r.status = Status::Unrecognized;
        r.message = QStringLiteral("Invalid KusArt JSON");
        r.raw.insert(QStringLiteral("text"), text);
        return r;
    }
    Metadata &m = r.metadata;
    m.software = QStringLiteral("kusart");
    m.prompt = jsonString(root.value(QStringLiteral("prompt")));
    m.negativePrompt = jsonString(root.value(QStringLiteral("negative_prompt")));
    const QJsonObject size = root.value(QStringLiteral("size")).toObject();
    m.width = jsonInt(size.value(QStringLiteral("width")));
    m.height = jsonInt(size.value(QStringLiteral("height")));

    const QString task =
        jsonString(root.value(QStringLiteral("task_type"))).toUpper();
    static const QMap<QString, QString> models = {
        {QStringLiteral("TEXT_TO_IMAGE"), QStringLiteral("Kusa-XL")},
        {QStringLiteral("ANIMA_TEXT_TO_IMAGE"), QStringLiteral("Kusa-Anima")},
        {QStringLiteral("TEXT_TO_IMAGE_EASY"), QStringLiteral("Kusa-Easy")},
        {QStringLiteral("TEXT_TO_IMAGE_KUSA_MIX"), QStringLiteral("Kusa-Mix")},
        {QStringLiteral("TEXT_TO_IMAGE_NIJI"), QStringLiteral("Kusa-Niji")},
        {QStringLiteral("KREA2_TEXT_TO_IMAGE"), QStringLiteral("Kusa-Krea2")},
    };
    if (!task.isEmpty())
        m.modelName = models.value(task, task);

    const QJsonArray styles = root.value(QStringLiteral("styles")).toArray();
    if (!styles.isEmpty()) {
        for (const QJsonValue &v : styles) {
            const QJsonObject style = v.toObject();
            const QString id = jsonString(style.value(QStringLiteral("style_id")));
            if (id.isEmpty())
                continue;
            Lora l;
            l.name = QStringLiteral("Style ") + id;
            l.weight = jsonDouble(style.value(QStringLiteral("weight")));
            l.hasWeight = true;
            m.loras.append(l);
        }
    } else {
        const QString id = jsonString(root.value(QStringLiteral("style_id")));
        if (!id.isEmpty()) {
            Lora l;
            l.name = QStringLiteral("Style ") + id;
            m.loras.append(l);
        }
    }

    r.raw = root;
    r.raw.insert(QStringLiteral("format"), e.format);
    r.status = Status::Success;
    return r;
}

// ── Dezgo ────────────────────────────────────────────────────────────

QString yamlScalar(QString value) {
    value = value.trimmed();
    if (value.size() >= 2 && value.startsWith(u'\'') && value.endsWith(u'\'')) {
        value = value.mid(1, value.size() - 2);
        value.replace(QStringLiteral("''"), QStringLiteral("'"));
    } else if (value.size() >= 2 && value.startsWith(u'"') &&
               value.endsWith(u'"')) {
        value = value.mid(1, value.size() - 2);
        value.replace(QStringLiteral("\\\""), QStringLiteral("\""));
        value.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
    }
    return value;
}

QMap<QString, QString> dezgoYamlInput(const QString &text) {
    QMap<QString, QString> out;
    const QStringList lines = text.split(u'\n');
    bool inInput = false;
    for (const QString &line : lines) {
        if (!inInput) {
            if (line.trimmed() == QStringLiteral("Input:"))
                inInput = true;
            continue;
        }
        if (line.trimmed().isEmpty())
            continue;
        if (!line.startsWith(u' ') && !line.startsWith(u'\t'))
            break;
        const qsizetype colon = line.indexOf(u':');
        if (colon <= 0)
            continue;
        const QString key = line.left(colon).trimmed();
        const QString value = yamlScalar(line.mid(colon + 1));
        if (!key.isEmpty())
            out.insert(key, value);
    }
    return out;
}

Result parseDezgo(const EntryMap &e, const QString &jsonText,
                  const QString &yamlText) {
    Result r;
    r.raw.insert(QStringLiteral("format"), e.format);
    QMap<QString, QString> input;
    bool ok = false;
    const QJsonObject root = parseJsonObject(jsonText, &ok);
    if (ok) {
        const QJsonObject in = root.value(QStringLiteral("Input")).toObject();
        for (auto it = in.begin(); it != in.end(); ++it)
            input.insert(it.key(), jsonString(it.value()));
        r.raw = root;
        r.raw.insert(QStringLiteral("format"), e.format);
    } else {
        input = dezgoYamlInput(yamlText);
        r.raw.insert(QStringLiteral("yaml"), yamlText);
    }

    auto text = [&input](const char *key) { return input.value(QLatin1String(key)); };
    auto num = [&input](const char *key) {
        bool ok = false;
        const double d = input.value(QLatin1String(key)).trimmed().toDouble(&ok);
        return ok ? d : 0.0;
    };
    Metadata &m = r.metadata;
    m.software = QStringLiteral("dezgo");
    m.prompt = text("prompt");
    m.negativePrompt = text("negative_prompt");
    m.width = static_cast<int>(num("width"));
    m.height = static_cast<int>(num("height"));
    m.modelName = text("model");
    m.sampler = text("sampler");
    m.steps = static_cast<int>(num("steps"));
    m.cfg = num("guidance");
    m.seed = input.value(QStringLiteral("seed"));
    m.denoise = num("strength");

    static const char *slotNames[] = {"1", "2", "3", "4"};
    for (const char *slot : slotNames) {
        const QByteArray key = (QStringLiteral("lora") + QLatin1String(slot)).toUtf8();
        const QString hash = text(key.constData());
        if (hash.isEmpty())
            continue;
        Lora l;
        l.name = hash;
        l.hash = hash;
        const QByteArray weightKey =
            (QStringLiteral("lora") + QLatin1String(slot) +
             QStringLiteral("_strength")).toUtf8();
        l.weight = num(weightKey.constData());
        l.hasWeight = true;
        m.loras.append(l);
    }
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

bool looksLikeDezgoJson(const QString &text) {
    return text.contains(QStringLiteral("\"JobId\"")) &&
           text.contains(QStringLiteral("\"Function\"")) &&
           text.contains(QStringLiteral("\"Input\""));
}

bool looksLikeDezgoYaml(const QString &text) {
    return text.contains(QStringLiteral("JobId:")) &&
           text.contains(QStringLiteral("Function:")) &&
           text.contains(QStringLiteral("Input:"));
}

bool looksLikeCivitai(const QString &text) {
    return text.contains(QStringLiteral("\"extraMetadata\"")) ||
           text.contains(QStringLiteral(":civitai:")) ||
           text.contains(QStringLiteral("Civitai resources:"));
}

bool looksLikeComfy(const EntryMap &e, const QString &promptEntry,
                    const QString &workflowEntry) {
    return (!promptEntry.isEmpty() && e.has("workflow")) ||
           promptEntry.contains(QStringLiteral("\"class_type\"")) ||
           workflowEntry.contains(QStringLiteral("\"class_type\""));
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
    const QString workflowEntry = e.get({"workflow"});

    // Draw Things keeps everything in XMP; expandXmp already moved the
    // CreatorTool/UserComment/description into flat entries.
    if (e.get(QStringLiteral("creatortool"))
            .startsWith(QStringLiteral("Draw Things")))
        return parseDrawThings(e, !userComment.isEmpty() ? userComment : comment);

    // InvokeAI: unique invokeai_metadata chunk (or field of a converted
    // UserComment JSON).
    QString invokeText = e.get(QStringLiteral("invokeai_metadata"));
    if (invokeText.isEmpty())
        invokeText = commentJsonText(e, QStringLiteral("invokeai_metadata"));
    if (!invokeText.isEmpty())
        return parseInvokeAI(e, invokeText);

    // TensorArt: generation_data chunk + ComfyUI prompt graph.
    const QString generationData = !e.get(QStringLiteral("generation_data"))
                                        .isEmpty()
                                     ? e.get(QStringLiteral("generation_data"))
                                     : commentJsonText(e, QStringLiteral("generation_data"));
    if (!generationData.isEmpty()) {
        const QString graph = !promptEntry.isEmpty()
                                  ? promptEntry
                                  : commentJsonText(e, QStringLiteral("prompt"));
        return parseTensorArt(e, generationData, graph);
    }

    // Stability Matrix: smproj project data next to a ComfyUI graph.
    if (e.has(QStringLiteral("smproj")) ||
        !commentJsonText(e, QStringLiteral("smproj")).isEmpty())
        return parseStabilityMatrix(e);

    // KusArt/KusaPics: Copyright chunk and its extra JSON.
    QString kusartCopyright = e.get(QStringLiteral("copyright"));
    if (kusartCopyright.isEmpty())
        kusartCopyright = commentJsonText(e, QStringLiteral("Copyright"));
    const QString kusartExtra = !e.get(QStringLiteral("extra")).isEmpty()
                                    ? e.get(QStringLiteral("extra"))
                                    : commentJsonText(e, QStringLiteral("extra"));
    if (!kusartExtra.isEmpty() &&
        (kusartCopyright == QStringLiteral("Generated by KusArt") ||
         kusartCopyright == QStringLiteral("Generated by KusaPics")))
        return parseKusArt(e, kusartExtra);

    // Dezgo: GenInfo JSON (PNG) or the same job as YAML in UserComment.
    const QString genInfo = e.get(QStringLiteral("geninfo"));
    if (!genInfo.isEmpty() && looksLikeDezgoJson(genInfo))
        return parseDezgo(e, genInfo, QString());
    if (looksLikeDezgoYaml(userComment))
        return parseDezgo(e, QString(), userComment);

    // Easy Diffusion: unique use_stable_diffusion_model chunk.
    if (e.has("use_stable_diffusion_model") ||
        commentJsonHas(e, "use_stable_diffusion_model")) {
        const QString jsonText = userComment.trimmed().startsWith(u'{')
                                     ? userComment
                                     : parameters.trimmed().startsWith(u'{')
                                           ? parameters
                                           : QString();
        return parseEasyDiffusion(e, jsonText);
    }

    // SwarmUI: parameters (or converted UserComment) with sui_image_params.
    const QString suiText =
        parameters.contains(QStringLiteral("sui_image_params"))
            ? parameters
            : userComment.contains(QStringLiteral("sui_image_params"))
                  ? userComment
                  : comment.contains(QStringLiteral("sui_image_params"))
                        ? comment
                        : QString();
    if (!suiText.isEmpty())
        return parseSwarmUI(e, suiText);

    // Fooocus JSON scheme. The a1111 scheme keeps the text parser.
    if (e.has("fooocus_scheme")) {
        const QString content =
            !parameters.isEmpty() ? parameters : userComment;
        if (e.get(QStringLiteral("fooocus_scheme")) == QStringLiteral("a1111") ||
            !content.trimmed().startsWith(u'{'))
            return parseA1111(e, content);
        return parseFooocus(e, content);
    }
    if (text.trimmed().startsWith(u'{') &&
        text.contains(QStringLiteral("\"base_model\"")) &&
        text.contains(QStringLiteral("\"prompt\"")))
        return parseFooocus(e, text);

    // Ruined Fooocus: parameters JSON with its own software marker.
    if (text.trimmed().startsWith(u'{') &&
        text.contains(QStringLiteral("RuinedFooocus")))
        return parseRuinedFooocus(e, text);

    // NovelAI PNG: Software says NovelAI and Comment holds the JSON.
    if (softwareEntry.startsWith(QStringLiteral("NovelAI"),
                                 Qt::CaseInsensitive) &&
        (!userComment.isEmpty() || !comment.isEmpty()))
        return parseNovelAI(e);

    // ComfyUI: prompt + workflow chunks, or a prompt chunk holding a graph.
    if (looksLikeComfy(e, promptEntry, workflowEntry)) {
        Result comfy = parseComfyUI(e);
        if (comfy.status == Status::Success &&
            looksLikeCivitai(promptEntry.isEmpty() ? workflowEntry
                                                   : promptEntry))
            comfy.metadata.software = QStringLiteral("civitai");
        return comfy;
    }

    // JSON stored in Comment/UserComment/parameters (converted images).
    if (text.trimmed().startsWith(u'{')) {
        if (text.contains(QStringLiteral("v4_prompt")) ||
            text.contains(QStringLiteral("noise_schedule")) ||
            text.contains(QStringLiteral("\"Software\":\"NovelAI\"")))
            return parseNovelAI(e);
        if (looksLikeHfSpace(text))
            return parseHfSpace(e, text);
        if (text.contains(QStringLiteral("class_type"))) {
            QString graph = !promptEntry.isEmpty()
                                ? promptEntry
                                : commentJsonText(e, QStringLiteral("prompt"));
            if (graph.isEmpty())
                graph = text;
            Result comfy = parseComfyUIGraph(e, graph, QStringLiteral("comfyui"));
            if (comfy.status == Status::Success && looksLikeCivitai(text))
                comfy.metadata.software = QStringLiteral("civitai");
            return comfy;
        }
        if (text.contains(QStringLiteral("RuinedFooocus")))
            return parseRuinedFooocus(e, text);
        if (text.contains(QStringLiteral("\"base_model\"")) &&
            text.contains(QStringLiteral("\"prompt\"")))
            return parseFooocus(e, text);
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
    expandXmp(e);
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
    if (k == QStringLiteral("invokeai"))
        return QStringLiteral("InvokeAI");
    if (k == QStringLiteral("swarmui"))
        return QStringLiteral("SwarmUI");
    if (k == QStringLiteral("tensorart"))
        return QStringLiteral("TensorArt");
    if (k == QStringLiteral("stability-matrix"))
        return QStringLiteral("Stability Matrix");
    if (k == QStringLiteral("easydiffusion"))
        return QStringLiteral("Easy Diffusion");
    if (k == QStringLiteral("draw-things"))
        return QStringLiteral("Draw Things");
    if (k == QStringLiteral("ruined-fooocus"))
        return QStringLiteral("Ruined Fooocus");
    if (k == QStringLiteral("kusart"))
        return QStringLiteral("KusArt");
    if (k == QStringLiteral("dezgo"))
        return QStringLiteral("Dezgo");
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
