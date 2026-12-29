#pragma once

#include "post.h"

#include <QJsonObject>
#include <QString>

// Tries every known sidecar metadata format and fills `post` (except
// file/absFile/ext/category, which the scanner sets). Returns true when a
// sidecar was parsed, false when the post has no usable metadata.
class MetaParser {
public:
    // raw is the parsed sidecar JSON object.
    static bool parse(const QJsonObject &raw, Post &post);

private:
    static bool parseLosn(const QJsonObject &raw, Post &post);
    static bool parseGalleryDlFlat(const QJsonObject &raw, Post &post);
    static bool parseDanbooruNative(const QJsonObject &raw, Post &post);
    static bool parseGelbooruNative(const QJsonObject &raw, Post &post);
    static bool parseSzuruNative(const QJsonObject &raw, Post &post);
    // Stray sidecars (hand-tagged _Stray files): the flat "tags" string is
    // genuinely untyped, so it lands in general AND untyped - the normal
    // classify pipeline (manual overrides + online fetch) categorizes it
    // on the next scan instead of sticking in general forever.
    static bool parseStray(const QJsonObject &raw, Post &post);
};

// Merge a freshly fetched API object into an existing sidecar file,
// preserving its format (LOSN sidecars get re-typed tag arrays, native ones
// are replaced wholesale). Returns false when the sidecar shape is unknown.
bool writeRefreshedSidecar(const QString &sidecarPath, const QJsonObject &fresh,
                           const QString &siteKey, bool clearTagOverride = false,
                           bool clearRatingOverride = false);

// The sidecar the scanner would use for a local media file (`<stem>.json`,
// or `<file>.json`), empty when neither exists.
QString localSidecarPath(const QString &absFile);

// Merge cached notes into an existing sidecar object under the box-owned
// `box_notes` key (+ `box_notes_at`). Any other key/shape is preserved.
// Atomic write; false on unreadable/absent/non-object sidecars.
bool writeSidecarNotes(const QString &sidecarPath, const QVector<PostNote> &notes);

// Hard write-refusal for library archive roots (everything outside the
// download dir). All file-write code paths call this first: if it
// returns true the write MUST be skipped, no exceptions. Keeps
// read-only mirrors (Syncthing, etc.) free of local additions.
bool refuseArchiveWrite(const QString &path, const QString &downloadDir);
