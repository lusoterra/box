#include "genaistore.h"

#include "explicittags.h"
#include "genaimetadata.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#include <QUrl>

#include <algorithm>

namespace GenAiStore {
namespace {

QString parseStatusKey(GenAi::Status s) {
    switch (s) {
    case GenAi::Status::Success:
        return QStringLiteral("success");
    case GenAi::Status::Unrecognized:
        return QStringLiteral("unrecognized");
    case GenAi::Status::Empty:
        return QStringLiteral("empty");
    case GenAi::Status::Invalid:
        return QStringLiteral("invalid");
    }
    return QStringLiteral("empty");
}

QStringList cleanTokens(const QStringList &raw) {
    QStringList out;
    QSet<QString> seen;
    for (const QString &t : raw) {
        const QString v = GenAiTags::normalizeTag(t);
        if (v.isEmpty() || seen.contains(v))
            continue;
        seen.insert(v);
        out << v;
    }
    return out;
}

struct Split {
    QString ns;
    QString tag;
};
Split splitTag(const QString &tag) {
    Split s;
    const qsizetype colon = tag.indexOf(u':');
    if (colon > 0) {
        s.ns = tag.left(colon).toLower();
        s.tag = tag.mid(colon + 1);
        if (s.ns.isEmpty() || s.tag.isEmpty()) {
            s.ns.clear();
            s.tag = tag;
        }
    } else {
        s.tag = tag;
    }
    return s;
}

QSqlDatabase dbFor(const QString &conn) {
    return QSqlDatabase::database(conn, false);
}

QString textOrEmpty(const QString &s) {
    return s.isNull() ? QStringLiteral("") : s;
}

Record recordFromQuery(const QSqlQuery &q) {
    Record r;
    r.sha256 = q.value(0).toString();
    r.fileName = q.value(1).toString();
    r.ext = q.value(2).toString();
    r.bytes = q.value(3).toLongLong();
    r.width = q.value(4).toInt();
    r.height = q.value(5).toInt();
    r.addedMs = q.value(6).toLongLong();
    r.source = q.value(7).toString();
    r.software = q.value(8).toString();
    r.model = q.value(9).toString();
    r.sampler = q.value(10).toString();
    r.steps = q.value(11).toInt();
    r.cfg = q.value(12).toDouble();
    r.seed = q.value(13).toString();
    r.prompt = q.value(14).toString();
    r.negativePrompt = q.value(15).toString();
    r.parseStatus = q.value(16).toString();
    r.tags = cleanTokens(q.value(17).toString().split(
        QChar::Space, Qt::SkipEmptyParts));
    r.searchTokens = cleanTokens(q.value(18).toString().split(
        QChar::Space, Qt::SkipEmptyParts));
    r.manualOverride = q.value(19).toInt() != 0;
    r.lastParseMs = q.value(20).toLongLong();
    return r;
}

const char *kSelectColumns =
    "sha256, file_name, ext, bytes, width, height, added_ms, source, "
    "software, model, sampler, steps, cfg, seed, prompt, negative_prompt, "
    "parse_status, tags, search_tokens, manual_override, last_parse_ms";

void bindRecord(QSqlQuery &q, const Record &r) {
    q.addBindValue(r.sha256.trimmed().toLower());
    q.addBindValue(textOrEmpty(r.fileName));
    q.addBindValue(textOrEmpty(r.ext));
    q.addBindValue(r.bytes);
    q.addBindValue(r.width);
    q.addBindValue(r.height);
    q.addBindValue(r.addedMs);
    q.addBindValue(textOrEmpty(r.source));
    q.addBindValue(textOrEmpty(r.software));
    q.addBindValue(textOrEmpty(r.model));
    q.addBindValue(textOrEmpty(r.sampler));
    q.addBindValue(r.steps);
    q.addBindValue(r.cfg);
    q.addBindValue(textOrEmpty(r.seed));
    q.addBindValue(textOrEmpty(r.prompt));
    q.addBindValue(textOrEmpty(r.negativePrompt));
    q.addBindValue(textOrEmpty(r.parseStatus));
    q.addBindValue(cleanTokens(r.tags).join(u' '));
    q.addBindValue(cleanTokens(r.searchTokens).join(u' '));
    q.addBindValue(r.manualOverride ? 1 : 0);
    q.addBindValue(r.lastParseMs);
}

} // namespace

Record fromParsed(const QString &sha256, const QString &fileName,
                  const QString &ext, qint64 bytes, const QString &source,
                  const GenAi::Result &parsed,
                  const GenAiTags::TagSet &tags, qint64 addedMs) {
    Record r;
    r.sha256 = sha256.trimmed().toLower();
    r.fileName = fileName;
    r.ext = ext;
    r.bytes = bytes;
    r.source = source;
    r.addedMs = addedMs > 0 ? addedMs : QDateTime::currentMSecsSinceEpoch();
    r.lastParseMs = QDateTime::currentMSecsSinceEpoch();
    r.parseStatus = parseStatusKey(parsed.status);
    r.width = parsed.metadata.width;
    r.height = parsed.metadata.height;
    r.software = parsed.metadata.software;
    r.model = parsed.metadata.modelName;
    r.sampler = parsed.metadata.sampler;
    r.steps = parsed.metadata.steps;
    r.cfg = parsed.metadata.cfg;
    r.seed = parsed.metadata.seed;
    r.prompt = parsed.metadata.prompt;
    r.negativePrompt = parsed.metadata.negativePrompt;
    r.tags = tags.flatTags();
    r.searchTokens = tags.search;
    return r;
}

Post Record::toPost(const QString &mediaDir) const {
    Post p;
    p.sha256 = sha256; // genAiRecordFor() keys every action by this
    p.file = fileName;
    p.absFile = QDir(mediaDir).filePath(fileName);
    p.ext = ext;
    if (p.ext.isEmpty())
        p.ext = QFileInfo(fileName).suffix().toLower();
    p.width = width;
    p.height = height;
    p.id = 0;
    p.siteKey = QStringLiteral("genai");
    p.siteName = QStringLiteral("GenAI");
    p.siteShort = QStringLiteral("AI");
    p.source = source;
    if (source.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) ||
        source.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive))
        p.postUrl = source;
    if (addedMs > 0)
        p.date = QDateTime::fromMSecsSinceEpoch(addedMs).toString(Qt::ISODate);

    QStringList search;
    QSet<QString> searchSeen;
    QStringList general;
    QStringList artist, character, copyright, meta;
    QMap<QString, QStringList> custom;
    const auto addToken = [&search, &searchSeen](const QString &v) {
        if (v.isEmpty() || searchSeen.contains(v))
            return;
        searchSeen.insert(v);
        search << v;
    };
    for (const QString &tag : cleanTokens(tags)) {
        const Split s = splitTag(tag);
        addToken(tag);
        if (!s.ns.isEmpty())
            addToken(s.tag);
        if (s.ns == QStringLiteral("model") ||
            s.ns == QStringLiteral("lora")) {
            custom[s.ns] << s.tag;
        } else if (s.ns == QStringLiteral("artist")) {
            // GenAI libraries have no artist role; old rows and manual tags
            // stay searchable, displayed as General.
            general << s.tag;
        } else if (s.ns == QStringLiteral("character")) {
            character << s.tag;
        } else if (s.ns == QStringLiteral("copyright")) {
            copyright << s.tag;
        } else if (s.ns == QStringLiteral("meta")) {
            meta << s.tag;
        } else if (s.ns.isEmpty() ||
                   s.ns == QStringLiteral("general")) {
            general << s.tag;
        } else {
            custom[s.ns] << s.tag;
        }
    }
    for (const QString &t : cleanTokens(searchTokens))
        addToken(t);

    p.tags = search.join(u' ');
    p.tagsGeneral = general.join(u' ');
    p.tagsArtist = artist.join(u' ');
    p.tagsCharacter = character.join(u' ');
    p.tagsCopyright = copyright.join(u' ');
    p.tagsMeta = meta.join(u' ');
    for (auto it = custom.begin(); it != custom.end(); ++it) {
        if (it.key().isEmpty() || it.value().isEmpty())
            continue;
        p.customTags.insert(it.key(), it.value());
    }
    const auto [rating, inferred] = inferRatingFromTags(
        p.tags.split(QChar::Space, Qt::SkipEmptyParts), p.rating);
    p.rating = rating;
    p.ratingInferred = inferred;
    p.hasMeta = parseStatus == QStringLiteral("success") || !tags.isEmpty();
    return p;
}

QString sidecarPathFor(const QString &mediaDir, const QString &fileName) {
    const QFileInfo fi(fileName);
    QString stem = fi.completeBaseName();
    if (stem.isEmpty())
        stem = fi.fileName();
    return QDir(mediaDir).filePath(stem + QStringLiteral(".json"));
}

bool writeSidecar(const QString &mediaDir, const Record &r,
                  const GenAi::Result &parsed, QString *error) {
    const QString path = sidecarPathFor(mediaDir, r.fileName);
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject box;
    box.insert(QStringLiteral("version"), 1);
    box.insert(QStringLiteral("sha256"), r.sha256);
    box.insert(QStringLiteral("file_name"), r.fileName);
    box.insert(QStringLiteral("source"), r.source);
    box.insert(QStringLiteral("imported_at"), r.addedMs);
    box.insert(QStringLiteral("parse_status"), r.parseStatus);
    box.insert(QStringLiteral("software"), r.software);
    box.insert(QStringLiteral("model"), r.model);
    box.insert(QStringLiteral("metadata"),
               GenAi::metadataToJson(parsed.metadata));
    box.insert(QStringLiteral("raw"), parsed.raw);
    QJsonArray tags;
    for (const QString &t : r.tags)
        tags.append(t);
    box.insert(QStringLiteral("tags"), tags);
    QJsonArray search;
    for (const QString &t : r.searchTokens)
        search.append(t);
    box.insert(QStringLiteral("search_tokens"), search);
    box.insert(QStringLiteral("manual_override"), r.manualOverride);

    QJsonObject root;
    root.insert(QStringLiteral("box_genai"), box);

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    const QByteArray bytes =
        QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (f.write(bytes) != bytes.size() || !f.commit()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return true;
}

QJsonObject readSidecar(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return {};
    return doc.object().value(QStringLiteral("box_genai")).toObject();
}

QStringList readSidecarTags(const QString &path, bool *manualOverride) {
    const QJsonObject box = readSidecar(path);
    if (manualOverride)
        *manualOverride =
            box.value(QStringLiteral("manual_override")).toBool(false);
    QStringList out;
    for (const QJsonValue &v : box.value(QStringLiteral("tags")).toArray()) {
        if (v.isString())
            out << v.toString();
    }
    return cleanTokens(out);
}

bool updateSidecarTags(const QString &mediaDir, const QString &fileName,
                       const QStringList &tags, bool manualOverride,
                       QString *error) {
    const QString path = sidecarPathFor(mediaDir, fileName);
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly)) {
        if (error)
            *error = in.errorString();
        return false;
    }
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(in.readAll(), &err);
    in.close();
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error)
            *error = QStringLiteral("Invalid sidecar JSON");
        return false;
    }
    QJsonObject root = doc.object();
    QJsonObject box = root.value(QStringLiteral("box_genai")).toObject();
    QJsonArray arr;
    for (const QString &t : cleanTokens(tags))
        arr.append(t);
    box.insert(QStringLiteral("tags"), arr);
    box.insert(QStringLiteral("manual_override"), manualOverride);
    root.insert(QStringLiteral("box_genai"), box);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    const QByteArray bytes =
        QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (f.write(bytes) != bytes.size() || !f.commit()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return true;
}

bool Db::exec(const QString &sql) const {
    QSqlQuery q(dbFor(m_conn));
    return q.exec(sql);
}

bool Db::open(const QString &dbPath) {
    close();
    if (dbPath.trimmed().isEmpty())
        return false;
    const QFileInfo fi(dbPath);
    if (!QDir().mkpath(fi.absolutePath()))
        return false;
    m_path = dbPath;
    m_conn = QStringLiteral("genai_%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                m_conn);
    db.setDatabaseName(dbPath);
    if (!db.open()) {
        QSqlDatabase::removeDatabase(m_conn);
        m_conn.clear();
        m_path.clear();
        return false;
    }
    {
        QSqlQuery q(db);
        q.exec(QStringLiteral("PRAGMA journal_mode=WAL"));
        q.exec(QStringLiteral("PRAGMA synchronous=NORMAL"));
    }
    if (!exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS posts ("
            "sha256 TEXT PRIMARY KEY,"
            "file_name TEXT NOT NULL,"
            "ext TEXT NOT NULL DEFAULT '',"
            "bytes INTEGER NOT NULL DEFAULT 0,"
            "width INTEGER NOT NULL DEFAULT 0,"
            "height INTEGER NOT NULL DEFAULT 0,"
            "added_ms INTEGER NOT NULL DEFAULT 0,"
            "source TEXT NOT NULL DEFAULT '',"
            "software TEXT NOT NULL DEFAULT '',"
            "model TEXT NOT NULL DEFAULT '',"
            "sampler TEXT NOT NULL DEFAULT '',"
            "steps INTEGER NOT NULL DEFAULT 0,"
            "cfg REAL NOT NULL DEFAULT 0,"
            "seed TEXT NOT NULL DEFAULT '',"
            "prompt TEXT NOT NULL DEFAULT '',"
            "negative_prompt TEXT NOT NULL DEFAULT '',"
            "parse_status TEXT NOT NULL DEFAULT 'empty',"
            "tags TEXT NOT NULL DEFAULT '',"
            "search_tokens TEXT NOT NULL DEFAULT '',"
            "manual_override INTEGER NOT NULL DEFAULT 0,"
            "last_parse_ms INTEGER NOT NULL DEFAULT 0)")) ||
        !exec(QStringLiteral(
            "CREATE INDEX IF NOT EXISTS posts_added ON posts(added_ms DESC)"))) {
        close();
        return false;
    }
    m_open = true;
    return true;
}

void Db::close() {
    if (m_conn.isEmpty())
        return;
    {
        QSqlDatabase db = QSqlDatabase::database(m_conn, false);
        if (db.isOpen())
            db.close();
    }
    QSqlDatabase::removeDatabase(m_conn);
    m_conn.clear();
    m_path.clear();
    m_open = false;
}

int Db::count() const {
    if (!m_open)
        return 0;
    QSqlQuery q(dbFor(m_conn));
    if (!q.exec(QStringLiteral("SELECT COUNT(*) FROM posts")) || !q.next())
        return 0;
    return q.value(0).toInt();
}

bool Db::contains(const QString &sha256) const {
    if (!m_open)
        return false;
    QSqlQuery q(dbFor(m_conn));
    q.prepare(QStringLiteral("SELECT 1 FROM posts WHERE sha256 = ?"));
    q.addBindValue(sha256.trimmed().toLower());
    return q.exec() && q.next();
}

Record Db::record(const QString &sha256) const {
    if (!m_open)
        return {};
    QSqlQuery q(dbFor(m_conn));
    q.prepare(QStringLiteral("SELECT ") + QString::fromLatin1(kSelectColumns) +
              QStringLiteral(" FROM posts WHERE sha256 = ?"));
    q.addBindValue(sha256.trimmed().toLower());
    if (!q.exec() || !q.next())
        return {};
    return recordFromQuery(q);
}

QVector<Record> Db::list() const {
    QVector<Record> out;
    if (!m_open)
        return out;
    QSqlQuery q(dbFor(m_conn));
    if (!q.exec(QStringLiteral("SELECT ") +
                QString::fromLatin1(kSelectColumns) +
                QStringLiteral(" FROM posts ORDER BY added_ms DESC, sha256 ASC")))
        return out;
    while (q.next())
        out.append(recordFromQuery(q));
    return out;
}

bool Db::insert(const Record &r) {
    if (!m_open)
        return false;
    const QString sha = r.sha256.trimmed().toLower();
    if (sha.isEmpty() || contains(sha))
        return false;
    QSqlQuery q(dbFor(m_conn));
    q.prepare(QStringLiteral(
        "INSERT INTO posts (sha256, file_name, ext, bytes, width, height, "
        "added_ms, source, software, model, sampler, steps, cfg, seed, prompt, "
        "negative_prompt, parse_status, tags, search_tokens, manual_override, "
        "last_parse_ms) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    bindRecord(q, r);
    const bool ok = q.exec();
    return ok && q.numRowsAffected() > 0;
}

bool Db::updateParsed(const QString &sha256, const Record &parsed,
                      bool replaceTags) {
    if (!m_open)
        return false;
    QSqlQuery q(dbFor(m_conn));
    if (replaceTags) {
        q.prepare(QStringLiteral(
            "UPDATE posts SET software = ?, model = ?, sampler = ?, steps = ?, "
            "cfg = ?, seed = ?, prompt = ?, negative_prompt = ?, "
            "parse_status = ?, tags = ?, search_tokens = ?, last_parse_ms = ? "
            "WHERE sha256 = ?"));
    } else {
        q.prepare(QStringLiteral(
            "UPDATE posts SET software = ?, model = ?, sampler = ?, steps = ?, "
            "cfg = ?, seed = ?, prompt = ?, negative_prompt = ?, "
            "parse_status = ?, search_tokens = ?, last_parse_ms = ? "
            "WHERE sha256 = ?"));
    }
    q.addBindValue(textOrEmpty(parsed.software));
    q.addBindValue(textOrEmpty(parsed.model));
    q.addBindValue(textOrEmpty(parsed.sampler));
    q.addBindValue(parsed.steps);
    q.addBindValue(parsed.cfg);
    q.addBindValue(textOrEmpty(parsed.seed));
    q.addBindValue(textOrEmpty(parsed.prompt));
    q.addBindValue(textOrEmpty(parsed.negativePrompt));
    q.addBindValue(textOrEmpty(parsed.parseStatus));
    if (replaceTags)
        q.addBindValue(cleanTokens(parsed.tags).join(u' '));
    q.addBindValue(cleanTokens(parsed.searchTokens).join(u' '));
    q.addBindValue(parsed.lastParseMs);
    q.addBindValue(sha256.trimmed().toLower());
    return q.exec() && q.numRowsAffected() > 0;
}

bool Db::updateManualTags(const QString &sha256, const QStringList &tags) {
    if (!m_open)
        return false;
    QSqlQuery q(dbFor(m_conn));
    q.prepare(QStringLiteral(
        "UPDATE posts SET tags = ?, manual_override = 1 WHERE sha256 = ?"));
    q.addBindValue(cleanTokens(tags).join(u' '));
    q.addBindValue(sha256.trimmed().toLower());
    return q.exec() && q.numRowsAffected() > 0;
}

bool Db::updateTagsOnly(const QString &sha256, const QStringList &tags) {
    if (!m_open)
        return false;
    QSqlQuery q(dbFor(m_conn));
    q.prepare(QStringLiteral("UPDATE posts SET tags = ? WHERE sha256 = ?"));
    q.addBindValue(cleanTokens(tags).join(u' '));
    q.addBindValue(sha256.trimmed().toLower());
    return q.exec() && q.numRowsAffected() > 0;
}

bool Db::updateFile(const QString &sha256, const QString &fileName,
                    const QString &ext, qint64 bytes) {
    if (!m_open)
        return false;
    QSqlQuery q(dbFor(m_conn));
    q.prepare(QStringLiteral(
        "UPDATE posts SET file_name = ?, ext = ?, bytes = ? WHERE sha256 = ?"));
    q.addBindValue(fileName);
    q.addBindValue(ext);
    q.addBindValue(bytes);
    q.addBindValue(sha256.trimmed().toLower());
    return q.exec() && q.numRowsAffected() > 0;
}

bool Db::remove(const QString &sha256) {
    if (!m_open || sha256.trimmed().isEmpty())
        return false;
    QSqlQuery q(dbFor(m_conn));
    q.prepare(QStringLiteral("DELETE FROM posts WHERE sha256 = ?"));
    q.addBindValue(sha256.trimmed().toLower());
    return q.exec() && q.numRowsAffected() > 0;
}

} // namespace GenAiStore
