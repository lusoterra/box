// Persistent tag vocabulary cache: prefix queries ranked by post count,
// favourite tags lifted, counts never shrink, rows survive a reopen.
#include "tagcountcache.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

namespace {
CachedTag row(const QString &tag, int count,
              const QString &bucket = QStringLiteral("general")) {
    CachedTag t;
    t.tag = tag;
    t.bucket = bucket;
    t.count = count;
    return t;
}
} // namespace

class TestTagCountCache : public QObject {
    Q_OBJECT
private slots:
    void prefixMatchesOnly() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TagCountCache cache;
        QVERIFY(cache.open(TagCountCache::dbPath(dir.path())));
        cache.upsert({row(QStringLiteral("blue_sky"), 900),
                      row(QStringLiteral("sky"), 500),
                      row(QStringLiteral("bluesky"), 10)});
        const auto out = cache.suggest(QStringLiteral("bl"), 10);
        QCOMPARE(out.size(), 2);
        QCOMPARE(out.at(0).tag, QStringLiteral("blue_sky"));
        QCOMPARE(out.at(1).tag, QStringLiteral("bluesky"));
        // Substring (not a prefix) never shows up.
        QCOMPARE(cache.suggest(QStringLiteral("sky"), 10).size(), 1);
    }

    void ranksExactThenFavThenCount() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TagCountCache cache;
        QVERIFY(cache.open(TagCountCache::dbPath(dir.path())));
        cache.upsert({row(QStringLiteral("sailor_moon"), 40),
                      row(QStringLiteral("sailor"), 90),
                      row(QStringLiteral("sailor_uniform"), 900)});
        QSet<QString> fav{QStringLiteral("sailor_moon")};
        const auto out = cache.suggest(QStringLiteral("sailor"), 10, fav);
        // Exact tag, then the favourite, then plain matches by count.
        QCOMPARE(out.at(0).tag, QStringLiteral("sailor"));
        QCOMPARE(out.at(1).tag, QStringLiteral("sailor_moon"));
        QCOMPARE(out.at(2).tag, QStringLiteral("sailor_uniform"));
        // Without the favourite, counts decide.
        const auto plain = cache.suggest(QStringLiteral("sailor"), 10);
        QCOMPARE(plain.at(1).tag, QStringLiteral("sailor_uniform"));
        QCOMPARE(plain.at(2).tag, QStringLiteral("sailor_moon"));
    }

    void broadPrefixKeepsTopCounts() {
        // The two-char bucket index must preserve the "most popular first"
        // contract when many rows share the same broad prefix.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TagCountCache cache;
        QVERIFY(cache.open(TagCountCache::dbPath(dir.path())));
        QVector<CachedTag> rows;
        for (int i = 0; i < 200; ++i)
            rows.append(row(QStringLiteral("tag_number_%1").arg(i), i));
        rows.append(row(QStringLiteral("tag_number_999"), 100000));
        cache.upsert(rows);
        const auto out = cache.suggest(QStringLiteral("tag_number"), 10);
        QCOMPARE(out.size(), 10);
        QCOMPARE(out.first().tag, QStringLiteral("tag_number_999"));
        QCOMPARE(out.first().count, 100000);
        QCOMPARE(out.at(1).count, 199);
    }

    void countsNeverShrink() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TagCountCache cache;
        QVERIFY(cache.open(TagCountCache::dbPath(dir.path())));
        cache.upsert({row(QStringLiteral("cat"), 500)});
        cache.upsert({row(QStringLiteral("cat"), 0)});
        cache.upsert({row(QStringLiteral("CAT"), 120, QStringLiteral("artist"))});
        const auto out = cache.suggest(QStringLiteral("cat"), 5);
        QCOMPARE(out.size(), 1);
        QCOMPARE(out.at(0).count, 500); // the 0/120 answers did not demote it
        QCOMPARE(out.at(0).tag, QStringLiteral("CAT")); // newest spelling wins
        QCOMPARE(out.at(0).bucket, QStringLiteral("artist"));
    }

    void bucketMapKeepsBuckets() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TagCountCache cache;
        QVERIFY(cache.open(TagCountCache::dbPath(dir.path())));
        cache.upsert({row(QStringLiteral("izumi_konata"), 500,
                          QStringLiteral("character")),
                      row(QStringLiteral("lucky_star"), 300,
                          QStringLiteral("copyright")),
                      row(QStringLiteral("rare_tag"), 1,
                          QStringLiteral("artist"))});
        const auto map = cache.bucketMap(0);
        QCOMPARE(map.value(QStringLiteral("izumi_konata")),
                 QStringLiteral("character"));
        QCOMPARE(map.value(QStringLiteral("lucky_star")),
                 QStringLiteral("copyright"));
        QCOMPARE(map.value(QStringLiteral("rare_tag")),
                 QStringLiteral("artist"));
        const auto popular = cache.bucketMap(100);
        QVERIFY(popular.contains(QStringLiteral("izumi_konata")));
        QVERIFY(!popular.contains(QStringLiteral("rare_tag")));
    }

    void suggestReportsFreshness() {
        // The popup treats rows older than a week as stale; the cache must
        // report when each row was last confirmed.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TagCountCache cache;
        QVERIFY(cache.open(TagCountCache::dbPath(dir.path())));
        cache.upsert({row(QStringLiteral("paper"), 42)});
        const auto out = cache.suggest(QStringLiteral("pa"), 5);
        QCOMPARE(out.size(), 1);
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        QVERIFY(out.at(0).updated > 0);
        QVERIFY(out.at(0).updated <= now + 5);
        QVERIFY(now - out.at(0).updated < 60);
    }

    void survivesReopen() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = TagCountCache::dbPath(dir.path());
        {
            TagCountCache first;
            QVERIFY(first.open(path));
            first.upsert({row(QStringLiteral("blonde_hair"), 120000)});
            QCOMPARE(first.size(), 1);
        }
        TagCountCache second;
        QVERIFY(second.open(path)); // migration path (existing file)
        const auto out = second.suggest(QStringLiteral("blo"), 5);
        QCOMPARE(out.size(), 1);
        QCOMPARE(out.at(0).tag, QStringLiteral("blonde_hair"));
        QCOMPARE(out.at(0).count, 120000);
    }

    void zeroCountPrunedOnOpen() {
        // Aliases/empties reported with count 0 never complete a search:
        // opening the cache drops them (anything real is re-reported
        // with its count on next use; MAX() still protects live rows).
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = TagCountCache::dbPath(dir.path());
        {
            QSqlDatabase db =
                QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"));
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE tags (name TEXT PRIMARY KEY COLLATE NOCASE,"
                "tag TEXT NOT NULL,bucket TEXT NOT NULL DEFAULT 'general',"
                "count INTEGER NOT NULL DEFAULT 0,"
                "updated INTEGER NOT NULL DEFAULT 0)")));
            QVERIFY(q.exec(QStringLiteral(
                "INSERT INTO tags VALUES "
                "('junk', 'junk', 'general', 0, 1),"
                "('real', 'real', 'general', 42, 1)")));
            db.close();
        }
        QSqlDatabase::removeDatabase(QSqlDatabase::database().connectionName());
        TagCountCache cache;
        QVERIFY(cache.open(path));
        QCOMPARE(cache.size(), 1);
        QCOMPARE(cache.suggest(QStringLiteral("re"), 5).size(), 1);
        QVERIFY(cache.suggest(QStringLiteral("ju"), 5).isEmpty());
    }

    void emptyInputsAreSafe() {
        TagCountCache closed;
        QCOMPARE(closed.size(), 0);
        QVERIFY(closed.suggest(QStringLiteral("ab"), 5).isEmpty());
        closed.upsert({row(QStringLiteral("ab"), 5)}); // no DB: no crash
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TagCountCache cache;
        QVERIFY(cache.open(TagCountCache::dbPath(dir.path())));
        QVERIFY(cache.suggest(QString(), 5).isEmpty());
        QVERIFY(cache.suggest(QStringLiteral("ab"), 0).isEmpty());
        cache.upsert({}); // empty batch: no-op
        cache.upsert({row(QString(), 5)}); // blank name dropped
        QCOMPARE(cache.size(), 0);
    }

};

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    TestTagCountCache tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_tagcountcache.moc"
