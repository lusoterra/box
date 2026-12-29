#include "tagoverride.h"

#include "explicittags.h"
#include "post.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>

namespace {
QStringList normalized(const QStringList &in) {
    QStringList out;
    QSet<QString> seen;
    for (const QString &raw : in) {
        const QString lowered = raw.trimmed().toLower();
        if (lowered.isEmpty())
            continue;
        // Booru/search tags are space-separated tokens: Hydrus tags with
        // spaces fold to underscores (same as HydrusStore::normalizeTag).
        QString t;
        bool inSpace = false;
        for (const QChar c : lowered) {
            if (c.isSpace()) {
                inSpace = true;
                continue;
            }
            if (inSpace && !t.isEmpty())
                t += u'_';
            inSpace = false;
            t += c;
        }
        if (t.isEmpty() || !tagTokenOk(t) || seen.contains(t))
            continue;
        seen.insert(t);
        out.append(t);
    }
    return out;
}

QJsonArray arrayOf(const QStringList &tags) {
    QJsonArray a;
    for (const QString &t : tags)
        a.append(t);
    return a;
}

bool readObject(const QString &path, QJsonObject &out) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    out = doc.object();
    return true;
}

QJsonObject atomicWrite(const QString &path, const QJsonObject &obj,
                        QString *error) {
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) {
        if (error)
            *error = out.errorString();
        return {};
    }
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (out.write(bytes) != bytes.size()) {
        out.cancelWriting();
        if (error)
            *error = QStringLiteral("short write");
        return {};
    }
    if (!out.commit()) {
        if (error)
            *error = out.errorString();
        return {};
    }
    return obj;
}
} // namespace

namespace TagOverride {

QJsonObject buildTags(const QStringList &artist, const QStringList &character,
                      const QStringList &copyright, const QStringList &general,
                      const QStringList &meta) {
    QJsonObject o;
    o[QStringLiteral("artist")] = arrayOf(normalized(artist));
    o[QStringLiteral("character")] = arrayOf(normalized(character));
    o[QStringLiteral("copyright")] = arrayOf(normalized(copyright));
    o[QStringLiteral("general")] = arrayOf(normalized(general));
    o[QStringLiteral("meta")] = arrayOf(normalized(meta));
    return o;
}

QJsonObject writeTagsToSidecar(const QString &sidecarPath,
                               const QJsonObject &tagsOverride,
                               bool clearRating, QString *error) {
    QJsonObject obj;
    if (!readObject(sidecarPath, obj)) {
        if (error)
            *error = QStringLiteral("sidecar not readable");
        return {};
    }
    obj[QString::fromLatin1(kTagsKey)] = tagsOverride;
    if (clearRating)
        obj.remove(QString::fromLatin1(kRatingKey));
    return atomicWrite(sidecarPath, obj, error);
}

QJsonObject writeRatingToSidecar(const QString &sidecarPath,
                                 const QString &rating,
                                 QString *error) {
    QJsonObject obj;
    if (!readObject(sidecarPath, obj)) {
        if (error)
            *error = QStringLiteral("sidecar not readable");
        return {};
    }
    obj[QString::fromLatin1(kRatingKey)] = normalizeRating(rating);
    return atomicWrite(sidecarPath, obj, error);
}

QJsonObject clearRatingInSidecar(const QString &sidecarPath, QString *error) {
    QJsonObject obj;
    if (!readObject(sidecarPath, obj)) {
        if (error)
            *error = QStringLiteral("sidecar not readable");
        return {};
    }
    if (!obj.contains(QString::fromLatin1(kRatingKey)))
        return obj;
    obj.remove(QString::fromLatin1(kRatingKey));
    return atomicWrite(sidecarPath, obj, error);
}

} // namespace TagOverride
