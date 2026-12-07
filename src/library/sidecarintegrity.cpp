#include "sidecarintegrity.h"

#include "cache.h"
#include "downloadmanager.h"
#include "metaparser.h"
#include "scanner.h"
#include "stray.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <algorithm>

namespace {

constexpr qint64 kMaxSidecar = 8LL * 1024 * 1024;

const QStringList &sidecarKeys() {
    static const QStringList keys = {
        QStringLiteral("id"),
        QStringLiteral("file_url"),
        QStringLiteral("post_url"),
        QStringLiteral("md5"),
        QStringLiteral("checksumMD5"),
        QStringLiteral("md5String"),
        QStringLiteral("file_ext"),
        QStringLiteral("tag_string"),
        QStringLiteral("tag_string_general"),
        QStringLiteral("tags"),
        QStringLiteral("tags_general"),
        QStringLiteral("stray"),
        QStringLiteral("serverId"),
        QStringLiteral("postURL"),
    };
    return keys;
}

bool looksLikeSidecar(const QJsonObject &o) {
    int hits = 0;
    for (const QString &k : sidecarKeys()) {
        if (o.contains(k))
            hits++;
    }
    if (hits >= 2)
        return true;
    // One strong key is enough for the shapes that are always sidecars.
    for (const char *k : {"file_url", "post_url", "tag_string", "tag_string_general",
                          "serverId", "postURL", "md5String", "stray"}) {
        if (o.contains(QString::fromLatin1(k)))
            return true;
    }
    return false;
}

QString readObject(const QString &path, QJsonObject &out) {
    const QFileInfo fi(path);
    if (!fi.isFile() || fi.size() > kMaxSidecar)
        return QStringLiteral("oversized or missing");
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QStringLiteral("unreadable");
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return QStringLiteral("not a JSON object");
    out = doc.object();
    return {};
}

QString firstUrl(const QJsonObject &o, const QStringList &keys) {
    for (const QString &k : keys) {
        const QString v = o.value(k).toString().trimmed();
        if (v.startsWith(QStringLiteral("http://")) ||
            v.startsWith(QStringLiteral("https://")))
            return v;
    }
    return {};
}

QString cleanAbs(const QString &path) {
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool isMediaPath(const QString &path) {
    const QFileInfo fi(path);
    const QString ext = fi.suffix().toLower();
    if (ext.isEmpty() || ext == QStringLiteral("json") ||
        ext == QStringLiteral("part") || ext == QStringLiteral("tmp"))
        return false;
    if (Scanner::mediaExtensions().contains(ext))
        return true;
    return Stray::isStrayPath(path);
}

QString stemKey(const QString &dir, const QString &stem) {
    return dir + u'\n' + stem;
}

void addTagString(QJsonObject &o, const QString &key, const QString &tags) {
    if (!tags.trimmed().isEmpty())
        o.insert(key, tags.trimmed());
}

} // namespace

namespace SidecarIntegrity {

QString md5FromStem(const QString &stem) {
    static const QRegularExpression re(
        QStringLiteral("_([0-9a-fA-F]{32})$"));
    const auto m = re.match(stem);
    return m.hasMatch() ? m.captured(1).toLower() : QString();
}

Report scan(const QString &downloadDir) {
    Report out;
    const QDir root(downloadDir);
    if (!root.exists())
        return out;

    QSet<QString> files;
    QSet<QString> stems;
    QStringList all;
    QDirIterator it(root.absolutePath(), QDir::Files | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        files.insert(path);
        all.append(path);
        if (QFileInfo(path).suffix().compare(QStringLiteral("json"),
                                             Qt::CaseInsensitive) != 0) {
            const QFileInfo fi(path);
            stems.insert(stemKey(fi.absolutePath(), fi.completeBaseName()));
        }
    }

    for (const QString &path : all) {
        const QFileInfo fi(path);
        if (fi.suffix().compare(QStringLiteral("json"), Qt::CaseInsensitive) != 0)
            continue;
        const QString flat = path.left(path.size() - 5);
        const bool flatParent = files.contains(flat);
        const bool stemParent =
            stems.contains(stemKey(fi.absolutePath(), fi.completeBaseName()));
        if (flatParent || stemParent)
            continue;
        QJsonObject obj;
        if (!readObject(path, obj).isEmpty() || !looksLikeSidecar(obj))
            continue;
        OrphanSidecar orphan;
        orphan.jsonPath = path;
        if (!fi.completeBaseName().isEmpty() &&
            fi.completeBaseName().contains(u'.'))
            orphan.expectedMediaPath = flat;
        out.orphans.append(orphan);
    }

    // Stable order: prompts and tests should not depend on hash iteration.
    std::sort(out.orphans.begin(), out.orphans.end(),
              [](const OrphanSidecar &a, const OrphanSidecar &b) {
                  return a.jsonPath < b.jsonPath;
              });

    for (const QString &path : all) {
        if (!isMediaPath(path))
            continue;
        bool hasSidecar = false;
        for (const QString &candidate : DownloadManager::sidecarPathsFor(path)) {
            if (files.contains(candidate)) {
                hasSidecar = true;
                break;
            }
        }
        if (!hasSidecar)
            out.missing.append({path});
    }
    std::sort(out.missing.begin(), out.missing.end(),
              [](const MissingSidecar &a, const MissingSidecar &b) {
                  return a.mediaPath < b.mediaPath;
              });
    return out;
}

QJsonObject buildSidecar(const QString &mediaPath, const Post *meta) {
    const QFileInfo fi(mediaPath);
    const bool stray = Stray::isStrayPath(mediaPath);
    QJsonObject o;

    if (stray) {
        QStringList all;
        if (meta) {
            all = (meta->tagsArtist + u' ' + meta->tagsCharacter + u' ' +
                   meta->tagsCopyright + u' ' + meta->tagsGeneral + u' ' +
                   meta->tagsMeta + u' ' + meta->untyped)
                      .split(QChar::Space, Qt::SkipEmptyParts);
            for (auto it = meta->customTags.begin();
                 it != meta->customTags.end(); ++it)
                all += it.value();
            if (all.isEmpty())
                all = meta->tags.split(QChar::Space, Qt::SkipEmptyParts);
        }
        all.removeDuplicates();
        o[QStringLiteral("stray")] = true;
        o[QStringLiteral("tags")] = all.join(QChar::Space);
        addTagString(o, QStringLiteral("tags_artist"),
                     meta ? meta->tagsArtist : QString());
        addTagString(o, QStringLiteral("tags_character"),
                     meta ? meta->tagsCharacter : QString());
        addTagString(o, QStringLiteral("tags_copyright"),
                     meta ? meta->tagsCopyright : QString());
        addTagString(o, QStringLiteral("tags_general"),
                     meta ? meta->tagsGeneral : QString());
        addTagString(o, QStringLiteral("tags_meta"),
                     meta ? meta->tagsMeta : QString());
    } else {
        const QStringList artist =
            meta ? meta->tagsArtist.split(QChar::Space, Qt::SkipEmptyParts)
                 : QStringList();
        const QStringList character =
            meta ? meta->tagsCharacter.split(QChar::Space, Qt::SkipEmptyParts)
                 : QStringList();
        const QStringList copyright =
            meta ? meta->tagsCopyright.split(QChar::Space, Qt::SkipEmptyParts)
                 : QStringList();
        const QStringList general =
            meta ? meta->tagsGeneral.split(QChar::Space, Qt::SkipEmptyParts)
                 : QStringList();
        const QStringList metaTags =
            meta ? meta->tagsMeta.split(QChar::Space, Qt::SkipEmptyParts)
                 : QStringList();
        QStringList allTags = artist + character + copyright + general + metaTags;
        if (meta) {
            for (const QString &t :
                 meta->untyped.split(QChar::Space, Qt::SkipEmptyParts)) {
                if (!allTags.contains(t))
                    allTags << t;
            }
            for (auto it = meta->customTags.begin();
                 it != meta->customTags.end(); ++it) {
                for (const QString &t : it.value()) {
                    if (!allTags.contains(t))
                        allTags << t;
                }
            }
            if (allTags.isEmpty())
                allTags = meta->tags.split(QChar::Space, Qt::SkipEmptyParts);
        }
        allTags.removeDuplicates();
        QStringList generalOut = general;
        for (const QString &t : allTags) {
            if (!artist.contains(t) && !character.contains(t) &&
                !copyright.contains(t) && !metaTags.contains(t) &&
                !generalOut.contains(t))
                generalOut << t;
        }
        o[QStringLiteral("id")] = meta ? meta->id : 0;
        o[QStringLiteral("score")] = meta ? meta->score : 0;
        o[QStringLiteral("rating")] =
            meta && !meta->rating.isEmpty() ? meta->rating
                                            : QStringLiteral("general");
        o[QStringLiteral("tag_string")] = allTags.join(QChar::Space);
        o[QStringLiteral("tag_string_artist")] = artist.join(QChar::Space);
        o[QStringLiteral("tag_string_character")] = character.join(QChar::Space);
        o[QStringLiteral("tag_string_copyright")] = copyright.join(QChar::Space);
        o[QStringLiteral("tag_string_general")] = generalOut.join(QChar::Space);
        o[QStringLiteral("tag_string_meta")] = metaTags.join(QChar::Space);
        o[QStringLiteral("tag_count")] = static_cast<int>(allTags.size());
    }

    QString md5 = meta ? meta->md5.trimmed().toLower() : QString();
    if (md5.isEmpty())
        md5 = md5FromStem(fi.completeBaseName());
    if (!md5.isEmpty())
        o[QStringLiteral("md5")] = md5;
    o[QStringLiteral("file_ext")] = fi.suffix().toLower();
    if (meta) {
        o[QStringLiteral("width")] = meta->width;
        o[QStringLiteral("height")] = meta->height;
        o[QStringLiteral("image_width")] = meta->width;
        o[QStringLiteral("image_height")] = meta->height;
        if (!meta->source.isEmpty())
            o[QStringLiteral("source")] = meta->source;
        if (!meta->date.isEmpty())
            o[QStringLiteral("created_at")] = meta->date;
        if (!meta->fileUrl.isEmpty())
            o[QStringLiteral("file_url")] = meta->fileUrl;
        if (!meta->postUrl.isEmpty())
            o[QStringLiteral("post_url")] = meta->postUrl;
    }
    return o;
}

bool postFromSidecar(const QString &jsonPath, Post &post, QString *reason) {
    QJsonObject obj;
    const QString err = readObject(jsonPath, obj);
    if (!err.isEmpty()) {
        if (reason)
            *reason = err;
        return false;
    }
    if (!looksLikeSidecar(obj)) {
        if (reason)
            *reason = QStringLiteral("not a sidecar");
        return false;
    }
    Post parsed;
    MetaParser::parse(obj, parsed);
    const QString fileUrl = firstUrl(obj, {QStringLiteral("file_url"),
                                           QStringLiteral("fileUrl"),
                                           QStringLiteral("url")});
    if (fileUrl.isEmpty()) {
        if (reason)
            *reason = QStringLiteral("no media URL");
        return false;
    }
    post = parsed;
    post.isRemote = true;
    post.fileUrl = fileUrl;
    post.rawJson = obj;
    if (post.postUrl.isEmpty())
        post.postUrl = firstUrl(obj, {QStringLiteral("post_url"),
                                      QStringLiteral("postUrl")});
    if (post.siteName.isEmpty() && obj.value(QStringLiteral("stray")).toBool())
        post.siteName = Stray::dirName();
    if (post.md5.isEmpty()) {
        QString md5 = obj.value(QStringLiteral("md5")).toString().toLower();
        if (md5.size() != 32)
            md5 = obj.value(QStringLiteral("checksumMD5")).toString().toLower();
        if (md5.size() == 32)
            post.md5 = md5;
    }
    if (post.ext.isEmpty())
        post.ext = obj.value(QStringLiteral("file_ext")).toString().toLower();
    return true;
}

RebuildResult rebuild(const QList<MissingSidecar> &missing,
                      const Sources &sources, const QString &downloadDir,
                      ScanCache *cache, const std::atomic<bool> *cancel) {
    RebuildResult out;
    const QDir root(downloadDir);
    for (const MissingSidecar &m : missing) {
        if (cancel && cancel->load())
            break;
        const QFileInfo fi(m.mediaPath);
        if (!fi.isFile()) {
            out.skipped++;
            continue;
        }
        bool exists = false;
        for (const QString &candidate : DownloadManager::sidecarPathsFor(m.mediaPath)) {
            if (QFileInfo::exists(candidate)) {
                exists = true;
                break;
            }
        }
        if (exists) {
            out.skipped++;
            continue;
        }

        Post metaPost;
        const Post *meta = nullptr;
        const QString key = cleanAbs(m.mediaPath);
        auto it = sources.byPath.constFind(key);
        if (it != sources.byPath.constEnd()) {
            metaPost = it.value();
            meta = &metaPost;
        } else {
            const QString md5 = md5FromStem(fi.completeBaseName());
            auto mit = sources.byMd5.constFind(md5);
            if (!md5.isEmpty() && mit != sources.byMd5.constEnd()) {
                metaPost = mit.value();
                meta = &metaPost;
            } else if (cache && cache->isOpen()) {
                Post cached;
                const QString rel = root.relativeFilePath(fi.absoluteFilePath());
                if (cache->lookupAny(rel, cached) && cached.hasMeta) {
                    metaPost = cached;
                    meta = &metaPost;
                }
            }
        }

        const QJsonObject obj = buildSidecar(m.mediaPath, meta);
        const QString sidecar =
            fi.absolutePath() + u'/' + fi.completeBaseName() +
            QStringLiteral(".json");
        QSaveFile f(sidecar);
        if (!f.open(QIODevice::WriteOnly)) {
            out.failed++;
            continue;
        }
        const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
        if (f.write(bytes) != bytes.size() || !f.commit()) {
            out.failed++;
            continue;
        }
        out.written++;
    }
    return out;
}

} // namespace SidecarIntegrity
