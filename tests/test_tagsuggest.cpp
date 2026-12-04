// Remote tag autocomplete response parsers: per-engine shapes, buckets,
// caps, garbage tolerance.
#include "tagsuggest.h"

#include "tagcountcache.h"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <QtTest>

#include <utility>

class TestTagSuggest : public QObject {
    Q_OBJECT
private slots:
    void danbooru() {
        const QByteArray body =
            R"([{"name":"hatsune_miku","category":4,"post_count":500},
                {"name":"vocaloid","category":3,"post_count":300},
                {"name":"","category":1,"post_count":1}])";
        const auto out = TagSuggester::parse(BooruEngine::Danbooru, body);
        QCOMPARE(out.size(), 2);
        QCOMPARE(out.at(0).tag, QStringLiteral("hatsune_miku"));
        QCOMPARE(out.at(0).bucket, QStringLiteral("character"));
        QCOMPARE(out.at(0).count, 500);
        QCOMPARE(out.at(1).bucket, QStringLiteral("copyright"));
    }

    void gelbooru() {
        const QByteArray body =
            R"({"tag":[{"id":1,"name":"an_artist","type":1,"count":50}]})";
        const auto out = TagSuggester::parse(BooruEngine::Gelbooru, body);
        QCOMPARE(out.size(), 1);
        QCOMPARE(out.at(0).tag, QStringLiteral("an_artist"));
        QCOMPARE(out.at(0).bucket, QStringLiteral("artist"));
        QCOMPARE(out.at(0).count, 50);
        // Bare arrays tolerated too.
        const auto bare = TagSuggester::parse(
            BooruEngine::Gelbooru, QByteArray(R"([{"name":"x","type":0,"count":2}])"));
        QCOMPARE(bare.size(), 1);
        QCOMPARE(bare.at(0).bucket, QStringLiteral("general"));
    }

    void moebooru() {
        const QByteArray body = R"([{"name":"twintails","type":0,"count":9}])";
        const auto out = TagSuggester::parse(BooruEngine::Moebooru, body);
        QCOMPARE(out.size(), 1);
        QCOMPARE(out.at(0).bucket, QStringLiteral("general"));
    }

    void szuru() {
        const QByteArray body =
            R"({"results":[{"names":["some_series"],"category":"series","usages":7},
                {"names":[],"category":"artist","usages":1}]})";
        const auto out = TagSuggester::parse(BooruEngine::Szurubooru, body);
        QCOMPARE(out.size(), 1); // empty-names entry skipped
        QCOMPARE(out.at(0).tag, QStringLiteral("some_series"));
        QCOMPARE(out.at(0).bucket, QStringLiteral("copyright"));
        QCOMPARE(out.at(0).count, 7);
    }

    void garbageAndShimmie() {
        QVERIFY(TagSuggester::parse(BooruEngine::Danbooru, QByteArray("nope")).isEmpty());
        QVERIFY(TagSuggester::parse(BooruEngine::Gelbooru, QByteArray("{}")).isEmpty());
        QVERIFY(TagSuggester::parse(BooruEngine::Szurubooru, QByteArray("[]")).isEmpty());
        QVERIFY(TagSuggester::parse(BooruEngine::Shimmie, QByteArray("[{}]")).isEmpty());
    }

    void localSuggestionsUseCacheWithoutNetwork() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TagCountCache cache;
        QVERIFY(cache.open(TagCountCache::dbPath(dir.path())));
        CachedTag row;
        row.tag = QStringLiteral("needy_girl_overdose");
        row.bucket = QStringLiteral("copyright");
        row.count = 6647;
        cache.upsert({row});

        BooruSite site;
        site.key = QStringLiteral("soy");
        site.engine = BooruEngine::Nuuru;
        site.baseUrl = QStringLiteral("https://soybooru.com");
        TagSuggester suggester;
        suggester.setTagCache(&cache);

        bool fired = false;
        QString firedKey, firedPrefix;
        QVector<TagSuggestion> got;
        QObject::connect(
            &suggester, &TagSuggester::localReady,
            [&](const QString &key, const QString &prefix,
                QVector<TagSuggestion> rows) {
                fired = true;
                firedKey = key;
                firedPrefix = prefix;
                got = std::move(rows);
            });
        suggester.suggestLocal(site, QStringLiteral("nee"));
        QVERIFY(fired);
        QCOMPARE(firedKey, QStringLiteral("soy"));
        QCOMPARE(firedPrefix, QStringLiteral("nee"));
        QCOMPARE(got.size(), 1);
        QCOMPARE(got.first().tag, QStringLiteral("needy_girl_overdose"));
        QCOMPARE(got.first().count, 6647);

        // No local rows for an unrelated prefix: stay silent (the popup
        // keeps whatever it had until the network answers).
        fired = false;
        suggester.suggestLocal(site, QStringLiteral("zzz"));
        QVERIFY(!fired);
    }

    void zeroCountDropped() {
        // 0-post rows (aliases, empties) never complete a search - they
        // are dropped at parse for every engine that reports counts.
        const auto dan = TagSuggester::parse(
            BooruEngine::Danbooru,
            QByteArray(R"([{"name":"real","category":0,"post_count":5},)"
                       R"({"name":"alias","category":0,"post_count":0}])"));
        QCOMPARE(dan.size(), 1);
        QCOMPARE(dan.at(0).tag, QStringLiteral("real"));
        const auto gel = TagSuggester::parse(
            BooruEngine::Gelbooru,
            QByteArray(R"({"tag":[{"name":"real","type":0,"count":3},)"
                       R"({"name":"junk","type":0,"count":0}]})"));
        QCOMPARE(gel.size(), 1);
        QCOMPARE(gel.at(0).tag, QStringLiteral("real"));
        const auto e6 = TagSuggester::parse(
            BooruEngine::E621,
            QByteArray(R"([{"name":"real","category":0,"post_count":9},)"
                       R"({"name":"junk","category":5,"post_count":0}])"));
        QCOMPARE(e6.size(), 1);
        QCOMPARE(e6.at(0).tag, QStringLiteral("real"));
        // AnimePictures reports no counts: zero there means unknown,
        // not empty - those rows must survive.
        const auto ap = TagSuggester::parse(
            BooruEngine::AnimePictures,
            QByteArray(R"({"tags":[{"t":"long hair","c":2,"id":1}]})"));
        QCOMPARE(ap.size(), 1);
        QCOMPARE(ap.at(0).tag, QStringLiteral("long_hair"));
        QCOMPARE(ap.at(0).count, 0);
    }

    void metaForNuuruSorts() {
        auto tags = [](const QVector<TagSuggestion> &v) {
            QStringList out;
            for (const TagSuggestion &s : v)
                out << s.tag;
            return out;
        };
        QCOMPARE(tags(TagSuggester::metaFor(QStringLiteral("sort:sc"),
                                            BooruEngine::Nuuru)),
                 QStringList({QStringLiteral("sort:score"),
                              QStringLiteral("sort:score_asc"),
                              QStringLiteral("sort:score_desc")}));
        QVERIFY(TagSuggester::metaFor(QStringLiteral("sort:zzz"),
                                      BooruEngine::Nuuru)
                    .isEmpty());
        // Rating has no verified Nuuru spelling: nothing offered.
        QVERIFY(TagSuggester::metaFor(QStringLiteral("rating:e"),
                                      BooruEngine::Nuuru)
                    .isEmpty());
        QVERIFY(TagSuggester::metaFor(QStringLiteral("sky"),
                                      BooruEngine::Nuuru)
                    .isEmpty());
    }

    void metaForRatings() {
        const auto tags = TagSuggester::metaFor(QStringLiteral("rating:e"),
                                                BooruEngine::Danbooru);
        QCOMPARE(tags.size(), 1);
        QCOMPARE(tags.first().tag, QStringLiteral("rating:explicit"));
        // Shimmie keeps rating: tokens server-side (translate only
        // strips them for Hybooru/Nuuru), so offer it there.
        QCOMPARE(TagSuggester::metaFor(QStringLiteral("rating:e"),
                                       BooruEngine::Shimmie)
                     .size(),
                 1);
    }

    void popularityLabels() {
        QCOMPARE(TagSuggester::formatCount(0), QString());
        QCOMPARE(TagSuggester::formatCount(7), QStringLiteral("7"));
        QCOMPARE(TagSuggester::formatCount(999), QStringLiteral("999"));
        QCOMPARE(TagSuggester::formatCount(1000), QStringLiteral("1k"));
        QCOMPARE(TagSuggester::formatCount(7500), QStringLiteral("7.5k"));
        QCOMPARE(TagSuggester::formatCount(500000), QStringLiteral("500k"));
        QCOMPARE(TagSuggester::formatCount(1000000), QStringLiteral("1M"));
        QCOMPARE(TagSuggester::formatCount(1500000), QStringLiteral("1.5M"));
    }

    void capped() {
        // Parsers keep a wider pool (64) so ranking happens before the
        // suggestion cap: truncating the API order to 24 threw away the
        // popular rows the ranked popup needed.
        QByteArray body = "[";
        for (int i = 0; i < 80; ++i)
            body += QString(R"({"name":"t%1","category":0,"post_count":%1},)").arg(i).toUtf8();
        body.chop(1);
        body += "]";
        QCOMPARE(TagSuggester::parse(BooruEngine::Danbooru, body).size(), 64);
        QCOMPARE(TagSuggester::parse(BooruEngine::Danbooru, "[" + body.mid(1))
                     .size(),
                 64); // malformed tail: still bounded, no overflow
    }

    void gelbooruXmlFallback() {
        // Older builds (Safebooru) answer the tag endpoint with XML:
        // same attributes, must parse instead of yielding nothing.
        const QByteArray body =
            R"(<?xml version="1.0" encoding="UTF-8"?><tags type="array"><tag type="0" count="3" name="sky-raft" id="59190"/><tag type="1" count="1" name="skyqidog" id="59541"/><tag count="1" name="" id="1"/></tags>)";
        const auto out = TagSuggester::parse(BooruEngine::Gelbooru, body);
        QCOMPARE(out.size(), 2);
        QCOMPARE(out.at(0).tag, QStringLiteral("sky-raft"));
        QCOMPARE(out.at(0).bucket, QStringLiteral("general"));
        QCOMPARE(out.at(0).count, 3);
        QCOMPARE(out.at(1).bucket, QStringLiteral("artist"));
    }

    void mergeKeepsPopularityOnDuplicate() {
        // Local rows are appended first; the popup rebuilds them from the
        // model (no count) and remote answers merge in later. The richer
        // count must survive the dedupe, not be erased by the first copy.
        QVector<TagSuggestion> local(1), remote(1);
        local[0].tag = QStringLiteral("roadrunner");
        local[0].bucket = QStringLiteral("general");
        local[0].count = 0;
        remote[0].tag = QStringLiteral("roadrunner");
        remote[0].bucket = QStringLiteral("character");
        remote[0].count = 4100;
        const auto merged =
            TagSuggester::merge(QStringLiteral("road"), local, remote);
        QCOMPARE(merged.size(), 1);
        QCOMPARE(merged.at(0).count, 4100);
        QCOMPARE(merged.at(0).bucket, QStringLiteral("character"));
    }

    void rankOrdersExactFirst() {
        // API order is count-only: ranking lifts the exact tag above
        // higher-count prefix matches, keeps prefix by count, and sinks
        // non-matches last (the popup prefix-filters them away anyway).
        auto sug = [](const char *tag, int count) {
            TagSuggestion s;
            s.tag = QString::fromLatin1(tag);
            s.count = count;
            return s;
        };
        const QVector<TagSuggestion> in = {
            sug("skyline", 9000), sug("SKY", 30), sug("unrelated", 99999),
            sug("skydive", 400)};
        const auto out = TagSuggester::rank(QStringLiteral("sky"), in);
        QCOMPARE(out.size(), 4);
        QCOMPARE(out.at(0).tag, QStringLiteral("SKY")); // exact, case-insensitive
        QCOMPARE(out.at(1).tag, QStringLiteral("skyline")); // prefix by count
        QCOMPARE(out.at(2).tag, QStringLiteral("skydive"));
        QCOMPARE(out.at(3).tag, QStringLiteral("unrelated")); // sunk
        // Longer tags win count ties over short noise.
        const QVector<TagSuggestion> tied = {sug("sob", 5), sug("sober_long", 5)};
        QCOMPARE(TagSuggester::rank(QStringLiteral("so"), tied).at(0).tag,
                 QStringLiteral("sober_long"));
        QVERIFY(TagSuggester::rank(QStringLiteral("so"), {}).isEmpty());
    }

    void rankFavTagsFirst() {
        // Starred prefix matches outrank higher-count plain ones; the
        // exact tag still wins over a starred non-exact tag.
        auto sug = [](const char *tag, int count) {
            TagSuggestion s;
            s.tag = QString::fromLatin1(tag);
            s.count = count;
            return s;
        };
        const QSet<QString> fav = {QStringLiteral("skydive")};
        const QVector<TagSuggestion> in = {
            sug("skyline", 9000), sug("skydive", 400), sug("sky", 30)};
        const auto out = TagSuggester::rank(QStringLiteral("sky"), in, fav);
        QCOMPARE(out.at(0).tag, QStringLiteral("sky")); // exact still first
        QCOMPARE(out.at(1).tag, QStringLiteral("skydive")); // starred prefix
        QCOMPARE(out.at(2).tag, QStringLiteral("skyline"));
        // No favs: previous order stands.
        const auto plain = TagSuggester::rank(QStringLiteral("sky"), in);
        QCOMPARE(plain.at(1).tag, QStringLiteral("skyline"));
    }

    void mergeRanksUnion() {
        // Union + one global relevance pass (was: locals-first fill that
        // starved server hits when the local vocabulary was rich enough
        // to fill the cap alone). Dupes collapse, keeping the higher
        // popularity and the richer bucket; an empty remote never blanks
        // good local answers.
        auto sug = [](const char *tag, const char *bucket, int count) {
            TagSuggestion s;
            s.tag = QString::fromLatin1(tag);
            s.bucket = QString::fromLatin1(bucket);
            s.count = count;
            return s;
        };
        const QVector<TagSuggestion> local = {
            sug("sky", "general", 30), sug("skyblue", "general", 5)};
        const QVector<TagSuggestion> remote = {
            sug("SKY", "general", 999), // dupe: higher count wins
            sug("skyline", "general", 400)};
        const auto merged =
            TagSuggester::merge(QStringLiteral("sky"), local, remote);
        QCOMPARE(merged.size(), 3);
        QCOMPARE(merged.at(0).tag, QStringLiteral("sky"));
        QCOMPARE(merged.at(0).count, 999); // richer popularity survives
        QCOMPARE(merged.at(1).tag, QStringLiteral("skyline"));
        QCOMPARE(merged.at(2).tag, QStringLiteral("skyblue"));
        // Empty remote keeps locals untouched.
        QCOMPARE(TagSuggester::merge(QStringLiteral("sky"), local, {}).size(),
                 2);
        QVERIFY(TagSuggester::merge(QStringLiteral("x"), {}, {}).isEmpty());
        // Rich local vocabularies no longer starve ranked server hits:
        // a higher-count remote row outranks the locals either way.
        QVector<TagSuggestion> many;
        for (int i = 0; i < 20; ++i)
            many.append(sug(QByteArray("sky" + QByteArray::number(i)).constData(),
                            "general", i));
        const auto big =
            TagSuggester::merge(QStringLiteral("sky"), many, remote);
        QCOMPARE(big.size(), 20); // default cap
        // "SKY" is an exact (case-insensitive) match, so it still wins;
        // the high-count server hit follows, then the best locals.
        QCOMPARE(big.at(0).tag, QStringLiteral("SKY"));
        QCOMPARE(big.at(1).tag, QStringLiteral("skyline"));
        QCOMPARE(big.at(2).tag, QStringLiteral("sky19"));
    }};

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    TestTagSuggest tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_tagsuggest.moc"
