#pragma once

// Box-owned metadata overrides written into download sidecars. They live
// under `box_*` keys so every native sidecar shape (gallery-dl, Danbooru,
// Gelbooru, Szuru, LOSN) can carry them without rewriting its own fields.

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace TagOverride {
// Sidecar keys. MetaParser reads them after normal parsing; refreshes keep
// them unless a caller explicitly clears the tag override.
inline constexpr const char *kTagsKey = "box_tags_override";
inline constexpr const char *kRatingKey = "box_rating_override";

// Build the JSON value stored under box_tags_override. Lists are normalized
// (lowercase, trimmed, deduped, hygiene-checked).
QJsonObject buildTags(const QStringList &artist, const QStringList &character,
                      const QStringList &copyright, const QStringList &general,
                      const QStringList &meta);

// Write/remove overrides in one existing sidecar object atomically.
// Returns the updated sidecar object (empty when the write failed).
QJsonObject writeTagsToSidecar(const QString &sidecarPath,
                               const QJsonObject &tagsOverride,
                               bool clearRating = false,
                               QString *error = nullptr);
QJsonObject writeRatingToSidecar(const QString &sidecarPath,
                                 const QString &rating,
                                 QString *error = nullptr);
QJsonObject clearRatingInSidecar(const QString &sidecarPath,
                                 QString *error = nullptr);
} // namespace TagOverride
