#include "cache.h"
#include "settings.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>

namespace {

// v5: persist engineHint/md5 and fingerprint the sidecar JSON. Sidecar
// edits (bulk refresh, hand edits) leave the media mtime untouched, so a
// media-only key served the previous parse forever.
constexpr int kVersion = 5; // v4: Nuuru sidecars parse their post_url

QString cacheDirFor(const QString &rootAbs) {
    const QString base = appCacheDir();
    const QString hash =
        QString::fromLatin1(QCryptographicHash::hash(rootAbs.toUtf8(),
                                                     QCryptographicHash::Sha1)
                                 .toHex()
                                 .left(12));
    return base + u'/' + QStringLiteral("roots") + u'/' + hash;
}

QJsonObject postToJson(const Post &p) {
    QJsonObject o;
    o[QStringLiteral("id")] = p.id;
    o[QStringLiteral("score")] = p.score;
    o[QStringLiteral("rating")] = p.rating;
    o[QStringLiteral("ratingInferred")] = p.ratingInferred;
    o[QStringLiteral("ratingOverridden")] = p.ratingOverridden;
    o[QStringLiteral("tags")] = p.tags;
    o[QStringLiteral("tagsArtist")] = p.tagsArtist;
    o[QStringLiteral("tagsCharacter")] = p.tagsCharacter;
    o[QStringLiteral("tagsCopyright")] = p.tagsCopyright;
    o[QStringLiteral("tagsMeta")] = p.tagsMeta;
    o[QStringLiteral("tagsGeneral")] = p.tagsGeneral;
    o[QStringLiteral("untyped")] = p.untyped;
    QJsonObject custom;
    for (auto it = p.customTags.begin(); it != p.customTags.end(); ++it)
        custom.insert(it.key(), QJsonArray::fromStringList(it.value()));
    o[QStringLiteral("custom")] = custom;
    o[QStringLiteral("width")] = p.width;
    o[QStringLiteral("height")] = p.height;
    o[QStringLiteral("source")] = p.source;
    o[QStringLiteral("date")] = p.date;
    o[QStringLiteral("title")] = p.title;
    o[QStringLiteral("postUrl")] = p.postUrl;
    o[QStringLiteral("category")] = p.category;
    // Provenance/identity: without these a cache hit lost the Nuuru engine
    // hint and content hash, so fixes that key off them stopped applying
    // on the second scan.
    o[QStringLiteral("engineHint")] = p.engineHint;
    o[QStringLiteral("md5")] = p.md5;
    o[QStringLiteral("sha256")] = p.sha256;
    o[QStringLiteral("siteName")] = p.siteName;
    o[QStringLiteral("siteShort")] = p.siteShort;
    o[QStringLiteral("fileUrl")] = p.fileUrl;
    o[QStringLiteral("sampleUrl")] = p.sampleUrl;
    o[QStringLiteral("previewUrl")] = p.previewUrl;
    o[QStringLiteral("commentCount")] = p.commentCount;
    o[QStringLiteral("hasComments")] = p.hasComments;
    o[QStringLiteral("hasNotes")] = p.hasNotes;
    o[QStringLiteral("notesCached")] = p.notesCached;
    QJsonArray notes;
    for (const PostNote &n : p.cachedNotes) {
        QJsonObject no;
        no[QStringLiteral("x")] = n.x;
        no[QStringLiteral("y")] = n.y;
        no[QStringLiteral("w")] = n.w;
        no[QStringLiteral("h")] = n.h;
        no[QStringLiteral("body")] = n.body;
        notes.append(no);
    }
    o[QStringLiteral("cachedNotes")] = notes;
    o[QStringLiteral("hasMeta")] = p.hasMeta;
    return o;
}

void postFromJson(const QJsonObject &o, Post &p) {
    p.id = o.value(QStringLiteral("id")).toVariant().toLongLong();
    p.score = o.value(QStringLiteral("score")).toInt();
    p.rating = o.value(QStringLiteral("rating")).toString(QStringLiteral("general"));
    p.ratingInferred = o.value(QStringLiteral("ratingInferred")).toBool();
    p.ratingOverridden =
        o.value(QStringLiteral("ratingOverridden")).toBool();
    p.tags = o.value(QStringLiteral("tags")).toString();
    p.tagsArtist = o.value(QStringLiteral("tagsArtist")).toString();
    p.tagsCharacter = o.value(QStringLiteral("tagsCharacter")).toString();
    p.tagsCopyright = o.value(QStringLiteral("tagsCopyright")).toString();
    p.tagsMeta = o.value(QStringLiteral("tagsMeta")).toString();
    p.tagsGeneral = o.value(QStringLiteral("tagsGeneral")).toString();
    p.untyped = o.value(QStringLiteral("untyped")).toString();
    p.customTags.clear();
    const QJsonObject custom = o.value(QStringLiteral("custom")).toObject();
    for (auto it = custom.begin(); it != custom.end(); ++it) {
        if (!it.value().isArray())
            continue;
        QStringList tags;
        for (const QJsonValue &v : it.value().toArray()) {
            if (v.isString() && !v.toString().isEmpty())
                tags << v.toString();
        }
        if (!tags.isEmpty())
            p.customTags.insert(it.key(), tags);
    }
    p.width = o.value(QStringLiteral("width")).toInt();
    p.height = o.value(QStringLiteral("height")).toInt();
    p.source = o.value(QStringLiteral("source")).toString();
    p.date = o.value(QStringLiteral("date")).toString();
    p.title = o.value(QStringLiteral("title")).toString();
    p.postUrl = o.value(QStringLiteral("postUrl")).toString();
    p.category = o.value(QStringLiteral("category")).toString();
    p.engineHint = o.value(QStringLiteral("engineHint")).toString();
    p.md5 = o.value(QStringLiteral("md5")).toString();
    p.sha256 = o.value(QStringLiteral("sha256")).toString();
    p.siteName = o.value(QStringLiteral("siteName")).toString();
    p.siteShort = o.value(QStringLiteral("siteShort")).toString();
    p.fileUrl = o.value(QStringLiteral("fileUrl")).toString();
    p.sampleUrl = o.value(QStringLiteral("sampleUrl")).toString();
    p.previewUrl = o.value(QStringLiteral("previewUrl")).toString();
    p.commentCount = o.value(QStringLiteral("commentCount")).toInt();
    p.hasComments = o.value(QStringLiteral("hasComments")).toBool();
    p.hasNotes = o.value(QStringLiteral("hasNotes")).toBool();
    p.notesCached = o.value(QStringLiteral("notesCached")).toBool();
    p.cachedNotes.clear();
    for (const QJsonValue &v :
         o.value(QStringLiteral("cachedNotes")).toArray()) {
        if (!v.isObject())
            continue;
        const QJsonObject no = v.toObject();
        PostNote n;
        n.x = no.value(QStringLiteral("x")).toInt();
        n.y = no.value(QStringLiteral("y")).toInt();
        n.w = no.value(QStringLiteral("w")).toInt();
        n.h = no.value(QStringLiteral("h")).toInt();
        n.body = no.value(QStringLiteral("body")).toString();
        if (!n.body.isEmpty() && n.w > 0 && n.h > 0)
            p.cachedNotes.append(n);
    }
    p.hasMeta = o.value(QStringLiteral("hasMeta")).toBool();
}

} // namespace

ScanCache::~ScanCache() {
    // Cancelled scans never reach finish(): roll the partial batch back
    // so no write lock lingers on the next scan's connection.
    if (m_batch && !m_conn.isEmpty())
        QSqlDatabase::database(m_conn).rollback();
    close();
}

QString ScanCache::dbPathFor(const QString &rootAbs) {
    return cacheDirFor(rootAbs) + u'/' + QStringLiteral("index.db");
}

bool ScanCache::open(const QString &rootAbs, const QString &explicitHash) {
    close();
    const QString dir = cacheDirFor(rootAbs);
    if (!QDir().mkpath(dir))
        return false;
    m_conn = QStringLiteral("scan_%1_%2").arg(
        QString::fromLatin1(QCryptographicHash::hash(rootAbs.toUtf8(),
                                                     QCryptographicHash::Sha1)
                                 .toHex()
                                 .left(8)),
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_conn);
    db.setDatabaseName(dbPathFor(rootAbs));
    if (!db.open()) {
        QSqlDatabase::removeDatabase(m_conn);
        m_conn.clear();
        return false;
    }
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS meta (k TEXT PRIMARY KEY, v TEXT)")) ||
        !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS files ("
                               "path TEXT PRIMARY KEY, mtime INTEGER, size INTEGER, "
                               "post TEXT)")) ||
        !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS tag_types ("
                               "tag TEXT PRIMARY KEY, type INTEGER)"))) {
        close();
        return false;
    }
    q.prepare(QStringLiteral("SELECT v FROM meta WHERE k='version'"));
    QString ver;
    if (q.exec() && q.next())
        ver = q.value(0).toString();
    QSqlQuery w(db);
    if (ver != QString::number(kVersion)) {
        w.exec(QStringLiteral("DELETE FROM files"));
        w.prepare(QStringLiteral(
            "INSERT OR REPLACE INTO meta (k, v) VALUES ('version', ?)"));
        w.addBindValue(QString::number(kVersion));
        w.exec();
        // remember which root this db belongs to (debug aid)
        w.prepare(QStringLiteral(
            "INSERT OR REPLACE INTO meta (k, v) VALUES ('root', ?)"));
        w.addBindValue(rootAbs);
        w.exec();
    }
    // Explicit-tag set changed -> stored ratings are stale, re-parse all.
    QString oldHash;
    {
        QSqlQuery h(db);
        h.prepare(QStringLiteral("SELECT v FROM meta WHERE k='explicit'"));
        if (h.exec() && h.next())
            oldHash = h.value(0).toString();
    }
    if (oldHash != explicitHash) {
        w.exec(QStringLiteral("DELETE FROM files"));
        w.prepare(QStringLiteral(
            "INSERT OR REPLACE INTO meta (k, v) VALUES ('explicit', ?)"));
        w.addBindValue(explicitHash);
        w.exec();
    }
    m_open = true;
    return true;
}

bool ScanCache::lookup(const QString &relPath, qint64 mtime, qint64 size,
                       Post &post, const QString &sideStamp) {
    if (!m_open)
        return false;
    QSqlQuery q(QSqlDatabase::database(m_conn));
    q.prepare(QStringLiteral("SELECT mtime, size, post FROM files WHERE path=?"));
    q.addBindValue(relPath);
    if (!q.exec() || !q.next()) {
        m_misses++;
        return false;
    }
    if (q.value(0).toLongLong() != mtime || q.value(1).toLongLong() != size) {
        m_misses++;
        return false;
    }
    const QJsonDocument doc =
        QJsonDocument::fromJson(q.value(2).toString().toUtf8());
    if (!doc.isObject()) {
        m_misses++;
        return false;
    }
    const QJsonObject obj = doc.object();
    // Sidecar edits do not touch the media mtime. Refreshing a sidecar
    // (or hand-editing it) must reparse the metadata, not reuse the old
    // Post from the media-only key.
    if (obj.value(QStringLiteral("_sideStamp")).toString() != sideStamp) {
        m_misses++;
        return false;
    }
    postFromJson(obj, post);
    m_hits++;
    return true;
}

bool ScanCache::lookupAny(const QString &relPath, Post &post) {
    if (!m_open)
        return false;
    QSqlQuery q(QSqlDatabase::database(m_conn));
    q.prepare(QStringLiteral("SELECT post FROM files WHERE path=?"));
    q.addBindValue(relPath);
    if (!q.exec() || !q.next())
        return false;
    const QJsonDocument doc =
        QJsonDocument::fromJson(q.value(0).toString().toUtf8());
    if (!doc.isObject())
        return false;
    postFromJson(doc.object(), post);
    return true;
}

void ScanCache::store(const QString &relPath, qint64 mtime, qint64 size,
                      const Post &post, const QString &sideStamp) {
    if (!m_open)
        return;
    if (!m_batch) {
        // One transaction for the whole scan: per-file autocommits were
        // ~6x slower than the scan itself on cold caches (fsync per row).
        // If the begin fails (locked), fall through to a single
        // autocommit write rather than dropping the row.
        if (QSqlDatabase::database(m_conn).transaction())
            m_batch = true;
    }
    QSqlQuery q(QSqlDatabase::database(m_conn));
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO files (path, mtime, size, post) "
                             "VALUES (?, ?, ?, ?)"));
    q.addBindValue(relPath);
    q.addBindValue(mtime);
    q.addBindValue(size);
    QJsonObject obj = postToJson(post);
    obj[QStringLiteral("_sideStamp")] = sideStamp;
    q.addBindValue(QString::fromUtf8(
        QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    if (!q.exec() && m_batch) {
        QSqlDatabase::database(m_conn).rollback();
        m_batch = false;
    }
}

void ScanCache::finish(const QSet<QString> &seen) {
    if (!m_open)
        return;
    if (m_batch) {
        QSqlDatabase::database(m_conn).commit();
        m_batch = false;
    }
    {
        // NOTE: every handle must die before close() below - removeDatabase
        // with live handles/queries segfaults Qt's SQLite driver.
        QSqlDatabase db = QSqlDatabase::database(m_conn);
        QSet<QString> stale;
        {
            QSqlQuery sel(db);
            if (sel.exec(QStringLiteral("SELECT path FROM files"))) {
                while (sel.next()) {
                    const QString p = sel.value(0).toString();
                    if (!seen.contains(p))
                        stale.insert(p);
                }
            }
        }
        // Delete stale rows in chunks to stay under SQLite variable limits.
        const QList<QString> list(stale.begin(), stale.end());
        for (int i = 0; i < list.size(); i += 900) {
            const QList<QString> chunk = list.mid(i, 900);
            QString ph;
            for (int j = 0; j < chunk.size(); ++j)
                ph += (j ? QStringLiteral(",?") : QStringLiteral("?"));
            QSqlQuery del(db);
            del.prepare(QStringLiteral("DELETE FROM files WHERE path IN (") + ph +
                        QStringLiteral(")"));
            for (const QString &p : chunk)
                del.addBindValue(p);
            del.exec();
        }
    }
    close();
}

void ScanCache::close() {
    if (m_conn.isEmpty())
        return;
    {
        QSqlDatabase db = QSqlDatabase::database(m_conn, false);
        if (db.isValid() && db.isOpen())
            db.close();
    }
    QSqlDatabase::removeDatabase(m_conn);
    m_conn.clear();
    m_open = false;
}
