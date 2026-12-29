#include "metaparser.h"
#include "tagcategories.h"
#include "explicittags.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>

#include <cmath>

namespace {

qint64 toInt(const QJsonValue &v, qint64 def = 0) {
    if (v.isDouble()) {
        // Clamp: out-of-range double->integer casts are UB (mirrors
        // BooruEngineOps::jsonInt).
        const double d = v.toDouble();
        if (!std::isfinite(d) || d > 9.0e18 || d < -9.0e18)
            return def;
        return static_cast<qint64>(d);
    }
    if (v.isString()) {
        bool ok = false;
        qint64 n = v.toString().trimmed().toLongLong(&ok);
        return ok ? n : def;
    }
    if (v.isBool())
        return v.toBool() ? 1 : 0;
    return def;
}

QStringList splitTags(const QString &s) {
    return s.split(QChar::Space, Qt::SkipEmptyParts);
}

QString firstSource(const QJsonValue &v) {
    if (v.isArray()) {
        for (const QJsonValue &e : v.toArray()) {
            if (e.isString() && !e.toString().isEmpty())
                return e.toString();
        }
        return {};
    }
    if (v.isString())
        return v.toString();
    return {};
}

void applyRatingAndTags(Post &post, const QString &rawRating,
                        const QStringList &artistIn, const QStringList &characterIn,
                        const QStringList &copyrightIn, const QStringList &generalIn,
                        const QStringList &metaIn) {
    // Hygiene first: every sidecar/API shape funnels through here.
    const QStringList artist = cleanTagTokens(artistIn);
    const QStringList character = cleanTagTokens(characterIn);
    const QStringList copyright = cleanTagTokens(copyrightIn);
    const QStringList general = cleanTagTokens(generalIn);
    const QStringList meta = cleanTagTokens(metaIn);
    QStringList all;
    all << artist << character << copyright << general << meta;
    auto [rating, inferred] = inferRatingFromTags(all, normalizeRating(rawRating));
    post.rating = rating;
    post.ratingInferred = inferred;
    post.tags = all.join(u' ');
    post.tagsArtist = artist.join(u' ');
    post.tagsCharacter = character.join(u' ');
    post.tagsCopyright = copyright.join(u' ');
    post.tagsGeneral = general.join(u' ');
    post.tagsMeta = meta.join(u' ');
}

} // namespace

bool MetaParser::parse(const QJsonObject &raw, Post &post) {
    bool ok = false;
    // Stray sidecars first: marker + flat tag string, no id/rating. Without
    // this they fall into the flat parser, whose tags never reach untyped
    // and can never be categorized.
    if (raw.value(QStringLiteral("stray")).toBool()) {
        ok = parseStray(raw, post);
    } else if (raw.contains(QStringLiteral("serverId")) ||
               raw.contains(QStringLiteral("postURL")) ||
               raw.contains(QStringLiteral("md5String"))) {
        // LOSN / testfile format: tags is an array of {fullString, tagType},
        // identified by serverId/postURL markers.
        ok = parseLosn(raw, post);
    } else if (raw.contains(QStringLiteral("tag_string")) ||
               raw.contains(QStringLiteral("tag_string_general"))) {
        // gallery-dl native danbooru info.json uses tag_string_* fields.
        ok = parseDanbooruNative(raw, post);
    } else if (raw.contains(QStringLiteral("tags")) &&
               raw.value(QStringLiteral("tags")).isString() &&
               (raw.contains(QStringLiteral("id")) ||
                raw.contains(QStringLiteral("rating")))) {
        // gallery-dl native gelbooru info.json: id/score/rating + tags.
        ok = parseGelbooruNative(raw, post);
    } else if (raw.value(QStringLiteral("tags")).isArray() &&
               (raw.value(QStringLiteral("tags")).toArray().isEmpty()
                    ? (raw.contains(QStringLiteral("safety")) ||
                       raw.contains(QStringLiteral("mimeType")) ||
                       raw.contains(QStringLiteral("canvasWidth")) ||
                       raw.contains(QStringLiteral("checksumMD5")))
                    : (raw.value(QStringLiteral("tags"))
                           .toArray()
                           .first()
                           .toObject()
                           .contains(QStringLiteral("names")) ||
                       raw.value(QStringLiteral("tags"))
                           .toArray()
                           .first()
                           .toObject()
                           .contains(QStringLiteral("name"))))) {
        // Szurubooru/Nuuru native object (our own download sidecars
        // included): "tags" is an array of {names, category} (Szuru) or
        // {name, category} (Nuuru/soybooru). Empty-tag posts still carry
        // the native markers and must not fall into the flat parser
        // (which would drop their recorded page).
        ok = parseSzuruNative(raw, post);
    } else {
        // Fallback: flat gallery-dl layout: id/score/rating/tags[_*] keys.
        ok = parseGalleryDlFlat(raw, post);
    }
    if (!ok)
        return false;
    post.ratingOverridden = false;
    // Box-owned tag override (Hydrus override): replaces every parsed bucket
    // without touching the native sidecar fields, so it works on any shape.
    const QJsonValue ov = raw.value(QStringLiteral("box_tags_override"));
    if (ov.isObject()) {
        const QJsonObject o = ov.toObject();
        auto bucket = [&o](const char *key) {
            QStringList out;
            for (const QJsonValue &v :
                 o.value(QLatin1String(key)).toArray()) {
                if (!v.isString())
                    continue;
                const QString lowered = v.toString().trimmed().toLower();
                if (lowered.isEmpty())
                    continue;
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
                if (!t.isEmpty())
                    out.append(t);
            }
            return out;
        };
        applyRatingAndTags(post, post.rating, bucket("artist"),
                           bucket("character"), bucket("copyright"),
                           bucket("general"), bucket("meta"));
        post.customTags.clear();
        post.untyped.clear();
    }
    // Manual rating override: wins over the source rating and tag inference
    // (set from the grid/viewer Rating submenu).
    const QString ratingOv =
        raw.value(QStringLiteral("box_rating_override")).toString().trimmed();
    if (!ratingOv.isEmpty()) {
        post.rating = normalizeRating(ratingOv);
        post.ratingOverridden = true;
        post.ratingInferred = false;
    }
    // Notes cached next to the media by the downloader (or a refresh).
    // An empty array still marks the sidecar as checked, so a downloaded
    // post does not hit the network for notes that are confirmed absent.
    const QJsonValue cached = raw.value(QStringLiteral("box_notes"));
    if (cached.isArray()) {
        post.notesCached = true;
        post.cachedNotes.clear();
        for (const QJsonValue &v : cached.toArray()) {
            if (!v.isObject())
                continue;
            const QJsonObject o = v.toObject();
            PostNote n;
            n.x = static_cast<int>(toInt(o.value(QStringLiteral("x"))));
            n.y = static_cast<int>(toInt(o.value(QStringLiteral("y"))));
            n.w = static_cast<int>(toInt(o.value(QStringLiteral("width"))));
            n.h = static_cast<int>(toInt(o.value(QStringLiteral("height"))));
            n.body = o.value(QStringLiteral("body")).toString().trimmed();
            if (!n.body.isEmpty() && n.w > 0 && n.h > 0)
                post.cachedNotes.append(n);
        }
    }
    return true;
}

bool MetaParser::parseLosn(const QJsonObject &raw, Post &post) {
    QStringList artist, character, copyright, general, meta, untyped;
    const QJsonValue tagsV = raw.value(QStringLiteral("tags"));
    if (tagsV.isString()) {
        general = splitTags(tagsV.toString());
    } else if (tagsV.isArray()) {
        for (const QJsonValue &e : tagsV.toArray()) {
            if (e.isObject()) {
                const QJsonObject o = e.toObject();
                const QString name = o.value(QStringLiteral("fullString")).toString().trimmed();
                if (name.isEmpty())
                    continue;
                const QString t = o.value(QStringLiteral("tagType")).toString().trimmed().toLower();
                if (t == QStringLiteral("artist"))
                    artist << name;
                else if (t == QStringLiteral("character"))
                    character << name;
                else if (t == QStringLiteral("copyright"))
                    copyright << name;
                else if (t == QStringLiteral("meta"))
                    meta << name;
                else if (t == QStringLiteral("general"))
                    general << name;
                else {
                    if (!tagTokenOk(name))
                        continue; // split artifact, not a tag
                    general << name; // "none" / unknown: tentatively general
                    untyped << name;
                }
            } else if (e.isString() && !e.toString().trimmed().isEmpty()) {
                general << e.toString().trimmed();
            }
        }
    }

    post.id = toInt(raw.value(QStringLiteral("serverId")));
    post.score = static_cast<int>(toInt(raw.value(QStringLiteral("score"))));
    applyRatingAndTags(post, raw.value(QStringLiteral("rating")).toString(),
                       artist, character, copyright, general, meta);
    post.untyped = untyped.join(u' ');
    post.width = static_cast<int>(toInt(raw.value(QStringLiteral("width"))));
    post.height = static_cast<int>(toInt(raw.value(QStringLiteral("height"))));
    post.source = firstSource(raw.value(QStringLiteral("sources")));
    const QJsonValue dateV = raw.value(QStringLiteral("postDate"));
    post.date = dateV.isString() ? dateV.toString() : QString();
    post.postUrl = raw.value(QStringLiteral("postURL")).toString();
    post.title = QString();
    if (raw.contains(QStringLiteral("category")))
        post.category = raw.value(QStringLiteral("category")).toString();
    post.hasMeta = true;
    return true;
}

bool MetaParser::parseGalleryDlFlat(const QJsonObject &raw, Post &post) {
    post.id = toInt(raw.value(QStringLiteral("id")));
    post.score = static_cast<int>(toInt(raw.value(QStringLiteral("score"))));
    applyRatingAndTags(post, raw.value(QStringLiteral("rating")).toString(),
                       splitTags(raw.value(QStringLiteral("tags_artist")).toString()),
                       splitTags(raw.value(QStringLiteral("tags_character")).toString()),
                       splitTags(raw.value(QStringLiteral("tags_copyright")).toString()),
                       splitTags(raw.value(QStringLiteral("tags_general")).toString()),
                       splitTags(raw.value(QStringLiteral("tags_metadata")).toString()));
    // Some flat files carry a combined "tags" value; merge it into general.
    // Pixiv/Pawchive shape is a string array (no buckets): those are
    // untyped source tags, so they also land in untyped for the
    // classifier to bucket later (string form stays general-only, as
    // before: it accompanies explicit tags_* buckets).
    QStringList extra = splitTags(raw.value(QStringLiteral("tags")).toString());
    QStringList arrayTags;
    const QJsonValue tagsV = raw.value(QStringLiteral("tags"));
    if (tagsV.isArray()) {
        for (const QJsonValue &e : tagsV.toArray()) {
            if (!e.isString())
                continue;
            const QString t = e.toString().trimmed();
            if (!t.isEmpty() && !arrayTags.contains(t))
                arrayTags << t;
        }
        extra.append(arrayTags);
    }
    if (!extra.isEmpty()) {
        // Set membership, not re-split per token (quadratic hang on blobs
        // with tens of thousands of tags).
        const QStringList curGeneral = splitTags(post.tagsGeneral);
        QSet<QString> seen(curGeneral.begin(), curGeneral.end());
        QString gen = post.tagsGeneral;
        for (const QString &t : extra) {
            if (!seen.contains(t)) {
                seen.insert(t);
                gen += u' ' + t;
            }
        }
        post.tagsGeneral = gen.trimmed();
        if (!arrayTags.isEmpty()) {
            QStringList untyped = splitTags(post.untyped);
            for (const QString &t : arrayTags) {
                if (!untyped.contains(t))
                    untyped << t;
            }
            post.untyped = untyped.join(u' ');
        }
        post.tags = (post.tagsArtist + u' ' + post.tagsCharacter + u' ' + post.tagsCopyright +
                     u' ' + post.tagsGeneral + u' ' + post.tagsMeta)
                        .simplified();
        auto [rating, inferred] =
            inferRatingFromTags(post.tags.split(QChar::Space, Qt::SkipEmptyParts), post.rating);
        post.rating = rating;
        post.ratingInferred = post.ratingInferred || inferred;
    }
    post.width = static_cast<int>(toInt(raw.value(QStringLiteral("width"))));
    post.height = static_cast<int>(toInt(raw.value(QStringLiteral("height"))));
    post.source = raw.value(QStringLiteral("source")).toString();
    post.date = raw.value(QStringLiteral("date")).toString();
    post.title = raw.value(QStringLiteral("title")).toString();
    if (raw.contains(QStringLiteral("category")))
        post.category = raw.value(QStringLiteral("category")).toString();
    post.hasMeta = true;
    return true;
}

bool MetaParser::parseDanbooruNative(const QJsonObject &raw, Post &post) {
    // Real gallery-dl --write-info-json output for danbooru.
    post.id = toInt(raw.value(QStringLiteral("id")));
    QJsonValue scoreV = raw.value(QStringLiteral("score"));
    if (scoreV.isObject())
        scoreV = scoreV.toObject().value(QStringLiteral("total"));
    post.score = static_cast<int>(toInt(scoreV));
    const QString ratingRaw = raw.value(QStringLiteral("rating")).toString();
    QStringList artist = splitTags(raw.value(QStringLiteral("tag_string_artist")).toString());
    QStringList character = splitTags(raw.value(QStringLiteral("tag_string_character")).toString());
    QStringList copyright = splitTags(raw.value(QStringLiteral("tag_string_copyright")).toString());
    QStringList general = splitTags(raw.value(QStringLiteral("tag_string_general")).toString());
    QStringList meta = splitTags(raw.value(QStringLiteral("tag_string_meta")).toString());
    if (general.isEmpty() && !raw.value(QStringLiteral("tag_string")).toString().isEmpty())
        general = splitTags(raw.value(QStringLiteral("tag_string")).toString());
    applyRatingAndTags(post, ratingRaw, artist, character, copyright, general, meta);
    post.width = static_cast<int>(toInt(raw.value(QStringLiteral("image_width"))));
    if (!post.width)
        post.width = static_cast<int>(toInt(raw.value(QStringLiteral("width"))));
    post.height = static_cast<int>(toInt(raw.value(QStringLiteral("image_height"))));
    if (!post.height)
        post.height = static_cast<int>(toInt(raw.value(QStringLiteral("height"))));
    post.source = raw.value(QStringLiteral("source")).toString();
    if (post.source.isEmpty())
        post.source = firstSource(raw.value(QStringLiteral("sources")));
    post.date = raw.value(QStringLiteral("created_at")).toString();
    post.title = raw.value(QStringLiteral("tag_string_artist")).toString().split(
                                                               QChar::Space, Qt::SkipEmptyParts)
                     .value(0);
    if (raw.contains(QStringLiteral("category")))
        post.category = raw.value(QStringLiteral("category")).toString();
    post.hasMeta = true;
    return true;
}

bool MetaParser::parseSzuruNative(const QJsonObject &raw, Post &post) {
    // Nuuru/soybooru sidecars share the Szuru tag shape but use their own
    // category vocabulary (variant/subvariant/trend/...) which must fold
    // like the live engine parse. Detect the shape before the tags loop.
    const bool nuuruShape =
        raw.contains(QStringLiteral("storageIdentifier")) ||
        raw.contains(QStringLiteral("md5Hash")) ||
        raw.contains(QStringLiteral("mimeType")) ||
        raw.contains(QStringLiteral("uploadedAt")) ||
        raw.contains(QStringLiteral("originalFileName")) ||
        raw.contains(QStringLiteral("durationSeconds"));
    // Same bucket mapping as the live Szurubooru objects (see remotesource).
    SzuruSplit split;
    for (const QJsonValue &tv : raw.value(QStringLiteral("tags")).toArray()) {
        if (!tv.isObject())
            continue;
        const QJsonObject t = tv.toObject();
        QString name;
        for (const QJsonValue &n : t.value(QStringLiteral("names")).toArray()) {
            if (n.isString() && !n.toString().isEmpty()) {
                name = n.toString();
                break;
            }
        }
        // Nuuru/soybooru uses the singular key; without it the downloaded
        // sidecar parsed as tagless (local favourite lost every tag).
        if (name.isEmpty())
            name = t.value(QStringLiteral("name")).toString();
        // Trimmed + hygiene-gated like every other shape: untrimmed names
        // split tag matching downstream (" x" never equals "x").
        name = name.trimmed();
        if (name.isEmpty() || !tagTokenOk(name))
            continue;
        const QString cat =
            t.value(QStringLiteral("category")).toString().toLower();
        if (!nuuruShape) {
            szuruPlace(split, name, cat);
            continue;
        }
        // Nuuru's live parse folds native names through the classic
        // taxonomy (variant/subvariant -> character, creator -> artist,
        // series -> copyright, media/medium/title -> meta) and keeps
        // genuinely native groups (namefag, trend, ...) alongside their
        // General membership. Downloaded sidecars used the generic Szuru
        // mapping, so the same post listed different buckets in
        // Favourites (live parse) and Downloads (sidecar rescan).
        const QString catKey =
            cat.isEmpty() ? QStringLiteral("uncategorized") : cat;
        const QString bucket = TagCategories::classicBucket(catKey);
        if (bucket == QStringLiteral("artist"))
            split.artist << name;
        else if (bucket == QStringLiteral("character"))
            split.character << name;
        else if (bucket == QStringLiteral("copyright"))
            split.copyright << name;
        else if (bucket == QStringLiteral("meta"))
            split.meta << name;
        else if (bucket == QStringLiteral("general"))
            split.general << name;
        else {
            split.custom[catKey] << name;
            split.general << name; // native groups stay searchable
        }
    }
    QJsonObject rated = raw;
    const QString safety = raw.value(QStringLiteral("safety")).toString().toLower();
    // Nuuru carries "rating" (safe/explicit/...) instead of Szuru's
    // "safety"; fall back so explicit videos are not flattened to general.
    if (safety.isEmpty()) {
        rated[QStringLiteral("rating")] =
            normalizeRating(raw.value(QStringLiteral("rating")).toString());
    } else {
        rated[QStringLiteral("rating")] =
            safety == QStringLiteral("unsafe")
                ? QStringLiteral("explicit")
                : (safety == QStringLiteral("sketchy") ||
                   safety == QStringLiteral("questionable"))
                      ? QStringLiteral("questionable")
                      : (safety == QStringLiteral("sensitive") ? QStringLiteral("sensitive")
                                                              : QStringLiteral("general"));
    }
    applyRatingAndTags(post, rated.value(QStringLiteral("rating")).toString(),
                       split.artist, split.character, split.copyright,
                       split.general, split.meta);
    // Native custom categories ride along: searchable via tags, shown as
    // their own groups, never folded or classified away.
    post.customTags = split.custom;
    for (auto it = split.custom.begin(); it != split.custom.end(); ++it)
        post.tags += u' ' + it.value().join(u' ');
    post.tags = post.tags.simplified();
    post.width = static_cast<int>(toInt(raw.value(QStringLiteral("canvasWidth"))));
    if (!post.width)
        post.width = static_cast<int>(toInt(raw.value(QStringLiteral("width"))));
    post.height = static_cast<int>(toInt(raw.value(QStringLiteral("canvasHeight"))));
    if (!post.height)
        post.height = static_cast<int>(toInt(raw.value(QStringLiteral("height"))));
    post.source = raw.value(QStringLiteral("source")).toString();
    post.date = raw.value(QStringLiteral("creationTime")).toString();
    // Box writes the canonical page into downloaded sidecars (enrich
    // step), but the native object has no such field: dropping it made
    // rescans fall back to the *folder* for provenance - a Nuuru video in
    // a legacy glegle folder was badged and "linked" as glegle.gallery.
    // Older sidecars can also carry a page written from that bad folder.
    // A Nuuru file_url is shape-specific (`<base>/api/booru/posts/<id>/file`),
    // so rebuild the page from it instead of trusting a foreign host.
    QString postUrl = raw.value(QStringLiteral("post_url")).toString();
    if (nuuruShape) {
        post.engineHint = QStringLiteral("nuuru");
        const QUrl file(raw.value(QStringLiteral("file_url")).toString());
        static const QRegularExpression apiFile(
            QStringLiteral("^(.*)/api/booru/posts/(\\d+)/file$"));
        const QRegularExpressionMatch m = apiFile.match(file.path());
        const qint64 id = toInt(raw.value(QStringLiteral("id")));
        if (m.hasMatch() && id > 0) {
            QUrl base = file;
            base.setPath(m.captured(1));
            base.setQuery({});
            base.setFragment({});
            const QString root = base.toString(QUrl::StripTrailingSlash);
            if (!root.isEmpty())
                postUrl = root + QStringLiteral("/post/view/") +
                          QString::number(id);
        }
    }
    if (!postUrl.isEmpty())
        post.postUrl = postUrl;
    QString md5 = raw.value(QStringLiteral("md5")).toString();
    if (!isMd5Hex(md5))
        md5 = raw.value(QStringLiteral("checksumMD5")).toString();
    if (isMd5Hex(md5))
        post.md5 = md5.toLower();
    post.id = toInt(raw.value(QStringLiteral("id")));
    post.score = static_cast<int>(toInt(raw.value(QStringLiteral("score"))));
    post.hasMeta = true;
    return true;
}

bool MetaParser::parseStray(const QJsonObject &raw, Post &post) {
    // Resolved booru strays carry the API's buckets under tags_* keys;
    // hand-tagged strays have only the flat "tags" blob. The flat blob
    // stays untyped for hand edits (classifier work), while a bucketed
    // record is already categorized and keeps its buckets as-is.
    const QStringList artist = splitTags(raw.value(QStringLiteral("tags_artist")).toString());
    const QStringList character = splitTags(raw.value(QStringLiteral("tags_character")).toString());
    const QStringList copyright = splitTags(raw.value(QStringLiteral("tags_copyright")).toString());
    const QStringList general = splitTags(raw.value(QStringLiteral("tags_general")).toString());
    const QStringList meta = splitTags(raw.value(QStringLiteral("tags_meta")).toString());
    QStringList flat = splitTags(raw.value(QStringLiteral("tags")).toString());
    if (flat.isEmpty())
        flat = splitTags(raw.value(QStringLiteral("stray_tags")).toString());
    const bool bucketed = !artist.isEmpty() || !character.isEmpty() ||
                          !copyright.isEmpty() || !general.isEmpty() ||
                          !meta.isEmpty();
    if (bucketed) {
        // Anything only in the flat blob stays in general (never dropped).
        const QStringList bucketedTags =
            artist + character + copyright + general + meta;
        const QSet<QString> known(bucketedTags.begin(), bucketedTags.end());
        QStringList allGeneral = general;
        for (const QString &t : flat) {
            if (!known.contains(t))
                allGeneral << t;
        }
        applyRatingAndTags(post, raw.value(QStringLiteral("rating")).toString(),
                           artist, character, copyright, allGeneral, meta);
        flat.clear();
    } else {
        applyRatingAndTags(post, QString(), {}, {}, {}, flat, {});
    }
    post.untyped = flat.join(u' ');
    post.width = static_cast<int>(toInt(raw.value(QStringLiteral("width"))));
    post.height = static_cast<int>(toInt(raw.value(QStringLiteral("height"))));
    post.source = raw.value(QStringLiteral("source")).toString();
    const QString postUrl = raw.value(QStringLiteral("post_url")).toString();
    if (!postUrl.isEmpty())
        post.postUrl = postUrl;
    post.hasMeta = true;
    return true;
}

bool MetaParser::parseGelbooruNative(const QJsonObject &raw, Post &post) {    // Real gallery-dl --write-info-json output for gelbooru.
    post.id = toInt(raw.value(QStringLiteral("id")));
    post.score = static_cast<int>(toInt(raw.value(QStringLiteral("score"))));
    QStringList general = splitTags(raw.value(QStringLiteral("tags")).toString());
    applyRatingAndTags(post, raw.value(QStringLiteral("rating")).toString(),
                       {}, {}, {}, general, {});
    post.untyped = general.join(u' '); // one flat blob: all tentative
    post.width = static_cast<int>(toInt(raw.value(QStringLiteral("width"))));
    post.height = static_cast<int>(toInt(raw.value(QStringLiteral("height"))));
    post.source = raw.value(QStringLiteral("source")).toString();
    post.date = raw.value(QStringLiteral("created_at")).toString();
    if (raw.contains(QStringLiteral("category")))
        post.category = raw.value(QStringLiteral("category")).toString();
    post.hasMeta = true;
    return true;
}

namespace {
// Buckets from a fresh API object, by site family. Only buckets + score +
// rating are used (URLs are irrelevant for sidecar merges).
struct FreshMeta {
    QStringList artist, character, copyright, general, meta, untypedBlob;
    int score = 0;
    QString rating;
};

QStringList splitWs(const QString &s) {
    return s.split(QChar::Space, Qt::SkipEmptyParts);
}

FreshMeta freshFrom(const QJsonObject &o, const QString &siteKey) {
    FreshMeta m;
    auto getScore = [&] {
        QJsonValue v = o.value(QStringLiteral("score"));
        if (v.isObject())
            v = v.toObject().value(QStringLiteral("total"));
        if (v.isDouble())
            return static_cast<int>(v.toDouble());
        if (v.isString()) {
            bool ok = false;
            const int n = v.toString().trimmed().toInt(&ok);
            return ok ? n : 0;
        }
        return 0;
    };
    m.score = getScore();
    if (siteKey == QStringLiteral("danbooru")) {
        m.artist = splitWs(o.value(QStringLiteral("tag_string_artist")).toString());
        m.character = splitWs(o.value(QStringLiteral("tag_string_character")).toString());
        m.copyright = splitWs(o.value(QStringLiteral("tag_string_copyright")).toString());
        m.general = splitWs(o.value(QStringLiteral("tag_string_general")).toString());
        if (m.general.isEmpty())
            m.general = splitWs(o.value(QStringLiteral("tag_string")).toString());
        m.meta = splitWs(o.value(QStringLiteral("tag_string_meta")).toString());
        m.rating = o.value(QStringLiteral("rating")).toString();
    } else if (siteKey == QStringLiteral("szurubooru")) {
        for (const QJsonValue &tv : o.value(QStringLiteral("tags")).toArray()) {
            if (!tv.isObject())
                continue;
            const QJsonObject t = tv.toObject();
            QString name;
            for (const QJsonValue &n : t.value(QStringLiteral("names")).toArray()) {
                if (n.isString() && !n.toString().isEmpty()) {
                    name = n.toString();
                    break;
                }
            }
            name = name.trimmed();
            if (name.isEmpty() || !tagTokenOk(name))
                continue;
            const QString cat = t.value(QStringLiteral("category")).toString().toLower();
            if (cat == QStringLiteral("artist"))
                m.artist << name;
            else if (cat == QStringLiteral("character"))
                m.character << name;
            else if (cat == QStringLiteral("copyright") || cat == QStringLiteral("series") ||
                     cat == QStringLiteral("studio"))
                m.copyright << name;
            else if (cat == QStringLiteral("meta"))
                m.meta << name;
            else
                m.general << name;
        }
        const QString safety = o.value(QStringLiteral("safety")).toString().toLower();
        if (safety == QStringLiteral("unsafe"))
            m.rating = QStringLiteral("explicit");
        else if (safety == QStringLiteral("sketchy") ||
                 safety == QStringLiteral("questionable"))
            m.rating = QStringLiteral("questionable");
        else if (safety == QStringLiteral("sensitive"))
            m.rating = QStringLiteral("sensitive");
        else
            m.rating = QStringLiteral("general");
    } else {
        // Gelbooru family + Moebooru: one flat blob.
        m.untypedBlob = splitWs(o.value(QStringLiteral("tags")).toString());
        m.rating = o.value(QStringLiteral("rating")).toString();
    }
    return m;
}
} // namespace

bool refuseArchiveWrite(const QString &path, const QString &downloadDir) {
    const QString dlRoot = QDir(downloadDir).canonicalPath();
    const QString absDir =
        QDir(QFileInfo(path).absolutePath()).canonicalPath();
    if (dlRoot.isEmpty() || absDir.isEmpty())
        return true; // safety: unresolvable = refuse
    return absDir != dlRoot && !absDir.startsWith(dlRoot + u'/');
}

bool writeRefreshedSidecar(const QString &sidecarPath, const QJsonObject &fresh,
                           const QString &siteKey, bool clearTagOverride,
                           bool clearRatingOverride) {
    QFile f(sidecarPath);
    static constexpr qint64 kMaxSidecar = 8LL * 1024 * 1024;
    if (f.size() > kMaxSidecar)
        return false;
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    f.close();
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    QJsonObject cur = doc.object();
    const bool isLosn = cur.contains(QStringLiteral("serverId")) ||
                        cur.contains(QStringLiteral("postURL")) ||
                        cur.contains(QStringLiteral("md5String"));
    const bool isDanNative = cur.contains(QStringLiteral("tag_string")) ||
                             cur.contains(QStringLiteral("tag_string_general"));
    const bool isBlobNative =
        cur.contains(QStringLiteral("tags")) && cur.value(QStringLiteral("tags")).isString();

    const FreshMeta m = freshFrom(fresh, siteKey);
    // Atomic replace (QSaveFile tmp+rename, full-write checked): a kill
    // between truncate and write used to leave 0B sidecars behind,
    // which Syncthing-style mirrors then flag as local additions.
    auto atomicReplace = [&](const QJsonDocument &outDoc) {
        QSaveFile outFile(sidecarPath);
        if (!outFile.open(QIODevice::WriteOnly))
            return false;
        const QByteArray bytes = outDoc.toJson(QJsonDocument::Indented); // jq-readable
        if (outFile.write(bytes) != bytes.size()) {
            outFile.cancelWriting();
            return false;
        }
        return outFile.commit();
    };
    const QString tagsKey = QStringLiteral("box_tags_override");
    const QString ratingKey = QStringLiteral("box_rating_override");
    if (clearTagOverride)
        cur.remove(tagsKey);
    else if (cur.contains(tagsKey))
        fresh[tagsKey] = cur.value(tagsKey);
    if (clearRatingOverride)
        cur.remove(ratingKey);
    if (isLosn) {
        // Rebuild the tag array with real types; blob tags stay "none"
        // (reclassifiable), split tags take their bucket names.
        QJsonArray tags;
        auto push = [&](const QStringList &names, const char *type) {
            for (const QString &n : names) {
                QJsonObject t;
                t[QStringLiteral("fullString")] = n;
                t[QStringLiteral("tagType")] = QString::fromLatin1(type);
                tags.append(t);
            }
        };
        push(m.artist, "artist");
        push(m.character, "character");
        push(m.copyright, "copyright");
        push(m.general, "general");
        push(m.meta, "meta");
        push(m.untypedBlob, "none");
        cur[QStringLiteral("tags")] = tags;
        cur[QStringLiteral("score")] = QString::number(m.score);
        cur[QStringLiteral("rating")] = normalizeRating(m.rating);
        return atomicReplace(QJsonDocument(cur));
    }
    if (isDanNative || isBlobNative) {
        // Same shape, fresher data: wholesale replacement, but keep the
        // box-owned note cache (the fresh API object never carries it).
        QJsonObject out = fresh;
        for (const char *k : {"box_notes", "box_notes_at", "box_rating_override"}) {
            const QString key = QString::fromLatin1(k);
            if (!clearRatingOverride && cur.contains(key))
                out[key] = cur.value(key);
        }
        if (!clearTagOverride && cur.contains(tagsKey))
            out[tagsKey] = cur.value(tagsKey);
        return atomicReplace(QJsonDocument(out));
    }
    return false;
}

QString localSidecarPath(const QString &absFile) {
    if (absFile.isEmpty())
        return {};
    const QFileInfo fi(absFile);
    const QString flat = absFile + QStringLiteral(".json");
    if (QFile::exists(flat))
        return flat;
    const QString stem =
        fi.absolutePath() + u'/' + fi.completeBaseName() + QStringLiteral(".json");
    if (QFile::exists(stem))
        return stem;
    return {};
}

bool writeSidecarNotes(const QString &sidecarPath, const QVector<PostNote> &notes) {
    if (sidecarPath.isEmpty())
        return false;
    QFile f(sidecarPath);
    static constexpr qint64 kMaxSidecar = 8LL * 1024 * 1024;
    if (f.size() > kMaxSidecar || !f.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    f.close();
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    QJsonObject cur = doc.object();
    QJsonArray arr;
    for (const PostNote &n : notes) {
        QJsonObject o;
        o[QStringLiteral("x")] = n.x;
        o[QStringLiteral("y")] = n.y;
        o[QStringLiteral("width")] = n.w;
        o[QStringLiteral("height")] = n.h;
        o[QStringLiteral("body")] = n.body;
        arr.append(o);
    }
    cur[QStringLiteral("box_notes")] = arr;
    cur[QStringLiteral("box_notes_at")] =
        QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    QSaveFile outFile(sidecarPath);
    if (!outFile.open(QIODevice::WriteOnly))
        return false;
    const QByteArray bytes = QJsonDocument(cur).toJson(QJsonDocument::Indented);
    if (outFile.write(bytes) != bytes.size()) {
        outFile.cancelWriting();
        return false;
    }
    return outFile.commit();
}
