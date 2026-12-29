// Sidecar metadata parsing: LOSN/testfile, Danbooru/Gelbooru native,
// flat gallery-dl, explicit inference, sidecar refresh merges.
#include "metaparser.h"
#include "tagoverride.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QCoreApplication>
#include <QtTest>

namespace {
QJsonObject tagObj(const char *name, const char *type) {
    QJsonObject o;
    o[QStringLiteral("fullString")] = QString::fromLatin1(name);
    o[QStringLiteral("tagType")] = QString::fromLatin1(type);
    return o;
}

QJsonObject losnSidecar(const QStringList &names, const QString &rating = QStringLiteral("g")) {
    QJsonObject o;
    o[QStringLiteral("serverId")] = QStringLiteral("11984812");
    o[QStringLiteral("score")] = QStringLiteral("7");
    o[QStringLiteral("rating")] = rating;
    QJsonArray tags;
    for (const QString &n : names)
        tags.append(tagObj(n.toLatin1().constData(), "none"));
    o[QStringLiteral("tags")] = tags;
    o[QStringLiteral("sources")] =
        QJsonArray{QStringLiteral("https://x.com/u/status/1")};
    o[QStringLiteral("postDate")] = QStringLiteral("2026-08-13T04:54:42.580");
    o[QStringLiteral("postURL")] = QStringLiteral("https://danbooru.donmai.us/posts/11984812");
    o[QStringLiteral("width")] = 100;
    o[QStringLiteral("height")] = 200;
    return o;
}
} // namespace

class TestMetaParser : public QObject {
    Q_OBJECT
private slots:
    void losnBucketsAndUntyped() {
        QJsonObject o = losnSidecar({});
        QJsonArray tags;
        tags.append(tagObj("1girl", "none"));
        tags.append(tagObj("some_artist", "artist"));
        tags.append(tagObj("some_char", "character"));
        tags.append(tagObj("some_series", "copyright"));
        tags.append(tagObj("tall_image", "meta"));
        o[QStringLiteral("tags")] = tags;
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.id, 11984812LL);
        QCOMPARE(p.score, 7);
        QCOMPARE(p.rating, QStringLiteral("general"));
        QVERIFY(!p.ratingInferred);
        QCOMPARE(p.tagsArtist, QStringLiteral("some_artist"));
        QCOMPARE(p.tagsCharacter, QStringLiteral("some_char"));
        QCOMPARE(p.tagsCopyright, QStringLiteral("some_series"));
        QCOMPARE(p.tagsMeta, QStringLiteral("tall_image"));
        QCOMPARE(p.untyped, QStringLiteral("1girl")); // "none" stays reclassifiable
        QVERIFY(p.tagsGeneral.contains(QStringLiteral("1girl")));
        QCOMPARE(p.source, QStringLiteral("https://x.com/u/status/1"));
        QCOMPARE(p.postUrl, QStringLiteral("https://danbooru.donmai.us/posts/11984812"));
        QCOMPARE(p.width, 100);
        QCOMPARE(p.height, 200);
        QVERIFY(p.hasMeta);
    }

    void losnExplicitInference() {
        Post p;
        QVERIFY(MetaParser::parse(losnSidecar({QStringLiteral("1girl"), QStringLiteral("blowjob")}), p));
        QCOMPARE(p.rating, QStringLiteral("explicit"));
        QVERIFY(p.ratingInferred);
    }

    void losnAmbiguousTagStaysGeneral() {
        // Regression guard for the deliberate "breasts" exclusion.
        Post p;
        QVERIFY(MetaParser::parse(losnSidecar({QStringLiteral("breasts")}), p));
        QCOMPARE(p.rating, QStringLiteral("general"));
        QVERIFY(!p.ratingInferred);
    }

    void losnAlreadyExplicitNotInferred() {
        Post p;
        QVERIFY(MetaParser::parse(losnSidecar({QStringLiteral("blowjob")}, QStringLiteral("e")), p));
        QCOMPARE(p.rating, QStringLiteral("explicit"));
        QVERIFY(!p.ratingInferred);
    }

    void danbooruNative() {
        QJsonObject o;
        o[QStringLiteral("id")] = 42;
        QJsonObject score;
        score[QStringLiteral("total")] = 5;
        o[QStringLiteral("score")] = score;
        o[QStringLiteral("rating")] = QStringLiteral("s");
        o[QStringLiteral("tag_string_artist")] = QStringLiteral("some_artist");
        o[QStringLiteral("tag_string_character")] = QStringLiteral("");
        o[QStringLiteral("tag_string_copyright")] = QStringLiteral("some_series");
        o[QStringLiteral("tag_string_general")] = QStringLiteral("1girl sky");
        o[QStringLiteral("tag_string_meta")] = QStringLiteral("tall_image");
        o[QStringLiteral("image_width")] = 800;
        o[QStringLiteral("image_height")] = 1200;
        o[QStringLiteral("source")] = QStringLiteral("https://example.com");
        o[QStringLiteral("created_at")] = QStringLiteral("2024-01-01T00:00:00Z");
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.id, 42LL);
        QCOMPARE(p.score, 5);
        QCOMPARE(p.rating, QStringLiteral("sensitive"));
        QCOMPARE(p.tagsArtist, QStringLiteral("some_artist"));
        QCOMPARE(p.title, QStringLiteral("some_artist")); // first artist
        QCOMPARE(p.width, 800);
        QCOMPARE(p.height, 1200);
        QCOMPARE(p.date, QStringLiteral("2024-01-01T00:00:00Z"));
    }

    void danbooruNativeFallbacks() {
        QJsonObject o;
        o[QStringLiteral("id")] = 7;
        o[QStringLiteral("score")] = 3;
        o[QStringLiteral("rating")] = QStringLiteral("g");
        o[QStringLiteral("tag_string")] = QStringLiteral("solo"); // no _general
        o[QStringLiteral("width")] = 640;                         // no image_width
        o[QStringLiteral("height")] = 480;
        o[QStringLiteral("sources")] =
            QJsonArray{QStringLiteral(""), QStringLiteral("https://src.example")};
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.tagsGeneral, QStringLiteral("solo"));
        QCOMPARE(p.width, 640);
        QCOMPARE(p.height, 480);
        QCOMPARE(p.source, QStringLiteral("https://src.example"));
        QVERIFY(p.title.isEmpty()); // no artist
    }

    void gelbooruNativeBlob() {
        QJsonObject o;
        o[QStringLiteral("id")] = 9;
        o[QStringLiteral("score")] = QStringLiteral("11");
        o[QStringLiteral("rating")] = QStringLiteral("general");
        o[QStringLiteral("tags")] = QStringLiteral("1girl sky school_uniform");
        o[QStringLiteral("width")] = 500;
        o[QStringLiteral("height")] = 500;
        o[QStringLiteral("source")] = QStringLiteral("s");
        o[QStringLiteral("created_at")] = QStringLiteral("d");
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.tagsGeneral, QStringLiteral("1girl sky school_uniform"));
        QCOMPARE(p.untyped, QStringLiteral("1girl sky school_uniform"));
        QCOMPARE(p.score, 11);
        QVERIFY(p.hasMeta);
    }

    void strayTagsLandInGeneralAndUntyped() {
        // Hand-tagged strays: flat tag string with the stray marker.
        // General for display AND untyped so the classify pipeline
        // (manual overrides + online fetch) can categorize them.
        QJsonObject o;
        o[QStringLiteral("tags")] = QStringLiteral("hatsune_miku sky");
        o[QStringLiteral("file_ext")] = QStringLiteral("jpg");
        o[QStringLiteral("md5")] = QStringLiteral("d41d8cd98f00b204e9800998ecf8427e");
        o[QStringLiteral("stray")] = true;
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.tagsGeneral, QStringLiteral("hatsune_miku sky"));
        QCOMPARE(p.untyped, QStringLiteral("hatsune_miku sky"));
        QVERIFY(p.tags.contains(QStringLiteral("hatsune_miku")));
        QVERIFY(p.tagsArtist.isEmpty());
        QVERIFY(p.hasMeta);
    }

    void galleryDlFlatMergesCombined() {
        QJsonObject o;
        o[QStringLiteral("id")] = 3;
        o[QStringLiteral("score")] = 1;
        o[QStringLiteral("rating")] = QStringLiteral("g");
        o[QStringLiteral("tags_artist")] = QStringLiteral("a");
        o[QStringLiteral("tags_general")] = QStringLiteral("1girl");
        o[QStringLiteral("tags")] = QStringLiteral("1girl sky"); // dup + new
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.tagsGeneral, QStringLiteral("1girl sky")); // merged, deduped
        QVERIFY(p.tags.contains(QStringLiteral("sky")));
    }

    void szuruNativeSidecar() {
        QJsonObject o;
        o[QStringLiteral("id")] = 12;
        o[QStringLiteral("safety")] = QStringLiteral("unsafe");
        QJsonArray tags;
        QJsonObject artist;
        artist[QStringLiteral("names")] = QJsonArray{QStringLiteral("an_artist")};
        artist[QStringLiteral("category")] = QStringLiteral("artist");
        tags.append(artist);
        QJsonObject series;
        series[QStringLiteral("names")] = QJsonArray{QStringLiteral("some_series")};
        series[QStringLiteral("category")] = QStringLiteral("series");
        tags.append(series);
        QJsonObject dirty;
        dirty[QStringLiteral("names")] = QJsonArray{QStringLiteral("bad,tag")};
        dirty[QStringLiteral("category")] = QStringLiteral("general");
        tags.append(dirty);
        o[QStringLiteral("tags")] = tags;
        o[QStringLiteral("canvasWidth")] = 1000;
        o[QStringLiteral("canvasHeight")] = 500;
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.id, 12LL);
        QCOMPARE(p.rating, QStringLiteral("explicit"));
        QCOMPARE(p.tagsArtist, QStringLiteral("an_artist"));
        QCOMPARE(p.tagsCopyright, QStringLiteral("some_series"));
        QVERIFY(!p.tags.contains(QStringLiteral("bad,tag")));
        QVERIFY(p.hasMeta);
    }

    void nuuruSidecarKeepsTagsPageAndRating() {
        // Soybooru/Nuuru download sidecars use {name, category} tags,
        // "rating" instead of Szuru's "safety", and box writes post_url
        // into the object. All three used to be dropped on rescan.
        QJsonObject o;
        o[QStringLiteral("id")] = 59918;
        o[QStringLiteral("rating")] = QStringLiteral("explicit");
        QJsonArray tags;
        auto addTag = [&](const char *name, const char *cat) {
            QJsonObject t;
            t[QStringLiteral("name")] = QString::fromLatin1(name);
            t[QStringLiteral("category")] = QString::fromLatin1(cat);
            tags.append(t);
        };
        addTag("some_artist", "artist");
        addTag("soy_creator", "creator");
        addTag("femjak", "variant");
        addTag("nas_focus", "meta");
        addTag("1soyjak", "uncategorized");
        addTag("kazakh_soy", "namefag");
        o[QStringLiteral("tags")] = tags;
        o[QStringLiteral("post_url")] =
            QStringLiteral("https://soybooru.com/post/view/59918");
        o[QStringLiteral("md5Hash")] =
            QStringLiteral("4f0a3d37c18e61c8550ab82b94ef06a2");
        o[QStringLiteral("mimeType")] = QStringLiteral("video/mp4");
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.id, 59918LL);
        QCOMPARE(p.rating, QStringLiteral("explicit"));
        QCOMPARE(p.postUrl,
                 QStringLiteral("https://soybooru.com/post/view/59918"));
        QVERIFY(p.tagsArtist.split(u' ').contains(QStringLiteral("some_artist")));
        QVERIFY(p.tagsArtist.split(u' ').contains(QStringLiteral("soy_creator")));
        QCOMPARE(p.tagsCharacter, QStringLiteral("femjak")); // variant fold
        QVERIFY(!p.customTags.contains(QStringLiteral("variant")));
        QCOMPARE(p.tagsMeta, QStringLiteral("nas_focus"));
        QVERIFY(p.tags.contains(QStringLiteral("1soyjak")));
        // Genuinely native groups survive and stay searchable in General.
        QCOMPARE(p.customTags.value(QStringLiteral("namefag")),
                 QStringList({QStringLiteral("kazakh_soy")}));
        QVERIFY(p.tagsGeneral.split(u' ').contains(QStringLiteral("kazakh_soy")));
        QVERIFY(p.hasMeta);

        // Empty tag list still carries the native markers: the page must
        // survive (a tagless video is exactly the glegle-badge case).
        QJsonObject empty;
        empty[QStringLiteral("id")] = 59919;
        empty[QStringLiteral("mimeType")] = QStringLiteral("video/mp4");
        empty[QStringLiteral("tags")] = QJsonArray();
        empty[QStringLiteral("post_url")] =
            QStringLiteral("https://soybooru.com/post/view/59919");
        Post q;
        QVERIFY(MetaParser::parse(empty, q));
        QCOMPARE(q.id, 59919LL);
        QCOMPARE(q.postUrl, empty.value(QStringLiteral("post_url")).toString());

        // Old buggy heals stamped a foreign folder host (glegle.gallery)
        // onto the sidecar page. The Nuuru media URL still names the real
        // base, so rebuild the page from it instead of trusting the host.
        QJsonObject poisoned;
        poisoned[QStringLiteral("id")] = 59920;
        poisoned[QStringLiteral("mimeType")] = QStringLiteral("video/mp4");
        poisoned[QStringLiteral("tags")] = QJsonArray();
        poisoned[QStringLiteral("post_url")] =
            QStringLiteral("https://glegle.gallery/59920");
        poisoned[QStringLiteral("file_url")] =
            QStringLiteral("https://soybooru.com/api/booru/posts/59920/file");
        Post r;
        QVERIFY(MetaParser::parse(poisoned, r));
        QCOMPARE(r.postUrl,
                 QStringLiteral("https://soybooru.com/post/view/59920"));
        QCOMPARE(r.engineHint, QStringLiteral("nuuru"));
    }

    void szuruCustomCategoriesSurvive() {
        // Instance-native categories (meme, ...) are preserved as custom
        // buckets instead of dissolving into general, and stay searchable
        // through the combined tag blob.
        QJsonObject o;
        auto maketag = [](const char *name, const char *cat) {
            QJsonObject t;
            QJsonArray names;
            names.append(QString::fromLatin1(name));
            t[QStringLiteral("names")] = names;
            t[QStringLiteral("category")] = QString::fromLatin1(cat);
            return t;
        };
        QJsonArray tags;
        tags.append(maketag("an_artist", "artist"));
        tags.append(maketag("dank_meme", "meme"));
        tags.append(maketag("oc_guy", "oc"));
        o[QStringLiteral("tags")] = tags;
        o[QStringLiteral("safety")] = QStringLiteral("safe");
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.tagsArtist, QStringLiteral("an_artist"));
        QVERIFY(!p.tagsGeneral.contains(QStringLiteral("dank_meme")));
        QCOMPARE(p.customTags.value(QStringLiteral("meme")),
                 QStringList({QStringLiteral("dank_meme")}));
        QCOMPARE(p.customTags.value(QStringLiteral("oc")),
                 QStringList({QStringLiteral("oc_guy")}));
        QVERIFY(p.tags.contains(QStringLiteral("dank_meme")));
        QVERIFY(p.tags.contains(QStringLiteral("oc_guy")));
        QVERIFY(p.untyped.isEmpty()); // typed natively: nothing to classify
    }

    void routingByShape() {
        Post p;
        QJsonObject md5marker;
        md5marker[QStringLiteral("md5String")] = QStringLiteral("abc");
        md5marker[QStringLiteral("tags")] = QStringLiteral("solo");
        QVERIFY(MetaParser::parse(md5marker, p)); // LOSN branch
        QCOMPARE(p.tagsGeneral, QStringLiteral("solo"));
    }

    void refreshLosnRetypesTags() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString path = tmp.filePath(QStringLiteral("post.json"));
        QJsonObject cur = losnSidecar({QStringLiteral("1girl")});
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(cur).toJson(QJsonDocument::Compact));
        f.close();

        QJsonObject fresh;
        fresh[QStringLiteral("tag_string_artist")] = QStringLiteral("fresh_artist");
        fresh[QStringLiteral("tag_string_general")] = QStringLiteral("1girl sky");
        fresh[QStringLiteral("score")] = 9;
        fresh[QStringLiteral("rating")] = QStringLiteral("s");
        QVERIFY(writeRefreshedSidecar(path, fresh, QStringLiteral("danbooru")));

        QFile f2(path);
        QVERIFY(f2.open(QIODevice::ReadOnly));
        const QJsonObject back =
            QJsonDocument::fromJson(f2.readAll()).object();
        QCOMPARE(back[QStringLiteral("rating")].toString(), QStringLiteral("sensitive"));
        QCOMPARE(back[QStringLiteral("score")].toString(), QStringLiteral("9"));
        QSet<QString> types;
        for (const QJsonValue &v : back[QStringLiteral("tags")].toArray())
            types.insert(v.toObject()[QStringLiteral("fullString")].toString() + u'=' +
                         v.toObject()[QStringLiteral("tagType")].toString());
        QVERIFY(types.contains(QStringLiteral("fresh_artist=artist")));
        QVERIFY(types.contains(QStringLiteral("sky=general")));
    }

    void refreshNativeReplacesWholesale() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString path = tmp.filePath(QStringLiteral("post.json"));
        QJsonObject cur;
        cur[QStringLiteral("id")] = 1;
        cur[QStringLiteral("tag_string_general")] = QStringLiteral("old");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(cur).toJson(QJsonDocument::Compact));
        f.close();

        QJsonObject fresh;
        fresh[QStringLiteral("id")] = 2;
        fresh[QStringLiteral("tag_string_general")] = QStringLiteral("new");
        QVERIFY(writeRefreshedSidecar(path, fresh, QStringLiteral("danbooru")));
        QFile f2(path);
        QVERIFY(f2.open(QIODevice::ReadOnly));
        const QJsonObject back =
            QJsonDocument::fromJson(f2.readAll()).object();
        QCOMPARE(back[QStringLiteral("id")].toDouble(), 2.0);
        QCOMPARE(back[QStringLiteral("tag_string_general")].toString(),
                 QStringLiteral("new"));
    }

    void cachedNotesParseFromSidecar() {
        QJsonObject raw;
        raw[QStringLiteral("id")] = 42;
        raw[QStringLiteral("tag_string_general")] = QStringLiteral("solo");
        QJsonArray notes;
        QJsonObject n;
        n[QStringLiteral("x")] = 10;
        n[QStringLiteral("y")] = 20;
        n[QStringLiteral("width")] = 30;
        n[QStringLiteral("height")] = 40;
        n[QStringLiteral("body")] = QStringLiteral("hello");
        notes.append(n);
        raw[QStringLiteral("box_notes")] = notes;
        Post p;
        QVERIFY(MetaParser::parse(raw, p));
        QVERIFY(p.notesCached);
        QCOMPARE(p.cachedNotes.size(), 1);
        QCOMPARE(p.cachedNotes.at(0).x, 10);
        QCOMPARE(p.cachedNotes.at(0).w, 30);
        QCOMPARE(p.cachedNotes.at(0).body, QStringLiteral("hello"));

        // Confirmed empty: still marks the sidecar as checked so a
        // downloaded post does not refetch on every open.
        raw[QStringLiteral("box_notes")] = QJsonArray();
        Post empty;
        QVERIFY(MetaParser::parse(raw, empty));
        QVERIFY(empty.notesCached);
        QVERIFY(empty.cachedNotes.isEmpty());
        // No key at all: never checked.
        raw.remove(QStringLiteral("box_notes"));
        Post absent;
        QVERIFY(MetaParser::parse(raw, absent));
        QVERIFY(!absent.notesCached);
    }

    void writeSidecarNotesMerges() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString path = tmp.filePath(QStringLiteral("post.json"));
        QJsonObject cur;
        cur[QStringLiteral("id")] = 7;
        cur[QStringLiteral("tag_string_general")] = QStringLiteral("keep");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(cur).toJson(QJsonDocument::Compact));
        f.close();

        PostNote a;
        a.x = 1;
        a.y = 2;
        a.w = 3;
        a.h = 4;
        a.body = QStringLiteral("one");
        PostNote b;
        b.x = 5;
        b.y = 6;
        b.w = 7;
        b.h = 8;
        b.body = QStringLiteral("two");
        QVERIFY(writeSidecarNotes(path, {a, b}));

        QFile in(path);
        QVERIFY(in.open(QIODevice::ReadOnly));
        const QJsonObject back =
            QJsonDocument::fromJson(in.readAll()).object();
        QCOMPARE(back[QStringLiteral("id")].toInt(), 7);
        QCOMPARE(back[QStringLiteral("tag_string_general")].toString(),
                 QStringLiteral("keep"));
        QVERIFY(back.contains(QStringLiteral("box_notes_at")));
        const QJsonArray notes = back[QStringLiteral("box_notes")].toArray();
        QCOMPARE(notes.size(), 2);
        QCOMPARE(notes.at(1).toObject()[QStringLiteral("body")].toString(),
                 QStringLiteral("two"));
        QCOMPARE(notes.at(1).toObject()[QStringLiteral("width")].toInt(), 7);

        // Round-trip through the parser.
        Post p;
        QVERIFY(MetaParser::parse(back, p));
        QCOMPARE(p.cachedNotes.size(), 2);
        QCOMPARE(p.cachedNotes.at(0).body, QStringLiteral("one"));
    }

    void refreshNativeKeepsCachedNotes() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString path = tmp.filePath(QStringLiteral("post.json"));
        QJsonObject cur;
        cur[QStringLiteral("id")] = 1;
        cur[QStringLiteral("tag_string_general")] = QStringLiteral("old");
        QJsonArray notes;
        QJsonObject n;
        n[QStringLiteral("x")] = 1;
        n[QStringLiteral("y")] = 2;
        n[QStringLiteral("width")] = 3;
        n[QStringLiteral("height")] = 4;
        n[QStringLiteral("body")] = QStringLiteral("keep me");
        notes.append(n);
        cur[QStringLiteral("box_notes")] = notes;
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(cur).toJson(QJsonDocument::Compact));
        f.close();

        QJsonObject fresh;
        fresh[QStringLiteral("id")] = 1;
        fresh[QStringLiteral("tag_string_general")] = QStringLiteral("new");
        QVERIFY(writeRefreshedSidecar(path, fresh, QStringLiteral("danbooru")));
        QFile in(path);
        QVERIFY(in.open(QIODevice::ReadOnly));
        const QJsonObject back =
            QJsonDocument::fromJson(in.readAll()).object();
        QCOMPARE(back[QStringLiteral("tag_string_general")].toString(),
                 QStringLiteral("new"));
        QCOMPARE(back[QStringLiteral("box_notes")].toArray().size(), 1);
        QCOMPARE(back[QStringLiteral("box_notes")]
                     .toArray()
                     .at(0)
                     .toObject()[QStringLiteral("body")]
                     .toString(),
                 QStringLiteral("keep me"));
    }

    void refreshRejectsUnknown() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString path = tmp.filePath(QStringLiteral("post.json"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{\"foo\":1}");
        f.close();
        QVERIFY(!writeRefreshedSidecar(path, QJsonObject(), QStringLiteral("danbooru")));
        QVERIFY(!writeRefreshedSidecar(tmp.filePath(QStringLiteral("missing.json")),
                                       QJsonObject(), QStringLiteral("danbooru")));
    }
    void refuseArchiveWriteGaps() {
        // src/library/metaparser.cpp:440
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QDir().mkpath(tmp.filePath(QStringLiteral("dl")));
        const QString dl = tmp.filePath(QStringLiteral("dl"));
        QVERIFY(!refuseArchiveWrite(dl + QStringLiteral("/x.json"), dl));
        QVERIFY(refuseArchiveWrite(tmp.filePath(QStringLiteral("other/x.json")), dl));
        QVERIFY(refuseArchiveWrite(QString(), dl));
        QVERIFY(refuseArchiveWrite(dl + QStringLiteral("/x.json"), QString()));
    }

    void writeRefreshedSidecarGaps() {
        // src/library/metaparser.cpp:449
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dl = tmp.filePath(QStringLiteral("dl"));
        QDir().mkpath(dl);
        // losn sidecar gets re-typed tag arrays
        const QString losnPath = tmp.filePath(QStringLiteral("losn.json"));
        QJsonObject losn;
        losn[QStringLiteral("serverId")] = 1;
        losn[QStringLiteral("postURL")] = QStringLiteral("https://x/posts/1");
        losn[QStringLiteral("md5String")] = QStringLiteral("abc");
        losn[QStringLiteral("tags")] = QStringLiteral("a b");
        QJsonDocument losnDoc(losn);
        QFile lf(losnPath);
        QVERIFY(lf.open(QIODevice::WriteOnly));
        lf.write(losnDoc.toJson());
        lf.close();
        QJsonObject fresh;
        fresh[QStringLiteral("tag_string_general")] = QStringLiteral("c d");
        QVERIFY(writeRefreshedSidecar(losnPath, fresh, QStringLiteral("danbooru")));
        QFile lf2(losnPath);
        QVERIFY(lf2.open(QIODevice::ReadOnly));
        const QJsonObject updated = QJsonDocument::fromJson(lf2.readAll()).object();
        QVERIFY(updated.contains(QStringLiteral("tags")));
        // native sidecar replaced wholesale
        const QString nativePath = tmp.filePath(QStringLiteral("native.json"));
        QJsonObject native;
        native[QStringLiteral("tag_string")] = QStringLiteral("a b");
        native[QStringLiteral("id")] = 1;
        QJsonDocument nativeDoc(native);
        QFile nf(nativePath);
        QVERIFY(nf.open(QIODevice::WriteOnly));
        nf.write(nativeDoc.toJson());
        nf.close();
        QJsonObject fresh2;
        fresh2[QStringLiteral("id")] = 2;
        QVERIFY(writeRefreshedSidecar(nativePath, fresh2, QStringLiteral("danbooru")));
        QFile nf2(nativePath);
        QVERIFY(nf2.open(QIODevice::ReadOnly));
        const QJsonObject updated2 = QJsonDocument::fromJson(nf2.readAll()).object();
        QCOMPARE(updated2.value(QStringLiteral("id")).toInt(), 2);
        // unknown shape -> false
        const QString unknownPath = tmp.filePath(QStringLiteral("unknown.json"));
        QJsonObject unknown;
        unknown[QStringLiteral("foo")] = QStringLiteral("bar");
        QJsonDocument unknownDoc(unknown);
        QFile uf(unknownPath);
        QVERIFY(uf.open(QIODevice::WriteOnly));
        uf.write(unknownDoc.toJson());
        uf.close();
        QVERIFY(!writeRefreshedSidecar(unknownPath, fresh, QStringLiteral("danbooru")));
        // oversized sidecar -> false
        const QString bigPath = tmp.filePath(QStringLiteral("big.json"));
        QFile bf(bigPath);
        QVERIFY(bf.open(QIODevice::WriteOnly));
        QByteArray big(8 * 1024 * 1024 + 10, 'x');
        bf.write(big);
        bf.close();
        QVERIFY(!writeRefreshedSidecar(bigPath, fresh, QStringLiteral("danbooru")));
    }

    void boxTagsOverrideReplacesBuckets() {
        QJsonObject o;
        o[QStringLiteral("id")] = 11;
        o[QStringLiteral("rating")] = QStringLiteral("general");
        o[QStringLiteral("tag_string_general")] = QStringLiteral("old_tag");
        QJsonObject ov;
        ov[QStringLiteral("artist")] = QJsonArray{QStringLiteral("Alice")};
        ov[QStringLiteral("character")] = QJsonArray{QStringLiteral("bob")};
        ov[QStringLiteral("copyright")] = QJsonArray{QStringLiteral("series")};
        ov[QStringLiteral("general")] = QJsonArray{QStringLiteral("new_tag")};
        ov[QStringLiteral("meta")] = QJsonArray{QStringLiteral("highres")};
        o[QStringLiteral("box_tags_override")] = ov;
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.tagsArtist, QStringLiteral("alice"));
        QCOMPARE(p.tagsCharacter, QStringLiteral("bob"));
        QCOMPARE(p.tagsCopyright, QStringLiteral("series"));
        QCOMPARE(p.tagsGeneral, QStringLiteral("new_tag"));
        QCOMPARE(p.tagsMeta, QStringLiteral("highres"));
        QVERIFY(!p.tags.contains(QStringLiteral("old_tag")));
        QVERIFY(p.untyped.isEmpty());
    }

    void boxRatingOverrideWinsAndRoundTrips() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sidecar = dir.filePath(QStringLiteral("post.json"));
        QJsonObject o;
        o[QStringLiteral("id")] = 12;
        o[QStringLiteral("rating")] = QStringLiteral("general");
        o[QStringLiteral("tag_string_general")] = QStringLiteral("solo");
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QJsonDocument(o).toJson());
        }
        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.rating, QStringLiteral("general")); // no override yet
        QVERIFY(!p.ratingOverridden);
        QJsonObject updated =
            TagOverride::writeRatingToSidecar(sidecar, QStringLiteral("questionable"));
        QVERIFY(!updated.isEmpty());
        QFile f(sidecar);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject back = QJsonDocument::fromJson(f.readAll()).object();
        QVERIFY(MetaParser::parse(back, p));
        QCOMPARE(p.rating, QStringLiteral("questionable"));
        QVERIFY(p.ratingOverridden);
        QVERIFY(!p.ratingInferred);
        QJsonObject cleared = TagOverride::clearRatingInSidecar(sidecar);
        QVERIFY(!cleared.isEmpty());
        QVERIFY(MetaParser::parse(cleared, p));
        QVERIFY(!p.ratingOverridden);
        QCOMPARE(p.rating, QStringLiteral("general")); // source rating restored
    }

    void boxTagsOverrideWriteAndClearRating() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sidecar = dir.filePath(QStringLiteral("post.json"));
        QJsonObject o;
        o[QStringLiteral("id")] = 14;
        o[QStringLiteral("rating")] = QStringLiteral("general");
        o[QStringLiteral("tag_string_general")] = QStringLiteral("old");
        o[QStringLiteral("box_rating_override")] = QStringLiteral("explicit");
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QJsonDocument(o).toJson());
        }
        const QJsonObject ov = TagOverride::buildTags(
            {QStringLiteral("Alice")}, {}, {}, {QStringLiteral("Hydrus Tag")},
            {});
        const QJsonObject written = TagOverride::writeTagsToSidecar(
            sidecar, ov, /*clearRating=*/true);
        QVERIFY(!written.isEmpty());
        Post p;
        QVERIFY(MetaParser::parse(written, p));
        QCOMPARE(p.tagsArtist, QStringLiteral("alice"));
        QCOMPARE(p.tagsGeneral, QStringLiteral("hydrus_tag"));
        QVERIFY(!p.ratingOverridden);
        QCOMPARE(p.rating, QStringLiteral("general"));
        QVERIFY(!written.contains(QStringLiteral("box_rating_override")));
    }

    void refreshPreservesOverridesUnlessCleared() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sidecar = dir.filePath(QStringLiteral("post.json"));
        QJsonObject o;
        o[QStringLiteral("id")] = 13;
        o[QStringLiteral("rating")] = QStringLiteral("general");
        o[QStringLiteral("tag_string_general")] = QStringLiteral("old");
        QJsonObject ov;
        ov[QStringLiteral("general")] = QJsonArray{QStringLiteral("hydrus_tag")};
        o[QStringLiteral("box_tags_override")] = ov;
        o[QStringLiteral("box_rating_override")] = QStringLiteral("explicit");
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QJsonDocument(o).toJson());
        }
        QJsonObject fresh;
        fresh[QStringLiteral("id")] = 13;
        fresh[QStringLiteral("rating")] = QStringLiteral("general");
        fresh[QStringLiteral("tag_string_general")] = QStringLiteral("fresh");
        QVERIFY(writeRefreshedSidecar(sidecar, fresh, QStringLiteral("danbooru")));
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QJsonObject saved = QJsonDocument::fromJson(f.readAll()).object();
            QVERIFY(saved.contains(QStringLiteral("box_tags_override")));
            QCOMPARE(saved.value(QStringLiteral("box_rating_override")).toString(),
                     QStringLiteral("explicit"));
        }
        QVERIFY(writeRefreshedSidecar(sidecar, fresh, QStringLiteral("danbooru"),
                                      true, false));
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QJsonObject saved = QJsonDocument::fromJson(f.readAll()).object();
            QVERIFY(!saved.contains(QStringLiteral("box_tags_override")));
            QVERIFY(saved.contains(QStringLiteral("box_rating_override")));
        }
        QVERIFY(writeRefreshedSidecar(sidecar, fresh, QStringLiteral("danbooru"),
                                      true, true));
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QJsonObject saved = QJsonDocument::fromJson(f.readAll()).object();
            QVERIFY(!saved.contains(QStringLiteral("box_tags_override")));
            QVERIFY(!saved.contains(QStringLiteral("box_rating_override")));
        }
    }

    void soybooru45707TagBuckets() {
        // Parser-relevant fields of a real soybooru/Nuuru sidecar that
        // showed science_lover/markiplier_soyjak under General in
        // Downloads while Favourites had them as Character.
        QJsonObject o;
        o[QStringLiteral("category")] = QStringLiteral("gallery");
        o[QStringLiteral("id")] = 45707;
        o[QStringLiteral("md5")] =
            QStringLiteral("cc11b83bd8f054d153edd4ddcb775ffb");
        o[QStringLiteral("md5Hash")] =
            QStringLiteral("cc11b83bd8f054d153edd4ddcb775ffb");
        o[QStringLiteral("mimeType")] = QStringLiteral("image/png");
        o[QStringLiteral("post_url")] =
            QStringLiteral("https://soybooru.com/post/view/45707");
        o[QStringLiteral("rating")] = QStringLiteral("safe");
        o[QStringLiteral("storageIdentifier")] =
            QStringLiteral("239f0a41939b44a9bd77f6d72b6ddbea");
        o[QStringLiteral("uploadedAt")] =
            QStringLiteral("2023-06-20T14:49:47Z");
        o[QStringLiteral("width")] = 800;
        o[QStringLiteral("height")] = 789;
        QJsonArray tags;
        auto add = [&tags](const char *name, const char *cat) {
            QJsonObject t;
            t[QStringLiteral("name")] = QString::fromLatin1(name);
            t[QStringLiteral("category")] =
                cat ? QString::fromLatin1(cat) : QJsonValue();
            tags.append(t);
        };
        add("science_lover", "subvariant");
        add("markiplier_soyjak", "variant");
        add("angry", nullptr);
        add("fune", nullptr);
        add("soyjak", nullptr);
        add("tshirt", nullptr);
        o[QStringLiteral("tags")] = tags;

        Post p;
        QVERIFY(MetaParser::parse(o, p));
        QCOMPARE(p.id, 45707LL);
        QCOMPARE(p.engineHint, QStringLiteral("nuuru"));
        QCOMPARE(p.postUrl,
                 QStringLiteral("https://soybooru.com/post/view/45707"));
        QCOMPARE(p.md5, QStringLiteral("cc11b83bd8f054d153edd4ddcb775ffb"));
        const QStringList chars =
            p.tagsCharacter.split(u' ', Qt::SkipEmptyParts);
        QVERIFY(chars.contains(QStringLiteral("science_lover")));
        QVERIFY(chars.contains(QStringLiteral("markiplier_soyjak")));
        QVERIFY(!p.tagsGeneral.split(u' ', Qt::SkipEmptyParts)
                     .contains(QStringLiteral("science_lover")));
        QVERIFY(!p.customTags.contains(QStringLiteral("subvariant")));
        QVERIFY(!p.customTags.contains(QStringLiteral("variant")));
        const QStringList general =
            p.tagsGeneral.split(u' ', Qt::SkipEmptyParts);
        QVERIFY(general.contains(QStringLiteral("soyjak")));
        QVERIFY(general.contains(QStringLiteral("fune")));
    }
};

int main(int argc, char *argv[]) {
    // QCoreApplication (not appless): QSqlDatabase and friends
    // require an application instance. Still no display needed.
    QCoreApplication app(argc, argv);
    TestMetaParser tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_metaparser.moc"
