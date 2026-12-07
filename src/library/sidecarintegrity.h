#pragma once

// Download-folder sidecar hygiene. Launch walks the download root and
// separates two disk states that the scanner cannot heal by itself:
//   - orphan JSON sidecars (media deleted outside the app): the UI asks
//     whether to re-download the recorded posts or delete the sidecars;
//   - media with no sidecar in either layout: rebuilt automatically from
//     the favourites DB, the scan cache's last parse, or the filename
//     provenance (md5 + extension).
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QString>

#include <atomic>

#include "post.h"

class ScanCache;

namespace SidecarIntegrity {
struct OrphanSidecar {
    QString jsonPath;
    QString expectedMediaPath; // empty when the sidecar has no media suffix
};
struct MissingSidecar {
    QString mediaPath;
};
struct Report {
    QList<OrphanSidecar> orphans;
    QList<MissingSidecar> missing;
};

// Local metadata available without touching the network. Keys are
// absolute, cleaned media paths; md5 keys are lowercase hex.
struct Sources {
    QHash<QString, Post> byPath;
    QHash<QString, Post> byMd5;
};

// Recursive collection. Pure: also used by tests.
Report scan(const QString &downloadDir);

// Sidecar bytes for one media file. `meta` may be null (filename/folder
// provenance only). The shape is parseable by MetaParser::parse.
QJsonObject buildSidecar(const QString &mediaPath, const Post *meta);

// Read one sidecar and turn its recorded post into a re-downloadable
// remote Post. False when the JSON is not a sidecar or has no http(s)
// media URL (post-page-only records cannot be downloaded directly).
bool postFromSidecar(const QString &jsonPath, Post &post,
                     QString *reason = nullptr);

struct RebuildResult {
    int written = 0;
    int failed = 0;
    int skipped = 0;
};
// Write the missing sidecars (stem layout). `cache` may be null; it is
// only a richer metadata fallback for non-favourited downloads.
RebuildResult rebuild(const QList<MissingSidecar> &missing,
                      const Sources &sources, const QString &downloadDir,
                      ScanCache *cache = nullptr,
                      const std::atomic<bool> *cancel = nullptr);

// Lowercase 32-hex suffix from a media stem (`Site_<md5>`), else empty.
QString md5FromStem(const QString &stem);
} // namespace SidecarIntegrity
