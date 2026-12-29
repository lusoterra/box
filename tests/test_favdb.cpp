// Favourites database: add/isFavourite/remove/count/list/clear in a
// temp dir (never the real data dir).
#include "favdb.h"

#include <QFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QCoreApplication>
#include <QtTest>

namespace {
Post samplePost() {
    Post p;
    p.isRemote = true;
    p.siteName = QStringLiteral("Gelbooru");
    p.id = 7103104;
    p.rating = QStringLiteral("general");
    p.score = 7;
    p.ext = QStringLiteral("jpg");
    p.tags = QStringLiteral("1girl sky");
    p.tagsGeneral = p.tags;
    p.fileUrl = QStringLiteral("https://img/x.jpg");
    p.sampleUrl = QStringLiteral("https://img/x_s.jpg");
    p.previewUrl = QStringLiteral("https://img/x_p.jpg");
    p.postUrl = QStringLiteral("https://gelbooru.com/index.php?page=post&s=view&id=7103104");
    p.width = 800;
    p.height = 600;
    p.hasMeta = true;
    return p;
}
} // namespace

class TestFavDb : public QObject {
    Q_OBJECT
private slots:
    void addFindRemove() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        QVERIFY(!db.isFavourite(QStringLiteral("Gelbooru"), 7103104));
        QVERIFY(db.add(samplePost()));
        QVERIFY(!db.add(samplePost())); // duplicate rejected
        QVERIFY(db.isFavourite(QStringLiteral("Gelbooru"), 7103104));
        QCOMPARE(db.count(), 1);
        QVERIFY(db.remove(QStringLiteral("Gelbooru"), 7103104));
        QVERIFY(!db.isFavourite(QStringLiteral("Gelbooru"), 7103104));
        QCOMPARE(db.count(), 0);
    }

    void removeMissingReportsFalse() {
        // Callers (bulk unfavourite) must tell a real removal from an
        // identity miss: local cards key ("local", hash), DB rows key
        // ("Site", id), so a miss used to read as success and strand rows.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        QVERIFY(!db.remove(QStringLiteral("Gelbooru"), 123));
        QVERIFY(db.add(samplePost()));
        QVERIFY(!db.remove(QStringLiteral("Gelbooru"), 999));
        QVERIFY(db.remove(QStringLiteral("Gelbooru"), 7103104));
    }

    void extHealedFromFileUrl() {
        // Old rows may lack ext: listing derives it from the file URL
        // (or path) so video-vs-image routing keeps working.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post p = samplePost();
        p.ext.clear();
        p.fileUrl = QStringLiteral("https://img/x.mp4?token=abc");
        QVERIFY(db.add(p));
        const QVector<Post> rows = db.list();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().ext, QStringLiteral("mp4"));
    }

    void idlessImportsKeyByUrl() {
        // Stray link posts all carry id 0: they must favourite (and
        // un-favourite) independently by URL hash, not collide on (site, 0).
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post a = samplePost();
        a.siteName = QStringLiteral("_Stray");
        a.id = 0;
        a.fileUrl = QStringLiteral("https://example.com/a.png");
        Post b = samplePost();
        b.siteName = QStringLiteral("_Stray");
        b.id = 0;
        b.fileUrl = QStringLiteral("https://example.com/b.png");
        QVERIFY(FavDb::pidFor(a) != FavDb::pidFor(b));
        QVERIFY(db.add(a));
        QVERIFY(db.add(b));
        QCOMPARE(db.count(), 2);
        QVERIFY(!db.add(a)); // same URL: duplicate rejected
        QVERIFY(db.isFavourite(QStringLiteral("_Stray"), FavDb::pidFor(a)));
        QVERIFY(
            db.remove(QStringLiteral("_Stray"), FavDb::pidFor(a)));
        QCOMPARE(db.count(), 1);
        QVERIFY(db.isFavourite(QStringLiteral("_Stray"), FavDb::pidFor(b)));
    }

    void legacyHashRowsHealOnOpen() {
        // Stuck favourites: rows keyed by unstable identities ((site,0)
        // from before URL-hash identity, qHash rows from before the stable
        // scheme) are rewritten to stable ids on open, so unfavouriting
        // works again. True API ids are untouched.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        {
            // Pre-seed legacy rows with raw SQL (bypassing add()).
            QSqlDatabase db =
                QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                          QStringLiteral("legacyseed"));
            db.setDatabaseName(
                tmp.filePath(QStringLiteral("store.db")));
            QVERIFY(db.open());
            QSqlQuery setup(db);
            QVERIFY(setup.exec(QStringLiteral(
                "CREATE TABLE favourites (site TEXT, post_id INTEGER, "
                "rating TEXT, score INTEGER, ext TEXT, tags TEXT, "
                "tags_artist TEXT, tags_character TEXT, tags_copyright TEXT, "
                "tags_general TEXT, tags_meta TEXT, file_url TEXT, "
                "sample_url TEXT, preview_url TEXT, post_url TEXT, "
                "width INTEGER, height INTEGER, added INTEGER, "
                "local_path TEXT, untyped TEXT, "
                "PRIMARY KEY (site, post_id))")));
            QSqlQuery q(db);
            // (a) pre-identity (site,0) stray row.
            QVERIFY(q.exec(QStringLiteral(
                "INSERT INTO favourites (site, post_id, rating, score, ext, tags, "
                "tags_artist, tags_character, tags_copyright, tags_general, "
                "tags_meta, file_url, sample_url, preview_url, post_url, width, "
                "height, added, local_path, untyped) VALUES ('_Stray', 0, "
                "'general', 0, 'png', 'sky', '', '', '', 'sky', '', "
                "'https://example.com/legacy.png', '', '', '', 0, 0, 1, "
                "NULL, 'sky')")));
            // (b) normal API-id row: must survive untouched.
            QVERIFY(q.exec(QStringLiteral(
                "INSERT INTO favourites (site, post_id, rating, score, ext, tags, "
                "tags_artist, tags_character, tags_copyright, tags_general, "
                "tags_meta, file_url, sample_url, preview_url, post_url, width, "
                "height, added, local_path, untyped) VALUES ('Danbooru', 4242, "
                "'general', 0, 'jpg', 'sky', '', '', '', 'sky', '', "
                "'https://example.com/x.jpg', '', '', '', 0, 0, 1, NULL, "
                "'sky')")));
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("legacyseed"));
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post probe;
        probe.isRemote = true;
        probe.siteName = QStringLiteral("_Stray");
        probe.id = 0;
        probe.fileUrl = QStringLiteral("https://example.com/legacy.png");
        const qint64 healed = FavDb::pidFor(probe);
        QVERIFY(healed != 0);
        // The stuck row is now reachable (and removable) by identity.
        QVERIFY(db.isFavourite(QStringLiteral("_Stray"), healed));
        QVERIFY(db.remove(QStringLiteral("_Stray"), healed));
        QCOMPARE(db.count(), 1);
        // Untouched survivor still keyed by API id.
        QVERIFY(db.isFavourite(QStringLiteral("Danbooru"), 4242));
    }

    void localFavKeepsFilePath() {
        // Regression: archive posts carry a source URL in postUrl; the
        // favourites list must still resolve to the file on disk.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post p;
        p.isRemote = false;
        p.absFile = tmp.filePath(QStringLiteral("pic.jpg"));
        p.file = p.absFile;
        p.postUrl = QStringLiteral("https://gelbooru.com/index.php?page=post&s=view&id=1");
        p.rating = QStringLiteral("general");
        p.tags = QStringLiteral("sky");
        p.tagsGeneral = p.tags;
        p.ext = QStringLiteral("jpg");
        // File must exist for rowToPost to serve it locally.
        QFile f(p.absFile);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
        f.close();
        QVERIFY(db.add(p));
        QCOMPARE(db.count(), 1);
        const QVector<Post> listed = db.list();
        QCOMPARE(listed.size(), 1);
        QVERIFY(!listed.first().isRemote);
        QCOMPARE(listed.first().absFile, p.absFile);
    }

    void sidecarLocalPathHealsToMedia() {
        // Older relink indexed the JSON sidecar first (same stem as the
        // image) and stored it as local_path: favourites then opened the
        // JSON in a text editor while the image sat next to it.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        QVERIFY(db.add(samplePost()));
        const QString media =
            tmp.filePath(QStringLiteral("Gelbooru_0123456789abcdef.png"));
        const QString side = tmp.filePath(
            QStringLiteral("Gelbooru_0123456789abcdef.json"));
        QFile mf(media);
        QVERIFY(mf.open(QIODevice::WriteOnly));
        mf.write("png");
        mf.close();
        QFile sf(side);
        QVERIFY(sf.open(QIODevice::WriteOnly));
        sf.write("{}");
        sf.close();
        QVERIFY(db.setLocalPath(QStringLiteral("Gelbooru"), 7103104, side));
        // Listing heals in memory; the startup relink persists it.
        const QVector<Post> rows = db.list();
        QCOMPARE(rows.size(), 1);
        QVERIFY(!rows.first().isRemote);
        QCOMPARE(rows.first().absFile, media);
        QCOMPARE(rows.first().ext, QStringLiteral("png"));
        QCOMPARE(db.localPaths().value({QStringLiteral("Gelbooru"), 7103104}),
                 media);
        // Still reported as unlinked so relinkFavourites can rewrite the
        // DB row to the media path.
        const auto missing = db.unlinked();
        QCOMPARE(missing.size(), 1);
        // Flat gallery-dl sidecars resolve too (image.jpg.json).
        const QString flat = tmp.filePath(QStringLiteral("pic.jpg.json"));
        QFile ff(flat);
        QVERIFY(ff.open(QIODevice::WriteOnly));
        ff.write("{}");
        ff.close();
        QFile jf(tmp.filePath(QStringLiteral("pic.jpg")));
        QVERIFY(jf.open(QIODevice::WriteOnly));
        jf.write("jpg");
        jf.close();
        QCOMPARE(FavDb::mediaPathForSidecar(flat),
                 tmp.filePath(QStringLiteral("pic.jpg")));
    }

    void restoredAddTimeIsKept() {
        // CSV restores carry the original date_added; addMany must use it
        // instead of stamping "now", and addedTimes() must report it.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post p = samplePost();
        p.added = 1700000000000LL;
        QCOMPARE(db.addMany({p}), 1);
        QCOMPARE(db.addedTimes().value({p.siteName, p.id}), 1700000000000LL);
    }

    void addManyBatchesOneTransaction() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        QVector<Post> posts;
        for (int i = 0; i < 50; ++i) {
            Post p = samplePost();
            p.id = 1000 + i;
            posts.append(p);
        }
        posts.append(samplePost()); // id collides below, not here
        QCOMPARE(db.addMany(posts), 51);
        QCOMPARE(db.count(), 51);
        // Duplicates skipped, still one transaction.
        QCOMPARE(db.addMany(posts), 0);
        QCOMPARE(db.count(), 51);
        QVector<Post> mixed = posts.mid(0, 10);
        Post fresh = samplePost();
        fresh.id = 9999;
        mixed.append(fresh);
        QCOMPARE(db.addMany(mixed), 1);
        QCOMPARE(db.count(), 52);
    }

    void listRoundTripsFields() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        QVERIFY(db.add(samplePost()));
        const QVector<Post> posts = db.list();
        QCOMPARE(posts.size(), 1);
        const Post &p = posts.first();
        QVERIFY(p.isRemote && p.hasMeta);
        QCOMPARE(p.siteName, QStringLiteral("Gelbooru"));
        QCOMPARE(p.id, 7103104LL);
        QCOMPARE(p.rating, QStringLiteral("general"));
        QCOMPARE(p.score, 7);
        QCOMPARE(p.ext, QStringLiteral("jpg"));
        QCOMPARE(p.tags, QStringLiteral("1girl sky"));
        QCOMPARE(p.fileUrl, QStringLiteral("https://img/x.jpg"));
        QCOMPARE(p.sampleUrl, QStringLiteral("https://img/x_s.jpg"));
        QCOMPARE(p.previewUrl, QStringLiteral("https://img/x_p.jpg"));
        QCOMPARE(p.postUrl,
                 QStringLiteral("https://gelbooru.com/index.php?page=post&s=view&id=7103104"));
        QCOMPARE(p.width, 800);
        QCOMPARE(p.height, 600);
        QCOMPARE(p.category, QStringLiteral("Gelbooru"));
    }

    void customBucketsRoundTrip() {
        // Native instance categories survive the DB (and empty stays empty).
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post p = samplePost();
        p.customTags = {{"meme", {"dank", "lol"}},
                        {"oc", {"my_guy"}}};
        QVERIFY(db.add(p));
        const QVector<Post> posts = db.list();
        QCOMPARE(posts.size(), 1);
        QCOMPARE(posts.first().customTags,
                 (QMap<QString, QStringList>(
                     {{"meme", {"dank", "lol"}}, {"oc", {"my_guy"}}})));
    }

    void tagSplitsRoundTrip() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        QVERIFY(db.add(samplePost()));
        FavDb::TagSplit split;
        split.tags = QStringLiteral("an_artist some_character 1girl sky");
        split.artist = QStringLiteral("an_artist");
        split.character = QStringLiteral("some_character");
        split.copyright = QString();
        split.general = QStringLiteral("1girl sky");
        split.meta = QString();
        split.untyped = QStringLiteral("an_artist some_character");
        QHash<QPair<QString, qint64>, FavDb::TagSplit> splits;
        splits.insert({QStringLiteral("Gelbooru"), 7103104LL}, split);
        QCOMPARE(db.setTagSplits(splits), 1);
        const QVector<Post> posts = db.list();
        QCOMPARE(posts.size(), 1);
        QCOMPARE(posts.first().tagsArtist, QStringLiteral("an_artist"));
        QCOMPARE(posts.first().tagsCharacter, QStringLiteral("some_character"));
        QCOMPARE(posts.first().tagsGeneral, QStringLiteral("1girl sky"));
        QCOMPARE(posts.first().tags,
                 QStringLiteral("an_artist some_character 1girl sky"));
        // Unknown rows are ignored, not created.
        QHash<QPair<QString, qint64>, FavDb::TagSplit> ghost;
        ghost.insert({QStringLiteral("Gelbooru"), 1LL}, split);
        QCOMPARE(db.setTagSplits(ghost), 0);
    }

    void listNewestFirstAndClear() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post a = samplePost();
        a.id = 1;
        Post b = samplePost();
        b.id = 2;
        QVERIFY(db.add(a));
        QVERIFY(db.add(b));
        const QVector<Post> posts = db.list();
        QCOMPARE(posts.size(), 2);
        QCOMPARE(posts.at(0).id, 2LL); // newest first
        QCOMPARE(posts.at(1).id, 1LL);
        db.clear();
        QCOMPARE(db.count(), 0);
        QVERIFY(db.list().isEmpty());
    }

    void listDedupesByLocalPath() {
        // A remote favourite and a "local" (file-hash) favourite can both
        // point at the same downloaded file. The list shows one card (the
        // newer row); the other stays in the DB.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post a = samplePost();
        a.siteName = QStringLiteral("Nuuru");
        a.id = 100;
        Post b = samplePost();
        b.siteName = QStringLiteral("Glegle");
        b.id = 200;
        QVERIFY(db.add(a));
        QVERIFY(db.add(b));
        const QString file = tmp.filePath(QStringLiteral("shared.mp4"));
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
        f.close();
        QHash<QPair<QString, qint64>, QString> paths;
        paths.insert({QStringLiteral("Nuuru"), 100}, file);
        paths.insert({QStringLiteral("Glegle"), 200}, file);
        QVERIFY(db.setLocalPaths(paths) == 2);
        QCOMPARE(db.list().size(), 1);
        // Without the links they are distinct rows again.
        QHash<QPair<QString, qint64>, QString> unlink;
        unlink.insert({QStringLiteral("Nuuru"), 100}, QString());
        unlink.insert({QStringLiteral("Glegle"), 200}, QString());
        QVERIFY(db.setLocalPaths(unlink) == 2);
        QCOMPARE(db.list().size(), 2);
    }

    void localFavouriteStoresFilePathAndPage() {
        // A downloaded post favourited from Downloads used to store only
        // its path in the post_url column: Open post stayed disabled and
        // the row carried no local_path, so twin collapse could not see it.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        const QString file = tmp.filePath(QStringLiteral("soybooru_59918.mp4"));
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("mp4");
        f.close();
        Post p;
        p.isRemote = false;
        p.id = 59918;
        p.ext = QStringLiteral("mp4");
        p.absFile = file;
        p.file = file;
        p.tags = QStringLiteral("femjak nas_focus");
        p.tagsGeneral = p.tags;
        p.postUrl = QStringLiteral("https://soybooru.com/post/view/59918");
        QVERIFY(db.add(p));
        const QVector<Post> rows = db.list();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().postUrl, p.postUrl); // Open post stays live
        QCOMPARE(rows.first().absFile, file);      // media stays local
        QCOMPARE(db.localPaths().value({QStringLiteral("local"),
                                        FavDb::pidFor(p)}),
                 file);
    }

    void listCollapsesByPostUrlAndKeepsRicherTags() {
        // The remote favourite may never get linked (Nuuru file URLs carry
        // no md5): the same page URL must still collapse the local twin,
        // and the full remote tag set must win over the sidecar subset.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        const QString file = tmp.filePath(QStringLiteral("soybooru_59918.mp4"));
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("mp4");
        f.close();
        Post remote = samplePost();
        remote.siteName = QStringLiteral("Nuuru");
        remote.id = 59918;
        remote.postUrl = QStringLiteral("https://soybooru.com/post/view/59918");
        remote.tags = QStringLiteral("femjak nas_focus 1soyjak");
        remote.tagsGeneral = remote.tags;
        QVERIFY(db.add(remote));
        Post local;
        local.isRemote = false;
        local.id = 59918;
        local.ext = QStringLiteral("mp4");
        local.absFile = file;
        local.file = file;
        local.tags = QStringLiteral("femjak");
        local.tagsGeneral = local.tags;
        local.postUrl = remote.postUrl;
        QVERIFY(db.add(local));
        QCOMPARE(db.count(), 2); // rows stay; the list collapses them
        const QVector<Post> rows = db.list();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().postUrl, remote.postUrl);
        QCOMPARE(rows.first().absFile, file);
        QVERIFY(rows.first().tags.contains(QStringLiteral("nas_focus")));
        QVERIFY(rows.first().tags.contains(QStringLiteral("1soyjak")));
        // Collapsing also works when neither row is linked to the file.
        QHash<QPair<QString, qint64>, QString> clear;
        clear.insert({QStringLiteral("Nuuru"), 59918}, QString());
        clear.insert({QStringLiteral("local"), FavDb::pidFor(local)},
                     QString());
        QVERIFY(db.setLocalPaths(clear) == 2);
        QCOMPARE(db.list().size(), 1);
    }

    void localPathResolution() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        // A real file on disk.
        const QString real = tmp.filePath(QStringLiteral("pic.jpg"));
        QFile f(real);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("jpeg");
        f.close();
        Post p = samplePost();
        QVERIFY(db.add(p));
        // Remote first (no path recorded).
        QCOMPARE(db.list().first().isRemote, true);
        // Nothing recorded -> one unlinked row.
        QCOMPARE(db.unlinked().size(), 1);
        QCOMPARE(db.unlinked().first().id, p.id);
        QVERIFY(db.setLocalPath(QStringLiteral("Gelbooru"), p.id, real));
        QVERIFY(db.unlinked().isEmpty());
        const Post back = db.list().first();
        QVERIFY(!back.isRemote);
        QCOMPARE(back.absFile, real);
        QCOMPARE(back.ext, QStringLiteral("jpg"));
        // Missing file falls back to remote.
        QVERIFY(db.setLocalPath(QStringLiteral("Gelbooru"), p.id,
                                tmp.filePath(QStringLiteral("gone.jpg"))));
        QVERIFY(db.list().first().isRemote);
        // Batch paths: one transaction, per-row counts.
        Post q = samplePost();
        q.id = 555;
        QVERIFY(db.add(q));
        QHash<QPair<QString, qint64>, QString> paths;
        paths.insert({QStringLiteral("Gelbooru"), 555LL}, real);
        paths.insert({QStringLiteral("Gelbooru"), 999LL}, real); // no such row
        QCOMPARE(db.setLocalPaths(paths), 1);
        // 555 resolves locally; the gone.jpg row is reported unlinked
        // again (moved/deleted files come back for relinking).
        QCOMPARE(db.unlinked().size(), 1);
        QCOMPARE(db.unlinked().first().id, p.id);
        // 555 resolves locally; the gone.jpg row falls back to remote.
        for (const Post &b : db.list()) {
            if (b.id == 555) {
                QVERIFY(!b.isRemote);
                QCOMPARE(b.absFile, real);
            } else if (b.id == p.id) {
                QVERIFY(b.isRemote);
            }
        }
    }

    void flatRemoteRowOffersGeneralForClassification() {
        // Old LOSN imports have no untyped column value: the flat general
        // blob must still reach the cached classifier, or lucky_star stays
        // under General while downloaded siblings show Copyright.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        QVERIFY(db.add(samplePost()));
        const Post p = db.list().first();
        QCOMPARE(p.untyped, p.tagsGeneral);
        // A row with real bucket splits keeps its stored untyped list.
        Post split = samplePost();
        split.id = 2;
        split.tagsGeneral = QStringLiteral("1girl");
        split.tagsCopyright = QStringLiteral("lucky_star");
        split.untyped = QString();
        QVERIFY(db.add(split));
        for (const Post &row : db.list()) {
            if (row.id != 2)
                continue;
            QCOMPARE(row.tagsCopyright, QStringLiteral("lucky_star"));
            QVERIFY(row.untyped.isEmpty());
        }
    }

    void untypedRoundTrips() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post p = samplePost();
        p.untyped = QStringLiteral("hatsune_miku vocaloid");
        QVERIFY(db.add(p));
        QCOMPARE(db.list().first().untyped, QStringLiteral("hatsune_miku vocaloid"));
    }

    void legacyBackfill() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        {
            // Simulate a pre-untyped store.db: table without the column.
            QSqlDatabase cdb =
                QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("legacy"));
            cdb.setDatabaseName(tmp.filePath(QStringLiteral("store.db")));
            QVERIFY(cdb.open());
            QSqlQuery q(cdb);
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE favourites (site TEXT, post_id INTEGER, rating TEXT, "
                "score INTEGER, ext TEXT, tags TEXT, tags_artist TEXT, tags_character TEXT, "
                "tags_copyright TEXT, tags_general TEXT, tags_meta TEXT, file_url TEXT, "
                "sample_url TEXT, preview_url TEXT, post_url TEXT, width INTEGER, "
                "height INTEGER, added INTEGER, local_path TEXT, "
                "PRIMARY KEY (site, post_id))")));
            QVERIFY(q.exec(QStringLiteral(
                "INSERT INTO favourites (site, post_id, rating, score, ext, tags, "
                "tags_artist, tags_character, tags_copyright, tags_general, "
                "tags_meta, file_url, sample_url, preview_url, post_url, width, "
                "height, added, local_path) VALUES ('Gelbooru', 5, "
                "'general', 0, 'jpg', 'a b', '', '', '', 'a b', '', '', '', '', "
                "'', 0, 0, 0, '')")));
            cdb.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("legacy"));
        FavDb db;
        QVERIFY(db.open(tmp.path())); // migrates + backfills
        QCOMPARE(db.list().size(), 1);
        QCOMPARE(db.list().first().untyped, QStringLiteral("a b"));
    }

    void explicitRatingHealsOnList() {
        // LOSN imports store "general" with no rating source: listing
        // upgrades rows whose tags hit the explicit list (same rule the
        // scanner applies) and heals the stored value once.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post e = samplePost();
        e.id = 11;
        e.tags = QStringLiteral("1girl nude");
        e.tagsGeneral = e.tags;
        QVERIFY(db.add(e));
        Post g = samplePost();
        g.id = 12;
        QVERIFY(db.add(g)); // "1girl sky": stays general
        QVector<Post> listed = db.list();
        QCOMPARE(listed.size(), 2);
        for (const Post &p : listed) {
            if (p.id == 11) {
                QCOMPARE(p.rating, QStringLiteral("explicit"));
                QVERIFY(p.ratingInferred);
            } else {
                QCOMPARE(p.rating, QStringLiteral("general"));
                QVERIFY(!p.ratingInferred);
            }
        }
        // Stored value healed: raw SQL sees explicit, not general.
        {
            QSqlDatabase cdb =
                QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                          QStringLiteral("healcheck"));
            cdb.setDatabaseName(tmp.filePath(QStringLiteral("store.db")));
            QVERIFY(cdb.open());
            QSqlQuery q(cdb);
            QVERIFY(q.exec(QStringLiteral(
                "SELECT rating FROM favourites WHERE post_id=11")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toString(), QStringLiteral("explicit"));
            QVERIFY(q.exec(QStringLiteral(
                "SELECT rating FROM favourites WHERE post_id=12")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toString(), QStringLiteral("general"));
            cdb.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("healcheck"));
    }

    void ratingOverrideRoundTripsAndSkipsInference() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post p = samplePost();
        p.tags = p.tagsGeneral = QStringLiteral("1girl nude");
        p.rating = QStringLiteral("general");
        p.ratingOverridden = true;
        QVERIFY(db.add(p));
        QVector<Post> rows = db.list();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().rating, QStringLiteral("general"));
        QVERIFY(rows.first().ratingOverridden);
        QVERIFY(!rows.first().ratingInferred);
        QHash<QPair<QString, qint64>, QPair<QString, bool>> states;
        states.insert({QStringLiteral("Gelbooru"), 7103104},
                      {QStringLiteral("questionable"), true});
        QCOMPARE(db.setRatingStates(states), 1);
        rows = db.list();
        QCOMPARE(rows.first().rating, QStringLiteral("questionable"));
        QVERIFY(rows.first().ratingOverridden);
        states[{QStringLiteral("Gelbooru"), 7103104}] =
            {QStringLiteral("general"), false};
        QCOMPARE(db.setRatingStates(states), 1);
        rows = db.list();
        QVERIFY(!rows.first().ratingOverridden);
        QCOMPARE(rows.first().rating, QStringLiteral("explicit")); // healed
    }

    void mediaPathsIncludesBackingFile() {
        // A stray favourited as a remote row (id 0, no post page) stores
        // its media path in post_url and leaves local_path NULL. Tag
        // write-back must still find it.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        const QString file = tmp.filePath(QStringLiteral("_Stray_abc.png"));
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("png");
        f.close();
        Post p = samplePost();
        p.siteName = QStringLiteral("_Stray");
        p.id = 0;
        p.fileUrl = QStringLiteral("https://example.com/stray.png");
        p.postUrl.clear();
        p.absFile = file;
        p.tags.clear();
        p.tagsGeneral.clear();
        QVERIFY(db.add(p));
        const auto key = QPair<QString, qint64>(QStringLiteral("_Stray"),
                                                FavDb::pidFor(p));
        QVERIFY(db.localPaths().value(key).isEmpty());
        QCOMPARE(db.mediaPaths().value(key), file);
        FavDb::TagSplit split;
        split.tags = QStringLiteral("hand_tag");
        split.general = split.tags;
        QHash<QPair<QString, qint64>, FavDb::TagSplit> splits;
        splits.insert(key, split);
        QCOMPARE(db.setTagSplits(splits), 1);
        const Post row = db.list().first();
        QCOMPARE(row.tags, QStringLiteral("hand_tag"));
        QCOMPARE(row.absFile, file);
    }

    void listHealsEmptyTagsFromSidecar() {
        // Rows whose tag write-back was missed (old downloads, remote
        // backing-path strays) must show the sidecar tags on the tab
        // instead of a blank post; the heal persists once.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        const QString file = tmp.filePath(QStringLiteral("_Stray_abc.png"));
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("png");
        f.close();
        QFile s(tmp.filePath(QStringLiteral("_Stray_abc.json")));
        QVERIFY(s.open(QIODevice::WriteOnly));
        s.write(R"({"stray":true,"tags":"hand_tag other",
                    "file_ext":"png"})");
        s.close();
        Post p;
        p.isRemote = false;
        p.absFile = file;
        p.file = file;
        p.ext = QStringLiteral("png");
        p.rating = QStringLiteral("general");
        QVERIFY(db.add(p));
        QCOMPARE(db.list().first().tags, QStringLiteral("hand_tag other"));
        // Persisted: a second list does not depend on the JSON.
        QFile::remove(tmp.filePath(QStringLiteral("_Stray_abc.json")));
        QCOMPARE(db.list().first().tags, QStringLiteral("hand_tag other"));
    }

    void localPathsMap() {        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post p = samplePost();
        Post q = samplePost();
        q.id = 555;
        QVERIFY(db.add(p));
        QVERIFY(db.add(q));
        auto paths = db.localPaths();
        QCOMPARE(paths.size(), 2);
        // Nothing linked yet: both rows map to empty.
        QVERIFY(paths.value({QStringLiteral("Gelbooru"), p.id}).isEmpty());
        const QString real = tmp.filePath(QStringLiteral("pic.jpg"));
        QVERIFY(db.setLocalPath(QStringLiteral("Gelbooru"), q.id, real));
        paths = db.localPaths();
        QCOMPARE(paths.value({QStringLiteral("Gelbooru"), q.id}), real);
        QVERIFY(paths.value({QStringLiteral("Gelbooru"), p.id}).isEmpty());
    }

    void postUrlSurvivesLocalLink() {
        // The post page stays the post page after a download links
        // the row to disk (viewer/grid keep pointing at the URL).
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        const QString real = tmp.filePath(QStringLiteral("pic.jpg"));
        QFile f(real);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("jpeg");
        f.close();
        Post p = samplePost();
        QVERIFY(db.add(p));
        QVERIFY(db.setLocalPath(QStringLiteral("Gelbooru"), p.id, real));
        const Post back = db.list().first();
        QVERIFY(!back.isRemote);
        QCOMPARE(back.absFile, real);
        QCOMPARE(back.postUrl, p.postUrl);
    }

    void strayBackingFileNeverBecomesPostUrl() {
        // Non-http values in the post_url column are backing files
        // (strays), never post links.
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post p = samplePost();
        p.siteName = QStringLiteral("_Stray");
        p.postUrl.clear();
        p.absFile = tmp.filePath(QStringLiteral("stray.jpg"));
        QVERIFY(db.add(p));
        const Post back = db.list().first();
        QVERIFY(back.postUrl.isEmpty());
        QCOMPARE(back.absFile, p.absFile);
    }

    void localPostsUseAbsFile() {        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FavDb db;
        QVERIFY(db.open(tmp.path()));
        Post p;
        p.absFile = QStringLiteral("/pics/a.jpg");
        p.ext = QStringLiteral("jpg");
        p.tags = QStringLiteral("solo");
        p.tagsGeneral = p.tags;
        p.hasMeta = true;
        QVERIFY(db.add(p)); // site "local", id 0
        const QVector<Post> posts = db.list();
        QCOMPARE(posts.size(), 1);
        QVERIFY(!posts.first().isRemote);
        QCOMPARE(posts.first().absFile, QStringLiteral("/pics/a.jpg"));
        QCOMPARE(posts.first().category, QStringLiteral("pics"));
    }

    void pidForGaps() {
        // local post keys by absFile hash
        Post local;
        local.isRemote = false;
        local.siteName.clear();
        local.absFile = QStringLiteral("/pics/a.jpg");
        const qint64 localId = FavDb::pidFor(local);
        QVERIFY(localId > 0);
        // same path -> same id
        Post local2 = local;
        QCOMPARE(FavDb::pidFor(local2), localId);
        // remote with real id -> id
        Post remote;
        remote.isRemote = true;
        remote.siteName = QStringLiteral("Gelbooru");
        remote.id = 42;
        QCOMPARE(FavDb::pidFor(remote), 42LL);
        // id-less remote keys by fileUrl
        Post idless;
        idless.isRemote = true;
        idless.siteName = QStringLiteral("_Stray");
        idless.id = 0;
        idless.fileUrl = QStringLiteral("https://example.com/a.png");
        const qint64 idlessId = FavDb::pidFor(idless);
        QVERIFY(idlessId > 0);
        QVERIFY(idlessId != localId);
        // different url -> different id
        Post idless2 = idless;
        idless2.fileUrl = QStringLiteral("https://example.com/b.png");
        QVERIFY(FavDb::pidFor(idless2) != idlessId);
        // id-less with empty fileUrl falls back to absFile
        Post idless3;
        idless3.isRemote = true;
        idless3.siteName = QStringLiteral("_Stray");
        idless3.id = 0;
        idless3.absFile = QStringLiteral("/tmp/x.jpg");
        QVERIFY(FavDb::pidFor(idless3) > 0);
        // empty input -> stable id of empty string (still >0? could be 0 masked)
        Post empty;
        empty.isRemote = true;
        empty.siteName = QStringLiteral("X");
        empty.id = 0;
        // fileUrl and absFile both empty -> stableId("")
        const qint64 emptyId = FavDb::pidFor(empty);
        QVERIFY(emptyId >= 0);
    }
};

int main(int argc, char *argv[]) {
    // QCoreApplication (not appless): QSqlDatabase and friends
    // require an application instance. Still no display needed.
    QCoreApplication app(argc, argv);
    TestFavDb tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_favdb.moc"
