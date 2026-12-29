#include "settingsexport.h"

#include "cachepolicy.h"
#include "settings.h"
#include "tagtypes.h"

#include <QJsonArray>
#include <QObject>

namespace SettingsBackup {
namespace {
QJsonArray strList(const QStringList &in) {
    QJsonArray a;
    for (const QString &s : in)
        a.append(s);
    return a;
}
QStringList strList(const QJsonValue &v) {
    QStringList out;
    for (const QJsonValue &e : v.toArray()) {
        if (e.isString())
            out.append(e.toString());
    }
    return out;
}
QJsonObject booruToJson(const BooruSite &b) {
    QJsonObject o;
    o[QStringLiteral("key")] = b.key;
    o[QStringLiteral("label")] = b.label;
    o[QStringLiteral("enabled")] = b.enabled;
    o[QStringLiteral("short")] = b.shortName;
    o[QStringLiteral("badgeColor")] = b.badgeColor;
    o[QStringLiteral("baseUrl")] = b.baseUrl;
    o[QStringLiteral("engine")] = RemotePosts::engineKey(b.engine);
    o[QStringLiteral("needsCreds")] = b.needsCreds;
    o[QStringLiteral("user")] = b.user;
    o[QStringLiteral("secret")] = b.secret;
    o[QStringLiteral("cookies")] = strList(b.cookies);
    o[QStringLiteral("skipAutoClassify")] = b.skipAutoClassify;
    QJsonArray dis;
    for (const QString &d : b.disabledBuckets)
        dis.append(d);
    o[QStringLiteral("disabledBuckets")] = dis;
    o[QStringLiteral("defaultTags")] = b.defaultTags;
    o[QStringLiteral("proxy")] = b.proxy;
    o[QStringLiteral("localBlacklist")] = b.localBlacklist;
    o[QStringLiteral("rootIdPosts")] = b.rootIdPosts;
    o[QStringLiteral("cacheMode")] = MediaCache::modeKey(b.cacheMode);
    o[QStringLiteral("dragMode")] =
        b.dragLinkMode == DragLinkMode::DirectMedia
            ? QStringLiteral("direct")
            : (b.dragLinkMode == DragLinkMode::PostPage
                   ? QStringLiteral("post")
                   : QStringLiteral("inherit"));
    return o;
}
BooruSite booruFromJson(const QJsonObject &o) {
    BooruSite b;
    b.key = o.value(QStringLiteral("key")).toString();
    b.label = o.value(QStringLiteral("label")).toString();
    b.enabled = o.contains(QStringLiteral("enabled"))
                    ? o.value(QStringLiteral("enabled")).toBool()
                    : true;
    b.shortName = o.value(QStringLiteral("short")).toString();
    if (!o.value(QStringLiteral("badgeColor")).toString().isEmpty())
        b.badgeColor = o.value(QStringLiteral("badgeColor")).toString();
    b.baseUrl = o.value(QStringLiteral("baseUrl")).toString();
    b.engine = RemotePosts::engineForKey(
        o.value(QStringLiteral("engine")).toString());
    b.needsCreds = o.value(QStringLiteral("needsCreds")).toBool();
    b.user = o.value(QStringLiteral("user")).toString();
    b.secret = o.value(QStringLiteral("secret")).toString();
    b.cookies = strList(o.value(QStringLiteral("cookies")));
    b.skipAutoClassify = o.value(QStringLiteral("skipAutoClassify")).toBool();
    for (const QJsonValue &d :
         o.value(QStringLiteral("disabledBuckets")).toArray()) {
        if (d.isString() && !d.toString().isEmpty())
            b.disabledBuckets.insert(d.toString());
    }
    b.defaultTags = o.value(QStringLiteral("defaultTags")).toString();
    b.proxy = o.value(QStringLiteral("proxy")).toString();
    b.localBlacklist = o.value(QStringLiteral("localBlacklist")).toBool();
    if (o.contains(QStringLiteral("rootIdPosts")))
        b.rootIdPosts = o.value(QStringLiteral("rootIdPosts")).toBool();
    else if (b.engine == BooruEngine::Szurubooru)
        b.rootIdPosts = RemotePosts::isSzuruRootIdHost(QUrl(b.baseUrl).host());
    b.cacheMode = MediaCache::modeFromKey(
        o.value(QStringLiteral("cacheMode")).toString(), CacheMode::Inherit);
    const QString drag = o.value(QStringLiteral("dragMode")).toString();
    b.dragLinkMode = drag == QStringLiteral("direct")
                         ? DragLinkMode::DirectMedia
                         : (drag == QStringLiteral("post")
                                ? DragLinkMode::PostPage
                                : DragLinkMode::Inherit);
    return b;
}
} // namespace

QJsonObject postToJson(const Post &p) {
    QJsonObject o;
    o[QStringLiteral("site")] = p.siteName;
    o[QStringLiteral("postId")] = QString::number(p.id);
    o[QStringLiteral("rating")] = p.rating;
    o[QStringLiteral("ratingOverridden")] = p.ratingOverridden;
    o[QStringLiteral("score")] = p.score;
    o[QStringLiteral("ext")] = p.ext;
    o[QStringLiteral("tags")] = p.tags;
    o[QStringLiteral("tagsArtist")] = p.tagsArtist;
    o[QStringLiteral("tagsCharacter")] = p.tagsCharacter;
    o[QStringLiteral("tagsCopyright")] = p.tagsCopyright;
    o[QStringLiteral("tagsGeneral")] = p.tagsGeneral;
    o[QStringLiteral("tagsMeta")] = p.tagsMeta;
    o[QStringLiteral("fileUrl")] = p.fileUrl;
    o[QStringLiteral("sampleUrl")] = p.sampleUrl;
    o[QStringLiteral("previewUrl")] = p.previewUrl;
    o[QStringLiteral("postUrl")] = p.postUrl;
    o[QStringLiteral("width")] = p.width;
    o[QStringLiteral("height")] = p.height;
    o[QStringLiteral("untyped")] = p.untyped;
    QJsonObject custom;
    for (auto it = p.customTags.begin(); it != p.customTags.end(); ++it) {
        QJsonArray arr;
        for (const QString &t : it.value())
            arr.append(t);
        custom.insert(it.key(), arr);
    }
    o[QStringLiteral("customTags")] = custom;
    return o;
}

Post postFromJson(const QJsonObject &o) {
    Post p;
    p.isRemote = true;
    p.siteName = o.value(QStringLiteral("site")).toString();
    p.id = o.value(QStringLiteral("postId")).toString().toLongLong();
    p.rating = o.value(QStringLiteral("rating")).toString();
    if (p.rating.isEmpty())
        p.rating = QStringLiteral("general");
    p.ratingOverridden = o.value(QStringLiteral("ratingOverridden")).toBool();
    p.score = o.value(QStringLiteral("score")).toInt();
    p.ext = o.value(QStringLiteral("ext")).toString();
    p.tags = o.value(QStringLiteral("tags")).toString();
    p.tagsArtist = o.value(QStringLiteral("tagsArtist")).toString();
    p.tagsCharacter = o.value(QStringLiteral("tagsCharacter")).toString();
    p.tagsCopyright = o.value(QStringLiteral("tagsCopyright")).toString();
    p.tagsGeneral = o.value(QStringLiteral("tagsGeneral")).toString();
    p.tagsMeta = o.value(QStringLiteral("tagsMeta")).toString();
    p.fileUrl = o.value(QStringLiteral("fileUrl")).toString();
    p.sampleUrl = o.value(QStringLiteral("sampleUrl")).toString();
    p.previewUrl = o.value(QStringLiteral("previewUrl")).toString();
    p.postUrl = o.value(QStringLiteral("postUrl")).toString();
    p.width = o.value(QStringLiteral("width")).toInt();
    p.height = o.value(QStringLiteral("height")).toInt();
    p.untyped = o.value(QStringLiteral("untyped")).toString();
    const QJsonObject custom = o.value(QStringLiteral("customTags")).toObject();
    for (auto it = custom.begin(); it != custom.end(); ++it) {
        QStringList tags;
        for (const QJsonValue &t : it.value().toArray()) {
            if (t.isString())
                tags.append(t.toString());
        }
        if (!tags.isEmpty())
            p.customTags.insert(it.key(), tags);
    }
    p.hasMeta = true;
    return p;
}

QJsonObject exportJson(const AppSettings &s, const QVector<Post> &favs) {
    QJsonObject o;
    o[QStringLiteral("app")] = QStringLiteral("box");
    o[QStringLiteral("format")] = 1;
    QJsonObject browse;
    browse[QStringLiteral("mode")] = s.browseMode;
    browse[QStringLiteral("defaultSource")] = s.defaultSource;
    browse[QStringLiteral("defaultLocalRoot")] = s.defaultLocalRoot;
    browse[QStringLiteral("sites")] = strList(s.browseSites);
    browse[QStringLiteral("limit")] = s.browseLimit;
    browse[QStringLiteral("wallAutoPopup")] = s.wallAutoPopup;
    o[QStringLiteral("browse")] = browse;
    QJsonObject fav;
    fav[QStringLiteral("autoDownload")] = s.favAutoDownload;
    fav[QStringLiteral("autoFav")] = s.favAutoFav;
    fav[QStringLiteral("unfavDeletesFile")] = s.unfavDeletesFile;
    fav[QStringLiteral("deleteUnfavs")] = s.deleteUnfavs;
    fav[QStringLiteral("tags")] = strList(s.favTags);
    o[QStringLiteral("fav")] = fav;
    QJsonObject filter;
    filter[QStringLiteral("blacklist")] = strList(s.blacklist);
    filter[QStringLiteral("hideAi")] = s.hideAi;
    o[QStringLiteral("filter")] = filter;
    QJsonArray boorus;
    for (const BooruSite &b : s.boorus) {
        if (b.key.trimmed().isEmpty())
            continue;
        boorus.append(booruToJson(b));
    }
    o[QStringLiteral("boorus")] = boorus;
    QJsonArray dis;
    for (const QString &d : s.disabledBuckets)
        dis.append(d);
    o[QStringLiteral("disabledBuckets")] = dis;
    QJsonObject manual;
    for (auto it = s.manualTagTypes.begin(); it != s.manualTagTypes.end();
         ++it)
        manual.insert(it.key(), it.value());
    o[QStringLiteral("manualTagTypes")] = manual;
    QJsonObject customBuckets;
    for (auto it = s.customBucketMap.begin(); it != s.customBucketMap.end();
         ++it)
        customBuckets.insert(it.key(), it.value());
    o[QStringLiteral("customBuckets")] = customBuckets;
    o[QStringLiteral("tagCategoryMerges")] =
        strList(TagCategories::toLines(s.tagCategoryMerges));
    o[QStringLiteral("customTagCategories")] = strList(s.customTagCategories);
    QStringList customPairs;
    for (auto it = s.tagCustomCategories.begin();
         it != s.tagCustomCategories.end(); ++it)
        customPairs << it.key() + u'=' + it.value();
    o[QStringLiteral("tagCustomCategories")] = strList(customPairs);
    o[QStringLiteral("explicitTags")] = strList(s.explicitTags);
    QJsonObject theme;
    theme[QStringLiteral("mode")] = s.themeMode;
    theme[QStringLiteral("accent")] = s.accent;
    o[QStringLiteral("theme")] = theme;
    QJsonObject ugoira;
    ugoira[QStringLiteral("format")] = s.ugoiraFormat;
    ugoira[QStringLiteral("frameDelayMs")] = s.ugoiraFrameDelayMs;
    o[QStringLiteral("ugoira")] = ugoira;
    QJsonObject cache;
    cache[QStringLiteral("dir")] = s.cacheDir;
    cache[QStringLiteral("limitMB")] = s.cacheLimitMB;
    cache[QStringLiteral("favs")] = s.cacheFavs;
    o[QStringLiteral("cache")] = cache;
    o[QStringLiteral("tabsDefault")] = s.tabsDefault;
    o[QStringLiteral("homeHiddenButtons")] = strList(s.homeHiddenButtons);
    o[QStringLiteral("hideSidebarInViewer")] = s.hideSidebarInViewer;
    o[QStringLiteral("gridCardRadius")] = s.cardRadius;
    QJsonObject blur;
    blur[QStringLiteral("enabled")] = s.blurMature;
    blur[QStringLiteral("general")] = s.blurGeneral;
    blur[QStringLiteral("explicit")] = s.blurExplicit;
    blur[QStringLiteral("sensitive")] = s.blurSensitive;
    blur[QStringLiteral("questionable")] = s.blurQuestionable;
    blur[QStringLiteral("radius")] = s.blurRadius;
    blur[QStringLiteral("dimAlpha")] = s.blurDim;
    blur[QStringLiteral("revealDelay")] = s.blurRevealDelay;
    blur[QStringLiteral("animate")] = s.blurAnimate;
    blur[QStringLiteral("singleReveal")] = s.blurSingleReveal;
    blur[QStringLiteral("trail")] = s.blurTrail;
    blur[QStringLiteral("gridMode")] = s.blurGridMode;
    o[QStringLiteral("blur")] = blur;
    o[QStringLiteral("language")] = s.language;
    o[QStringLiteral("autoFavicons")] = s.autoFavicons;
    QJsonObject video;
    video[QStringLiteral("muted")] = s.videoMuted;
    video[QStringLiteral("loop")] = s.videoLoop;
    video[QStringLiteral("pitchCompensation")] = s.videoPitch;
    video[QStringLiteral("volume")] = s.volume;
    o[QStringLiteral("video")] = video;
    QJsonObject hydrus;
    hydrus[QStringLiteral("tagLookups")] = s.hydrusTagLookups;
    hydrus[QStringLiteral("tab")] = s.hydrusTab;
    hydrus[QStringLiteral("url")] = s.hydrusUrl;
    hydrus[QStringLiteral("accessKey")] = s.hydrusAccessKey;
    hydrus[QStringLiteral("proxy")] = s.hydrusProxy;
    hydrus[QStringLiteral("mediaDir")] = s.hydrusDir;
    hydrus[QStringLiteral("dbPath")] = s.hydrusDb;
    hydrus[QStringLiteral("minTagPosts")] = s.hydrusMinTagPosts;
    hydrus[QStringLiteral("dropUnknownTags")] = s.hydrusDropUnknownTags;
    o[QStringLiteral("hydrus")] = hydrus;
    QJsonObject genai;
    genai[QStringLiteral("tab")] = s.genaiTab;
    genai[QStringLiteral("mediaDir")] = s.genaiDir;
    genai[QStringLiteral("dbPath")] = s.genaiDb;
    genai[QStringLiteral("extractTags")] = s.genaiExtractTags;
    genai[QStringLiteral("useVocabulary")] = s.genaiUseVocabulary;
    genai[QStringLiteral("reviewImport")] = s.genaiReviewImport;
    o[QStringLiteral("genai")] = genai;
    QJsonObject dedup;
    dedup[QStringLiteral("allowArchiveDelete")] = s.dedupAllowArchiveDelete;
    o[QStringLiteral("dedup")] = dedup;
    QJsonObject classify;
    classify[QStringLiteral("backend")] = s.classifyBackend;
    classify[QStringLiteral("auto")] = s.classifyAuto;
    classify[QStringLiteral("customUrl")] = s.classifyCustomUrl;
    classify[QStringLiteral("customFormat")] = s.classifyCustomFormat;
    o[QStringLiteral("classify")] = classify;
    QJsonObject share;
    share[QStringLiteral("bind")] = s.shareBind;
    share[QStringLiteral("port")] = s.sharePort;
    share[QStringLiteral("hydrus")] = s.shareHydrus;
    share[QStringLiteral("downloads")] = s.shareDownloads;
    share[QStringLiteral("favourites")] = s.shareFavourites;
    share[QStringLiteral("localFolder")] = s.shareLocalFolder;
    share[QStringLiteral("webUi")] = s.shareWebUi;
    share[QStringLiteral("folders")] = strList(s.shareFolders);
    // Legacy single-folder key (first entry).
    share[QStringLiteral("folder")] = s.shareFolders.value(0);
    o[QStringLiteral("share")] = share;
    o[QStringLiteral("viewerMaxSide")] = s.viewerMaxSide;
    QJsonObject grid;
    grid[QStringLiteral("aspectNum")] = s.aspectNum;
    grid[QStringLiteral("aspectDen")] = s.aspectDen;
    grid[QStringLiteral("boxW")] = s.gridBoxW;
    grid[QStringLiteral("scrollRows")] = s.gridScrollRows;
    o[QStringLiteral("grid")] = grid;
    QJsonArray favList;
    for (const Post &p : favs)
        favList.append(postToJson(p));
    o[QStringLiteral("favourites")] = favList;
    return o;
}

bool importJson(const QJsonObject &o, AppSettings *s, QVector<Post> *favs,
                QString *error) {
    auto fail = [&](const QString &msg) {
        if (error)
            *error = msg;
        return false;
    };
    if (o.value(QStringLiteral("app")).toString() != QStringLiteral("box"))
        return fail(QObject::tr("Not a box settings backup"));
    if (o.value(QStringLiteral("format")).toInt(-1) != 1)
        return fail(QObject::tr("Unsupported backup format"));
    if (!s || !favs)
        return fail(QObject::tr("Internal error"));
    const QJsonObject browse = o.value(QStringLiteral("browse")).toObject();
    if (!browse.value(QStringLiteral("mode")).toString().isEmpty())
        s->browseMode = browse.value(QStringLiteral("mode")).toString();
    if (browse.contains(QStringLiteral("defaultSource")))
        s->defaultSource =
            browse.value(QStringLiteral("defaultSource")).toString();
    if (browse.contains(QStringLiteral("defaultLocalRoot")))
        s->defaultLocalRoot =
            browse.value(QStringLiteral("defaultLocalRoot")).toString();
    if (browse.contains(QStringLiteral("sites")))
        s->browseSites = strList(browse.value(QStringLiteral("sites")));
    if (browse.contains(QStringLiteral("limit")))
        s->browseLimit =
            qBound(10, browse.value(QStringLiteral("limit")).toInt(40), 200);
    if (browse.contains(QStringLiteral("wallAutoPopup")))
        s->wallAutoPopup = browse.value(QStringLiteral("wallAutoPopup")).toBool(true);
    const QJsonObject fav = o.value(QStringLiteral("fav")).toObject();
    if (fav.contains(QStringLiteral("autoDownload")))
        s->favAutoDownload = fav.value(QStringLiteral("autoDownload")).toBool();
    if (fav.contains(QStringLiteral("autoFav")))
        s->favAutoFav = fav.value(QStringLiteral("autoFav")).toBool();
    if (fav.contains(QStringLiteral("unfavDeletesFile")))
        s->unfavDeletesFile = fav.value(QStringLiteral("unfavDeletesFile")).toBool();
    if (fav.contains(QStringLiteral("deleteUnfavs")))
        s->deleteUnfavs = fav.value(QStringLiteral("deleteUnfavs")).toBool();
    if (fav.contains(QStringLiteral("tags")))
        s->favTags = strList(fav.value(QStringLiteral("tags")));
    const QJsonObject filter = o.value(QStringLiteral("filter")).toObject();
    if (filter.contains(QStringLiteral("blacklist")))
        s->blacklist = normalizeExplicitTags(
            strList(filter.value(QStringLiteral("blacklist"))));
    if (filter.contains(QStringLiteral("hideAi")))
        s->hideAi = filter.value(QStringLiteral("hideAi")).toBool();
    if (o.contains(QStringLiteral("boorus"))) {
        for (const QJsonValue &v : o.value(QStringLiteral("boorus")).toArray()) {
            if (!v.isObject())
                continue;
            const BooruSite b = booruFromJson(v.toObject());
            if (b.key.trimmed().isEmpty())
                continue;
            bool replaced = false;
            for (BooruSite &live : s->boorus) {
                if (live.key == b.key) {
                    live = b;
                    replaced = true;
                    break;
                }
            }
            if (!replaced)
                s->boorus.append(b);
        }
    }
    if (o.contains(QStringLiteral("disabledBuckets"))) {
        s->disabledBuckets.clear();
        for (const QString &d : strList(o.value(QStringLiteral("disabledBuckets")))) {
            if (!d.trimmed().isEmpty())
                s->disabledBuckets.insert(d.trimmed().toLower());
        }
    }
    if (o.contains(QStringLiteral("manualTagTypes"))) {
        QStringList raw;
        const QJsonObject manual = o.value(QStringLiteral("manualTagTypes")).toObject();
        for (auto it = manual.begin(); it != manual.end(); ++it) {
            if (it.value().isString())
                raw.append(it.key() + QStringLiteral("=") + it.value().toString());
        }
        s->manualTagTypes = TagTypes::normalizeTagOverrides(raw);
    }
    if (o.contains(QStringLiteral("customBuckets"))) {
        QStringList raw;
        const QJsonObject buckets = o.value(QStringLiteral("customBuckets")).toObject();
        for (auto it = buckets.begin(); it != buckets.end(); ++it) {
            if (it.value().isString())
                raw.append(it.key() + QStringLiteral("=") + it.value().toString());
        }
        s->customBucketMap = TagTypes::normalizeTagOverrides(raw);
    }
    if (o.contains(QStringLiteral("tagCategoryMerges")))
        s->tagCategoryMerges = TagCategories::fromLines(
            strList(o.value(QStringLiteral("tagCategoryMerges"))));
    if (o.contains(QStringLiteral("customTagCategories"))) {
        s->customTagCategories.clear();
        for (const QString &cat :
             strList(o.value(QStringLiteral("customTagCategories")))) {
            const QString t = cat.trimmed();
            if (!t.isEmpty() && !s->customTagCategories.contains(t))
                s->customTagCategories << t;
        }
    }
    if (o.contains(QStringLiteral("tagCustomCategories"))) {
        s->tagCustomCategories.clear();
        for (const QString &line :
             strList(o.value(QStringLiteral("tagCustomCategories")))) {
            const qsizetype eq = line.indexOf(u'=');
            if (eq <= 0)
                continue;
            const QString tag = line.left(eq).trimmed().toLower();
            const QString cat = line.mid(eq + 1).trimmed();
            if (!tag.isEmpty() && !cat.isEmpty())
                s->tagCustomCategories.insert(tag, cat);
        }
    }
    if (o.contains(QStringLiteral("explicitTags")))
        s->explicitTags =
            normalizeExplicitTags(strList(o.value(QStringLiteral("explicitTags"))));
    const QJsonObject theme = o.value(QStringLiteral("theme")).toObject();
    if (!theme.value(QStringLiteral("mode")).toString().isEmpty())
        s->themeMode = theme.value(QStringLiteral("mode")).toString();
    if (!theme.value(QStringLiteral("accent")).toString().isEmpty())
        s->accent = theme.value(QStringLiteral("accent")).toString();
    const QJsonObject ugoira = o.value(QStringLiteral("ugoira")).toObject();
    const QString uf = ugoira.value(QStringLiteral("format")).toString();
    if (uf == QStringLiteral("webp") || uf == QStringLiteral("jxl") ||
        uf == QStringLiteral("zip"))
        s->ugoiraFormat = uf;
    if (ugoira.contains(QStringLiteral("frameDelayMs")))
        s->ugoiraFrameDelayMs = qBound(
            20, ugoira.value(QStringLiteral("frameDelayMs")).toInt(100), 2000);
    if (!o.value(QStringLiteral("tabsDefault")).toString().isEmpty())
        s->tabsDefault = o.value(QStringLiteral("tabsDefault")).toString();
    if (o.contains(QStringLiteral("homeHiddenButtons")))
        s->homeHiddenButtons =
            strList(o.value(QStringLiteral("homeHiddenButtons")));
    if (o.contains(QStringLiteral("hideSidebarInViewer")))
        s->hideSidebarInViewer =
            o.value(QStringLiteral("hideSidebarInViewer")).toBool();
    if (o.contains(QStringLiteral("gridCardRadius")))
        s->cardRadius =
            qBound(0, o.value(QStringLiteral("gridCardRadius")).toInt(6), 32);
    const QJsonObject blur = o.value(QStringLiteral("blur")).toObject();
    if (blur.contains(QStringLiteral("enabled")))
        s->blurMature = blur.value(QStringLiteral("enabled")).toBool();
    if (blur.contains(QStringLiteral("general")))
        s->blurGeneral = blur.value(QStringLiteral("general")).toBool();
    if (blur.contains(QStringLiteral("explicit")))
        s->blurExplicit = blur.value(QStringLiteral("explicit")).toBool();
    if (blur.contains(QStringLiteral("sensitive")))
        s->blurSensitive = blur.value(QStringLiteral("sensitive")).toBool();
    if (blur.contains(QStringLiteral("questionable")))
        s->blurQuestionable =
            blur.value(QStringLiteral("questionable")).toBool();
    if (blur.contains(QStringLiteral("radius")))
        s->blurRadius =
            qBound(0.0, blur.value(QStringLiteral("radius")).toDouble(14.0), 64.0);
    else if (blur.contains(QStringLiteral("strength")))
        s->blurRadius = qBound(
            0.0, blur.value(QStringLiteral("strength")).toInt(60) * 0.24, 64.0);
    if (blur.contains(QStringLiteral("dimAlpha")))
        s->blurDim = qBound(
            0, blur.value(QStringLiteral("dimAlpha")).toInt(102), 255);
    else if (blur.contains(QStringLiteral("dim")))
        s->blurDim = qBound(
            0, blur.value(QStringLiteral("dim")).toInt(40) * 255 / 100, 255);
    if (blur.contains(QStringLiteral("revealDelay")))
        s->blurRevealDelay = qBound(
            0, blur.value(QStringLiteral("revealDelay")).toInt(1500), 60000);
    if (blur.contains(QStringLiteral("animate")))
        s->blurAnimate = blur.value(QStringLiteral("animate")).toBool();
    if (blur.contains(QStringLiteral("singleReveal")))
        s->blurSingleReveal =
            blur.value(QStringLiteral("singleReveal")).toBool();
    if (blur.contains(QStringLiteral("trail")))
        s->blurTrail = blur.value(QStringLiteral("trail")).toBool();
    const QString mode = blur.value(QStringLiteral("gridMode")).toString();
    if (mode == QStringLiteral("click") || mode == QStringLiteral("hover"))
        s->blurGridMode = mode;
    const QJsonObject hydrus = o.value(QStringLiteral("hydrus")).toObject();
    // Older exports had a single "enabled" switch for both features.
    const bool legacyHydrus =
        hydrus.value(QStringLiteral("enabled")).toBool();
    if (hydrus.contains(QStringLiteral("tagLookups")))
        s->hydrusTagLookups =
            hydrus.value(QStringLiteral("tagLookups")).toBool();
    else if (hydrus.contains(QStringLiteral("enabled")))
        s->hydrusTagLookups = legacyHydrus;
    if (hydrus.contains(QStringLiteral("tab")))
        s->hydrusTab = hydrus.value(QStringLiteral("tab")).toBool();
    else if (hydrus.contains(QStringLiteral("enabled")))
        s->hydrusTab = legacyHydrus;
    if (hydrus.contains(QStringLiteral("url")))
        s->hydrusUrl = hydrus.value(QStringLiteral("url")).toString();
    if (hydrus.contains(QStringLiteral("accessKey")))
        s->hydrusAccessKey =
            hydrus.value(QStringLiteral("accessKey")).toString();
    if (hydrus.contains(QStringLiteral("proxy")))
        s->hydrusProxy = hydrus.value(QStringLiteral("proxy")).toString();
    if (hydrus.contains(QStringLiteral("mediaDir")))
        s->hydrusDir = hydrus.value(QStringLiteral("mediaDir")).toString();
    if (hydrus.contains(QStringLiteral("dbPath")))
        s->hydrusDb = hydrus.value(QStringLiteral("dbPath")).toString();
    if (hydrus.contains(QStringLiteral("minTagPosts")))
        s->hydrusMinTagPosts = qBound(
            0, hydrus.value(QStringLiteral("minTagPosts")).toInt(10), 1000000);
    if (hydrus.contains(QStringLiteral("dropUnknownTags")))
        s->hydrusDropUnknownTags =
            hydrus.value(QStringLiteral("dropUnknownTags")).toBool();

    const QJsonObject genai = o.value(QStringLiteral("genai")).toObject();
    if (genai.contains(QStringLiteral("tab")))
        s->genaiTab = genai.value(QStringLiteral("tab")).toBool();
    if (genai.contains(QStringLiteral("mediaDir")))
        s->genaiDir = genai.value(QStringLiteral("mediaDir")).toString();
    if (genai.contains(QStringLiteral("dbPath")))
        s->genaiDb = genai.value(QStringLiteral("dbPath")).toString();
    if (genai.contains(QStringLiteral("extractTags")))
        s->genaiExtractTags =
            genai.value(QStringLiteral("extractTags")).toBool();
    if (genai.contains(QStringLiteral("useVocabulary")))
        s->genaiUseVocabulary =
            genai.value(QStringLiteral("useVocabulary")).toBool();
    if (genai.contains(QStringLiteral("reviewImport")))
        s->genaiReviewImport =
            genai.value(QStringLiteral("reviewImport")).toBool();
    const QJsonObject dedup = o.value(QStringLiteral("dedup")).toObject();
    if (dedup.contains(QStringLiteral("allowArchiveDelete")))
        s->dedupAllowArchiveDelete =
            dedup.value(QStringLiteral("allowArchiveDelete")).toBool();
    const QJsonObject classify = o.value(QStringLiteral("classify")).toObject();
    if (!classify.isEmpty()) {
        if (classify.contains(QStringLiteral("backend")))
            s->classifyBackend = classifyBackendKey(
                classify.value(QStringLiteral("backend")).toString());
        if (classify.contains(QStringLiteral("auto")))
            s->classifyAuto =
                classify.value(QStringLiteral("auto")).toBool();
        if (classify.contains(QStringLiteral("customUrl")))
            s->classifyCustomUrl =
                classify.value(QStringLiteral("customUrl")).toString();
        if (classify.contains(QStringLiteral("customFormat")))
            s->classifyCustomFormat =
                classify.value(QStringLiteral("customFormat")).toString() ==
                        QStringLiteral("gelbooru")
                    ? QStringLiteral("gelbooru")
                    : QStringLiteral("danbooru");
    }
    const QJsonObject share = o.value(QStringLiteral("share")).toObject();
    if (share.contains(QStringLiteral("bind")))
        s->shareBind = share.value(QStringLiteral("bind")).toString();
    if (share.contains(QStringLiteral("port")))
        s->sharePort =
            qBound(1, share.value(QStringLiteral("port")).toInt(7071), 65535);
    if (share.contains(QStringLiteral("hydrus")))
        s->shareHydrus = share.value(QStringLiteral("hydrus")).toBool();
    if (share.contains(QStringLiteral("downloads")))
        s->shareDownloads = share.value(QStringLiteral("downloads")).toBool();
    if (share.contains(QStringLiteral("favourites")))
        s->shareFavourites = share.value(QStringLiteral("favourites")).toBool();
    if (share.contains(QStringLiteral("localFolder")))
        s->shareLocalFolder =
            share.value(QStringLiteral("localFolder")).toBool();
    if (share.contains(QStringLiteral("webUi")))
        s->shareWebUi = share.value(QStringLiteral("webUi")).toBool();
    if (share.contains(QStringLiteral("folders"))) {
        QStringList folders;
        for (const QString &f :
             strList(share.value(QStringLiteral("folders")))) {
            const QString t = f.trimmed();
            if (!t.isEmpty() && !folders.contains(t))
                folders << t;
        }
        s->shareFolders = folders;
    }
    if (share.contains(QStringLiteral("folder"))) {
        const QString folder =
            share.value(QStringLiteral("folder")).toString().trimmed();
        if (s->shareFolders.isEmpty() && !folder.isEmpty())
            s->shareFolders << folder;
    }
    s->shareFolder = s->shareFolders.value(0);
    const QJsonObject cache = o.value(QStringLiteral("cache")).toObject();
    if (cache.contains(QStringLiteral("dir")))
        s->cacheDir = cache.value(QStringLiteral("dir")).toString();
    if (cache.contains(QStringLiteral("limitMB")))
        s->cacheLimitMB = qBound(0, cache.value(QStringLiteral("limitMB")).toInt(s->cacheLimitMB), 1048576);
    if (cache.contains(QStringLiteral("favs")))
        s->cacheFavs = cache.value(QStringLiteral("favs")).toBool(s->cacheFavs);
    if (o.contains(QStringLiteral("language")))
        s->language = o.value(QStringLiteral("language")).toString();
    if (o.contains(QStringLiteral("autoFavicons")))
        s->autoFavicons =
            o.value(QStringLiteral("autoFavicons")).toBool();

    const QJsonObject video = o.value(QStringLiteral("video")).toObject();
    if (video.contains(QStringLiteral("muted")))
        s->videoMuted = video.value(QStringLiteral("muted")).toBool();
    if (video.contains(QStringLiteral("loop")))
        s->videoLoop = video.value(QStringLiteral("loop")).toBool();
    if (video.contains(QStringLiteral("pitchCompensation")))
        s->videoPitch = video.value(QStringLiteral("pitchCompensation")).toBool();
    if (video.contains(QStringLiteral("volume")))
        s->volume = qBound(0, video.value(QStringLiteral("volume")).toInt(100), 100);
    if (o.contains(QStringLiteral("viewerMaxSide")))
        s->viewerMaxSide =
            qBound(512, o.value(QStringLiteral("viewerMaxSide")).toInt(2560), 8192);
    const QJsonObject grid = o.value(QStringLiteral("grid")).toObject();
    if (grid.contains(QStringLiteral("aspectNum")) &&
        grid.value(QStringLiteral("aspectNum")).toInt() > 0)
        s->aspectNum = grid.value(QStringLiteral("aspectNum")).toInt();
    if (grid.contains(QStringLiteral("aspectDen")) &&
        grid.value(QStringLiteral("aspectDen")).toInt() > 0)
        s->aspectDen = grid.value(QStringLiteral("aspectDen")).toInt();
    if (grid.contains(QStringLiteral("boxW")))
        s->gridBoxW =
            qBound(96, grid.value(QStringLiteral("boxW")).toInt(184), 384);
    if (grid.contains(QStringLiteral("scrollRows")))
        s->gridScrollRows = qBound(
            0.1, grid.value(QStringLiteral("scrollRows")).toDouble(0.5), 3.0);
    favs->clear();
    for (const QJsonValue &v : o.value(QStringLiteral("favourites")).toArray()) {
        if (!v.isObject())
            continue;
        const Post p = postFromJson(v.toObject());
        if (!p.siteName.isEmpty() || p.id != 0)
            favs->append(p);
    }
    return true;
}
} // namespace SettingsBackup
