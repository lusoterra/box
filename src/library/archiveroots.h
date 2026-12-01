#pragma once

// Folder relationship helpers for read-only library roots. Saved archives
// must never swallow the app's managed folders (downloads, Hydrus media,
// data/cache/config) or another archive: scanning them twice yields
// duplicate rows and, for Hydrus/downloads, mixes managed libraries into a
// plain archive tab.
#include <QDir>
#include <QFileInfo>
#include <QString>

namespace ArchiveRoots {

// Canonical path when it exists (resolves symlinks), cleaned absolute
// path otherwise. Empty input stays empty.
inline QString keyFor(const QString &path) {
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty())
        return {};
    const QString canon = QDir(trimmed).canonicalPath();
    if (!canon.isEmpty())
        return canon;
    return QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath());
}

// True when `path` is `root` itself or lives inside it.
inline bool sameOrInside(const QString &path, const QString &root) {
    const QString p = keyFor(path);
    const QString r = keyFor(root);
    if (p.isEmpty() || r.isEmpty())
        return false;
    if (p == r)
        return true;
    const QString prefix = r.endsWith(u'/') ? r : r + u'/';
    return p.startsWith(prefix);
}

// True when either folder contains the other. Used for managed roots:
// both "downloads inside the chosen archive" and "chosen archive inside
// downloads" duplicate scans or mix managed media.
inline bool overlaps(const QString &path, const QString &root) {
    return sameOrInside(path, root) || sameOrInside(root, path);
}

} // namespace ArchiveRoots
