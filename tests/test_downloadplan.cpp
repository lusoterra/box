// Batch download planning: per-site layouts, skip rules, filename fallbacks.
#include "cachejanitor.h"
#include "downloadmanager.h"
#include "downloadqueue.h"
#include "imagecache.h"
#include "remotesource.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace {
Post remotePost(const QString &site, const QString &fileUrl, const QJsonObject &raw) {
    Post p;
    p.isRemote = true;
    p.siteName = site;
    p.id = raw[QStringLiteral("id")].toInt(1);
    p.fileUrl = fileUrl;
    p.rawJson = raw;
    return p;
}
// Favourite re-listed from the DB: no API object, but id + file URL survive.
Post favPost(const QString &site, qint64 id, const QString &fileUrl) {
    Post p;
    p.isRemote = true;
    p.siteName = site;
    p.id = id;
    p.fileUrl = fileUrl;
    p.hasMeta = true;
    return p;
}
} // namespace

class TestDownloadPlan : public QObject {
    Q_OBJECT
private slots:
    void layoutPerSite() {
        QJsonObject raw;
        raw[QStringLiteral("id")] = 7103104;
        raw[QStringLiteral("md5")] = QStringLiteral("516e1f01a05ea895b33316bd28bfd27f");
        raw[QStringLiteral("file_ext")] = QStringLiteral("jpg");
        const QList<DownloadJob> jobs = DownloadManager::plan(
            {remotePost(QStringLiteral("Gelbooru"),
                        QStringLiteral("https://img/x.jpg"), raw)},
            QStringLiteral("/dest"));
        QCOMPARE(jobs.size(), 1);
        const DownloadJob &j = jobs.first();
        QCOMPARE(j.fileName,
                 QStringLiteral("Gelbooru_516e1f01a05ea895b33316bd28bfd27f.jpg"));
        QCOMPARE(j.filePath,
                 QStringLiteral("/dest/Gelbooru/"
                                "Gelbooru_516e1f01a05ea895b33316bd28bfd27f.jpg"));
        QCOMPARE(j.jsonPath,
                 QStringLiteral("/dest/Gelbooru/"
                                "Gelbooru_516e1f01a05ea895b33316bd28bfd27f.json"));
    }

    void skipsUndownloadable() {
        QJsonObject raw;
        raw[QStringLiteral("id")] = 1;
        raw[QStringLiteral("md5")] = QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        raw[QStringLiteral("file_ext")] = QStringLiteral("jpg");
        Post walled = remotePost(QStringLiteral("Gelbooru"), QString(), raw); // login-walled
        Post local; // local files are never "downloaded"
        local.absFile = QStringLiteral("/pics/a.jpg");
        QVERIFY(DownloadManager::plan({walled, local}, QStringLiteral("/dest")).isEmpty());
    }

    void idFallbackName() {
        QJsonObject raw;
        raw[QStringLiteral("id")] = 77; // no md5 anywhere
        // Naming prefers the API object; the post itself fills the gaps.
        const QList<DownloadJob> jobs = DownloadManager::plan(
            {remotePost(QStringLiteral("Danbooru"), QStringLiteral("https://x/f.png"),
                        raw)},
            QStringLiteral("/d"));
        QCOMPARE(jobs.size(), 1);
        QCOMPARE(jobs.first().fileName, QStringLiteral("Danbooru_77.png"));
    }

    void favMd5FromFileUrl() {
        // LOSN-import workflow: favourite has no API object, but the file
        // URL carries the md5 stem (and the extension).
        const QList<DownloadJob> jobs = DownloadManager::plan(
            {favPost(QStringLiteral("Gelbooru"), 7103104,
                     QStringLiteral("https://img4.gelbooru.com/images/51/6e/"
                                    "516e1f01a05ea895b33316bd28bfd27f.png"))},
            QStringLiteral("/dest"));
        QCOMPARE(jobs.size(), 1);
        QCOMPARE(jobs.first().fileName,
                 QStringLiteral(
                     "Gelbooru_516e1f01a05ea895b33316bd28bfd27f.png"));
    }

    void favIdFallback() {
        // No md5 stem in the URL: post id still beats Site_0.
        const QList<DownloadJob> jobs = DownloadManager::plan(
            {favPost(QStringLiteral("Danbooru"), 77,
                     QStringLiteral("https://x/f.png"))},
            QStringLiteral("/d"));
        QCOMPARE(jobs.size(), 1);
        QCOMPARE(jobs.first().fileName, QStringLiteral("Danbooru_77.png"));
    }

    void rawObjectWins() {
        // A real API object is never overridden by URL-derived guesses.
        QJsonObject raw;
        raw[QStringLiteral("id")] = 5;
        raw[QStringLiteral("md5")] =
            QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        raw[QStringLiteral("file_ext")] = QStringLiteral("jpg");
        const QList<DownloadJob> jobs = DownloadManager::plan(
            {remotePost(
                QStringLiteral("Gelbooru"),
                QStringLiteral("https://img/x/"
                               "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb.png"),
                raw)},
            QStringLiteral("/d"));
        QCOMPARE(jobs.size(), 1);
        QCOMPARE(jobs.first().fileName,
                 QStringLiteral(
                     "Gelbooru_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.jpg"));
    }

    void hostBasedLayout() {
        // Configured sites file under their base-URL host, not the
        // display label: renaming the label never orphans the folder.
        RemoteSource::setConfiguredBoorus({});
        BooruSite gel;
        gel.key = QStringLiteral("gelbooru");
        gel.label = QStringLiteral("My Gel");
        gel.baseUrl = QStringLiteral("https://gelbooru.com");
        gel.engine = BooruEngine::Gelbooru;
        RemoteSource::setConfiguredBoorus({gel});
        QJsonObject raw;
        raw[QStringLiteral("id")] = 7103104;
        raw[QStringLiteral("md5")] =
            QStringLiteral("516e1f01a05ea895b33316bd28bfd27f");
        raw[QStringLiteral("file_ext")] = QStringLiteral("jpg");
        Post keyed = remotePost(QStringLiteral("My Gel"),
                                QStringLiteral("https://img/x.jpg"), raw);
        keyed.siteKey = QStringLiteral("gelbooru");
        // Label-only rows (favourites) resolve through the same host.
        Post labelled = favPost(
            QStringLiteral("My Gel"), 7103104,
            QStringLiteral("https://img4.gelbooru.com/images/51/6e/"
                           "516e1f01a05ea895b33316bd28bfd27f.png"));
        const QList<DownloadJob> jobs =
            DownloadManager::plan({keyed, labelled}, QStringLiteral("/dest"));
        RemoteSource::setConfiguredBoorus({});
        QCOMPARE(jobs.size(), 2);
        QCOMPARE(jobs.at(0).filePath,
                 QStringLiteral("/dest/gelbooru.com/"
                                "gelboorucom_516e1f01a05ea895b33316bd28bfd27f.jpg"));
        QCOMPARE(jobs.at(1).filePath,
                 QStringLiteral("/dest/gelbooru.com/"
                                "gelboorucom_516e1f01a05ea895b33316bd28bfd27f.png"));
    }

    void yandereUsesHostFolder() {
        // Configured entry under an odd label ("Yande.re"): favourites
        // rows stamped with the plain label still file under yande.re/.
        RemoteSource::setConfiguredBoorus({});
        BooruSite y;
        y.key = QStringLiteral("yandere");
        y.label = QStringLiteral("Yande.re");
        y.baseUrl = QStringLiteral("https://yande.re");
        y.engine = BooruEngine::Moebooru;
        RemoteSource::setConfiguredBoorus({y});
        QJsonObject raw;
        raw[QStringLiteral("id")] = 501;
        raw[QStringLiteral("md5")] =
            QStringLiteral("516e1f01a05ea895b33316bd28bfd27f");
        raw[QStringLiteral("file_ext")] = QStringLiteral("jpg");
        Post p = favPost(
            QStringLiteral("Yandere"), 501,
            QStringLiteral("https://files.yande.re/image/"
                           "516e1f01a05ea895b33316bd28bfd27f.jpg"));
        p.postUrl = QStringLiteral("https://yande.re/post/show/501");
        const QList<DownloadJob> jobs =
            DownloadManager::plan({p}, QStringLiteral("/dest"));
        RemoteSource::setConfiguredBoorus({});
        QCOMPARE(jobs.size(), 1);
        QCOMPARE(jobs.first().filePath,
                 QStringLiteral("/dest/yande.re/"
                                "yandere_516e1f01a05ea895b33316bd28bfd27f.jpg"));
    }

    void strayKeepsName() {
        // Homeless by design: no site, no host.
        QJsonObject raw;
        raw[QStringLiteral("id")] = 77;
        const QList<DownloadJob> jobs = DownloadManager::plan(
            {remotePost(QStringLiteral("_Stray"),
                        QStringLiteral("https://x/f.png"), raw)},
            QStringLiteral("/d"));
        QCOMPARE(jobs.size(), 1);
        QCOMPARE(jobs.first().filePath,
                 QStringLiteral("/d/_Stray/_Stray_77.png"));
        QVERIFY(jobs.first().post.rawJson
                    .value(QStringLiteral("stray"))
                    .toBool());
    }

    void strayFavouriteKeepsMarker() {
        // Re-pulled from a favourites row (no rawJson): the sidecar must
        // still be a stray record so rescan keeps flat tags + buckets.
        const Post p =
            favPost(QStringLiteral("_Stray"), 0,
                    QStringLiteral("https://x/stray.mp4"));
        const QList<DownloadJob> jobs =
            DownloadManager::plan({p}, QStringLiteral("/d"));
        QCOMPARE(jobs.size(), 1);
        QVERIFY(jobs.first().post.rawJson
                    .value(QStringLiteral("stray"))
                    .toBool());
        QCOMPARE(jobs.first().post.rawJson
                     .value(QStringLiteral("tags"))
                     .toString(),
                 QString());
    }

    void planGaps() {
        // non-http fileUrl skipped
        Post bad = favPost(QStringLiteral("Gelbooru"), 1,
                           QStringLiteral("file:///etc/passwd"));
        QVERIFY(DownloadManager::plan({bad}, QStringLiteral("/d")).isEmpty());
        // sidecar candidates: stem form + flat form, media itself excluded;
        // multi-dot + extensionless names collapse sanely.
        const QStringList two = DownloadManager::sidecarPathsFor(
            QStringLiteral("/d/Site_ab12.jpg"));
        QCOMPARE(two.size(), 2);
        QVERIFY(two.contains(QStringLiteral("/d/Site_ab12.json")));
        QVERIFY(two.contains(QStringLiteral("/d/Site_ab12.jpg.json")));
        QVERIFY(!two.contains(QStringLiteral("/d/Site_ab12.jpg")));
        const QStringList dotted = DownloadManager::sidecarPathsFor(
            QStringLiteral("/d/a.b.c.jpg"));
        QCOMPARE(dotted.size(), 2);
        QVERIFY(dotted.contains(QStringLiteral("/d/a.b.c.json")));
        const QStringList bare = DownloadManager::sidecarPathsFor(
            QStringLiteral("/d/noext"));
        QCOMPARE(bare.size(), 1);
        QVERIFY(bare.contains(QStringLiteral("/d/noext.json")));
        // p.ext fills missing file_ext
        QJsonObject raw;
        raw[QStringLiteral("id")] = 9;
        raw[QStringLiteral("md5")] = QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        Post withExt = remotePost(QStringLiteral("Gelbooru"),
                                  QStringLiteral("https://img/x.jpg"), raw);
        withExt.ext = QStringLiteral("png");
        raw.remove(QStringLiteral("file_ext"));
        withExt.rawJson = raw;
        const auto jobs1 = DownloadManager::plan({withExt}, QStringLiteral("/d"));
        QCOMPARE(jobs1.size(), 1);
        QVERIFY(jobs1.first().fileName.endsWith(QStringLiteral(".png")));
        // empty posts -> empty
        QVERIFY(DownloadManager::plan({}, QStringLiteral("/d")).isEmpty());
    }

    void removeMediaAlsoRemovesBothSidecars() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString media = dir.filePath(QStringLiteral("Site/Site_ab12.jpg"));
        QVERIFY(QDir().mkpath(QFileInfo(media).absolutePath()));
        QFile f(media);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
        f.close();
        const QString stem = dir.filePath(QStringLiteral("Site/Site_ab12.json"));
        const QString flat = media + QStringLiteral(".json");
        for (const QString &sidecar : {stem, flat}) {
            QFile s(sidecar);
            QVERIFY(s.open(QIODevice::WriteOnly));
            s.write("{}");
        }
        QVERIFY(DownloadManager::removeMediaAndSidecars(media));
        QVERIFY(!QFile::exists(media));
        QVERIFY(!QFile::exists(stem));
        QVERIFY(!QFile::exists(flat));
        // Already gone: still true, and no stale sidecar survives.
        QFile orphan(media + QStringLiteral(".json"));
        QVERIFY(orphan.open(QIODevice::WriteOnly));
        orphan.write("{}");
        orphan.close();
        QVERIFY(DownloadManager::removeMediaAndSidecars(media));
        QVERIFY(!QFile::exists(media + QStringLiteral(".json")));
    }

    void batchCollisionsDisambiguated() {        // Two id-less rows with plain URLs: previously both planned as
        // Site_0.ext and the second download overwrote the first.
        const Post a =
            favPost(QStringLiteral("Gelbooru"), 0, QStringLiteral("https://x/a.jpg"));
        const Post b =
            favPost(QStringLiteral("Gelbooru"), 0, QStringLiteral("https://x/b.jpg"));
        const QList<DownloadJob> jobs =
            DownloadManager::plan({a, b}, QStringLiteral("/d"));
        QCOMPARE(jobs.size(), 2);
        QVERIFY(jobs.at(0).filePath != jobs.at(1).filePath);
        QCOMPARE(jobs.at(0).fileName, QStringLiteral("Gelbooru_0.jpg"));
        QCOMPARE(jobs.at(1).fileName, QStringLiteral("Gelbooru_0_2.jpg"));
    }

    void dedupeJobsKeepsFirstTarget() {
        // Two backup rows can resolve to one content hash/path: only the
        // first job may fetch, the rest are reported as skipped.
        DownloadJob a;
        a.fileName = QStringLiteral("Gelbooru_abc.jpg");
        a.filePath = QStringLiteral("/d/Gelbooru/Gelbooru_abc.jpg");
        a.post.fileUrl = QStringLiteral("https://x/a.jpg");
        DownloadJob b = a;
        b.post.fileUrl = QStringLiteral("https://x/b.jpg"); // same bytes/path
        DownloadJob c = a;
        c.fileName = QStringLiteral("Gelbooru_def.jpg");
        c.filePath = QStringLiteral("/d/Gelbooru/Gelbooru_def.jpg");
        QList<DownloadJob> skipped;
        const QList<DownloadJob> unique =
            DownloadManager::dedupeJobs({a, b, c}, &skipped);
        QCOMPARE(unique.size(), 2);
        QCOMPARE(unique.at(0).filePath, a.filePath);
        QCOMPARE(unique.at(1).filePath, c.filePath);
        QCOMPARE(skipped.size(), 1);
        QCOMPARE(skipped.first().post.fileUrl,
                 QStringLiteral("https://x/b.jpg"));
    }

    void cachedFullResMovesIntoDownloads() {
        // Viewing a post buffers the full-res bytes: pressing Download must
        // move that file (instant, no second fetch) and evict the cache
        // entry, not duplicate the bytes.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        CacheJanitor::setTrackingDir(tmp.filePath(QStringLiteral("janitor")));
        ImageCache cache;
        cache.setBaseDir(tmp.filePath(QStringLiteral("cache")));
        cache.setEnabled(true);
        QVERIFY(QDir().mkpath(tmp.filePath(QStringLiteral("cache"))));
        const QString url =
            QStringLiteral("https://img.example/abc.png");
        const QString cached =
            tmp.filePath(QStringLiteral("cache")) + u'/' +
            QString::fromLatin1(
                QCryptographicHash::hash(url.toUtf8(),
                                         QCryptographicHash::Sha1).toHex()) +
            QStringLiteral(".png");
        {
            QFile f(cached);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("not html, pretend png");
        }
        QJsonObject raw;
        raw[QStringLiteral("id")] = 42;
        raw[QStringLiteral("md5")] =
            QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        raw[QStringLiteral("file_ext")] = QStringLiteral("png");
        DownloadManager dl;
        dl.setImageCache(&cache);
        QSignalSpy landed(&dl, &DownloadManager::fileFinished);
        const QString dest = tmp.filePath(QStringLiteral("dl"));
        dl.enqueue(DownloadManager::plan(
            {remotePost(QStringLiteral("Gelbooru"), url, raw)}, dest));
        QCOMPARE(landed.count(), 1);
        QVERIFY(landed.first().at(1).toBool());
        QVERIFY(!QFile::exists(cached)); // moved: cache entry is gone
        const QString final =
            dest + QStringLiteral(
                       "/Gelbooru/Gelbooru_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.png");
        QVERIFY(QFile::exists(final));
        QVERIFY(QFile::exists(
            dest + QStringLiteral(
                       "/Gelbooru/Gelbooru_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.json")));
        CacheJanitor::setTrackingDir(QString());
    }

    void queueJournalRoundTrip() {
        DownloadJob job;
        job.fileName = QStringLiteral("Gelbooru_abc.png");
        job.filePath = QStringLiteral("/dl/Gelbooru/Gelbooru_abc.png");
        job.jsonPath = QStringLiteral("/dl/Gelbooru/Gelbooru_abc.json");
        job.post = remotePost(
            QStringLiteral("Gelbooru"),
            QStringLiteral("https://img.example/abc.png"),
            QJsonObject{{QStringLiteral("id"), 7},
                        {QStringLiteral("md5"),
                         QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb")}});
        job.post.id = 7;
        job.post.tags = QStringLiteral("safe tag");
        job.post.customTags.insert(QStringLiteral("meme"),
                                   {QStringLiteral("one")});
        DownloadJob restored;
        QVERIFY(DownloadQueueStore::jobFromJson(
            DownloadQueueStore::jobToJson(job), restored));
        QCOMPARE(restored.fileName, job.fileName);
        QCOMPARE(restored.filePath, job.filePath);
        QCOMPARE(restored.jsonPath, job.jsonPath);
        QCOMPARE(restored.post.siteName, QStringLiteral("Gelbooru"));
        QCOMPARE(restored.post.id, qint64(7));
        QCOMPARE(restored.post.fileUrl,
                 QStringLiteral("https://img.example/abc.png"));
        QCOMPARE(restored.post.tags, QStringLiteral("safe tag"));
        QCOMPARE(restored.post.customTags.value(QStringLiteral("meme")),
                 QStringList{QStringLiteral("one")});
        QCOMPARE(restored.post.rawJson.value(QStringLiteral("id")).toInt(), 7);

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString db = tmp.filePath(QStringLiteral("queue.db"));
        {
            DownloadQueueStore store(db);
            QVERIFY(store.isOpen());
            QVERIFY(store.add({job}));
            QCOMPARE(store.count(), 1);
            const QList<DownloadJob> loaded = store.load();
            QCOMPARE(loaded.size(), 1);
            QCOMPARE(loaded.first().post.fileUrl, job.post.fileUrl);
            QVERIFY(store.removeUrl(job.post.fileUrl));
            QCOMPARE(store.count(), 0);
        }
        {
            DownloadQueueStore store(db);
            QVERIFY(store.isOpen());
            QVERIFY(store.add({job}));
            QVERIFY(store.clear());
            QCOMPARE(store.count(), 0);
        }
    }

    void queueJournalShrinksWhenEmpty() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString db = tmp.filePath(QStringLiteral("queue.db"));
        QJsonObject raw;
        raw[QStringLiteral("padding")] = QString(4096, QLatin1Char('x'));
        QList<DownloadJob> jobs;
        for (int i = 0; i < 120; ++i) {
            DownloadJob job;
            job.fileName = QStringLiteral("Gelbooru_%1.png").arg(i);
            job.filePath =
                QStringLiteral("/dl/Gelbooru/Gelbooru_%1.png").arg(i);
            job.jsonPath = QStringLiteral("/dl/Gelbooru/Gelbooru_%1.json").arg(i);
            job.post = remotePost(
                QStringLiteral("Gelbooru"),
                QStringLiteral("https://img.example/%1.png").arg(i), raw);
            job.post.id = i + 1;
            jobs.append(job);
        }
        {
            DownloadQueueStore store(db);
            QVERIFY(store.isOpen());
            QVERIFY(store.add(jobs));
            QCOMPARE(store.count(), jobs.size());
            QVERIFY(QFileInfo(db).size() > 200 * 1024);
            QVERIFY(store.clear());
            QCOMPARE(store.count(), 0);
            QVERIFY2(QFileInfo(db).size() < 64 * 1024,
                     qPrintable(QString::number(QFileInfo(db).size())));
            // Removing the last in-flight row compacts the same way.
            QVERIFY(store.add({jobs.first()}));
            QVERIFY(store.removeUrl(jobs.first().post.fileUrl));
            QCOMPARE(store.count(), 0);
            QVERIFY(QFileInfo(db).size() < 64 * 1024);
        }
    }

    void cancelUrlsDropsQueued() {
        // Explicit unfavourite mid-batch: queued jobs vanish silently
        // (no file, no fileFinished); flying jobs fail on their own.
        // 127.0.0.1:9 refuses instantly, so the 3 fliers fail fast.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        DownloadManager dl;
        QSignalSpy finished(&dl, &DownloadManager::fileFinished);
        QVector<Post> posts;
        for (int i = 0; i < 5; ++i) {
            QJsonObject raw;
            raw[QStringLiteral("stray")] = true;
            raw[QStringLiteral("tags")] = QString();
            posts.append(remotePost(
                QStringLiteral("_Stray"),
                QStringLiteral("http://127.0.0.1:9/f%1.jpg").arg(i), raw));
        }
        dl.enqueue(DownloadManager::plan(
            posts, tmp.filePath(QStringLiteral("dl"))));
        // Synchronously veto the two still queued (3 fly first); no event
        // loop turn ran yet, so this is race-free by construction.
        dl.cancelUrls({QStringLiteral("http://127.0.0.1:9/f3.jpg"),
                       QStringLiteral("http://127.0.0.1:9/f4.jpg")});
        QTest::qWait(5000); // let the fliers refuse
        QHash<QString, QString> errors;
        for (const QList<QVariant> &args : finished)
            errors.insert(args.at(0).toString(), args.at(2).toString());
        // The two vetoed jobs never started nor finished...
        QVERIFY(!errors.contains(QStringLiteral("_Stray_1_4.jpg")));
        QVERIFY(!errors.contains(QStringLiteral("_Stray_1_5.jpg")));
        // ...while the three fliers reported real (non-Cancelled) errors.
        QCOMPARE(errors.size(), 3);
        for (auto it = errors.begin(); it != errors.end(); ++it)
            QVERIFY(!it.value().contains(QStringLiteral("Cancelled")));
        // Nothing landed on disk either way, and a failed/aborted batch
        // must not leave an empty per-site folder behind.
        QDir dlDir(tmp.filePath(QStringLiteral("dl/_Stray")));
        QVERIFY(dlDir.entryList(QDir::Files).isEmpty());
        QVERIFY(!dlDir.exists());
    }

    void downloadLogReplaysSkippedBatch() {
        // A popup opened after the batch started replays the manager log
        // instead of starting empty. Fully-on-disk batches finish without
        // pumping, so their skipped rows must still be logged.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QJsonObject raw;
        raw[QStringLiteral("id")] = 9;
        raw[QStringLiteral("md5")] =
            QStringLiteral("cccccccccccccccccccccccccccccccc");
        raw[QStringLiteral("file_ext")] = QStringLiteral("png");
        const QString dest = tmp.filePath(QStringLiteral("dl"));
        const QList<DownloadJob> jobs = DownloadManager::plan(
            {remotePost(QStringLiteral("Gelbooru"),
                        QStringLiteral("https://img.example/c.png"), raw)},
            dest);
        QCOMPARE(jobs.size(), 1);
        QVERIFY(QDir().mkpath(
            QFileInfo(jobs.first().filePath).absolutePath()));
        QFile f(jobs.first().filePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("already here");
        f.close();

        DownloadManager dl;
        dl.enqueue(jobs);
        const QVector<DownloadManager::LogEvent> events = dl.logEvents();
        QVERIFY(events.size() >= 3);
        QVERIFY(events.first().type == DownloadManager::LogEvent::BatchStarted);
        bool skipped = false;
        bool finished = false;
        for (const DownloadManager::LogEvent &e : events) {
            if (e.type == DownloadManager::LogEvent::FileSkipped) {
                skipped = true;
                QCOMPARE(e.fileName, jobs.first().fileName);
            } else if (e.type == DownloadManager::LogEvent::Finished) {
                finished = true;
                QCOMPARE(e.summary.skipped, 1);
            }
        }
        QVERIFY(skipped);
        QVERIFY(finished);
    }
};

int main(int argc, char *argv[]) {
    // QCoreApplication (not appless): QSqlDatabase and friends
    // require an application instance. Still no display needed.
    QCoreApplication app(argc, argv);
    TestDownloadPlan tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_downloadplan.moc"
