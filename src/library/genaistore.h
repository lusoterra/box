#pragma once

// GenAI tab storage. Its own little world: `genai.db` + a media folder
// (default `<data>/genai`), keyed by SHA-256, plus a `<sha256>.json`
// sidecar next to each file. Nothing here reads or writes the booru
// favourites DB, downloads, Hydrus or the scan cache.
#include "genaimetadata.h"
#include "genaitags.h"
#include "post.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace GenAiStore {

// One genai.db row.
struct Record {
    QString sha256;
    QString fileName; // actual file name in the media folder
    QString ext;
    qint64 bytes = 0;
    int width = 0;
    int height = 0;
    qint64 addedMs = 0;
    QString source; // original path or URL, may be empty
    QString software;
    QString model;
    QString sampler;
    QString seed;
    int steps = 0;
    double cfg = 0;
    QString prompt;
    QString negativePrompt;
    QString parseStatus = QStringLiteral("empty"); // success|unrecognized|empty|invalid
    QStringList tags;         // namespaced flat tags
    QStringList searchTokens; // prompt words + structured operators
    bool manualOverride = false;
    qint64 lastParseMs = 0;

    // Grid/viewer row: classic buckets + model/lora/other custom groups.
    Post toPost(const QString &mediaDir) const;
};

// One imported source after hashing/parsing, before the review dialog and
// before any bytes are copied.
struct StagedFile {
    QString sha256;
    QString ext;
    QString source;
    qint64 bytes = 0;
    qint64 addedMs = 0;
    GenAi::Result parsed;
    GenAiTags::TagSet tags;
    QStringList reviewedTags; // dialog result; empty = auto tags
    bool manualOverride = false; // user changed the reviewed tags
    QString error;
    bool duplicate = false;
};

// One approved file after the copy worker.
struct CommittedFile {
    QString sha256;
    QString target;
    QString error;
    bool ok = false;
};

// Build a Record from a parsed file, with extracted tags.
Record fromParsed(const QString &sha256, const QString &fileName,
                  const QString &ext, qint64 bytes, const QString &source,
                  const GenAi::Result &parsed,
                  const GenAiTags::TagSet &tags, qint64 addedMs);

// `<mediaDir>/<stem>.json` (`<sha256>.png` -> `<sha256>.json`).
QString sidecarPathFor(const QString &mediaDir, const QString &fileName);

// Atomic sidecar write. Returns false with `error` on failure.
bool writeSidecar(const QString &mediaDir, const Record &r,
                  const GenAi::Result &parsed, QString *error = nullptr);
// Read the box_genai object from a sidecar (empty when absent/invalid).
QJsonObject readSidecar(const QString &path);
// Tags from a manual-override sidecar; empty when none.
QStringList readSidecarTags(const QString &path, bool *manualOverride = nullptr);
// Replace only the tags/manual flag in an existing sidecar (metadata kept).
bool updateSidecarTags(const QString &mediaDir, const QString &fileName,
                       const QStringList &tags, bool manualOverride,
                       QString *error = nullptr);

// SQLite store (one connection per instance; never shared across threads).
class Db {
public:
    Db() = default;
    ~Db() { close(); }
    Db(const Db &) = delete;
    Db &operator=(const Db &) = delete;

    bool open(const QString &dbPath);
    bool isOpen() const { return m_open; }
    void close();
    QString path() const { return m_path; }

    int count() const;
    bool contains(const QString &sha256) const;
    Record record(const QString &sha256) const;
    QVector<Record> list() const; // newest first

    bool insert(const Record &r);
    // Replace metadata + search tokens. `replaceTags` false keeps the
    // current (manual) tag set.
    bool updateParsed(const QString &sha256, const Record &parsed,
                      bool replaceTags);
    // Manual edit: tags replace the set and mark the row overridden.
    bool updateManualTags(const QString &sha256, const QStringList &tags);
    // Replace the tag set without changing the manual-override flag
    // (global recategorisation).
    bool updateTagsOnly(const QString &sha256, const QStringList &tags);
    // Orphan file discovered in the media folder: bind a real name/ext.
    bool updateFile(const QString &sha256, const QString &fileName,
                    const QString &ext, qint64 bytes);
    bool remove(const QString &sha256);

private:
    bool exec(const QString &sql) const;
    bool m_open = false;
    QString m_conn;
    QString m_path;
};

} // namespace GenAiStore
