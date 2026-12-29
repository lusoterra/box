#include "settings.h"
#include "archiveroots.h"
#include "cachepolicy.h"
#include "migrations/migrations.h"
#include "tagtypes.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>
#include <utility>

static QString s_configDirOverride;
void setConfigDirOverride(const QString &dir) { s_configDirOverride = dir; }
QString effectiveConfigDir() {
    if (!s_configDirOverride.isEmpty()) {
        QString d = s_configDirOverride;
        while (d.endsWith(u'/') && d.size() > 1) d.chop(1);
        return d;
    }
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) +
           QStringLiteral("/box");
}
QString settingsFilePath() {
    return effectiveConfigDir() + QStringLiteral("/settings.ini");
}

QString settingsBackupFilePath() {
    return settingsFilePath() + QStringLiteral(".bak");
}

static QString normalizeDir(QString d) {
    while (d.endsWith(u'/') && d.size() > 1) d.chop(1);
    return d;
}

QString moveConfigFiles(const QString &fromDir, const QString &toDir) {
    const QString from = normalizeDir(fromDir.trimmed());
    const QString to = normalizeDir(toDir.trimmed());
    if (to.isEmpty())
        return QStringLiteral("Destination folder is empty.");
    if (from == to)
        return QString();
    if (!QDir().mkpath(to))
        return QStringLiteral("Cannot create %1.").arg(to);
    for (const QString &n :
         {QStringLiteral("settings.ini"), QStringLiteral("settings.ini.bak"),
          QStringLiteral("boorus.json")}) {
        const QString src = from + u'/' + n;
        if (!QFile::exists(src))
            continue;
        const QString dst = to + u'/' + n;
        if (src == dst)
            continue;
        const QString tmp = dst + QStringLiteral(".move-tmp");
        QFile::remove(tmp);
        if (!QFile::copy(src, tmp))
            return QStringLiteral("Cannot copy %1.").arg(n);
        QFile::remove(dst);
        if (!QFile::rename(tmp, dst)) {
            QFile::remove(tmp);
            return QStringLiteral("Cannot move %1 into place.").arg(n);
        }
    }
    return QString();
}

QString writeConfigStub(const QString &defaultDir, const QString &customDir) {
    const QString dir = normalizeDir(defaultDir.trimmed());
    const QString custom = normalizeDir(customDir.trimmed());
    if (dir.isEmpty() || custom.isEmpty())
        return QStringLiteral("Folder is empty.");
    if (!QDir().mkpath(dir))
        return QStringLiteral("Cannot create %1.").arg(dir);
    const QString path = dir + QStringLiteral("/settings.ini");
    const QString tmp = path + QStringLiteral(".tmp");
    QFile::remove(tmp);
    {
        QSettings c(tmp, QSettings::IniFormat);
        c.setValue(QStringLiteral("app/configDir"), custom);
        c.sync();
    }
    if (!QFile::exists(tmp))
        return QStringLiteral("Cannot write stub.");
    QFile::remove(path);
    if (!QFile::rename(tmp, path))
        return QStringLiteral("Cannot install stub.");
    return QString();
}

void restoreSettingsBackupIfNeeded() {
    const QString path = settingsFilePath();
    const QFileInfo info(path);
    if (info.exists() && info.size() > 0)
        return; // main file intact: nothing to heal
    if (!QFile::exists(settingsBackupFilePath()))
        return; // nothing to restore from
    if (info.exists())
        QFile::remove(path); // truncated/empty husk
    QFile::copy(settingsBackupFilePath(), path);
}

static QString s_cacheDirOverride;
void setAppCacheDirOverride(const QString &dir) { s_cacheDirOverride = dir; }
QString appCacheDir() {
    if (!s_cacheDirOverride.isEmpty())
        return s_cacheDirOverride;
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
}

namespace {
QSettings openSettings() {
    return QSettings(settingsFilePath(), QSettings::IniFormat);
}
QString dragModeKey(DragLinkMode m) {
    switch (m) {
    case DragLinkMode::DirectMedia:
        return QStringLiteral("direct");
    case DragLinkMode::PostPage:
        return QStringLiteral("post");
    case DragLinkMode::Inherit:
        break;
    }
    return QStringLiteral("inherit");
}
DragLinkMode dragModeFromKey(const QString &key, DragLinkMode def) {
    if (key == QStringLiteral("direct"))
        return DragLinkMode::DirectMedia;
    if (key == QStringLiteral("post"))
        return DragLinkMode::PostPage;
    if (key == QStringLiteral("inherit"))
        return DragLinkMode::Inherit;
    return def;
}
} // namespace

AppSettings loadSettings() {
    restoreSettingsBackupIfNeeded();
    AppSettings s;
    QSettings c = openSettings();
    s.indexCache = c.value(QStringLiteral("cache/index"), s.indexCache).toBool();
    s.dedupAllowArchiveDelete =
        c.value(QStringLiteral("dedup/allowArchiveDelete"), false).toBool();
    if (c.contains(QStringLiteral("cache/mode"))) {
        s.cacheMode = MediaCache::modeFromKey(
            c.value(QStringLiteral("cache/mode")).toString(), s.cacheMode);
    } else if (!c.value(QStringLiteral("cache/thumbs"), true).toBool()) {
        // Legacy "thumbnail disk cache" toggle: off meant no media cache.
        s.cacheMode = CacheMode::None;
    }
    if (s.cacheMode == CacheMode::Inherit)
        s.cacheMode = CacheMode::All;
    s.fullCache = c.value(QStringLiteral("cache/full"), s.fullCache).toBool();
    s.dragLinkMode = dragModeFromKey(
        c.value(QStringLiteral("drag/linkMode")).toString(), s.dragLinkMode);
    if (s.dragLinkMode == DragLinkMode::Inherit)
        s.dragLinkMode = DragLinkMode::PostPage;
    s.cacheLimitMB =
        qBound(0, c.value(QStringLiteral("cache/limitMB"), s.cacheLimitMB).toInt(),
               1048576);
    s.cacheDir = c.value(QStringLiteral("cache/dir"), s.cacheDir).toString();
    s.cacheFavs = c.value(QStringLiteral("cache/favs"), s.cacheFavs).toBool();
    s.thumbLongSide = qBound(
        128, c.value(QStringLiteral("cache/thumbSize"), s.thumbLongSide).toInt(),
        1024);
    s.lastRoot = c.value(QStringLiteral("library/root")).toString();
    s.history = c.value(QStringLiteral("library/history")).toStringList();
    s.archives.clear();
    c.beginGroup(QStringLiteral("library/archives"));
    {
        QList<int> order;
        for (const QString &g : c.childGroups()) {
            bool ok = false;
            const int idx = g.toInt(&ok);
            if (ok)
                order << idx;
        }
        std::sort(order.begin(), order.end());
        for (int idx : order) {
            c.beginGroup(QString::number(idx));
            AppSettings::SavedArchive a;
            a.name = c.value(QStringLiteral("name")).toString();
            a.root = c.value(QStringLiteral("root")).toString();
            c.endGroup();
            if (!a.root.trimmed().isEmpty())
                s.archives.append(a);
        }
    }
    c.endGroup();
    s.historyTokens =
        c.value(QStringLiteral("library/historyTokens")).toStringList().mid(0, 200);
    // NOTE: never a group literally named general/General - QSettings
    // reserves General for groupless keys, so that group can neither be
    // written readably nor read back (settings silently reset every
    // launch). app/ holds these instead; General/ is a read fallback
    // for files written before the rename.
    s.restoreSession = c.value(QStringLiteral("app/restoreSession"),
                               c.value(QStringLiteral("General/restoreSession"),
                                       s.restoreSession)).toBool();
    s.language = c.value(QStringLiteral("app/language"),
                         c.value(QStringLiteral("General/language"),
                                 s.language)).toString();
    // Opt-in only: default false keeps a fresh profile offline.
    s.autoFavicons =
        c.value(QStringLiteral("app/autoFavicons"), s.autoFavicons).toBool();
    s.favAutoDownload =
        c.value(QStringLiteral("fav/autoDownload"), s.favAutoDownload).toBool();
    s.favAutoFav = c.value(QStringLiteral("fav/autoFav"), s.favAutoFav).toBool();
    s.unfavDeletesFile =
        c.value(QStringLiteral("fav/unfavDeletesFile"), s.unfavDeletesFile).toBool();
    s.deleteUnfavs =
        c.value(QStringLiteral("fav/deleteUnfavs"), s.deleteUnfavs).toBool();
    s.strayAutoFav =
        c.value(QStringLiteral("stray/autoFav"), s.strayAutoFav).toBool();
    // Older profiles only had hydrus/enabled; it turned on both switches.
    const bool legacyHydrus =
        c.value(QStringLiteral("hydrus/enabled"), false).toBool();
    s.hydrusTagLookups =
        c.value(QStringLiteral("hydrus/tagLookups"), legacyHydrus).toBool();
    s.hydrusTab =
        c.value(QStringLiteral("hydrus/tab"), legacyHydrus).toBool();
    s.hydrusUrl = c.value(QStringLiteral("hydrus/url"), s.hydrusUrl).toString();
    if (s.hydrusUrl.trimmed().isEmpty())
        s.hydrusUrl = QStringLiteral("http://127.0.0.1:45869");
    s.hydrusAccessKey =
        c.value(QStringLiteral("hydrus/accessKey"), s.hydrusAccessKey).toString();
    s.hydrusProxy =
        c.value(QStringLiteral("hydrus/proxy"), s.hydrusProxy).toString();
    s.hydrusDir =
        c.value(QStringLiteral("hydrus/mediaDir"), s.hydrusDir).toString();
    s.hydrusDb = c.value(QStringLiteral("hydrus/dbPath"), s.hydrusDb).toString();
    s.hydrusMinTagPosts =
        qBound(0, c.value(QStringLiteral("hydrus/minTagPosts"),
                          s.hydrusMinTagPosts).toInt(),
               1000000);
    s.hydrusDropUnknownTags =
        c.value(QStringLiteral("hydrus/dropUnknownTags"),
                s.hydrusDropUnknownTags).toBool();
    s.genaiTab =
        c.value(QStringLiteral("genai/tab"), s.genaiTab).toBool();
    s.genaiDir =
        c.value(QStringLiteral("genai/mediaDir"), s.genaiDir).toString();
    s.genaiDb =
        c.value(QStringLiteral("genai/dbPath"), s.genaiDb).toString();
    s.genaiExtractTags =
        c.value(QStringLiteral("genai/extractTags"),
                s.genaiExtractTags).toBool();
    s.genaiUseVocabulary =
        c.value(QStringLiteral("genai/useVocabulary"),
                s.genaiUseVocabulary).toBool();
    s.genaiReviewImport =
        c.value(QStringLiteral("genai/reviewImport"),
                s.genaiReviewImport).toBool();
    s.shareBind =
        c.value(QStringLiteral("share/bind"), s.shareBind).toString();
    s.sharePort =
        qBound(1, c.value(QStringLiteral("share/port"), s.sharePort).toInt(),
               65535);
    s.shareHydrus =
        c.value(QStringLiteral("share/hydrus"), s.shareHydrus).toBool();
    s.shareDownloads =
        c.value(QStringLiteral("share/downloads"), s.shareDownloads).toBool();
    s.shareFavourites =
        c.value(QStringLiteral("share/favourites"), s.shareFavourites).toBool();
    s.shareLocalFolder =
        c.value(QStringLiteral("share/localFolder"), s.shareLocalFolder).toBool();
    s.shareWebUi =
        c.value(QStringLiteral("share/webUi"), s.shareWebUi).toBool();
    s.shareFolders =
        c.value(QStringLiteral("share/folders"), s.shareFolders).toStringList();
    s.shareFolder =
        c.value(QStringLiteral("share/folder"), s.shareFolder).toString();
    // Older configs stored one folder under share/folder.
    if (s.shareFolders.isEmpty() && !s.shareFolder.trimmed().isEmpty())
        s.shareFolders << s.shareFolder;
    QStringList folders;
    for (const QString &f : std::as_const(s.shareFolders)) {
        const QString t = f.trimmed();
        if (!t.isEmpty() && !folders.contains(t))
            folders << t;
    }
    s.shareFolders = folders;
    s.shareFolder = s.shareFolders.value(0);
    if (c.contains(QStringLiteral("filter/blacklist")))
        s.blacklist =
            normalizeExplicitTags(c.value(QStringLiteral("filter/blacklist")).toStringList());
    s.hideAi = c.value(QStringLiteral("filter/hideAi"), s.hideAi).toBool();
    s.wallAutoPopup = c.value(QStringLiteral("filter/wallAutoPopup"), s.wallAutoPopup).toBool();
    s.ugoiraFormat =
        c.value(QStringLiteral("downloads/ugoiraFormat"), s.ugoiraFormat).toString();
    if (s.ugoiraFormat != QStringLiteral("webp") &&
        s.ugoiraFormat != QStringLiteral("jxl") &&
        s.ugoiraFormat != QStringLiteral("zip"))
        s.ugoiraFormat = QStringLiteral("webp");
    s.ugoiraFrameDelayMs =
        qBound(20, c.value(QStringLiteral("downloads/ugoiraDelayMs"),
                           s.ugoiraFrameDelayMs).toInt(),
               2000);
    if (c.contains(QStringLiteral("fav/tags")))
        s.favTags = c.value(QStringLiteral("fav/tags")).toStringList();
    // classify/enabled is the pre-0.12 boolean. When it was on, the old
    // waterfall started with anonymous Danbooru, so migrate to that as an
    // explicit backend; a fresh profile stays off.
    const QString backendRaw =
        c.value(QStringLiteral("classify/backend")).toString();
    const bool legacyEnabled =
        c.value(QStringLiteral("classify/enabled"), false).toBool();
    if (!backendRaw.isEmpty())
        s.classifyBackend = classifyBackendKey(backendRaw);
    else if (legacyEnabled)
        s.classifyBackend = QStringLiteral("danbooru");
    s.classifyAuto =
        c.value(QStringLiteral("classify/auto"),
                backendRaw.isEmpty() ? legacyEnabled : false)
            .toBool();
    s.classifyCustomUrl =
        c.value(QStringLiteral("classify/customUrl"), s.classifyCustomUrl)
            .toString();
    s.classifyCustomFormat =
        c.value(QStringLiteral("classify/customFormat"), s.classifyCustomFormat)
            .toString();
    if (s.classifyCustomFormat != QStringLiteral("gelbooru"))
        s.classifyCustomFormat = QStringLiteral("danbooru");
    if (c.contains(QStringLiteral("tagtypes/manual")))
        s.manualTagTypes = TagTypes::normalizeTagOverrides(
            c.value(QStringLiteral("tagtypes/manual")).toStringList());
    if (c.contains(QStringLiteral("tagtypes/customBuckets")))
        s.customBucketMap = TagTypes::normalizeTagOverrides(
            c.value(QStringLiteral("tagtypes/customBuckets")).toStringList());
    s.tagCategoryMerges = TagCategories::fromLines(
        c.value(QStringLiteral("tagtypes/categoryMerges")).toStringList());
    s.customTagCategories.clear();
    for (const QString &cat :
         c.value(QStringLiteral("tagtypes/customCategories")).toStringList()) {
        const QString t = cat.trimmed();
        if (!t.isEmpty() && !s.customTagCategories.contains(t))
            s.customTagCategories << t;
    }
    s.tagCustomCategories.clear();
    for (const QString &line :
         c.value(QStringLiteral("tagtypes/tagCustomCategories"))
             .toStringList()) {
        const qsizetype eq = line.indexOf(u'=');
        if (eq <= 0)
            continue;
        const QString tag = line.left(eq).trimmed().toLower();
        const QString cat = line.mid(eq + 1).trimmed();
        if (!tag.isEmpty() && !cat.isEmpty())
            s.tagCustomCategories.insert(tag, cat);
    }
    if (c.contains(QStringLiteral("tagtypes/disabledBuckets"))) {
        s.disabledBuckets.clear();
        for (const QString &e :
             c.value(QStringLiteral("tagtypes/disabledBuckets")).toStringList()) {
            const QString t = e.trimmed().toLower();
            if (!t.isEmpty())
                s.disabledBuckets.insert(t);
        }
    }
    s.defaultSource =
        c.value(QStringLiteral("browse/defaultSource"), s.defaultSource)
            .toString();
    if (s.defaultSource != QStringLiteral("browse") &&
        s.defaultSource != QStringLiteral("local") &&
        s.defaultSource != QStringLiteral("hydrus") &&
        s.defaultSource != QStringLiteral("genai"))
        s.defaultSource = QStringLiteral("browse");
    s.defaultLocalRoot =
        c.value(QStringLiteral("browse/defaultLocalRoot"), s.defaultLocalRoot)
            .toString();
    s.browseMode = c.value(QStringLiteral("browse/mode"), s.browseMode).toString();
    if (c.contains(QStringLiteral("browse/sites")))
        s.browseSites = c.value(QStringLiteral("browse/sites")).toStringList();
    s.browseLimit = qBound(10, c.value(QStringLiteral("browse/limit"), s.browseLimit).toInt(), 200);
    s.savedTabs.clear();
    c.beginGroup(QStringLiteral("tabs/saved"));
    QList<int> order;
    for (const QString &g : c.childGroups()) {
        bool numOk = false;
        const int idx = g.toInt(&numOk);
        if (numOk)
            order << idx;
    }
    std::sort(order.begin(), order.end());
    for (int idx : order) {
        c.beginGroup(QString::number(idx));
        AppSettings::SavedTab t;
        t.kind = c.value(QStringLiteral("kind")).toString();
        t.root = c.value(QStringLiteral("root")).toString();
        t.sites = c.value(QStringLiteral("sites")).toStringList();
        t.tags = c.value(QStringLiteral("tags")).toStringList();
        t.query = c.value(QStringLiteral("query")).toString();
        t.rating = c.value(QStringLiteral("rating"), QStringLiteral("all")).toString();
        t.category = c.value(QStringLiteral("category")).toString();
        t.sort = c.value(QStringLiteral("sort"), QStringLiteral("id-desc")).toString();
        t.hydrusOnlyMissing = c.value(QStringLiteral("hydrusOnlyMissing"), false).toBool();
        t.genaiOnlyNoMeta =
            c.value(QStringLiteral("genaiOnlyNoMeta"), false).toBool();
        t.viewerKey = c.value(QStringLiteral("viewerKey")).toString();
        t.scrollRow = c.value(QStringLiteral("scrollRow"), -1).toInt();
        c.endGroup();
        if (!t.kind.isEmpty())
            s.savedTabs.append(t);
        if (s.savedTabs.size() >= 25)
            break;
    }
    c.endGroup();
    s.savedTabCurrent =
        c.value(QStringLiteral("tabs/savedCurrent"), 0).toInt();
    // Last place for the home-page resume button (any tab kind).
    s.hasLastPlace = false;
    if (!c.value(QStringLiteral("last/kind")).toString().isEmpty()) {
        s.hasLastPlace = true;
        s.lastPlace.kind = c.value(QStringLiteral("last/kind")).toString();
        s.lastPlace.root = c.value(QStringLiteral("last/root")).toString();
        s.lastPlace.sites = c.value(QStringLiteral("last/sites")).toStringList();
        s.lastPlace.tags = c.value(QStringLiteral("last/tags")).toStringList();
        s.lastPlace.query = c.value(QStringLiteral("last/query")).toString();
        s.lastPlace.rating =
            c.value(QStringLiteral("last/rating"), QStringLiteral("all")).toString();
        s.lastPlace.category = c.value(QStringLiteral("last/category")).toString();
        s.lastPlace.sort =
            c.value(QStringLiteral("last/sort"), QStringLiteral("id-desc")).toString();
        s.lastPlace.hydrusOnlyMissing =
            c.value(QStringLiteral("last/hydrusOnlyMissing"), false).toBool();
        s.lastPlace.genaiOnlyNoMeta =
            c.value(QStringLiteral("last/genaiOnlyNoMeta"), false).toBool();
        s.lastPlace.viewerKey = c.value(QStringLiteral("last/viewerKey")).toString();
        s.lastPlace.scrollRow = c.value(QStringLiteral("last/scrollRow"), -1).toInt();
    }
    s.downloadDir = c.value(QStringLiteral("downloads/dir")).toString();
    s.globalProxy = c.value(QStringLiteral("network/proxy")).toString();
    s.dataDir = c.value(QStringLiteral("storage/dataDir")).toString();
    s.tabsDefault = c.value(QStringLiteral("startup/defaultTab"), s.tabsDefault).toString();
    if (!c.contains(QStringLiteral("startup/defaultTab")) && s.restoreSession)
        s.tabsDefault = QStringLiteral("last"); // legacy toggle
    s.geometry = c.value(QStringLiteral("window/geometry")).toByteArray();
    s.sideSplitter = c.value(QStringLiteral("window/sideSplitter")).toByteArray();
    s.viewerPanelSplitter =
        c.value(QStringLiteral("viewer/panelSplitter")).toByteArray();
    s.sidebarSingleScroll =
        c.value(QStringLiteral("window/sidebarSingleScroll"), false).toBool();
    s.showLocalFolderInPlusMenu =
        c.value(QStringLiteral("window/showLocalFolderInPlusMenu"), false)
            .toBool();
    s.boorus = loadBoorus(c);
    if (c.contains(QStringLiteral("explicit/tags")))
        s.explicitTags =
            normalizeExplicitTags(c.value(QStringLiteral("explicit/tags")).toStringList());
    s.themeMode = c.value(QStringLiteral("theme/mode"), s.themeMode).toString();
    s.accent = c.value(QStringLiteral("theme/accent"), s.accent).toString();
    s.stylesheet = c.value(QStringLiteral("theme/stylesheet")).toString();
    s.defaultImageViewer =
        c.value(QStringLiteral("app/defaultImageViewer")).toString();
    s.defaultGifViewer =
        c.value(QStringLiteral("app/defaultGifViewer")).toString();
    s.defaultVideoPlayer =
        c.value(QStringLiteral("app/defaultVideoPlayer")).toString();
    s.defaultTextEditor =
        c.value(QStringLiteral("app/defaultTextEditor")).toString();
    s.loopGif = c.value(QStringLiteral("app/loopGif"), true).toBool();
    s.loopVideo = c.value(QStringLiteral("app/loopVideo"), true).toBool();
    s.mascotPath = c.value(QStringLiteral("home/mascot")).toString();
    s.mascotHidden =
        c.value(QStringLiteral("home/mascotHidden"), false).toBool();
    s.mascotOpacity = qBound(
        0.1, c.value(QStringLiteral("home/mascotOpacity"), s.mascotOpacity).toDouble(),
        1.0);
    s.mascotScale = qBound(
        0.1, c.value(QStringLiteral("home/mascotScale"), s.mascotScale).toDouble(),
        2.0);
    s.mascotMargin =
        qBound(0, c.value(QStringLiteral("home/mascotMargin"), s.mascotMargin).toInt(),
               256);
    s.homeHiddenButtons =
        c.value(QStringLiteral("home/hiddenButtons")).toStringList();
    s.aspectNum = c.value(QStringLiteral("grid/aspectNum"), s.aspectNum).toInt();
    s.aspectDen = c.value(QStringLiteral("grid/aspectDen"), s.aspectDen).toInt();
    s.gridBoxW =
        qBound(96, c.value(QStringLiteral("grid/boxW"), s.gridBoxW).toInt(), 384);
    s.cardRadius =
        qBound(0, c.value(QStringLiteral("grid/cardRadius"), s.cardRadius).toInt(),
               32);
    s.gridSnap =
        c.value(QStringLiteral("grid/snap"), s.gridSnap).toBool();
    s.gridStaggered =
        c.value(QStringLiteral("grid/staggered"), s.gridStaggered).toBool();
    s.blurMature =
        c.value(QStringLiteral("blur/enabled"), s.blurMature).toBool();
    s.blurGeneral =
        c.value(QStringLiteral("blur/general"), s.blurGeneral).toBool();
    s.blurExplicit =
        c.value(QStringLiteral("blur/explicit"), s.blurExplicit).toBool();
    s.blurSensitive =
        c.value(QStringLiteral("blur/sensitive"), s.blurSensitive).toBool();
    s.blurQuestionable =
        c.value(QStringLiteral("blur/questionable"), s.blurQuestionable)
            .toBool();
    // Native values: blur radius in px, dim as 0-255 alpha. Older builds
    // stored both as 0-100 percentages; migrate them once.
    if (c.contains(QStringLiteral("blur/radius"))) {
        s.blurRadius = qBound(
            0.0, c.value(QStringLiteral("blur/radius")).toDouble(), 64.0);
    } else if (c.contains(QStringLiteral("blur/strength"))) {
        s.blurRadius = qBound(
            0.0, c.value(QStringLiteral("blur/strength")).toInt() * 0.24, 64.0);
    }
    if (c.contains(QStringLiteral("blur/dimAlpha"))) {
        s.blurDim = qBound(
            0, c.value(QStringLiteral("blur/dimAlpha")).toInt(), 255);
    } else if (c.contains(QStringLiteral("blur/dim"))) {
        s.blurDim = qBound(
            0, c.value(QStringLiteral("blur/dim")).toInt() * 255 / 100, 255);
    }
    s.blurRevealDelay = qBound(
        0, c.value(QStringLiteral("blur/revealDelay"), s.blurRevealDelay).toInt(),
        60000);
    s.blurAnimate =
        c.value(QStringLiteral("blur/animate"), s.blurAnimate).toBool();
    s.blurSingleReveal =
        c.value(QStringLiteral("blur/singleReveal"), s.blurSingleReveal).toBool();
    s.blurTrail =
        c.value(QStringLiteral("blur/trail"), s.blurTrail).toBool();
    s.blurGridMode =
        c.value(QStringLiteral("blur/gridMode"), s.blurGridMode).toString();
    if (s.blurGridMode != QStringLiteral("hover"))
        s.blurGridMode = QStringLiteral("click");
    s.hideSidebarInViewer =
        c.value(QStringLiteral("viewer/hideSidebar"), s.hideSidebarInViewer)
            .toBool();
    s.gridScrollRows = qBound(
        0.1, c.value(QStringLiteral("grid/scrollRows"), s.gridScrollRows).toDouble(),
        3.0);
    if (s.aspectNum < 1 || s.aspectDen < 1) {
        s.aspectNum = 1;
        s.aspectDen = 1;
    }
    s.videoMuted = c.value(QStringLiteral("viewer/muted"), s.videoMuted).toBool();
    s.videoLoop = c.value(QStringLiteral("viewer/loop"), s.videoLoop).toBool();
    s.videoPitch = c.value(QStringLiteral("viewer/pitchCompensation"), true).toBool();
    s.volume = qBound(0, c.value(QStringLiteral("viewer/volume"), s.volume).toInt(), 100);
    s.viewerMaxSide = qBound(
        512, c.value(QStringLiteral("viewer/maxSide"), s.viewerMaxSide).toInt(),
        8192);
    // Saved archives are plain read-only libraries: never let a stale or
    // imported config point one at a managed folder (downloads, Hydrus
    // media/db, data/cache/config) or nest one inside another. Files are
    // untouched; only the convenience entry is dropped.
    const QStringList managed = {
        effectiveDownloadDir(s),
        effectiveHydrusDir(s),
        QFileInfo(effectiveHydrusDbPath(s)).absolutePath(),
        effectiveDataDir(s),
        s.cacheDir.isEmpty() ? appCacheDir() : s.cacheDir,
        effectiveConfigDir(),
    };
    QList<AppSettings::SavedArchive> keptArchives;
    for (const AppSettings::SavedArchive &a : std::as_const(s.archives)) {
        const QString root = a.root.trimmed();
        if (root.isEmpty())
            continue;
        bool bad = false;
        for (const QString &m : managed) {
            if (!m.trimmed().isEmpty() && ArchiveRoots::overlaps(root, m)) {
                bad = true;
                break;
            }
        }
        for (const AppSettings::SavedArchive &b :
             std::as_const(keptArchives)) {
            if (bad)
                break;
            if (ArchiveRoots::overlaps(root, b.root))
                bad = true;
        }
        if (!bad)
            keptArchives.append(a);
    }
    s.archives = keptArchives;
    return s;
}

namespace {
// Full ini content; target file supplied by the caller so saveSettings()
// can stage through a temp file (atomic replace, see below).
void writeSettingsTo(QSettings &c, const AppSettings &s) {
    c.setValue(QStringLiteral("cache/index"), s.indexCache);
    c.setValue(QStringLiteral("dedup/allowArchiveDelete"),
               s.dedupAllowArchiveDelete);
    c.setValue(QStringLiteral("cache/mode"), MediaCache::modeKey(s.cacheMode));
    // Legacy key kept in sync for older builds reading the same ini.
    c.setValue(QStringLiteral("cache/thumbs"),
               s.cacheMode != CacheMode::None);
    c.setValue(QStringLiteral("cache/full"), s.fullCache);
    c.setValue(QStringLiteral("drag/linkMode"), dragModeKey(s.dragLinkMode));
    c.setValue(QStringLiteral("cache/limitMB"), s.cacheLimitMB);
    c.setValue(QStringLiteral("cache/dir"), s.cacheDir);
    c.setValue(QStringLiteral("cache/favs"), s.cacheFavs);
    c.setValue(QStringLiteral("cache/thumbSize"), s.thumbLongSide);
    c.setValue(QStringLiteral("library/root"), s.lastRoot);
    c.setValue(QStringLiteral("library/history"), s.history);
    c.remove(QStringLiteral("library/archives"));
    c.beginGroup(QStringLiteral("library/archives"));
    {
        int n = 0;
        for (const AppSettings::SavedArchive &a : s.archives) {
            if (n >= 50)
                break; // bound ini growth
            c.beginGroup(QString::number(n++));
            c.setValue(QStringLiteral("name"), a.name);
            c.setValue(QStringLiteral("root"), a.root);
            c.endGroup();
        }
    }
    c.endGroup();
    c.setValue(QStringLiteral("library/historyTokens"),
               s.historyTokens.mid(0, 200));
    c.setValue(QStringLiteral("app/restoreSession"), s.restoreSession);
    c.setValue(QStringLiteral("app/language"), s.language);
    c.setValue(QStringLiteral("app/autoFavicons"), s.autoFavicons);
    c.setValue(QStringLiteral("fav/autoDownload"), s.favAutoDownload);
    c.setValue(QStringLiteral("fav/autoFav"), s.favAutoFav);
    c.setValue(QStringLiteral("fav/unfavDeletesFile"), s.unfavDeletesFile);
    c.setValue(QStringLiteral("fav/deleteUnfavs"), s.deleteUnfavs);
    c.setValue(QStringLiteral("stray/autoFav"), s.strayAutoFav);
    c.setValue(QStringLiteral("filter/blacklist"), s.blacklist);
    c.setValue(QStringLiteral("filter/hideAi"), s.hideAi);
    c.setValue(QStringLiteral("filter/wallAutoPopup"), s.wallAutoPopup);
    c.setValue(QStringLiteral("downloads/ugoiraFormat"), s.ugoiraFormat);
    c.setValue(QStringLiteral("downloads/ugoiraDelayMs"), s.ugoiraFrameDelayMs);
    c.setValue(QStringLiteral("fav/tags"), s.favTags);
    c.setValue(QStringLiteral("classify/backend"),
               classifyBackendKey(s.classifyBackend));
    const bool classifyOn = s.classifyAuto &&
                            classifyBackendKey(s.classifyBackend) !=
                                QStringLiteral("off");
    c.setValue(QStringLiteral("classify/auto"), classifyOn);
    // Legacy key for older builds reading the same ini.
    c.setValue(QStringLiteral("classify/enabled"), classifyOn);
    c.setValue(QStringLiteral("classify/customUrl"), s.classifyCustomUrl);
    c.setValue(QStringLiteral("classify/customFormat"), s.classifyCustomFormat);
    c.setValue(QStringLiteral("tagtypes/manual"),
                 TagTypes::serializeTagOverrides(s.manualTagTypes));
    c.setValue(QStringLiteral("tagtypes/customBuckets"),
                 TagTypes::serializeTagOverrides(s.customBucketMap));
    c.setValue(QStringLiteral("tagtypes/categoryMerges"),
               TagCategories::toLines(s.tagCategoryMerges));
    c.setValue(QStringLiteral("tagtypes/customCategories"),
               s.customTagCategories);
    QStringList customPairs;
    for (auto it = s.tagCustomCategories.begin();
         it != s.tagCustomCategories.end(); ++it)
        customPairs << it.key() + u'=' + it.value();
    c.setValue(QStringLiteral("tagtypes/tagCustomCategories"), customPairs);
    c.setValue(QStringLiteral("tagtypes/disabledBuckets"),
               QStringList(s.disabledBuckets.begin(), s.disabledBuckets.end()));
    c.setValue(QStringLiteral("browse/defaultSource"), s.defaultSource);
    c.setValue(QStringLiteral("browse/defaultLocalRoot"), s.defaultLocalRoot);
    c.setValue(QStringLiteral("browse/mode"), s.browseMode);
    c.setValue(QStringLiteral("browse/sites"), s.browseSites);
    c.setValue(QStringLiteral("browse/limit"), s.browseLimit);
    c.remove(QStringLiteral("tabs/saved"));
    c.beginGroup(QStringLiteral("tabs/saved"));
    int n = 0;
    for (const AppSettings::SavedTab &t : s.savedTabs) {
        if (n >= 25)
            break; // bound ini growth
        c.beginGroup(QString::number(n++));
        c.setValue(QStringLiteral("kind"), t.kind);
        c.setValue(QStringLiteral("root"), t.root);
        c.setValue(QStringLiteral("sites"), t.sites);
        c.setValue(QStringLiteral("tags"), t.tags);
        c.setValue(QStringLiteral("query"), t.query);
        c.setValue(QStringLiteral("rating"), t.rating);
        c.setValue(QStringLiteral("category"), t.category);
        c.setValue(QStringLiteral("sort"), t.sort);
        c.setValue(QStringLiteral("hydrusOnlyMissing"), t.hydrusOnlyMissing);
        c.setValue(QStringLiteral("genaiOnlyNoMeta"), t.genaiOnlyNoMeta);
        c.setValue(QStringLiteral("viewerKey"), t.viewerKey);
        c.setValue(QStringLiteral("scrollRow"), t.scrollRow);
        c.endGroup();
    }
    c.endGroup();
    c.setValue(QStringLiteral("tabs/savedCurrent"), s.savedTabCurrent);
    c.remove(QStringLiteral("last"));
    if (s.hasLastPlace && !s.lastPlace.kind.isEmpty()) {
        c.setValue(QStringLiteral("last/kind"), s.lastPlace.kind);
        c.setValue(QStringLiteral("last/root"), s.lastPlace.root);
        c.setValue(QStringLiteral("last/sites"), s.lastPlace.sites);
        c.setValue(QStringLiteral("last/tags"), s.lastPlace.tags);
        c.setValue(QStringLiteral("last/query"), s.lastPlace.query);
        c.setValue(QStringLiteral("last/rating"), s.lastPlace.rating);
        c.setValue(QStringLiteral("last/category"), s.lastPlace.category);
        c.setValue(QStringLiteral("last/sort"), s.lastPlace.sort);
        c.setValue(QStringLiteral("last/hydrusOnlyMissing"),
                   s.lastPlace.hydrusOnlyMissing);
        c.setValue(QStringLiteral("last/genaiOnlyNoMeta"),
                   s.lastPlace.genaiOnlyNoMeta);
        c.setValue(QStringLiteral("last/viewerKey"), s.lastPlace.viewerKey);
        c.setValue(QStringLiteral("last/scrollRow"), s.lastPlace.scrollRow);
    }
    c.setValue(QStringLiteral("downloads/dir"), s.downloadDir);
    c.setValue(QStringLiteral("network/proxy"), s.globalProxy);
    c.setValue(QStringLiteral("hydrus/tagLookups"), s.hydrusTagLookups);
    c.setValue(QStringLiteral("hydrus/tab"), s.hydrusTab);
    c.setValue(QStringLiteral("hydrus/url"), s.hydrusUrl);
    c.setValue(QStringLiteral("hydrus/accessKey"), s.hydrusAccessKey);
    c.setValue(QStringLiteral("hydrus/proxy"), s.hydrusProxy);
    c.setValue(QStringLiteral("hydrus/mediaDir"), s.hydrusDir);
    c.setValue(QStringLiteral("hydrus/dbPath"), s.hydrusDb);
    c.setValue(QStringLiteral("hydrus/minTagPosts"), s.hydrusMinTagPosts);
    c.setValue(QStringLiteral("hydrus/dropUnknownTags"), s.hydrusDropUnknownTags);
    c.setValue(QStringLiteral("genai/tab"), s.genaiTab);
    c.setValue(QStringLiteral("genai/mediaDir"), s.genaiDir);
    c.setValue(QStringLiteral("genai/dbPath"), s.genaiDb);
    c.setValue(QStringLiteral("genai/extractTags"), s.genaiExtractTags);
    c.setValue(QStringLiteral("genai/useVocabulary"), s.genaiUseVocabulary);
    c.setValue(QStringLiteral("genai/reviewImport"), s.genaiReviewImport);
    c.setValue(QStringLiteral("share/bind"), s.shareBind);
    c.setValue(QStringLiteral("share/port"), s.sharePort);
    c.setValue(QStringLiteral("share/hydrus"), s.shareHydrus);
    c.setValue(QStringLiteral("share/downloads"), s.shareDownloads);
    c.setValue(QStringLiteral("share/favourites"), s.shareFavourites);
    c.setValue(QStringLiteral("share/localFolder"), s.shareLocalFolder);
    c.setValue(QStringLiteral("share/webUi"), s.shareWebUi);
    c.setValue(QStringLiteral("share/folders"), s.shareFolders);
    // Keep the older single-folder key in sync for downgrades/imports.
    c.setValue(QStringLiteral("share/folder"), s.shareFolders.value(0));
    c.setValue(QStringLiteral("storage/dataDir"), s.dataDir);
    c.setValue(QStringLiteral("startup/defaultTab"), s.tabsDefault);
    c.setValue(QStringLiteral("window/geometry"), s.geometry);
    c.setValue(QStringLiteral("window/sideSplitter"), s.sideSplitter);
    c.setValue(QStringLiteral("viewer/panelSplitter"), s.viewerPanelSplitter);
    c.setValue(QStringLiteral("window/sidebarSingleScroll"),
               s.sidebarSingleScroll);
    c.setValue(QStringLiteral("window/showLocalFolderInPlusMenu"),
               s.showLocalFolderInPlusMenu);
    saveBoorus(c, s.boorus);
    c.setValue(QStringLiteral("explicit/tags"), s.explicitTags);
    c.setValue(QStringLiteral("theme/mode"), s.themeMode);
    c.setValue(QStringLiteral("theme/accent"), s.accent);
    c.setValue(QStringLiteral("theme/stylesheet"), s.stylesheet);
    c.setValue(QStringLiteral("app/defaultImageViewer"), s.defaultImageViewer);
    c.setValue(QStringLiteral("app/defaultGifViewer"), s.defaultGifViewer);
    c.setValue(QStringLiteral("app/defaultVideoPlayer"), s.defaultVideoPlayer);
    c.setValue(QStringLiteral("app/defaultTextEditor"), s.defaultTextEditor);
    c.setValue(QStringLiteral("app/loopGif"), s.loopGif);
    c.setValue(QStringLiteral("app/loopVideo"), s.loopVideo);
    c.setValue(QStringLiteral("home/mascot"), s.mascotPath);
    c.setValue(QStringLiteral("home/mascotHidden"), s.mascotHidden);
    c.setValue(QStringLiteral("home/mascotOpacity"), s.mascotOpacity);
    c.setValue(QStringLiteral("home/mascotScale"), s.mascotScale);
    c.setValue(QStringLiteral("home/mascotMargin"), s.mascotMargin);
    c.setValue(QStringLiteral("home/hiddenButtons"), s.homeHiddenButtons);
    c.setValue(QStringLiteral("grid/aspectNum"), s.aspectNum);
    c.setValue(QStringLiteral("grid/aspectDen"), s.aspectDen);
    c.setValue(QStringLiteral("grid/boxW"), s.gridBoxW);
    c.setValue(QStringLiteral("grid/cardRadius"), s.cardRadius);
    c.setValue(QStringLiteral("grid/snap"), s.gridSnap);
    c.setValue(QStringLiteral("grid/staggered"), s.gridStaggered);
    c.setValue(QStringLiteral("blur/enabled"), s.blurMature);
    c.setValue(QStringLiteral("blur/general"), s.blurGeneral);
    c.setValue(QStringLiteral("blur/explicit"), s.blurExplicit);
    c.setValue(QStringLiteral("blur/sensitive"), s.blurSensitive);
    c.setValue(QStringLiteral("blur/questionable"), s.blurQuestionable);
    c.setValue(QStringLiteral("blur/radius"), s.blurRadius);
    c.setValue(QStringLiteral("blur/dimAlpha"), s.blurDim);
    c.setValue(QStringLiteral("blur/revealDelay"), s.blurRevealDelay);
    c.setValue(QStringLiteral("blur/animate"), s.blurAnimate);
    c.setValue(QStringLiteral("blur/singleReveal"), s.blurSingleReveal);
    c.setValue(QStringLiteral("blur/trail"), s.blurTrail);
    c.setValue(QStringLiteral("blur/gridMode"), s.blurGridMode);
    c.setValue(QStringLiteral("viewer/hideSidebar"), s.hideSidebarInViewer);
    c.setValue(QStringLiteral("grid/scrollRows"), s.gridScrollRows);
    c.setValue(QStringLiteral("viewer/muted"), s.videoMuted);
    c.setValue(QStringLiteral("viewer/loop"), s.videoLoop);
    c.setValue(QStringLiteral("viewer/pitchCompensation"), s.videoPitch);
    c.setValue(QStringLiteral("viewer/volume"), s.volume);
    c.setValue(QStringLiteral("viewer/maxSide"), s.viewerMaxSide);
    c.remove(QStringLiteral("privacy/paranoia")); // retired: false promise
    c.remove(QStringLiteral("search/history")); // retired: search history removed
    c.sync();
}
} // namespace

void saveSettings(const AppSettings &s) {
    // Atomic replace + last-good backup: stage the full ini to a temp
    // file, then rotate (current -> .bak, temp -> current). The renames
    // are atomic, so a crash can never leave a truncated settings.ini;
    // at worst the main file is missing and loadSettings() heals it
    // from the backup.
    const QString path = settingsFilePath();
    const QString tmp = path + QStringLiteral(".tmp");
    const QString bak = settingsBackupFilePath();
    QFile::remove(tmp);
    {
        QSettings c(tmp, QSettings::IniFormat);
        writeSettingsTo(c, s);
        c.sync();
    }
    if (!QFile::exists(tmp))
        return; // staging failed: leave the current file alone
    QFile::remove(bak);
    if (QFile::exists(path))
        QFile::rename(path, bak);
    QFile::rename(tmp, path);
}

void noteFolderOpened(AppSettings &s, const QString &dir) {
    const QString d = dir.trimmed();
    if (d.isEmpty())
        return;
    s.history.removeAll(d);
    s.history.prepend(d);
    while (s.history.size() > 10)
        s.history.removeLast();
}

void clearIndexCache() {
    QDir(appCacheDir() + QStringLiteral("/roots")).removeRecursively();
}

namespace {
QString booruGroupKey(const QString &key) {
    QString k = key.trimmed();
    k.replace(u'/', u'_');
    return k.isEmpty() ? QStringLiteral("booru") : k;
}
} // namespace

// Configured boorus: order + one group per key. First run seeds the
// presets and folds the legacy per-site credentials/bases into them.
QList<BooruSite> loadBoorus(QSettings &c) {
    // Portable JSON wins when present.
    const QString jsonPath = QFileInfo(settingsFilePath()).absolutePath() +
                            QStringLiteral("/boorus.json");
    if (QFile::exists(jsonPath)) {
        QFile f(jsonPath);
        if (f.open(QIODevice::ReadOnly)) {
            const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
            if (doc.isArray()) {
                QList<BooruSite> out;
                for (const QJsonValue &v : doc.array()) {
                    const QJsonObject o = v.toObject();
                    BooruSite b;
                    b.key = o.value(QStringLiteral("key")).toString();
                    if (b.key.isEmpty())
                        continue;
                    b.label = o.value(QStringLiteral("label")).toString(b.key);
                    b.enabled = o.value(QStringLiteral("enabled")).toBool(true);
                    b.shortName = o.value(QStringLiteral("shortName")).toString();
                    if (b.shortName.isEmpty())
                        b.shortName = RemotePosts::shortFor(b.label);
                    b.badgeColor =
                        o.value(QStringLiteral("badgeColor")).toString(
                            QStringLiteral("#3a7ec2"));
                    b.baseUrl = o.value(QStringLiteral("baseUrl")).toString();
                    b.engine = RemotePosts::engineForKey(
                        o.value(QStringLiteral("engine")).toString(
                            QStringLiteral("danbooru")));
                    b.user = o.value(QStringLiteral("user")).toString();
                    b.secret = o.value(QStringLiteral("secret")).toString();
                    const QJsonValue cookies = o.value(QStringLiteral("cookies"));
                    if (cookies.isArray()) {
                        for (const QJsonValue &cv : cookies.toArray())
                            b.cookies << cv.toString();
                    } else if (cookies.isString() && !cookies.toString().isEmpty())
                        b.cookies << cookies.toString();
                    b.skipAutoClassify =
                        o.value(QStringLiteral("skipAutoClassify")).toBool(false);
                    const QJsonValue db = o.value(QStringLiteral("disabledBuckets"));
                    if (db.isArray())
                        for (const QJsonValue &dv : db.toArray())
                            b.disabledBuckets.insert(dv.toString());
                    b.defaultTags = o.value(QStringLiteral("defaultTags")).toString();
                    b.proxy = o.value(QStringLiteral("proxy")).toString();
                    b.localBlacklist =
                        o.value(QStringLiteral("localBlacklist")).toBool(false);
                    if (o.contains(QStringLiteral("rootIdPosts")))
                        b.rootIdPosts =
                            o.value(QStringLiteral("rootIdPosts")).toBool();
                    else if (b.engine == BooruEngine::Szurubooru)
                        b.rootIdPosts = RemotePosts::isSzuruRootIdHost(
                            QUrl(b.baseUrl).host());
                    b.cacheMode = MediaCache::modeFromKey(
                        o.value(QStringLiteral("cacheMode")).toString(),
                        CacheMode::Inherit);
                    b.dragLinkMode = dragModeFromKey(
                        o.value(QStringLiteral("dragMode")).toString(),
                        DragLinkMode::Inherit);
                    out.append(b);
                }
                if (!out.isEmpty())
                    return out;
            }
        }
    }
    QList<BooruSite> out;
    const QStringList order = c.value(QStringLiteral("boorus/order")).toStringList();
    for (const QString &key : order) {
        if (key.trimmed().isEmpty())
            continue;
        c.beginGroup(QStringLiteral("boorus/") + booruGroupKey(key));
        BooruSite b;
        b.key = key;
        b.label = c.value(QStringLiteral("label"), key).toString();
        b.enabled = c.value(QStringLiteral("enabled"), true).toBool();
        b.shortName = c.value(QStringLiteral("short")).toString();
        if (b.shortName.isEmpty())
            b.shortName = RemotePosts::shortFor(b.label);
        b.badgeColor =
            c.value(QStringLiteral("badgeColor"), QStringLiteral("#3a7ec2"))
                .toString();
        b.baseUrl = c.value(QStringLiteral("base")).toString();
        b.engine = RemotePosts::engineForKey(
            c.value(QStringLiteral("engine"), QStringLiteral("danbooru")).toString());
        b.user = c.value(QStringLiteral("user")).toString();
        b.secret = c.value(QStringLiteral("secret")).toString();
        // Also drops short-lived cf_chl state left by older captures.
        b.cookies = RemotePosts::mergeCookies(
            c.value(QStringLiteral("cookies")).toStringList(), {});
        b.skipAutoClassify =
            c.value(QStringLiteral("skipAutoClassify"), false).toBool();
        b.disabledBuckets.clear();
        for (const QString &bucket : c.value(QStringLiteral("disabledBuckets"))
                                         .toStringList()) {
            const QString t = bucket.trimmed().toLower();
            if (t == QStringLiteral("artist") || t == QStringLiteral("character") ||
                t == QStringLiteral("copyright") || t == QStringLiteral("meta"))
                b.disabledBuckets.insert(t);
        }
        b.defaultTags = c.value(QStringLiteral("tags")).toString();
        b.proxy = c.value(QStringLiteral("proxy")).toString();
        b.localBlacklist =
            c.value(QStringLiteral("localBlacklist"), false).toBool();
        b.cacheMode = MediaCache::modeFromKey(
            c.value(QStringLiteral("cacheMode")).toString(), CacheMode::Inherit);
        b.dragLinkMode = dragModeFromKey(
            c.value(QStringLiteral("dragMode")).toString(),
            DragLinkMode::Inherit);
        if (c.contains(QStringLiteral("rootIdPosts")))
            b.rootIdPosts = c.value(QStringLiteral("rootIdPosts")).toBool();
        else if (b.engine == BooruEngine::Szurubooru)
            b.rootIdPosts = RemotePosts::isSzuruRootIdHost(
                QUrl(b.baseUrl).host());
        c.endGroup();
        out.append(b);
    }
    if (!out.isEmpty())
        return out;
    // First run: seed the presets, folding legacy per-site credentials.
    // The one-time upgrade lives in src/migrations/m_booru_credentials.cpp
    // (the boot runner performs it with progress); this fallback keeps
    // temp-config unit tests seeding identically without the runner.
    if (Migrations::applyLegacyBooruCredentials(c) &&
        !c.value(QStringLiteral("boorus/order")).toStringList().isEmpty())
        return loadBoorus(c);
    // The write failed (read-only config?): serve the presets in memory
    // so first run still works; the next launch retries the migration.
    return RemoteSource::presetBoorus();
}

void saveBoorus(QSettings &c, const QList<BooruSite> &boorus) {
    // Drop groups for removed boorus so deletes persist.
    const QStringList old =
        c.value(QStringLiteral("boorus/order")).toStringList();
    QSet<QString> keep;
    for (const BooruSite &b : boorus)
        keep.insert(b.key);
    for (const QString &key : old) {
        if (!keep.contains(key))
            c.remove(QStringLiteral("boorus/") + booruGroupKey(key));
    }
    QStringList order;
    for (const BooruSite &b : boorus) {
        if (b.key.trimmed().isEmpty())
            continue;
        order << b.key;
        c.beginGroup(QStringLiteral("boorus/") + booruGroupKey(b.key));
        c.setValue(QStringLiteral("label"), b.label);
        c.setValue(QStringLiteral("enabled"), b.enabled);
        c.setValue(QStringLiteral("short"), b.shortName);
        c.setValue(QStringLiteral("badgeColor"), b.badgeColor);
        c.setValue(QStringLiteral("base"), b.baseUrl);
        c.setValue(QStringLiteral("engine"), RemotePosts::engineKey(b.engine));
        c.setValue(QStringLiteral("user"), b.user);
        c.setValue(QStringLiteral("secret"), b.secret);
        c.setValue(QStringLiteral("cookies"), b.cookies);
        c.setValue(QStringLiteral("skipAutoClassify"), b.skipAutoClassify);
        c.setValue(QStringLiteral("disabledBuckets"),
                   QStringList(b.disabledBuckets.begin(), b.disabledBuckets.end()));
        c.setValue(QStringLiteral("tags"), b.defaultTags);
        c.setValue(QStringLiteral("proxy"), b.proxy);
        c.setValue(QStringLiteral("localBlacklist"), b.localBlacklist);
        c.setValue(QStringLiteral("cacheMode"),
                   MediaCache::modeKey(b.cacheMode));
        c.setValue(QStringLiteral("dragMode"), dragModeKey(b.dragLinkMode));
        c.setValue(QStringLiteral("rootIdPosts"), b.rootIdPosts);
        c.endGroup();
    }
    c.setValue(QStringLiteral("boorus/order"), order);
    // Portable JSON copy.
    QJsonArray arr;
    for (const BooruSite &b : boorus) {
        if (b.key.trimmed().isEmpty())
            continue;
        QJsonObject o;
        o[QStringLiteral("key")] = b.key;
        o[QStringLiteral("label")] = b.label;
        o[QStringLiteral("enabled")] = b.enabled;
        o[QStringLiteral("shortName")] = b.shortName;
        o[QStringLiteral("badgeColor")] = b.badgeColor;
        o[QStringLiteral("baseUrl")] = b.baseUrl;
        o[QStringLiteral("engine")] = RemotePosts::engineKey(b.engine);
        o[QStringLiteral("user")] = b.user;
        o[QStringLiteral("secret")] = b.secret;
        QJsonArray cookies;
        for (const QString &ck : b.cookies)
            cookies.append(ck);
        o[QStringLiteral("cookies")] = cookies;
        o[QStringLiteral("skipAutoClassify")] = b.skipAutoClassify;
        QJsonArray db;
        for (const QString &d : b.disabledBuckets)
            db.append(d);
        o[QStringLiteral("disabledBuckets")] = db;
        o[QStringLiteral("defaultTags")] = b.defaultTags;
        o[QStringLiteral("proxy")] = b.proxy;
        o[QStringLiteral("localBlacklist")] = b.localBlacklist;
    o[QStringLiteral("rootIdPosts")] = b.rootIdPosts;
        o[QStringLiteral("cacheMode")] = MediaCache::modeKey(b.cacheMode);
        o[QStringLiteral("dragMode")] = dragModeKey(b.dragLinkMode);
        arr.append(o);
    }
    QFile jf(QFileInfo(settingsFilePath()).absolutePath() +
             QStringLiteral("/boorus.json"));
    if (jf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        jf.write(QJsonDocument(arr).toJson(QJsonDocument::Indented));
        jf.close();
    }
}
