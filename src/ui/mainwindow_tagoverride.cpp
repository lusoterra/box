#include "mainwindow.h"

#include "explicittags.h"
#include "downloadmanager.h"
#include "hydrusdialog.h"
#include "hydrusstore.h"
#include "losnimport.h"
#include "metaparser.h"
#include "remotesource.h"
#include "sidecarrefresh.h"
#include "tagoverride.h"
#include "uicons.h"
#include "viewerpage.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QSaveFile>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QMap>
#include <QMenu>

namespace {
QString syncCanon(const QString &path) {
    if (path.isEmpty())
        return {};
    const QFileInfo fi(path);
    const QString c = fi.canonicalFilePath();
    return c.isEmpty() ? fi.absoluteFilePath() : c;
}

QString syncMd5Hex(QString m) {
    m = m.trimmed().toLower();
    if (m.size() != 32)
        return {};
    for (const QChar c : m) {
        const ushort u = c.unicode();
        if (!((u >= u'0' && u <= u'9') || (u >= u'a' && u <= u'f')))
            return {};
    }
    return m;
}

QString syncMd5For(const Post &p) {
    if (const QString m = syncMd5Hex(p.md5); !m.isEmpty())
        return m;
    for (const char *key : {"md5", "checksumMD5"}) {
        if (const QString m = syncMd5Hex(
                p.rawJson.value(QLatin1String(key)).toString());
            !m.isEmpty())
            return m;
    }
    if (!p.fileUrl.isEmpty()) {
        if (const QString m = syncMd5Hex(LosnImport::md5FromFileUrl(p.fileUrl));
            !m.isEmpty())
            return m;
    }
    const QString stem = QFileInfo(p.absFile).completeBaseName();
    const qsizetype cut = stem.lastIndexOf(u'_');
    if (cut > 0 && cut + 1 < stem.size()) {
        if (const QString m = syncMd5Hex(stem.mid(cut + 1)); !m.isEmpty())
            return m;
    }
    return {};
}

QString syncSiteKey(const Post &p) {
    if (!p.siteKey.isEmpty())
        return p.siteKey;
    if (const BooruSite *e = RemotePosts::entryForPost(p))
        return e->key;
    if (!p.siteName.isEmpty()) {
        if (const QString k = RemotePosts::keyForLabel(p.siteName); !k.isEmpty())
            return k;
    }
    if (!p.category.isEmpty()) {
        if (const QString k = RemotePosts::keyForLabel(p.category); !k.isEmpty())
            return k;
        if (const BooruSite *e =
                RemotePosts::entryForHost(p.category.toLower()))
            return e->key;
    }
    if (!p.absFile.isEmpty()) {
        const QString dir = QFileInfo(p.absFile).dir().dirName();
        if (!dir.isEmpty()) {
            if (const QString k = RemotePosts::keyForLabel(dir); !k.isEmpty())
                return k;
            if (const BooruSite *e =
                    RemotePosts::entryForHost(dir.toLower()))
                return e->key;
        }
    }
    if (!p.siteName.isEmpty())
        return p.siteName.trimmed().toLower();
    if (!p.category.isEmpty())
        return p.category.trimmed().toLower();
    return {};
}
} // namespace

QStringList postSyncKeys(const Post &post) {
    QStringList keys;
    auto add = [&keys](const QString &k) {
        if (!k.isEmpty() && !keys.contains(k))
            keys.append(k);
    };
    if (!post.absFile.isEmpty())
        add(QStringLiteral("path:") + syncCanon(post.absFile));
    if (const QString url = FavDb::normalizedPostUrl(post.postUrl);
        !url.isEmpty())
        add(QStringLiteral("url:") + url);
    if (const QString md5 = syncMd5For(post); !md5.isEmpty())
        add(QStringLiteral("md5:") + md5);
    if (post.id > 0) {
        const QString site = syncSiteKey(post);
        if (!site.isEmpty())
            add(QStringLiteral("id:") + site + u'#' +
                QString::number(post.id));
        if (RemotePosts::isHttpUrl(post.postUrl)) {
            QString host = QUrl(post.postUrl).host().toLower();
            if (host.startsWith(QStringLiteral("www.")))
                host = host.mid(4);
            if (!host.isEmpty())
                add(QStringLiteral("idh:") + host + u'#' +
                    QString::number(post.id));
        }
    }
    return keys;
}

QString MainWindow::localMediaForPost(const Post &post) {
    auto existing = [](const QString &path) {
        if (path.isEmpty())
            return QString();
        const QFileInfo fi(path);
        if (!fi.isFile())
            return QString();
        const QString c = fi.canonicalFilePath();
        return c.isEmpty() ? fi.absoluteFilePath() : c;
    };
    if (const QString p = existing(post.absFile); !p.isEmpty())
        return p;
    if (m_favDb.isOpen()) {
        const auto paths = m_favDb.mediaPaths();
        const QString linked = paths.value(favIdentity(post));
        if (const QString p = existing(linked); !p.isEmpty())
            return p;
    }
    // Fallback for favourites whose DB link drifted or never got written:
    // identify the downloaded file by content hash or planned filename.
    QString found;
    const QString md5 = syncMd5For(post);
    if (!md5.isEmpty()) {
        const auto &idx = downloadDiskIndex();
        if (const QString p = idx.md5Paths.value(md5); !p.isEmpty())
            found = existing(p);
    }
    if (found.isEmpty()) {
        const QString root = effectiveDownloadDir(m_settings);
        const QList<DownloadJob> jobs = DownloadManager::plan({post}, root);
        const auto &idx = downloadDiskIndex();
        for (const DownloadJob &job : jobs) {
            if (const QString p = existing(job.filePath); !p.isEmpty()) {
                found = p;
                break;
            }
            const QString stem = QFileInfo(job.filePath).completeBaseName();
            if (const QString p = existing(idx.stemPaths.value(stem));
                !p.isEmpty()) {
                found = p;
                break;
            }
        }
    }
    if (found.isEmpty()) {
        // Last resort for unlinked rows already loaded in another view:
        // match the download card by post URL / hash / site+id.
        const QStringList want = postSyncKeys(post);
        auto scanRows = [&](const QVector<Post> &rows) -> QString {
            if (want.isEmpty())
                return {};
            for (const Post &cand : rows) {
                if (cand.absFile.isEmpty())
                    continue;
                bool hit = false;
                for (const QString &k : postSyncKeys(cand)) {
                    if (want.contains(k)) {
                        hit = true;
                        break;
                    }
                }
                if (hit) {
                    if (const QString p = existing(cand.absFile);
                        !p.isEmpty())
                        return p;
                }
            }
            return {};
        };
        found = scanRows(m_current);
        if (found.isEmpty())
            found = scanRows(m_allPosts);
        for (int i = 0; found.isEmpty() && i < m_tabs.size(); ++i) {
            if (!m_tabs.at(i)->isFavourites)
                found = scanRows(m_tabs.at(i)->browseMerged);
            if (found.isEmpty())
                found = scanRows(m_tabs.at(i)->localPosts);
        }
        if (found.isEmpty())
            found = scanRows(m_index.posts());
    }
    if (!found.isEmpty() && m_favDb.isOpen()) {
        const auto [site, pid] = favIdentity(post);
        if (m_favDb.isFavourite(site, pid)) {
            const QString current = m_favDb.mediaPaths().value({site, pid});
            if (existing(current).isEmpty())
                m_favDb.setLocalPath(site, pid, found);
        }
    }
    return found;
}

bool MainWindow::postHasHydrusOverrideTarget(const Post &post, bool *readOnly) {
    if (readOnly)
        *readOnly = false;
    if (!m_settings.hydrusTagLookups)
        return false;
    const QString media = localMediaForPost(post);
    if (media.isEmpty())
        return false;
    const QString sidecar = localSidecarPath(media);
    if (sidecar.isEmpty())
        return false;
    if (refuseArchiveWrite(sidecar, effectiveDownloadDir(m_settings))) {
        if (readOnly)
            *readOnly = true;
        return false;
    }
    return true;
}

bool MainWindow::postHasBooruRefreshTarget(const Post &post, bool *readOnly) {
    if (readOnly)
        *readOnly = false;
    const QString media = localMediaForPost(post);
    if (!media.isEmpty()) {
        const QString sidecar = localSidecarPath(media);
        if (sidecar.isEmpty())
            return false;
        if (refuseArchiveWrite(sidecar, effectiveDownloadDir(m_settings))) {
            if (readOnly)
                *readOnly = true;
            return false;
        }
        if (resolveRefreshTarget(post).valid())
            return true;
        if (post.id > 0 && RemotePosts::entryForPost(post))
            return true;
        return false;
    }
    return post.isRemote && resolveRefreshTarget(post).valid();
}

static bool askReplaceRatings(QWidget *parent, const QVector<Post> &targets,
                              bool *replace) {
    if (replace)
        *replace = false;
    int overridden = 0;
    for (const Post &p : targets)
        if (p.ratingOverridden)
            ++overridden;
    if (overridden == 0)
        return true;
    QMessageBox box(parent);
    box.setWindowTitle(QObject::tr("Rating overrides"));
    box.setText(QObject::tr("%1 post(s) have a manual rating override.")
                    .arg(overridden));
    box.setInformativeText(
        QObject::tr("Keep the manual ratings, or let the new tags/source "
                    "replace them?"));
    QPushButton *keep =
        box.addButton(QObject::tr("Keep overrides"), QMessageBox::AcceptRole);
    QPushButton *rep = box.addButton(QObject::tr("Replace ratings"),
                                     QMessageBox::DestructiveRole);
    QPushButton *cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(keep);
    box.exec();
    if (box.clickedButton() == cancel)
        return false;
    if (replace)
        *replace = box.clickedButton() == rep;
    return true;
}

void MainWindow::overrideTagsFromHydrus(const QVector<Post> &targets) {
    if (targets.isEmpty())
        return;
    if (m_tagOverrideFetch || !m_tagOverrideJobs.isEmpty()) {
        statusBar()->showMessage(
            tr("A Hydrus tag override is already running"), 4000);
        return;
    }
    if (!m_settings.hydrusTagLookups) {
        statusBar()->showMessage(
            tr("Enable Hydrus tag lookups in Preferences → Hydrus first"),
            6000);
        return;
    }
    QVector<TagOverrideJob> jobs;
    int skipped = 0;
    for (const Post &p : targets) {
        const QString media = localMediaForPost(p);
        if (media.isEmpty()) {
            ++skipped;
            continue;
        }
        const QString sidecar = localSidecarPath(media);
        if (sidecar.isEmpty() ||
            refuseArchiveWrite(sidecar, effectiveDownloadDir(m_settings))) {
            ++skipped;
            continue;
        }
        jobs.append({p, media, sidecar});
    }
    if (jobs.isEmpty()) {
        statusBar()->showMessage(
            tr("No writable downloaded sidecars in the selection"), 6000);
        return;
    }
    bool replaceRatings = false;
    if (!askReplaceRatings(this, targets, &replaceRatings))
        return;
    for (TagOverrideJob &job : jobs)
        job.post.ratingOverridden = replaceRatings;
    m_tagOverrideJobs = jobs;
    m_tagOverrideWritten.clear();
    m_tagOverrideTotal = static_cast<int>(jobs.size());
    m_tagOverrideDone = 0;
    m_tagOverrideOk = 0;
    m_tagOverrideMissing = 0;
    m_tagOverrideErrors = 0;
    m_tagOverrideSkipped = skipped;
    startNextTagOverrideJob();
}

void MainWindow::startNextTagOverrideJob() {
    if (m_tagOverrideJobs.isEmpty()) {
        finishTagOverrides();
        return;
    }
    const TagOverrideJob job = m_tagOverrideJobs.takeFirst();
    auto *fetch = new HydrusFetch(hydrusConfigFromSettings(m_settings), this,
                                  HydrusFetch::Fallback::Silent, this);
    m_tagOverrideFetch = fetch;
    statusBar()->showMessage(
        tr("Querying Hydrus tags… %1 / %2")
            .arg(m_tagOverrideDone + 1)
            .arg(m_tagOverrideTotal),
        0);
    connect(fetch, &HydrusFetch::found, this,
            [this, job](const Hydrus::FileTags &file, Hydrus::HashKind) {
                const Hydrus::CategorizedTags cats = Hydrus::categorize(
                    HydrusStore::normalizeTags(file.tags));
                const QJsonObject ov = TagOverride::buildTags(
                    cats.artist, cats.character, cats.copyright, cats.general,
                    cats.meta);
                QString err;
                const QJsonObject updated = TagOverride::writeTagsToSidecar(
                    job.sidecar, ov, job.post.ratingOverridden, &err);
                if (updated.isEmpty()) {
                    ++m_tagOverrideErrors;
                } else {
                    // The scan cache fingerprints sidecar mtime/size, so the
                    // next rescan sees the override without touching media.
                    m_tagOverrideWritten.append({job.mediaPath, updated});
                    ++m_tagOverrideOk;
                }
            });
    connect(fetch, &HydrusFetch::notFound, this,
            [this] { ++m_tagOverrideMissing; });
    connect(fetch, &HydrusFetch::error, this,
            [this](const QString &) { ++m_tagOverrideErrors; });
    connect(fetch, &HydrusFetch::finished, this, [this] {
        ++m_tagOverrideDone;
        if (m_tagOverrideFetch) {
            m_tagOverrideFetch->deleteLater();
            m_tagOverrideFetch = nullptr;
        }
        QTimer::singleShot(0, this, [this] { startNextTagOverrideJob(); });
    });
    fetch->startFile(job.mediaPath);
}

void MainWindow::finishTagOverrides() {
    if (!m_tagOverrideWritten.isEmpty())
        applyStrayTagUpdates(m_tagOverrideWritten);
    m_tagOverrideWritten.clear();
    QString msg = tr("Overrode tags from Hydrus for %1 post(s)")
                      .arg(m_tagOverrideOk);
    if (m_tagOverrideMissing > 0)
        msg += tr(", %1 not on Hydrus").arg(m_tagOverrideMissing);
    if (m_tagOverrideErrors > 0)
        msg += tr(", %1 failed").arg(m_tagOverrideErrors);
    if (m_tagOverrideSkipped > 0)
        msg += tr(", %1 skipped").arg(m_tagOverrideSkipped);
    statusBar()->showMessage(msg, 10000);
}

void MainWindow::redownloadTagsFromBooru(const QVector<Post> &targets) {
    if (targets.isEmpty())
        return;
    if (!m_tagBooruActive.isEmpty() || !m_tagBooruPending.isEmpty()) {
        statusBar()->showMessage(
            tr("A booru tag redownload is already running"), 4000);
        return;
    }
    QVector<TagBooruJob> jobs;
    int skipped = 0;
    for (const Post &p : targets) {
        RefreshTarget target = resolveRefreshTarget(p);
        if (!target.valid() && p.id > 0) {
            if (const BooruSite *site = RemotePosts::entryForPost(p)) {
                target.siteKey = site->key;
                target.baseUrl = site->baseUrl;
                target.id = p.id;
                target.creds.user = site->user;
                target.creds.secret = site->secret;
                target.cookies = site->cookies;
                target.proxy = site->proxy;
            }
        }
        if (!target.valid()) {
            ++skipped;
            continue;
        }
        QString media;
        QString sidecar;
        if (const QString m = localMediaForPost(p); !m.isEmpty()) {
            media = m;
            sidecar = localSidecarPath(m);
            if (sidecar.isEmpty() ||
                refuseArchiveWrite(sidecar, effectiveDownloadDir(m_settings))) {
                ++skipped;
                continue;
            }
        } else if (!p.isRemote) {
            ++skipped;
            continue;
        }
        jobs.append({p, target, media, sidecar});
    }
    if (jobs.isEmpty()) {
        statusBar()->showMessage(
            tr("Nothing in the selection can be refreshed from its booru"),
            6000);
        return;
    }
    bool replaceRatings = false;
    if (!askReplaceRatings(this, targets, &replaceRatings))
        return;
    for (TagBooruJob &job : jobs)
        job.clearRating = replaceRatings && job.post.ratingOverridden;
    m_tagBooruPending = jobs;
    m_tagBooruWritten.clear();
    m_tagBooruRemoteUpdates.clear();
    m_tagBooruTotal = static_cast<int>(jobs.size());
    m_tagBooruDone = 0;
    m_tagBooruUpdated = 0;
    m_tagBooruFailed = 0;
    m_tagBooruSkipped = skipped;
    if (m_tagBooruFlights.isEmpty()) {
        for (int i = 0; i < 3; ++i) {
            auto *flight = new PostRefresher(this);
            connect(flight, &PostRefresher::refreshed, this,
                    &MainWindow::onTagBooruRefreshed);
            connect(flight, &PostRefresher::failed, this,
                    &MainWindow::onTagBooruFailed);
            m_tagBooruFlights.append(flight);
        }
    }
    startTagBooruFlights();
}

void MainWindow::startTagBooruFlights() {
    for (PostRefresher *flight : m_tagBooruFlights) {
        if (m_tagBooruPending.isEmpty())
            break;
        bool busy = false;
        // A flight owns at most one request id at a time; ask by matching
        // the flight pointer stashed nowhere: rely on active ids and a
        // small per-flight busy list.
        if (!m_tagBooruActive.isEmpty()) {
            // PostRefresher only keeps one reply; track by storing a marker
            // in the job queue? Simplest: the finished handlers release ids;
            // we keep per-flight ids in the flight's property.
            busy = flight->property("tagBusy").toBool();
        }
        if (busy)
            continue;
        const TagBooruJob job = m_tagBooruPending.takeFirst();
        const qint64 id = m_tagBooruNextId++;
        m_tagBooruActive.insert(id, job);
        flight->setProperty("tagBusy", true);
        statusBar()->showMessage(
            tr("Redownloading booru tags… %1 / %2")
                .arg(m_tagBooruDone + 1)
                .arg(m_tagBooruTotal),
            0);
        flight->refresh(job.target, id);
    }
}

void MainWindow::onTagBooruRefreshed(qint64 reqId, const QJsonObject &raw) {
    auto *flight = qobject_cast<PostRefresher *>(sender());
    if (flight)
        flight->setProperty("tagBusy", false);
    if (!m_tagBooruActive.contains(reqId))
        return;
    const TagBooruJob job = m_tagBooruActive.take(reqId);
    Post fresh = remapFresh(raw, job.target);
    fresh.category = job.post.category;
    fresh.siteKey = job.target.siteKey;
    QStringList siteNames;
    siteNames << job.post.siteName;
    if (const BooruSite *site = RemoteSource::siteFor(job.target.siteKey))
        siteNames << site->label;
    if (fresh.siteName.isEmpty()) {
        if (const BooruSite *site = RemoteSource::siteFor(job.target.siteKey))
            fresh.siteName = site->label;
    }
    if (fresh.siteName.isEmpty())
        fresh.siteName = job.post.siteName;
    ++m_tagBooruDone;
    bool wrote = false;
    if (!job.sidecar.isEmpty()) {
        bool ok = writeRefreshedSidecar(job.sidecar, raw, job.target.siteKey,
                                        /*clearTagOverride=*/true,
                                        job.clearRating);
        if (!ok) {
            // Native engine sidecars outside the patterned shapes
            // (Szuru/Nuuru/Philomena arrays, flat gallery-dl): replace
            // wholesale with the fresh API object, keeping box-owned
            // provenance/notes and (unless asked) the rating override.
            QFile old(job.sidecar);
            QJsonObject prev;
            if (old.open(QIODevice::ReadOnly)) {
                const QJsonDocument d = QJsonDocument::fromJson(old.readAll());
                if (d.isObject())
                    prev = d.object();
            }
            QJsonObject out = raw;
            for (const char *k : {"post_url", "box_notes", "box_notes_at",
                                  "md5"}) {
                const QString key = QString::fromLatin1(k);
                if (!out.contains(key) && prev.contains(key))
                    out[key] = prev.value(key);
            }
            if (!job.clearRating &&
                prev.contains(QStringLiteral("box_rating_override")))
                out[QStringLiteral("box_rating_override")] =
                    prev.value(QStringLiteral("box_rating_override"));
            QSaveFile wf(job.sidecar);
            if (wf.open(QIODevice::WriteOnly)) {
                const QByteArray bytes =
                    QJsonDocument(out).toJson(QJsonDocument::Indented);
                if (wf.write(bytes) == bytes.size() && wf.commit())
                    ok = true;
            }
        }
        if (ok) {
            QFile f(job.sidecar);
            if (f.open(QIODevice::ReadOnly)) {
                const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
                if (doc.isObject()) {
                    m_tagBooruWritten.append({job.mediaPath, doc.object()});
                    // Remote rows for the same post keep any preserved
                    // rating override / inferred rating the sidecar parsed.
                    Post parsed;
                    if (MetaParser::parse(doc.object(), parsed)) {
                        fresh.rating = parsed.rating;
                        fresh.ratingOverridden = parsed.ratingOverridden;
                        fresh.ratingInferred = parsed.ratingInferred;
                    }
                    wrote = true;
                }
            }
        }
    } else {
        wrote = true; // remote-only row: in-memory refresh below
        if (job.post.ratingOverridden && !job.clearRating) {
            fresh.rating = job.post.rating;
            fresh.ratingOverridden = true;
            fresh.ratingInferred = false;
        } else if (job.post.ratingOverridden && job.clearRating &&
                   m_favDb.isOpen()) {
            QHash<QPair<QString, qint64>, QPair<QString, bool>> states;
            const auto [site, pid] = favIdentity(job.post);
            states.insert({site, pid}, {fresh.rating, false});
            m_favDb.setRatingStates(states);
        }
    }
    if (wrote) {
        ++m_tagBooruUpdated;
        // Remote rows for the same post (browse/favourites views) keep the
        // fresh tags too, regardless of whether a sidecar was written.
        for (const QString &siteName : siteNames) {
            if (siteName.isEmpty())
                continue;
            Post orig = job.post;
            orig.siteName = siteName;
            m_tagBooruRemoteUpdates.append({orig, fresh});
            break;
        }
    } else {
        ++m_tagBooruFailed;
    }
    if (m_tagBooruPending.size() + m_tagBooruActive.size() > 0)
        startTagBooruFlights();
    else
        QTimer::singleShot(0, this, [this] { finishTagBooruRefetch(); });
}

void MainWindow::onTagBooruFailed(qint64 reqId, const QString &error) {
    auto *flight = qobject_cast<PostRefresher *>(sender());
    if (flight)
        flight->setProperty("tagBusy", false);
    if (!m_tagBooruActive.contains(reqId))
        return;
    m_tagBooruActive.remove(reqId);
    ++m_tagBooruDone;
    ++m_tagBooruFailed;
    statusBar()->showMessage(tr("Tag redownload failed: %1").arg(error), 6000);
    if (m_tagBooruPending.size() + m_tagBooruActive.size() > 0)
        startTagBooruFlights();
    else
        QTimer::singleShot(0, this, [this] { finishTagBooruRefetch(); });
}

void MainWindow::finishTagBooruRefetch() {
    if (!m_tagBooruWritten.isEmpty())
        applyStrayTagUpdates(m_tagBooruWritten);
    m_tagBooruWritten.clear();
    if (!m_tagBooruRemoteUpdates.isEmpty()) {
        auto replaceIn = [&](QVector<Post> &vec) {
            for (const auto &[orig, merged] : m_tagBooruRemoteUpdates) {
                for (Post &p : vec) {
                    if (p.isRemote && p.id == orig.id &&
                        p.siteName == orig.siteName)
                        p = merged;
                }
            }
        };
        replaceIn(m_current);
        replaceIn(m_allPosts);
        replaceIn(m_browseMerged);
        for (BrowserTab *t : m_tabs)
            replaceIn(t->browseMerged);
        if (m_viewer) {
            // Viewer holds its own vector: patch every refreshed row there.
            for (const auto &[orig, merged] : m_tagBooruRemoteUpdates)
                m_viewer->applyRefreshedPost(merged);
        }
        fillModel();
        rebuildBrowseSidebar();
        updateResultLabel();
        if (m_pages && m_pages->currentIndex() == 1)
            m_viewer->setPosts(m_current);
    }
    m_tagBooruRemoteUpdates.clear();
    QString msg = tr("Redownloaded tags from booru for %1 post(s)")
                      .arg(m_tagBooruUpdated);
    if (m_tagBooruFailed > 0)
        msg += tr(", %1 failed").arg(m_tagBooruFailed);
    if (m_tagBooruSkipped > 0)
        msg += tr(", %1 skipped").arg(m_tagBooruSkipped);
    statusBar()->showMessage(msg, 10000);
}


void MainWindow::addRatingOverrideMenu(QMenu *menu,
                                       const QVector<Post> &targets) {
    if (targets.isEmpty())
        return;
    QMenu *sub = menu->addMenu(UiIcons::icon(QStringLiteral("star")),
                               tr("Override rating"));
    sub->setToolTip(
        tr("Set the content rating for these posts; the override survives "
           "Hydrus and booru refetches"));
    const QList<QPair<QString, QString>> choices = {
        {tr("General"), QStringLiteral("general")},
        {tr("Sensitive"), QStringLiteral("sensitive")},
        {tr("Questionable"), QStringLiteral("questionable")},
        {tr("Explicit"), QStringLiteral("explicit")}};
    const QString first = targets.first().rating.toLower();
    bool allSame = true;
    bool anyOverride = false;
    for (const Post &p : targets) {
        if (p.rating.toLower() != first)
            allSame = false;
        if (p.ratingOverridden)
            anyOverride = true;
    }
    for (const auto &[label, value] : choices) {
        QAction *a = sub->addAction(label);
        a->setCheckable(true);
        a->setChecked(allSame && first == value);
        connect(a, &QAction::triggered, this,
                [this, targets, value] { setPostRatingOverride(targets, value); });
    }
    sub->addSeparator();
    QAction *clear = sub->addAction(tr("Use source rating"));
    clear->setEnabled(anyOverride);
    clear->setToolTip(tr("Remove the manual rating override"));
    connect(clear, &QAction::triggered, this,
            [this, targets] { setPostRatingOverride(targets, QString()); });
}

void MainWindow::setPostRatingOverride(const QVector<Post> &targets,
                                       const QString &rating) {
    if (targets.isEmpty())
        return;
    const bool overridden = !rating.trimmed().isEmpty();
    const QString wanted =
        overridden ? normalizeRating(rating) : QString();
    auto canon = [](const QString &path) {
        const QFileInfo fi(path);
        const QString c = fi.canonicalFilePath();
        return c.isEmpty() ? fi.absoluteFilePath() : c;
    };
    struct State {
        Post post;
        QString media;
        QString finalRating;
        bool overridden = false;
        bool inferred = false;
        bool haveParsed = false;
        QStringList keys;
    };
    QVector<State> states;
    QVector<QPair<QString, QJsonObject>> written;
    const auto dlRoot = effectiveDownloadDir(m_settings);
    const auto favByPath =
        m_favDb.isOpen()
            ? favKeysByPath(m_favDb.localPaths())
            : QHash<QString, QList<QPair<QString, qint64>>>();
    for (const Post &p : targets) {
        State st;
        st.post = p;
        st.media = localMediaForPost(p);
        st.finalRating = overridden ? wanted : p.rating;
        st.overridden = overridden;
        st.keys = postSyncKeys(p);
        if (!st.media.isEmpty()) {
            const QString pk = QStringLiteral("path:") + canon(st.media);
            if (!st.keys.contains(pk))
                st.keys.append(pk);
        }
        const QString sidecar =
            st.media.isEmpty() ? QString() : localSidecarPath(st.media);
        if (!sidecar.isEmpty() && !refuseArchiveWrite(sidecar, dlRoot)) {
            QString err;
            QJsonObject out = overridden
                                  ? TagOverride::writeRatingToSidecar(
                                        sidecar, wanted, &err)
                                  : TagOverride::clearRatingInSidecar(sidecar,
                                                                     &err);
            if (!out.isEmpty()) {
                Post parsed;
                if (MetaParser::parse(out, parsed)) {
                    st.finalRating = parsed.rating;
                    st.overridden = parsed.ratingOverridden;
                    st.inferred = parsed.ratingInferred;
                    st.haveParsed = true;
                    for (const QString &k : postSyncKeys(parsed))
                        if (!st.keys.contains(k))
                            st.keys.append(k);
                }
                written.append({st.media, out});
            }
        } else if (!sidecar.isEmpty()) {
            // Read-only archive: apply for this session only.
            QFile f(sidecar);
            if (f.open(QIODevice::ReadOnly)) {
                const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
                if (doc.isObject()) {
                    QJsonObject out = doc.object();
                    if (overridden)
                        out[QStringLiteral("box_rating_override")] = wanted;
                    else
                        out.remove(QStringLiteral("box_rating_override"));
                    Post parsed;
                    if (MetaParser::parse(out, parsed)) {
                        st.finalRating = parsed.rating;
                        st.overridden = parsed.ratingOverridden;
                        st.inferred = parsed.ratingInferred;
                        st.haveParsed = true;
                        for (const QString &k : postSyncKeys(parsed))
                            if (!st.keys.contains(k))
                                st.keys.append(k);
                    }
                }
            }
        }
        states.append(st);
    }
    QHash<QString, int> keyState;
    for (int i = 0; i < states.size(); ++i)
        for (const QString &k : states.at(i).keys)
            if (!keyState.contains(k))
                keyState.insert(k, i);
    auto stateFor = [&](const Post &p) -> int {
        for (const QString &k : postSyncKeys(p))
            if (const auto it = keyState.constFind(k);
                it != keyState.constEnd())
                return it.value();
        if (!p.absFile.isEmpty()) {
            const QString cp = canon(p.absFile);
            for (int i = 0; i < states.size(); ++i)
                if (!states.at(i).media.isEmpty() &&
                    canon(states.at(i).media) == cp)
                    return i;
        }
        for (int i = 0; i < states.size(); ++i) {
            const State &st = states.at(i);
            if (p.id > 0 && p.id == st.post.id &&
                (st.post.siteName.isEmpty() || p.siteName.isEmpty() ||
                 st.post.siteName == p.siteName))
                return i;
            const auto fi = favIdentity(p);
            const auto fs = favIdentity(st.post);
            if (fi == fs && fi.second != 0 && !p.isRemote && !st.post.isRemote &&
                !p.absFile.isEmpty() && !st.post.absFile.isEmpty() &&
                canon(p.absFile) == canon(st.post.absFile))
                return i;
        }
        return -1;
    };
    QHash<QPair<QString, qint64>, QPair<QString, bool>> favStates;
    if (m_favDb.isOpen()) {
        QHash<QPair<QString, qint64>, int> pathState;
        for (int i = 0; i < states.size(); ++i) {
            for (const auto &key : favKeysFor(states.at(i).post, favByPath)) {
                if (!pathState.contains(key))
                    pathState.insert(key, i);
            }
        }
        for (const Post &fav : m_favDb.identityPosts()) {
            const auto ident = favIdentity(fav);
            int idx = pathState.value(ident, -1);
            if (idx < 0)
                idx = stateFor(fav);
            if (idx >= 0)
                favStates.insert(
                    ident,
                    {states.at(idx).finalRating, states.at(idx).overridden});
        }
        if (!favStates.isEmpty())
            m_favDb.setRatingStates(favStates);
    }
    auto patch = [&](Post &p) {
        const int idx = stateFor(p);
        if (idx < 0)
            return;
        const State &st = states.at(idx);
        p.rating = st.finalRating;
        p.ratingOverridden = st.overridden;
        if (st.haveParsed)
            p.ratingInferred = st.inferred;
        else if (st.overridden)
            p.ratingInferred = false;
    };
    QVector<Post> idx = m_index.posts();
    for (Post &p : idx)
        patch(p);
    m_index.setPosts(idx);
    for (BrowserTab *t : m_tabs) {
        for (Post &p : t->localPosts)
            patch(p);
        for (Post &p : t->browseMerged)
            patch(p);
    }
    for (Post &p : m_current)
        patch(p);
    for (Post &p : m_allPosts)
        patch(p);
    for (Post &p : m_browseMerged)
        patch(p);
    if (!written.isEmpty()) {
        applyStrayTagUpdates(written);
    } else {
        if (!favStates.isEmpty())
            refreshFavTabs();
        if (BrowserTab *t = currentTab()) {
            if (t->isFavourites || (!t->isRemote && !t->isHydrus &&
                                    !t->isGenAi)) {
                rebuildCombos();
                applyFilter();
            } else if (t->isRemote) {
                applyBrowseFilter();
            }
        }
        if (m_pages && m_pages->currentIndex() == 1 && m_viewer) {
            const QPixmap keep = m_viewer->currentPixmap();
            m_viewer->setPosts(m_current);
            if (!keep.isNull())
                m_viewer->showThumbPreview(keep);
            m_viewer->refreshCurrentPost();
        }
    }
    statusBar()->showMessage(
        overridden ? tr("Rating set to %1 for %2 post(s)")
                         .arg(wanted)
                         .arg(targets.size())
                   : tr("Rating override cleared for %1 post(s)")
                         .arg(targets.size()),
        5000);
}
