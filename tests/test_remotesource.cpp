// Remote booru clients: site registry, per-engine API-object mapping,
// filename/URL helpers, single-post parsing, refresh-target resolution.
// Pure functions only (remotesource.cpp); no network.
#include "remotesource.h"
#include "post.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QCoreApplication>
#include <QNetworkCookie>
#include <QNetworkRequest>
#include <QUrl>
#include <QUrlQuery>
#include <QtTest>

namespace {
QJsonObject danbooruObj() {
    QJsonObject o;
    o[QStringLiteral("id")] = 100;
    QJsonObject score;
    score[QStringLiteral("total")] = 8;
    o[QStringLiteral("score")] = score;
    o[QStringLiteral("rating")] = QStringLiteral("g");
    o[QStringLiteral("tag_string_artist")] = QStringLiteral("an_artist");
    o[QStringLiteral("tag_string_general")] = QStringLiteral("1girl sky");
    o[QStringLiteral("image_width")] = 800;
    o[QStringLiteral("image_height")] = 600;
    o[QStringLiteral("source")] = QStringLiteral("https://src.example");
    o[QStringLiteral("created_at")] = QStringLiteral("2024-05-01T00:00:00Z");
    o[QStringLiteral("file_url")] = QStringLiteral("https://cdn.donmai.us/a/b.jpg");
    o[QStringLiteral("large_file_url")] = QStringLiteral("https://cdn.donmai.us/a/b_large.jpg");
    o[QStringLiteral("preview_file_url")] = QStringLiteral("https://cdn.donmai.us/a/b_prev.jpg");
    return o;
}
} // namespace

class TestRemoteSource : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        // Registry-backed lookups resolve through this in these tests.
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }
    void cleanupTestCase() { RemoteSource::setConfiguredBoorus({}); }

    void registrySane() {
        // New users ship Safebooru-only (SFW default); the registry is
        // still what configured boorus are pushed into.
        const QList<BooruSite> sites = RemoteSource::presetBoorus();
        QCOMPARE(sites.size(), 1);
        QSet<QString> keys, shorts;
        for (const BooruSite &s : sites) {
            QVERIFY(!s.key.isEmpty() && !s.label.isEmpty());
            QVERIFY(!keys.contains(s.key));
            QVERIFY(!shorts.contains(s.shortName));
            keys.insert(s.key);
            shorts.insert(s.shortName);
            QVERIFY(RemoteSource::siteFor(s.key) != nullptr);
        }
        QCOMPARE(sites.first().key, QStringLiteral("safebooru"));
        QVERIFY(!sites.first().baseUrl.isEmpty());
        // Shipped default is Donmai's own SFW booru (Danbooru engine),
        // not the Gelbooru-fork safebooru.org.
        QCOMPARE(sites.first().baseUrl,
                 QStringLiteral("https://safebooru.donmai.us"));
        QCOMPARE(sites.first().engine, BooruEngine::Danbooru);
        QVERIFY(RemoteSource::siteFor(QStringLiteral("nope")) == nullptr);
    }

    void badgeColorDefaults() {
        using RemotePosts::defaultBadgeColor;
        QCOMPARE(defaultBadgeColor(QStringLiteral("https://gelbooru.com"),
                                   BooruEngine::Gelbooru),
                 QStringLiteral("#0870fa"));
        QCOMPARE(defaultBadgeColor(QStringLiteral("https://rule34.xxx"),
                                   BooruEngine::Gelbooru),
                 QStringLiteral("#55aa00"));
        QCOMPARE(defaultBadgeColor(QStringLiteral("https://aibooru.online"),
                                   BooruEngine::Danbooru),
                 QStringLiteral("#44cc00"));
        QCOMPARE(defaultBadgeColor(QStringLiteral("https://danbooru.donmai.us"),
                                   BooruEngine::Danbooru),
                 QStringLiteral("#daac82"));
        QCOMPARE(defaultBadgeColor(QStringLiteral("https://safebooru.org"),
                                   BooruEngine::Gelbooru),
                 QStringLiteral("#daac82"));
        QCOMPARE(defaultBadgeColor(QStringLiteral("https://safebooru.donmai.us"),
                                   BooruEngine::Danbooru),
                 QStringLiteral("#daac82"));
        QCOMPARE(defaultBadgeColor(QStringLiteral("https://shimmie.example"),
                                   BooruEngine::Shimmie),
                 QStringLiteral("#7f7f7f"));
        // Unknown hosts keep the neutral blue; shimmie rule needs the
        // engine (a danbooru on the same host is not a shimmie).
        QCOMPARE(defaultBadgeColor(QStringLiteral("https://unknown.example"),
                                   BooruEngine::Danbooru),
                 QStringLiteral("#3a7ec2"));
        QCOMPARE(defaultBadgeColor(QStringLiteral("https://shimmie.example"),
                                   BooruEngine::Danbooru),
                 QStringLiteral("#3a7ec2"));
        // The shipped preset already wears its house color.
        QCOMPARE(RemoteSource::presetBoorus().first().badgeColor,
                 QStringLiteral("#daac82"));
    }

    void configuredShadowsPresets() {
        BooruSite custom;
        custom.key = QStringLiteral("gelbooru");
        custom.label = QStringLiteral("My Gelbooru");
        custom.shortName = QStringLiteral("MGL");
        custom.baseUrl = QStringLiteral("https://gel.example");
        custom.engine = BooruEngine::Gelbooru;
        custom.user = QStringLiteral("u");
        custom.secret = QStringLiteral("s");
        RemoteSource::setConfiguredBoorus({custom});
        const BooruSite *found = RemoteSource::siteFor(QStringLiteral("gelbooru"));
        QVERIFY(found != nullptr);
        QCOMPARE(found->baseUrl, QStringLiteral("https://gel.example"));
        QCOMPARE(RemotePosts::keyForLabel(QStringLiteral("My Gelbooru")),
                 QStringLiteral("gelbooru"));
        // Preset labels still resolve when not shadowed.
        QCOMPARE(RemotePosts::keyForLabel(QStringLiteral("Danbooru")),
                 QStringLiteral("danbooru"));
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void mediaRefererPrefersPostPage() {
        // The post page itself satisfies hotlink checks with no registry
        // lookup, so renamed/custom labels work too.
        Post p;
        p.siteName = QStringLiteral("Some Custom Label");
        p.postUrl = QStringLiteral("https://rule34.xxx/index.php?page=post&s=view&id=5");
        QCOMPARE(RemotePosts::mediaRefererFor(p),
                 QStringLiteral("https://rule34.xxx/"));
        // No page link: falls back to the configured base URL.
        Post q;
        q.siteName = QStringLiteral("Gelbooru");
        BooruSite gel;
        gel.key = QStringLiteral("gelbooru");
        gel.label = QStringLiteral("Gelbooru");
        gel.baseUrl = QStringLiteral("https://gelbooru.com");
        gel.engine = BooruEngine::Gelbooru;
        RemoteSource::setConfiguredBoorus({gel});
        QCOMPARE(RemotePosts::mediaRefererFor(q),
                 QStringLiteral("https://gelbooru.com/"));
        // Unknown everywhere: empty (callers then send no Referer).
        Post r;
        r.siteName = QStringLiteral("Nope");
        QVERIFY(RemotePosts::mediaRefererFor(r).isEmpty());
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void mediaRefererGaps() {
        // src/remote/remotesource.cpp:1073 (mediaReferer), :1083 (mediaRefererFor)
        BooruSite gel;
        gel.key = QStringLiteral("g");
        gel.label = QStringLiteral("G");
        gel.baseUrl = QStringLiteral("https://gelbooru.com"); // no trailing slash
        gel.engine = BooruEngine::Gelbooru;
        BooruSite dan;
        dan.key = QStringLiteral("d");
        dan.label = QStringLiteral("D");
        dan.baseUrl = QStringLiteral("https://danbooru.donmai.us");
        dan.engine = BooruEngine::Danbooru;
        RemoteSource::setConfiguredBoorus({gel, dan});
        QCOMPARE(RemotePosts::mediaReferer(QStringLiteral("g")),
                 QStringLiteral("https://gelbooru.com/"));
        QVERIFY(RemotePosts::mediaReferer(QStringLiteral("d")).isEmpty()); // non-Gelbooru
        QVERIFY(RemotePosts::mediaReferer(QStringLiteral("nope")).isEmpty());
        BooruSite emptyBase = gel;
        emptyBase.key = QStringLiteral("e");
        emptyBase.baseUrl.clear();
        RemoteSource::setConfiguredBoorus({gel, dan, emptyBase});
        QVERIFY(RemotePosts::mediaReferer(QStringLiteral("e")).isEmpty());

        // mediaRefererFor: scheme-less postUrl defaults to https
        Post p;
        p.postUrl = QStringLiteral("//rule34.xxx/index.php?page=post&s=view&id=1");
        QCOMPARE(RemotePosts::mediaRefererFor(p), QStringLiteral("https://rule34.xxx/"));
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void refreshTargetPrefersStampedKey() {
        // Custom same-family instances (ATF vs gelbooru.com): the label
        // resolves to the wrong entry, so the stamped key must win -
        // otherwise refresh fires at the wrong host with the same id
        // (the "random post from the wrong booru" bug).
        BooruSite gel;
        gel.key = QStringLiteral("gelbooru");
        gel.label = QStringLiteral("Gelbooru");
        gel.baseUrl = QStringLiteral("https://gelbooru.com");
        gel.engine = BooruEngine::Gelbooru;
        BooruSite atf;
        atf.key = QStringLiteral("atf");
        atf.label = QStringLiteral("ATF");
        atf.baseUrl = QStringLiteral("https://atf.example");
        atf.engine = BooruEngine::Gelbooru;
        RemoteSource::setConfiguredBoorus({gel, atf});
        Post p;
        p.isRemote = true;
        p.id = 4242;
        p.siteName = QStringLiteral("Gelbooru"); // family label stamp
        p.siteKey = QStringLiteral("atf");       // exact entry stamp
        const RefreshTarget t = resolveRefreshTarget(p);
        QVERIFY(t.valid());
        QCOMPARE(t.siteKey, QStringLiteral("atf"));
        QCOMPARE(t.baseUrl, QStringLiteral("https://atf.example"));
        // Unstamped rows still resolve by label.
        Post q;
        q.isRemote = true;
        q.id = 7;
        q.siteName = QStringLiteral("Gelbooru");
        const RefreshTarget u = resolveRefreshTarget(q);
        QVERIFY(u.valid());
        QCOMPARE(u.siteKey, QStringLiteral("gelbooru"));
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void entryForPostResolvesDownloads() {
        BooruSite dan;
        dan.key = QStringLiteral("danbooru");
        dan.label = QStringLiteral("Danbooru");
        dan.shortName = QStringLiteral("DAN");
        dan.baseUrl = QStringLiteral("https://danbooru.donmai.us");
        dan.engine = BooruEngine::Danbooru;
        RemoteSource::setConfiguredBoorus({dan});
        // Remote posts resolve via site name...
        Post r;
        r.isRemote = true;
        r.siteName = QStringLiteral("Danbooru");
        QCOMPARE(RemotePosts::entryForPost(r)->key, QStringLiteral("danbooru"));
        // ...and downloaded rows resolve via their host folder.
        Post l;
        l.isRemote = false;
        l.category = QStringLiteral("danbooru.donmai.us");
        l.absFile = QStringLiteral("/dl/danbooru.donmai.us/x.jpg");
        const BooruSite *e = RemotePosts::entryForPost(l);
        QVERIFY(e != nullptr);
        QCOMPARE(e->key, QStringLiteral("danbooru"));
        // Legacy label folders resolve too.
        l.category = QStringLiteral("Danbooru");
        QCOMPARE(RemotePosts::entryForPost(l)->key, QStringLiteral("danbooru"));
        // Engine-shaped post URLs for downloads missing one.
        QCOMPARE(RemotePosts::postPageUrlFor(*e, 123),
                 QStringLiteral("https://danbooru.donmai.us/posts/123"));
        QVERIFY(RemotePosts::postPageUrlFor(*e, 0).isEmpty());
        // Strays and plain folders resolve to nothing.
        Post stray;
        stray.isRemote = false;
        stray.category = QStringLiteral("_Stray");
        QVERIFY(RemotePosts::entryForPost(stray) == nullptr);
        Post lib;
        lib.isRemote = false;
        lib.category = QStringLiteral("vacation");
        QVERIFY(RemotePosts::entryForPost(lib) == nullptr);
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void webDownloadRouting() {
        // Walled entries route by base host, not file host: CDN media
        // (cdn.*) rides the browser stack like same-host media does.
        BooruSite atf;
        atf.key = QStringLiteral("atf");
        atf.label = QStringLiteral("ATF");
        atf.baseUrl = QStringLiteral("https://booru.allthefallen.moe");
        atf.engine = BooruEngine::Shimmie;
        BooruSite gel;
        gel.key = QStringLiteral("gelbooru");
        gel.label = QStringLiteral("Gelbooru");
        gel.baseUrl = QStringLiteral("https://gelbooru.com");
        gel.engine = BooruEngine::Gelbooru;
        RemoteSource::setConfiguredBoorus({atf, gel});
        Post cdn;
        cdn.isRemote = true;
        cdn.siteKey = QStringLiteral("atf");
        cdn.siteName = QStringLiteral("ATF");
        cdn.fileUrl = QStringLiteral("https://cdn.allthefallen.moe/x.jpg");
        QVERIFY(RemotePosts::needsWebDownload(cdn));
        Post direct = cdn;
        direct.fileUrl =
            QStringLiteral("https://booru.allthefallen.moe/x.jpg");
        QVERIFY(RemotePosts::needsWebDownload(direct));
        // Label-only rows (favourites) resolve the same way.
        Post labelled;
        labelled.isRemote = true;
        labelled.siteName = QStringLiteral("ATF");
        labelled.fileUrl = QStringLiteral("https://cdn.allthefallen.moe/y.jpg");
        QVERIFY(RemotePosts::needsWebDownload(labelled));
        // Plain sites stay plain, even with CDN file hosts.
        Post plain;
        plain.isRemote = true;
        plain.siteKey = QStringLiteral("gelbooru");
        plain.fileUrl = QStringLiteral("https://img4.gelbooru.com/x.jpg");
        QVERIFY(!RemotePosts::needsWebDownload(plain));
        // Cloudflare-browser-only Danbooru: media on the sibling CDN also
        // skips the doomed plain request.
        BooruSite dan;
        dan.key = QStringLiteral("dan");
        dan.label = QStringLiteral("Dan");
        dan.baseUrl = QStringLiteral("https://danbooru.donmai.us");
        dan.engine = BooruEngine::Danbooru;
        RemoteSource::setConfiguredBoorus({atf, gel, dan});
        Post danCdn;
        danCdn.isRemote = true;
        danCdn.siteKey = QStringLiteral("dan");
        danCdn.fileUrl =
            QStringLiteral("https://cdn.donmai.us/original/x.jpg");
        QVERIFY(RemotePosts::needsWebDownload(danCdn));
        // Unknown sites fall back to the file host (old behavior).
        Post stray;
        stray.isRemote = true;
        stray.siteName = QStringLiteral("Nope");
        stray.fileUrl = QStringLiteral("https://booru.allthefallen.moe/z.jpg");
        QVERIFY(RemotePosts::needsWebDownload(stray));
        Post outer;
        outer.isRemote = true;
        outer.siteName = QStringLiteral("Nope");
        outer.fileUrl = QStringLiteral("https://example.com/z.jpg");
        QVERIFY(!RemotePosts::needsWebDownload(outer));
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void zipMediaSniff() {
        // Danbooru ugoira originals are application/zip; the media gate
        // must not mistake them for a wall page. Empty/spanned zip
        // signatures count too (a streamed archive may start with one).
        QVERIFY(RemotePosts::looksLikeMediaBytes(QByteArray::fromHex("504b0304")));
        QVERIFY(RemotePosts::looksLikeMediaBytes(QByteArray::fromHex("504b0506")));
        QVERIFY(RemotePosts::looksLikeMediaBytes(QByteArray::fromHex("504b0708")));
        QVERIFY(!RemotePosts::looksLikeMediaBytes("<html>blocked</html>"));
    }

    void engineKeysRoundTrip() {
        for (BooruEngine e : {BooruEngine::Danbooru, BooruEngine::Gelbooru,
                              BooruEngine::Moebooru, BooruEngine::Szurubooru,
                              BooruEngine::Shimmie, BooruEngine::Hybooru,
                              BooruEngine::Nuuru, BooruEngine::Philomena,
                              BooruEngine::BooruOnRails}) {
            QCOMPARE(RemotePosts::engineForKey(RemotePosts::engineKey(e)), e);
            QVERIFY(!RemotePosts::engineLabel(e).isEmpty());
        }
        // Safebooru rides the Gelbooru dapi engine key.
        QCOMPARE(RemotePosts::engineKey(BooruEngine::Safebooru),
                 QStringLiteral("gelbooru"));
        QCOMPARE(RemotePosts::engineForKey(QStringLiteral("gelbooru")),
                 BooruEngine::Gelbooru);
        QVERIFY(!RemotePosts::engineLabel(BooruEngine::Safebooru).isEmpty());
        QCOMPARE(RemotePosts::engineForKey(QStringLiteral("bogus")),
                 BooruEngine::Danbooru);
    }

    void engineForSiteKeyFollowsRegistry() {
        QCOMPARE(RemotePosts::engineForSiteKey(QStringLiteral("danbooru")),
                 BooruEngine::Danbooru);
        QCOMPARE(RemotePosts::engineForSiteKey(QStringLiteral("nope")),
                 BooruEngine::Danbooru); // unknown fallback
        BooruSite custom;
        custom.key = QStringLiteral("visuabusters");
        custom.label = QStringLiteral("Visuabusters");
        custom.baseUrl = QStringLiteral("https://www.visuabusters.com/booru");
        custom.engine = BooruEngine::Szurubooru;
        RemoteSource::setConfiguredBoorus({custom});
        QCOMPARE(RemotePosts::engineForSiteKey(QStringLiteral("visuabusters")),
                 BooruEngine::Szurubooru);
        // …and a custom instance refreshes through the family endpoints.
        Post p;
        p.isRemote = true;
        p.siteName = QStringLiteral("Visuabusters");
        p.id = 7;
        const RefreshTarget t = resolveRefreshTarget(p);
        QVERIFY(t.valid());
        QCOMPARE(t.siteKey, QStringLiteral("visuabusters"));
        QCOMPARE(t.baseUrl, QStringLiteral("https://www.visuabusters.com/booru"));
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void uniqueKeys() {
        QCOMPARE(RemotePosts::uniqueBooruKey(QStringLiteral("My Booru"), {}),
                 QStringLiteral("mybooru"));
        QCOMPARE(RemotePosts::uniqueBooruKey(QStringLiteral("My Booru!"),
                                             QSet<QString>{QStringLiteral("mybooru")}),
                 QStringLiteral("mybooru2"));
        QCOMPARE(RemotePosts::uniqueBooruKey(QStringLiteral("!!!"), {}),
                 QStringLiteral("booru"));
    }

    void ratingTagsTranslate() {
        const QStringList tags = {QStringLiteral("1girl"),
                                  QStringLiteral("rating:safe")};
        QCOMPARE(RemotePosts::translateSearchTags(tags, BooruEngine::Danbooru),
                 tags);
        QCOMPARE(RemotePosts::translateSearchTags(tags, BooruEngine::Moebooru),
                 tags);
        QCOMPARE(RemotePosts::translateSearchTags(tags, BooruEngine::Shimmie),
                 tags);
        // Gelbooru has no rating:safe: narrow to general.
        QCOMPARE(RemotePosts::translateSearchTags(tags, BooruEngine::Gelbooru),
                 QStringList({QStringLiteral("1girl"),
                              QStringLiteral("rating:general")}));
        QCOMPARE(RemotePosts::translateSearchTags(tags, BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("1girl"),
                              QStringLiteral("safety:safe")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("rating:explicit")}, BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("safety:unsafe")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("rating:general")}, BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("safety:safe")}));
        // Anything else passes through untouched.
        const QStringList other = {QStringLiteral("rating:explicit")};
        QCOMPARE(RemotePosts::translateSearchTags(other, BooruEngine::Danbooru),
                 other);
        QCOMPARE(RemotePosts::translateSearchTags(other, BooruEngine::Gelbooru),
                 other);
    }

    void ratingShorthandsTranslate() {
        // rating:g/s/q/e expand before the per-engine rules, so a
        // multibooru rating:g answers on every engine, not just the
        // ones that tolerate the shorthand.
        for (BooruEngine e : {BooruEngine::Danbooru, BooruEngine::Gelbooru,
                              BooruEngine::Moebooru, BooruEngine::Shimmie,
                              BooruEngine::Szurubooru,
                              BooruEngine::Safebooru}) {
            QCOMPARE(RemotePosts::translateSearchTags(
                         {QStringLiteral("1girl"),
                          QStringLiteral("rating:q")},
                         e),
                     QStringList({QStringLiteral("1girl"),
                                  QStringLiteral("rating:questionable")}));
        }
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("rating:g")}, BooruEngine::Danbooru),
                 QStringList({QStringLiteral("rating:general")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("rating:G")}, BooruEngine::Gelbooru),
                 QStringList({QStringLiteral("rating:general")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("rating:g")}, BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("safety:safe")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("rating:s")}, BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("safety:safe")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("rating:e")}, BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("safety:unsafe")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("rating:e")}, BooruEngine::Gelbooru),
                 QStringList({QStringLiteral("rating:explicit")}));
        // Non-shorthands and negations pass through untouched.
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("-rating:g")}, BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("-rating:g")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("rating:gg")}, BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("rating:gg")}));
        // Negated full rating tokens: shorthand/engine rewrites key off
        // `rating:` head (no '-' strip in that path), so they pass through
        // on rewrite engines (src/engines/booruengine.cpp:390-430). Current behavior.
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("-rating:safe")}, BooruEngine::Gelbooru),
                 QStringList({QStringLiteral("-rating:safe")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("-rating:explicit")}, BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("-rating:explicit")}));
        // No Szurubooru rewrite for questionable/sensitive (passes through).
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("rating:questionable")}, BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("rating:questionable")}));
    }

    void sortTagsTranslate() {
        // Danbooru order:* (help:cheatsheet).
        QCOMPARE(RemotePosts::sortSearchTag(QStringLiteral("id-asc"),
                                            BooruEngine::Danbooru),
                 QStringLiteral("order:id_asc"));
        QCOMPARE(RemotePosts::sortSearchTag(QStringLiteral("score-desc"),
                                            BooruEngine::Danbooru),
                 QStringLiteral("order:score"));
        QCOMPARE(RemotePosts::sortSearchTag(QStringLiteral("score-asc"),
                                            BooruEngine::Danbooru),
                 QStringLiteral("order:score_asc"));
        QCOMPARE(RemotePosts::sortSearchTag(QStringLiteral("random"),
                                            BooruEngine::Danbooru),
                 QStringLiteral("order:random"));
        // Gelbooru family sort:*:* (help topic=cheatsheet).
        for (BooruEngine e : {BooruEngine::Gelbooru, BooruEngine::Safebooru}) {
            QCOMPARE(RemotePosts::sortSearchTag(QStringLiteral("id-asc"), e),
                     QStringLiteral("sort:id:asc"));
            QCOMPARE(RemotePosts::sortSearchTag(QStringLiteral("score-desc"), e),
                     QStringLiteral("sort:score:desc"));
            QCOMPARE(RemotePosts::sortSearchTag(QStringLiteral("score-asc"), e),
                     QStringLiteral("sort:score:asc"));
            // Random unverified there: stays client-side.
            QVERIFY(RemotePosts::sortSearchTag(QStringLiteral("random"), e)
                        .isEmpty());
        }
        // Moebooru order:id (konachan help/cheatsheet); the rest unverified.
        QCOMPARE(RemotePosts::sortSearchTag(QStringLiteral("id-asc"),
                                            BooruEngine::Moebooru),
                 QStringLiteral("order:id"));
        QVERIFY(RemotePosts::sortSearchTag(QStringLiteral("score-desc"),
                                           BooruEngine::Moebooru)
                    .isEmpty());
        // Szurubooru/Shimmie sort styles unverified: client-side.
        QVERIFY(RemotePosts::sortSearchTag(QStringLiteral("score-desc"),
                                           BooruEngine::Szurubooru)
                    .isEmpty());
        QVERIFY(RemotePosts::sortSearchTag(QStringLiteral("score-desc"),
                                           BooruEngine::Shimmie)
                    .isEmpty());
        // "added" and the id-desc default need no tag anywhere.
        for (BooruEngine e : {BooruEngine::Danbooru, BooruEngine::Gelbooru,
                              BooruEngine::Moebooru, BooruEngine::Szurubooru,
                              BooruEngine::Shimmie, BooruEngine::Safebooru}) {
            QVERIFY(
                RemotePosts::sortSearchTag(QStringLiteral("added"), e).isEmpty());
            QVERIFY(RemotePosts::sortSearchTag(QStringLiteral("id-desc"), e)
                        .isEmpty());
            QVERIFY(RemotePosts::sortSearchTag(QStringLiteral("bogus"), e)
                        .isEmpty());
        }
    }

    void transientErrors() {
        // Retryable: rate limits, timeouts, server errors, dead network.
        QVERIFY(RemotePosts::isTransientSearchError(
            429, QStringLiteral("HTTP 429 (Too Many Requests)")));
        QVERIFY(RemotePosts::isTransientSearchError(
            503, QStringLiteral("HTTP 503 (Service Unavailable)")));
        QVERIFY(RemotePosts::isTransientSearchError(
            408, QStringLiteral("HTTP 408 (Request Timeout)")));
        QVERIFY(RemotePosts::isTransientSearchError(
            0, QStringLiteral("Network error: Connection timed out")));
        // Never retry: auth, walls, bad filters, silence, cancels.
        QVERIFY(!RemotePosts::isTransientSearchError(
            401, QStringLiteral("HTTP 401 (Unauthorized)")));
        QVERIFY(!RemotePosts::isTransientSearchError(
            403, QStringLiteral("HTTP 403 - challenge")));
        QVERIFY(!RemotePosts::isTransientSearchError(
            400, QStringLiteral("HTTP 400 (Bad Request)")));
        QVERIFY(!RemotePosts::isTransientSearchError(200, QString()));
        QVERIFY(!RemotePosts::isTransientSearchError(
            0, QStringLiteral("cancelled")));
    }

    void wallDetectors() {
        // Cloudflare "Just a moment" walls (403 + HTML body).
        QVERIFY(RemotePosts::looksLikeCloudflareWall(
            QByteArray("<html><title>Just a moment...</title>"
                       "<div id=\"challenge-platform\"></div></html>")));
        QVERIFY(RemotePosts::looksLikeCloudflareWall(
            QByteArray("<script src=\"/cdn-cgi/challenges.cloudflare.com"
                       "/turnstile.js\"></script>")));
        // JS proof-of-work / captcha pages (HTTP 200 + HTML body).
        QVERIFY(RemotePosts::looksLikeChallengePage(
            QByteArray("<html>Solve the captcha to continue</html>")));
        QVERIFY(RemotePosts::looksLikeChallengePage(
            QByteArray("<html>Verification required: challenge powSeed "
                       "abc123</html>")));
        // Negatives: real payloads, empty and oversized bodies.
        QVERIFY(!RemotePosts::looksLikeCloudflareWall(QByteArray()));
        QVERIFY(!RemotePosts::looksLikeChallengePage(QByteArray()));
        QVERIFY(!RemotePosts::looksLikeCloudflareWall(
            QByteArray("[{\"id\":1}]")));
        QVERIFY(!RemotePosts::looksLikeChallengePage(
            QByteArray("[{\"id\":1}]")));
        QVERIFY(!RemotePosts::looksLikeChallengePage(
            QByteArray("{\"posts\":[]}")));
        // API-wall kind used by the capture browser's two-stage pipeline.
        QCOMPARE(RemotePosts::apiWallKind(
                     QByteArray("{\"error\":\"pow_required\"}")),
                 QStringLiteral("pow"));
        QCOMPARE(RemotePosts::apiWallKind(
                     QByteArray("{\"error\":\"captcha_required\"}")),
                 QStringLiteral("captcha"));
        QVERIFY(RemotePosts::apiWallKind(QByteArray("{\"posts\":[]}")).isEmpty());
        QVERIFY(RemotePosts::apiWallKind(QByteArray()).isEmpty());
        QVERIFY(!RemotePosts::looksLikeCloudflareWall(
            QByteArray(200000, 'x')));
        QVERIFY(!RemotePosts::looksLikeChallengePage(
            QByteArray(70000, 'x')));
        // The actionable media error names the wall (not the markup).
        QCOMPARE(RemotePosts::wallAwareMediaError(
                     QStringLiteral("booru.example"),
                     QByteArray("<html>captcha</html>"),
                     QStringLiteral("text/html")),
                 QString::fromUtf8(
                     "Challenge page from booru.example instead of media "
                     "(captcha/wall still active \u2014 use Solve \u2026 in "
                     "browser\u2026 so the capture opens this exact media "
                     "host, or Booru manager \u2192 Capture in browser\u2026, "
                     "then retry)."));
    }

    void defaultTagsFor() {
        // Base passes through, defaults append in order, dropped tokens
        // (pill ×) are skipped.
        QCOMPARE(RemotePosts::defaultTagsFor(
                     {QStringLiteral("sky")},
                     QStringLiteral("rating:safe solo"), {}),
                 QStringList({QStringLiteral("sky"),
                              QStringLiteral("rating:safe"),
                              QStringLiteral("solo")}));
        QCOMPARE(RemotePosts::defaultTagsFor(
                     {QStringLiteral("sky")},
                     QStringLiteral("rating:safe solo"),
                     {QStringLiteral("solo")}),
                 QStringList({QStringLiteral("sky"),
                              QStringLiteral("rating:safe")}));
        QCOMPARE(RemotePosts::defaultTagsFor(
                     {}, QStringLiteral("  rating:safe  "), {}),
                 QStringList({QStringLiteral("rating:safe")}));
        QVERIFY(RemotePosts::defaultTagsFor({}, {}, {}).isEmpty());
        // Default new-booru tag: portable furry + general rating.
        QCOMPARE(RemotePosts::defaultTagsFor(
                     {}, QStringLiteral("furry:g"), {}),
                 QStringList({QStringLiteral("furry"),
                              QStringLiteral("rating:general")}));
    }

    void filetypeKeptOnlyOnDanbooru() {
        // filetype: support is verified on Danbooru only: other engines
        // get it stripped (literal-tag match would silently empty).
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("sky"),
                      QStringLiteral("filetype:gif,webp")},
                     BooruEngine::Danbooru),
                 QStringList({QStringLiteral("sky"),
                              QStringLiteral("filetype:gif,webp")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("sky"),
                      QStringLiteral("filetype:gif,webp")},
                     BooruEngine::Gelbooru),
                 QStringList({QStringLiteral("sky")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("sky"),
                      QStringLiteral("-filetype:mp4")},
                     BooruEngine::Moebooru),
                 QStringList({QStringLiteral("sky")}));
    }

    void translateMoebooruMediaTags() {
        // Moebooru drops bare animated/animated_gif/video server-side
        // (client filters); Gelbooru/Safebooru keep them (verified real
        // tags 2026-11-07); ugoira stays literal everywhere.
        // src/engines/booruengine.cpp:~466
        using enum BooruEngine;
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("sky"), QStringLiteral("animated"),
                      QStringLiteral("video"), QStringLiteral("ugoira")},
                     BooruEngine::Gelbooru),
                 QStringList({QStringLiteral("sky"), QStringLiteral("animated"),
                              QStringLiteral("video"), QStringLiteral("ugoira")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("-animated_gif"), QStringLiteral("cat")},
                     BooruEngine::Safebooru),
                 QStringList({QStringLiteral("-animated_gif"), QStringLiteral("cat")}));
        QCOMPARE(RemotePosts::translateSearchTags(
                     {QStringLiteral("animated"), QStringLiteral("solo")},
                     BooruEngine::Moebooru),
                 QStringList({QStringLiteral("solo")}));
    }

    void mediaKindsTranslateToNativeOnDanbooru() {
        // Live-verified 2026-10-22: `animated` spans gif/webp/ugoira/
        // video, `video` is mp4/webm. Canonical dropdown tokens expand;
        // custom/typed filetype: (negations included) passes through.
        using RemotePosts::translateSearchTags;
        constexpr BooruEngine danbooru = BooruEngine::Danbooru;
        QCOMPARE(translateSearchTags({mediaAnimatedToken()}, danbooru),
                 QStringList({QStringLiteral("animated")}));
        QCOMPARE(translateSearchTags({mediaGifToken()}, danbooru),
                 QStringList({QStringLiteral("animated"),
                              QStringLiteral("-video")}));
        QCOMPARE(translateSearchTags({mediaVideoToken()}, danbooru),
                 QStringList({QStringLiteral("video")}));
        QCOMPARE(translateSearchTags({mediaStillsToken()}, danbooru),
                 QStringList({QStringLiteral("-animated"),
                              QStringLiteral("-video")}));
        // Sound + customs ride as filetype: (server-answered).
        QCOMPARE(translateSearchTags({mediaSoundToken()}, danbooru),
                 QStringList({mediaSoundToken()}));
        QCOMPARE(translateSearchTags({QStringLiteral("-filetype:gif")}, danbooru),
                 QStringList({QStringLiteral("-filetype:gif")}));
        // Other engines: canonical tokens strip like any filetype:.
        QCOMPARE(translateSearchTags({mediaAnimatedToken()}, BooruEngine::Gelbooru),
                 QStringList());
        QCOMPARE(translateSearchTags({mediaVideoToken()}, BooruEngine::Moebooru),
                 QStringList());
    }

    void bareMediaTagsDropOnMoebooruOnly() {
        // Typed `animated` on Moebooru searches the sparse literal tag:
        // drop it server-side (full set returns, the client ext net
        // filters). Gelbooru/Safebooru keep it (verified real/comprehensive
        // 2026-11-07); Danbooru keeps the native tag; unverified engines
        // keep the literal; `ugoira` stays literal everywhere.
        using RemotePosts::translateSearchTags;
        QCOMPARE(translateSearchTags({QStringLiteral("animated")},
                                     BooruEngine::Gelbooru),
                 QStringList({QStringLiteral("animated")}));
        QCOMPARE(translateSearchTags({QStringLiteral("animated")},
                                     BooruEngine::Safebooru),
                 QStringList({QStringLiteral("animated")}));
        QCOMPARE(translateSearchTags({QStringLiteral("animated")},
                                     BooruEngine::Moebooru),
                 QStringList());
        QCOMPARE(translateSearchTags({QStringLiteral("-video")},
                                     BooruEngine::Gelbooru),
                 QStringList({QStringLiteral("-video")}));
        QCOMPARE(translateSearchTags({QStringLiteral("animated_gif")},
                                     BooruEngine::Moebooru),
                 QStringList());
        QCOMPARE(translateSearchTags({QStringLiteral("animated")},
                                     BooruEngine::Danbooru),
                 QStringList({QStringLiteral("animated")}));
        QCOMPARE(translateSearchTags({QStringLiteral("animated")},
                                     BooruEngine::Szurubooru),
                 QStringList({QStringLiteral("animated")}));
        QCOMPARE(translateSearchTags({QStringLiteral("ugoira")},
                                     BooruEngine::Gelbooru),
                 QStringList({QStringLiteral("ugoira")}));
    }

    void md5TwinKeys() {
        // Cross-entry twin collapse: same md5 anywhere keys identically
        // (Tor onion vs I2P mirror rows); unknown md5 never collapses.
        QVERIFY(isMd5Hex(QStringLiteral("4f0a3d37c18e61c8550ab82b94ef06a2")));
        QVERIFY(isMd5Hex(QStringLiteral("4F0A3D37C18E61C8550AB82B94EF06A2")));
        QVERIFY(!isMd5Hex(QString()));
        QVERIFY(!isMd5Hex(QStringLiteral("xyz")));
        QVERIFY(!isMd5Hex(QStringLiteral("4f0a3d37c18e61c8550ab82b94ef06a2ff")));
        Post a;
        a.isRemote = true;
        a.siteName = QStringLiteral("Onion");
        a.id = 1;
        a.md5 = QStringLiteral("4F0A3D37C18E61C8550AB82B94EF06A2");
        Post b;
        b.isRemote = true;
        b.siteName = QStringLiteral("I2P");
        b.id = 999;
        b.md5 = QStringLiteral("4f0a3d37c18e61c8550ab82b94ef06a2");
        QCOMPARE(md5DedupeKey(a), md5DedupeKey(b)); // case-insensitive
        QVERIFY(!md5DedupeKey(a).isEmpty());
        Post c;
        c.isRemote = true;
        c.siteName = QStringLiteral("Onion");
        c.id = 2;
        QVERIFY(md5DedupeKey(c).isEmpty());
    }

    void reverseSearchUrls() {
        const QString file =
            QStringLiteral("https://cdn.donmai.us/a/b.jpg?x=1&y=2");
        const auto out = RemotePosts::reverseSearchUrls(file);
        QCOMPARE(out.size(), 5);
        QCOMPARE(out.at(0).first, QStringLiteral("SauceNAO"));
        QVERIFY(out.at(0).second.startsWith(
            QStringLiteral("https://saucenao.com/search.php?url=")));
        QVERIFY(out.at(0).second.contains(QStringLiteral("x%3D1")));
        QCOMPARE(out.at(1).first, QStringLiteral("Yandex"));
        QVERIFY(out.at(1).second.contains(QStringLiteral("rpt=imageview")));
        QCOMPARE(out.at(2).first, QStringLiteral("Google Lens"));
        QCOMPARE(out.at(3).first, QStringLiteral("IQDB"));
        QCOMPARE(out.at(4).first, QStringLiteral("trace.moe"));
        // No fetchable remote file: no actions.
        QVERIFY(RemotePosts::reverseSearchUrls({}).isEmpty());
        QVERIFY(RemotePosts::reverseSearchUrls(
                    QStringLiteral("file:///tmp/a.jpg")).isEmpty());
        QVERIFY(RemotePosts::reverseSearchUrls(
                    QStringLiteral("not a url")).isEmpty());
    }

    void danbooruMapping() {
        const Post p = RemotePosts::fromDanbooru(
            danbooruObj(), QStringLiteral("https://danbooru.donmai.us"));
        QCOMPARE(p.id, 100LL);
        QCOMPARE(p.score, 8);
        QCOMPARE(p.rating, QStringLiteral("general"));
        QCOMPARE(p.tagsArtist, QStringLiteral("an_artist"));
        QCOMPARE(p.tagsGeneral, QStringLiteral("1girl sky"));
        QCOMPARE(p.fileUrl, QStringLiteral("https://cdn.donmai.us/a/b.jpg"));
        QCOMPARE(p.sampleUrl, QStringLiteral("https://cdn.donmai.us/a/b_large.jpg"));
        QCOMPARE(p.previewUrl, QStringLiteral("https://cdn.donmai.us/a/b_prev.jpg"));
        QCOMPARE(p.ext, QStringLiteral("jpg"));
        QCOMPARE(p.postUrl, QStringLiteral("https://danbooru.donmai.us/posts/100"));
        QVERIFY(p.isRemote && p.hasMeta);
        QCOMPARE(p.siteName, QStringLiteral("Danbooru"));
        QCOMPARE(p.siteShort, QStringLiteral("DAN"));
        QCOMPARE(p.category, QStringLiteral("Danbooru"));
        QVERIFY(!p.rawJson.isEmpty());
        // finishRemote upgrades ratings from tags, like the local scanner.
        QJsonObject o = danbooruObj();
        o[QStringLiteral("tag_string_general")] = QStringLiteral("blowjob");
        const Post q = RemotePosts::fromDanbooru(
            o, QStringLiteral("https://danbooru.donmai.us"));
        QCOMPARE(q.rating, QStringLiteral("explicit"));
        QVERIFY(q.ratingInferred);
    }

    void danbooruFileFallbacks() {
        QJsonObject o = danbooruObj();
        o.remove(QStringLiteral("file_url")); // login-walled listing
        const Post p = RemotePosts::fromDanbooru(
            o, QStringLiteral("https://danbooru.donmai.us"));
        QCOMPARE(p.fileUrl, QStringLiteral("https://cdn.donmai.us/a/b_large.jpg"));
        QJsonObject bare;
        bare[QStringLiteral("file_ext")] = QStringLiteral("png");
        const Post q = RemotePosts::fromDanbooru(
            bare, QStringLiteral("https://danbooru.donmai.us"));
        QCOMPARE(q.ext, QStringLiteral("png"));
    }

    void gelbooruMapping() {
        QJsonObject o;
        o[QStringLiteral("id")] = 5;
        o[QStringLiteral("score")] = 3;
        o[QStringLiteral("rating")] = QStringLiteral("general");
        o[QStringLiteral("tags")] = QStringLiteral("1girl sky");
        o[QStringLiteral("width")] = 640;
        o[QStringLiteral("height")] = 480;
        o[QStringLiteral("file_url")] = QStringLiteral("https://img.gelbooru.com/a.jpg");
        o[QStringLiteral("sample_url")] = QStringLiteral("https://img.gelbooru.com/a_s.jpg");
        o[QStringLiteral("preview_url")] = QStringLiteral("https://img.gelbooru.com/a_p.jpg");
        const Post p = RemotePosts::fromGelbooru(o, QStringLiteral("https://gelbooru.com"));
        QCOMPARE(p.siteName, QStringLiteral("Gelbooru"));
        QCOMPARE(p.siteShort, QStringLiteral("GEL"));
        QCOMPARE(p.untyped, QStringLiteral("1girl sky"));
        QCOMPARE(p.postUrl,
                 QStringLiteral("https://gelbooru.com/index.php?page=post&s=view&id=5"));
    }

    void gelbooruRelativeUrlsResolve() {
        // Safebooru-style dapi answers carry relative file URLs.
        QJsonObject o;
        o[QStringLiteral("id")] = 6;
        o[QStringLiteral("score")] = 0;
        o[QStringLiteral("rating")] = QStringLiteral("s");
        o[QStringLiteral("tags")] = QStringLiteral("solo");
        o[QStringLiteral("file_url")] = QStringLiteral("11/ab.gif");
        const Post p = RemotePosts::fromGelbooru(o, QStringLiteral("https://safebooru.org"));
        QCOMPARE(p.siteName, QStringLiteral("Safebooru"));
        QCOMPARE(p.fileUrl, QStringLiteral("https://safebooru.org/images/11/ab.gif"));
        QCOMPARE(p.postUrl,
                 QStringLiteral("https://safebooru.org/index.php?page=post&s=view&id=6"));
    }

    void moebooruMapping() {
        QJsonObject o;
        o[QStringLiteral("id")] = 9;
        o[QStringLiteral("score")] = 2;
        o[QStringLiteral("rating")] = QStringLiteral("q");
        o[QStringLiteral("tags")] = QStringLiteral("twintails");
        o[QStringLiteral("created_at")] = 1700000000.0;
        o[QStringLiteral("file_url")] = QStringLiteral("https://files.yande.re/f.png");
        const Post y = RemotePosts::fromMoebooru(o, QStringLiteral("https://yande.re"));
        QCOMPARE(y.siteName, QStringLiteral("Yandere"));
        QCOMPARE(y.postUrl, QStringLiteral("https://yande.re/post/show/9"));
        QVERIFY(!y.date.isEmpty()); // epoch double -> ISO date
        const Post k = RemotePosts::fromMoebooru(o, QStringLiteral("https://konachan.com"));
        QCOMPARE(k.siteName, QStringLiteral("Konachan"));
        QCOMPARE(k.postUrl, QStringLiteral("https://konachan.com/post/show/9"));
    }

    void szuruMapping() {
        QJsonObject o;
        o[QStringLiteral("id")] = 12;
        o[QStringLiteral("score")] = 4;
        o[QStringLiteral("safety")] = QStringLiteral("unsafe");
        QJsonArray tags;
        auto tag = [](const char *name, const char *cat) {
            QJsonObject t;
            t[QStringLiteral("names")] = QJsonArray{QString::fromLatin1(name)};
            t[QStringLiteral("category")] = QString::fromLatin1(cat);
            return t;
        };
        tags.append(tag("an_artist", "artist"));
        tags.append(tag("some_series", "series")); // series -> copyright
        tags.append(tag("plain", "default"));
        o[QStringLiteral("tags")] = tags;
        o[QStringLiteral("canvasWidth")] = 1000;
        o[QStringLiteral("canvasHeight")] = 500;
        o[QStringLiteral("creationTime")] = QStringLiteral("2024-01-02T00:00:00Z");
        o[QStringLiteral("contentUrl")] = QStringLiteral("/data/a.jpg");
        const Post p = RemotePosts::fromSzuru(o, QStringLiteral("https://szu.example"));
        QCOMPARE(p.rating, QStringLiteral("explicit"));
        QCOMPARE(p.tagsArtist, QStringLiteral("an_artist"));
        QCOMPARE(p.tagsCopyright, QStringLiteral("some_series"));
        QCOMPARE(p.tagsGeneral, QStringLiteral("plain"));
        QCOMPARE(p.fileUrl, QStringLiteral("https://szu.example/data/a.jpg"));
        QCOMPARE(p.postUrl, QStringLiteral("https://szu.example/post/12"));
        QCOMPARE(p.siteShort, QStringLiteral("SZU"));
    }

    void szuruSafetyLevels() {
        for (auto [safety, rating] : {std::pair<const char *, const char *>{"safe", "general"},
                                      {"sketchy", "questionable"},
                                      {"questionable", "questionable"},
                                      {"sensitive", "sensitive"}}) {
            QJsonObject o;
            o[QStringLiteral("id")] = 1;
            o[QStringLiteral("safety")] = QString::fromLatin1(safety);
            o[QStringLiteral("tags")] = QJsonArray{};
            const Post p = RemotePosts::fromSzuru(o, QStringLiteral("https://x"));
            QCOMPARE(p.rating, QString(rating));
        }
    }

    void shimmieXmlParses() {
        BooruSite eff;
        eff.key = QStringLiteral("shimmie");
        eff.label = QStringLiteral("Shimmie");
        eff.shortName = QStringLiteral("SHI");
        eff.baseUrl = QStringLiteral("https://sh.example");
        eff.engine = BooruEngine::Shimmie;
        const QByteArray xml =
            "<posts count=\"1\" offset=\"0\">"
            "<post id=\"7\" md5=\"abc123\" file_name=\"x.png\" "
            "file_url=\"https://sh.example/_images/abc123.png\" height=\"100\" width=\"200\" "
            "preview_url=\"/_thumbs/abc123.jpg\" rating=\"?\" date=\"2024-01-01 00:00:00\" "
            "tags=\"1girl long_hair\" source=\"https://src.example\" score=\"3\" />"
            "</posts>";
        const SearchResult r = RemotePosts::parseShimmieXml(eff, xml);
        QVERIFY(r.ok());
        QCOMPARE(r.posts.size(), 1);
        const Post &p = r.posts.first();
        QCOMPARE(p.id, 7LL);
        QCOMPARE(p.rating, QStringLiteral("general")); // "?" -> general
        QCOMPARE(p.tagsGeneral, QStringLiteral("1girl long_hair"));
        QCOMPARE(p.fileUrl, QStringLiteral("https://sh.example/_images/abc123.png"));
        QCOMPARE(p.previewUrl, QStringLiteral("https://sh.example/_thumbs/abc123.jpg"));
        QCOMPARE(p.postUrl, QStringLiteral("https://sh.example/post/view/7"));
        QCOMPARE(p.siteShort, QStringLiteral("SHI"));
    }

    void shimmieXmlGarbageFails() {
        BooruSite eff;
        eff.key = QStringLiteral("shimmie");
        eff.label = QStringLiteral("Shimmie");
        eff.baseUrl = QStringLiteral("https://sh.example");
        eff.engine = BooruEngine::Shimmie;
        const SearchResult r =
            RemotePosts::parseShimmieXml(eff, QByteArray("this is not xml <"));
        QVERIFY(!r.ok());
        QVERIFY(r.posts.isEmpty());
    }

    void postPageUrls() {
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("danbooru"),
                                          QStringLiteral("https://d"), 1),
                 QStringLiteral("https://d/posts/1"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("yandere"),
                                          QStringLiteral("https://y"), 2),
                 QStringLiteral("https://y/post/show/2"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("konachan"),
                                          QStringLiteral("https://k"), 3),
                 QStringLiteral("https://k/post/show/3"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("szurubooru"),
                                          QStringLiteral("https://s"), 4),
                 QStringLiteral("https://s/post/4"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("shimmie"),
                                          QStringLiteral("https://h"), 5),
                 QStringLiteral("https://h/post/view/5"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("gelbooru"),
                                          QStringLiteral("https://g"), 6),
                 QStringLiteral("https://g/index.php?page=post&s=view&id=6"));
        // src/engines/booruengine.cpp:660-680
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("hybooru"),
                                          QStringLiteral("https://hy"), 7),
                 QStringLiteral("https://hy/posts/7"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("nuuru"),
                                          QStringLiteral("https://nu"), 8),
                 QStringLiteral("https://nu/post/view/8"));
        // Szuru root-id hosts: post at the origin root.
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("szurubooru"),
                                          QStringLiteral("https://yosho.io"), 31121),
                 QStringLiteral("https://yosho.io/31121"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("szurubooru"),
                                          QStringLiteral("https://www.boymoders.com"), 12),
                 QStringLiteral("https://www.boymoders.com/12"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("szurubooru"),
                                          QStringLiteral("https://jej.lol"), 13),
                 QStringLiteral("https://jej.lol/13"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("szurubooru"),
                                          QStringLiteral("https://glegle.gallery"), 36712),
                 QStringLiteral("https://glegle.gallery/36712"));
        // Generic Szuru: /post/<id>, subpath bases keep their path.
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("szurubooru"),
                                          QStringLiteral("https://szuru.libre.moe"), 6556),
                 QStringLiteral("https://szuru.libre.moe/post/6556"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("szurubooru"),
                                          QStringLiteral("https://www.visuabusters.com/booru"), 2654),
                 QStringLiteral("https://www.visuabusters.com/booru/post/2654"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("derpibooru"),
                                          QStringLiteral("https://derp"), 9),
                 QStringLiteral("https://derp/images/9"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("twibooru"),
                                          QStringLiteral("https://twi"), 10),
                 QStringLiteral("https://twi/posts/10"));
        QCOMPARE(RemotePosts::postPageUrl(QStringLiteral("unknown"),
                                          QStringLiteral("https://u"), 11),
                 QStringLiteral("https://u/index.php?page=post&s=view&id=11"));
    }

    void downloadFileNames() {
        QJsonObject md5;
        md5[QStringLiteral("md5")] = QStringLiteral("abcdef0123456789abcdef0123456789");
        md5[QStringLiteral("file_ext")] = QStringLiteral("png");
        QCOMPARE(RemotePosts::downloadFileName(QStringLiteral("Gelbooru"), md5),
                 QStringLiteral("Gelbooru_abcdef0123456789abcdef0123456789.png"));
        QJsonObject szu; // szurubooru checksum field + ext from URL
        szu[QStringLiteral("checksumMD5")] = QStringLiteral("0123456789abcdef0123456789abcdef");
        szu[QStringLiteral("file_url")] = QStringLiteral("https://x/f.webm");
        QCOMPARE(RemotePosts::downloadFileName(QStringLiteral("Szurubooru"), szu),
                 QStringLiteral("Szurubooru_0123456789abcdef0123456789abcdef.webm"));
        QJsonObject byId; // no hash anywhere: id fallback, jpg default
        byId[QStringLiteral("id")] = 77;
        QCOMPARE(RemotePosts::downloadFileName(QStringLiteral("Danbooru"), byId),
                 QStringLiteral("Danbooru_77.jpg"));
        // Labels are filename-sanitized; empty labels fall back to Booru.
        QCOMPARE(RemotePosts::downloadFileName(QStringLiteral("Rule 34!"), byId),
                 QStringLiteral("Rule34_77.jpg"));
        QCOMPARE(RemotePosts::downloadFileName(QString(), byId),
                 QStringLiteral("Booru_77.jpg"));
    }

    void disabledBucketsFoldToGeneral() {
        QJsonObject o = danbooruObj();
        o[QStringLiteral("tag_string_character")] = QStringLiteral("some_character");
        o[QStringLiteral("tag_string_copyright")] = QStringLiteral("some_series");
        const Post plain = RemotePosts::fromDanbooru(
            o, QStringLiteral("https://danbooru.donmai.us"));
        QVERIFY(plain.tagsCharacter.contains(QStringLiteral("some_character")));
        RemotePosts::setDisabledBuckets(
            {QStringLiteral("danbooru:character"),
             QStringLiteral("danbooru:copyright")});
        const Post folded = RemotePosts::fromDanbooru(
            o, QStringLiteral("https://danbooru.donmai.us"));
        QVERIFY(folded.tagsCharacter.isEmpty());
        QVERIFY(folded.tagsCopyright.isEmpty());
        QVERIFY(folded.tagsGeneral.contains(QStringLiteral("some_character")));
        QVERIFY(folded.tagsGeneral.contains(QStringLiteral("some_series")));
        QVERIFY(folded.tagsArtist.contains(QStringLiteral("an_artist")));
        RemotePosts::setDisabledBuckets({});
    }

    void skipAutoClassifyFlag() {
        BooruSite meme;
        meme.key = QStringLiteral("memebooru");
        meme.label = QStringLiteral("Memebooru");
        meme.baseUrl = QStringLiteral("https://meme.example");
        meme.engine = BooruEngine::Gelbooru;
        meme.skipAutoClassify = true;
        RemoteSource::setConfiguredBoorus({meme});
        Post p;
        p.isRemote = true;
        p.siteName = QStringLiteral("Memebooru");
        p.siteKey = QStringLiteral("memebooru");
        QVERIFY(RemotePosts::skipAutoClassify(p));
        Post q;
        q.isRemote = true;
        q.siteName = QStringLiteral("Gelbooru");
        q.siteKey = QStringLiteral("gelbooru");
        QVERIFY(!RemotePosts::skipAutoClassify(q));
        Post local;
        local.absFile = QStringLiteral("/x.jpg");
        QVERIFY(!RemotePosts::skipAutoClassify(local));
        RemoteSource::setConfiguredBoorus({});
    }

    void redactSecrets() {
        QCOMPARE(RemotePosts::redactSecrets(
                     QStringLiteral("https://gelbooru.com/index.php?page=dapi&"
                                    "api_key=SECRET123&user_id=7")),
                 QStringLiteral("https://gelbooru.com/index.php?page=dapi&"
                                "api_key=<redacted>&user_id=7"));
        QCOMPARE(RemotePosts::redactSecrets(
                     QStringLiteral("https://x/api/posts/?token=abc&query=safe")),
                 QStringLiteral("https://x/api/posts/?token=<redacted>&query=safe"));
        QCOMPARE(RemotePosts::redactSecrets(
                     QStringLiteral("https://danbooru.donmai.us/posts.json?tags=a")),
                 QStringLiteral("https://danbooru.donmai.us/posts.json?tags=a"));
        QCOMPARE(RemotePosts::redactSecrets(QStringLiteral("https://x/?API_KEY=z")),
                 QStringLiteral("https://x/?API_KEY=<redacted>"));
    }

    void labelHelpers() {
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("Danbooru")), QStringLiteral("DAN"));
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("Szurubooru")), QStringLiteral("SZU"));
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("Rule34")), QStringLiteral("RUL"));
        // src/engines/booruengine.cpp:597
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("Gelbooru")), QStringLiteral("GEL"));
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("Safebooru")), QStringLiteral("SFW"));
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("Yandere")), QStringLiteral("YAN"));
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("Konachan")), QStringLiteral("KON"));
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("Shimmie")), QStringLiteral("SHI"));
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("Hybooru")), QStringLiteral("HYB"));
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("Nuuru")), QStringLiteral("NUU"));
        QCOMPARE(RemotePosts::shortFor(QStringLiteral("ab")), QStringLiteral("AB"));
        QCOMPARE(RemotePosts::shortFor(QString()), QString());
        QCOMPARE(RemotePosts::keyForLabel(QStringLiteral("Konachan")),
                 QStringLiteral("konachan"));
        QCOMPARE(RemotePosts::keyForLabel(QStringLiteral("Shimmie")),
                 QStringLiteral("shimmie"));
        // Popular aliases resolve even before an entry exists; callers
        // still need siteFor(key) for the actual entry.
        QCOMPARE(RemotePosts::keyForLabel(QStringLiteral("Rule34")),
                 QStringLiteral("rule34"));
    }

    void urlHelpers() {
        Post p;
        p.previewUrl = QStringLiteral("https://x/prev.jpg");
        p.sampleUrl = QStringLiteral("https://x/sample.jpg");
        p.fileUrl = QStringLiteral("https://x/full.jpg");
        QCOMPARE(RemotePosts::thumbUrlFor(p), QStringLiteral("https://x/prev.jpg"));
        QCOMPARE(RemotePosts::viewerUrlFor(p), QStringLiteral("https://x/sample.jpg"));
        p.previewUrl.clear();
        QCOMPARE(RemotePosts::thumbUrlFor(p), QStringLiteral("https://x/sample.jpg"));
        p.sampleUrl.clear();
        QCOMPARE(RemotePosts::thumbUrlFor(p), QStringLiteral("https://x/full.jpg"));
        QCOMPARE(RemotePosts::viewerUrlFor(p), QStringLiteral("https://x/full.jpg"));
        p.fileUrl.clear();
        QVERIFY(RemotePosts::thumbUrlFor(p).isEmpty());
        QVERIFY(RemotePosts::viewerUrlFor(p).isEmpty());
        // src/engines/booruengine.cpp:658
        QVERIFY(RemotePosts::isImageUrl(QStringLiteral("https://x/a.png")));
        QVERIFY(RemotePosts::isImageUrl(QStringLiteral("https://x/a.webp")));
        QVERIFY(RemotePosts::isImageUrl(QStringLiteral("https://x/a.gif")));
        QVERIFY(RemotePosts::isImageUrl(QStringLiteral("https://x/a.jpeg")));
        QVERIFY(RemotePosts::isImageUrl(QStringLiteral("https://x/a.jpg")));
        QVERIFY(RemotePosts::isImageUrl(QStringLiteral("https://x/a.avif")));
        QVERIFY(RemotePosts::isImageUrl(QStringLiteral("https://x/a.bmp")));
        QVERIFY(!RemotePosts::isImageUrl(QStringLiteral("https://x/a.mp4")));
        QVERIFY(!RemotePosts::isImageUrl(QStringLiteral("https://x/a.webm")));
        QVERIFY(!RemotePosts::isImageUrl(QString()));
    }

    void parseSingleShapes() {
        bool ok = false;
        const QJsonObject d = PostRefresher::parseSingle(
            BooruEngine::Danbooru, QByteArray("{\"id\":42}"), ok);
        QVERIFY(ok);
        QCOMPARE(d[QStringLiteral("id")].toDouble(), 42.0);
        const QJsonObject y = PostRefresher::parseSingle(
            BooruEngine::Moebooru, QByteArray("[{\"id\":1},{\"id\":2}]"), ok);
        QVERIFY(ok);
        QCOMPARE(y[QStringLiteral("id")].toDouble(), 1.0);
        const QJsonObject g = PostRefresher::parseSingle(
            BooruEngine::Gelbooru, QByteArray("{\"post\":[{\"id\":3}]}"), ok);
        QVERIFY(ok);
        QCOMPARE(g[QStringLiteral("id")].toDouble(), 3.0);
        const QJsonObject gb = PostRefresher::parseSingle(
            BooruEngine::Gelbooru, QByteArray("[{\"id\":4}]"), ok);
        QVERIFY(ok);
        QCOMPARE(gb[QStringLiteral("id")].toDouble(), 4.0);
        const QJsonObject s = PostRefresher::parseSingle(
            BooruEngine::Shimmie,
            QByteArray("<posts><post id=\"9\" tags=\"solo\"/></posts>"), ok);
        QVERIFY(ok);
        QCOMPARE(s[QStringLiteral("id")].toDouble(), 9.0);
        QCOMPARE(s[QStringLiteral("tags")].toString(), QStringLiteral("solo"));
        PostRefresher::parseSingle(BooruEngine::Danbooru, QByteArray("{{{"),
                                   ok);
        QVERIFY(!ok);
    }

    void refreshTargets() {
        // Registry-backed: configure the entries this test resolves.
        BooruSite dan;
        dan.key = QStringLiteral("danbooru");
        dan.label = QStringLiteral("Danbooru");
        dan.shortName = QStringLiteral("DAN");
        dan.baseUrl = QStringLiteral("https://danbooru.donmai.us");
        dan.engine = BooruEngine::Danbooru;
        RemoteSource::setConfiguredBoorus({dan});
        Post remote;
        remote.isRemote = true;
        remote.siteName = QStringLiteral("Danbooru");
        remote.id = 5;
        RefreshTarget t = resolveRefreshTarget(remote);
        QVERIFY(t.valid());
        QCOMPARE(t.siteKey, QStringLiteral("danbooru"));
        QCOMPARE(t.baseUrl, QStringLiteral("https://danbooru.donmai.us"));
        QCOMPARE(t.id, 5LL);

        Post szu;
        szu.isRemote = true;
        szu.siteName = QStringLiteral("Szurubooru");
        szu.id = 6;
        QVERIFY(!resolveRefreshTarget(szu).valid()); // no instance URL configured
        BooruSite szuCfg;
        szuCfg.key = QStringLiteral("szurubooru");
        szuCfg.label = QStringLiteral("Szurubooru");
        szuCfg.shortName = QStringLiteral("SZU");
        szuCfg.baseUrl = QStringLiteral("https://szu.example");
        szuCfg.engine = BooruEngine::Szurubooru;
        szuCfg.user = QStringLiteral("u");
        RemoteSource::setConfiguredBoorus({dan, szuCfg});
        RefreshTarget t2 = resolveRefreshTarget(szu);
        QVERIFY(t2.valid());
        QCOMPARE(t2.baseUrl, QStringLiteral("https://szu.example"));
        QCOMPARE(t2.creds.user, QStringLiteral("u"));
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());

        Post unknown;
        unknown.isRemote = true;
        unknown.siteName = QStringLiteral("Rule34");
        unknown.id = 1;
        QVERIFY(!resolveRefreshTarget(unknown).valid());

        // Local LOSN sidecars resolve via post URL host.
        RemoteSource::setConfiguredBoorus({dan});
        Post local;
        local.postUrl = QStringLiteral("https://danbooru.donmai.us/posts/8");
        local.id = 8;
        RefreshTarget t3 = resolveRefreshTarget(local);
        QVERIFY(t3.valid());
        QCOMPARE(t3.siteKey, QStringLiteral("danbooru"));

        Post gallerydl; // no source link: not refreshable
        gallerydl.id = 8;
        QVERIFY(!resolveRefreshTarget(gallerydl).valid());
        Post noid;
        noid.postUrl = QStringLiteral("https://danbooru.donmai.us/posts/8");
        QVERIFY(!resolveRefreshTarget(noid).valid());
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void cookiesNormalize() {
        using RemotePosts::normalizeCookies;
        // Plain lines pass through (sorted, later wins).
        QCOMPARE(normalizeCookies({QStringLiteral("b=2"), QStringLiteral("a=1")}),
                 QStringList({QStringLiteral("a=1"), QStringLiteral("b=2")}));
        QCOMPARE(normalizeCookies({QStringLiteral("a=1"), QStringLiteral("a=2")}),
                 QStringList({QStringLiteral("a=2")}));
        // Pasted header blobs split on ';'.
        QCOMPARE(normalizeCookies({QStringLiteral("a=1; b=2")}),
                 QStringList({QStringLiteral("a=1"), QStringLiteral("b=2")}));
        // Set-Cookie attributes and garbage are dropped.
        QCOMPARE(normalizeCookies({QStringLiteral("cf_clearance=abc; Path=/; HttpOnly"),
                                   QStringLiteral("noequals"),
                                   QStringLiteral("=noname"),
                                   QStringLiteral("empty=")}),
                 QStringList({QStringLiteral("cf_clearance=abc")}));
        QVERIFY(normalizeCookies({}).isEmpty());
        QCOMPARE(RemotePosts::cookieHeaderValue(
                     {QStringLiteral("b=2"), QStringLiteral("a=1")}),
                 QStringLiteral("a=1; b=2"));
        QVERIFY(RemotePosts::cookieHeaderValue({}).isEmpty());
    }

    // Capturing again refreshes the stored jar instead of appending
    // another copy of every cookie (the "15 cookies" pile).
    void cookiesMerge() {
        using RemotePosts::mergeCookies;
        // Same name/scope: fresh wins, unrelated cookies stay.
        QCOMPARE(mergeCookies({QStringLiteral("cf_clearance=old"),
                               QStringLiteral("keep=1")},
                              {QStringLiteral("cf_clearance=new")}),
                 QStringList({QStringLiteral("cf_clearance=new"),
                              QStringLiteral("keep=1")}));
        // Fresh entry-level value replaces stale host-scoped copies.
        QCOMPARE(mergeCookies(
                     {QStringLiteral("cdn.donmai.us!cf_clearance=old"),
                      QStringLiteral("keep=1")},
                     {QStringLiteral("cf_clearance=new")}),
                 QStringList({QStringLiteral("cf_clearance=new"),
                              QStringLiteral("keep=1")}));
        // A CDN-scoped refresh must not clobber the site clearance.
        QCOMPARE(mergeCookies(
                     {QStringLiteral("cf_clearance=site")},
                     {QStringLiteral("cdn.donmai.us!cf_clearance=cdn")}),
                 QStringList({QStringLiteral("cdn.donmai.us!cf_clearance=cdn"),
                              QStringLiteral("cf_clearance=site")}));
        // Same-scope scoped entries refresh in place.
        QCOMPARE(mergeCookies(
                     {QStringLiteral("cdn!cf_clearance=old"),
                      QStringLiteral("cf_clearance=site")},
                     {QStringLiteral("cdn!cf_clearance=new")}),
                 QStringList({QStringLiteral("cdn!cf_clearance=new"),
                              QStringLiteral("cf_clearance=site")}));
        // Cloudflare interstitial state never accumulates.
        QCOMPARE(mergeCookies(
                     {QStringLiteral("cf_chl_rc_i=junk"),
                      QStringLiteral("keep=1")},
                     {QStringLiteral("__cf_chl_tk=x"),
                      QStringLiteral("new=2")}),
                 QStringList({QStringLiteral("keep=1"),
                              QStringLiteral("new=2")}));
    }

    void cookiesApply() {
        BooruSite walled;
        walled.key = QStringLiteral("walled");
        walled.label = QStringLiteral("Walled");
        walled.baseUrl = QStringLiteral("https://booru.example");
        walled.engine = BooruEngine::Danbooru;
        walled.cookies = {QStringLiteral("cf_clearance=abc"),
                          QStringLiteral("sess=xyz")};
        RemoteSource::setConfiguredBoorus({walled});
        // Exact host gets the header.
        QNetworkRequest api(QUrl(QStringLiteral("https://booru.example/posts.json")));
        RemoteSource::applyCookies(api);
        QCOMPARE(api.rawHeader("Cookie"),
                 QByteArray("cf_clearance=abc; sess=xyz"));
        // Subdomain (media CDN next door) too.
        QNetworkRequest cdn(QUrl(QStringLiteral("https://cdn.booru.example/a.jpg")));
        RemoteSource::applyCookies(cdn);
        QCOMPARE(cdn.rawHeader("Cookie"),
                 QByteArray("cf_clearance=abc; sess=xyz"));
        // Unrelated hosts and cookieless setups stay clean.
        QNetworkRequest other(QUrl(QStringLiteral("https://other.example/x")));
        RemoteSource::applyCookies(other);
        QVERIFY(!other.hasRawHeader("Cookie"));
        // Danbooru CDN: the CDN-scoped clearance reaches cdn.donmai.us
        // (the 403 fix), while the site keeps its own clearance and
        // session. Sibling CDNs never get the session cookie.
        BooruSite dan;
        dan.key = QStringLiteral("dan");
        dan.label = QStringLiteral("Dan");
        dan.baseUrl = QStringLiteral("https://danbooru.donmai.us");
        dan.engine = BooruEngine::Danbooru;
        dan.cookies = {QStringLiteral("cf_clearance=site"),
                       QStringLiteral("sess=site"),
                       QStringLiteral("cdn.donmai.us!cf_clearance=cdn")};
        RemoteSource::setConfiguredBoorus({dan});
        QNetworkRequest site(QUrl(
            QStringLiteral("https://danbooru.donmai.us/posts.json")));
        RemoteSource::applyCookies(site);
        QCOMPARE(site.rawHeader("Cookie"),
                 QByteArray("cf_clearance=site; sess=site"));
        QNetworkRequest danCdn(
            QUrl(QStringLiteral("https://cdn.donmai.us/original/a.jpg")));
        RemoteSource::applyCookies(danCdn);
        QCOMPARE(danCdn.rawHeader("Cookie"), QByteArray("cf_clearance=cdn"));
        QNetworkRequest bare(QUrl(QStringLiteral("https://booru.example/x")));
        RemoteSource::setConfiguredBoorus({});
        RemoteSource::applyCookies(bare);
        QVERIFY(!bare.hasRawHeader("Cookie"));
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void siteQuirks() {
        // Gelbooru ships its restricted-content cookie.
        const RemotePosts::SiteQuirk *g =
            RemotePosts::quirkForHost(QStringLiteral("gelbooru.com"));
        QVERIFY(g);
        QVERIFY(g->defaultCookies.contains(
            QStringLiteral("fringeBenefits=yup")));
        QVERIFY(!g->powWall);
        // Case-insensitive lookup.
        QVERIFY(RemotePosts::quirkForHost(
            QStringLiteral("Gelbooru.COM")) == g);
        // rule34 API moves off the captcha-walled main host.
        QCOMPARE(RemotePosts::apiBaseUrl(
                     BooruEngine::Gelbooru,
                     QStringLiteral("https://rule34.xxx")),
                 QStringLiteral("https://api.rule34.xxx"));
        // Non-Gelbooru engines are unaffected by that override.
        QCOMPARE(RemotePosts::apiBaseUrl(
                     BooruEngine::Danbooru,
                     QStringLiteral("https://rule34.xxx")),
                 QStringLiteral("https://rule34.xxx"));
        // ATF is flagged as a periodic proof-of-work wall.
        const RemotePosts::SiteQuirk *atf = RemotePosts::quirkForHost(
            QStringLiteral("booru.allthefallen.moe"));
        QVERIFY(atf);
        QVERIFY(atf->powWall);
        QVERIFY(!atf->browserApi);
        QVERIFY(atf->defaultCookies.isEmpty());
        // Donmai's instances are Cloudflare-browser-only: the clearance
        // is fingerprint-bound, so API/media must ride the capture profile.
        for (const QString &host : {QStringLiteral("danbooru.donmai.us"),
                                    QStringLiteral("safebooru.donmai.us")}) {
            const RemotePosts::SiteQuirk *q =
                RemotePosts::quirkForHost(host);
            QVERIFY(q);
            QVERIFY(q->browserApi);
            QVERIFY(!q->powWall);
        }
        // Unknown hosts have no quirk and pass through.
        QVERIFY(!RemotePosts::quirkForHost(
            QStringLiteral("booru.example")));
        QCOMPARE(RemotePosts::apiBaseUrl(
                     BooruEngine::Gelbooru,
                     QStringLiteral("https://gelbooru.com")),
                 QStringLiteral("https://gelbooru.com"));
    }

    void proxySpec() {
        using RemotePosts::proxyFromSpec;
        // Empty/garbage means direct (same as never configured).
        QCOMPARE(proxyFromSpec(QString()).type(), QNetworkProxy().type());
        QCOMPARE(proxyFromSpec(QStringLiteral("not a url")).type(),
                 QNetworkProxy().type());
        QCOMPARE(proxyFromSpec(QStringLiteral("ftp://h:21")).type(),
                 QNetworkProxy().type());
        const QNetworkProxy http =
            proxyFromSpec(QStringLiteral("http://127.0.0.1:8080"));
        QCOMPARE(http.type(), QNetworkProxy::HttpProxy);
        QCOMPARE(http.hostName(), QStringLiteral("127.0.0.1"));
        QCOMPARE(http.port(), 8080);
        const QNetworkProxy socks = proxyFromSpec(
            QStringLiteral("socks5://u:p@proxy.example:1080"));
        QCOMPARE(socks.type(), QNetworkProxy::Socks5Proxy);
        QCOMPARE(socks.hostName(), QStringLiteral("proxy.example"));
        QCOMPARE(socks.port(), 1080);
        QCOMPARE(socks.user(), QStringLiteral("u"));
        QCOMPARE(socks.password(), QStringLiteral("p"));
        // socks5h parses to the same remote-DNS SOCKS5 type.
        const QNetworkProxy socksH =
            proxyFromSpec(QStringLiteral("socks5h://127.0.0.1:9050"));
        QCOMPARE(socksH.type(), QNetworkProxy::Socks5Proxy);
        QCOMPARE(socksH.hostName(), QStringLiteral("127.0.0.1"));
        QCOMPARE(socksH.port(), 9050);
    }

    void globalProxyFallback() {
        using RemotePosts::proxyFromSpec;
        RemotePosts::setGlobalProxy(QString());
        // No global: empty stays direct (default proxy).
        QCOMPARE(proxyFromSpec(QString()).type(),
                 QNetworkProxy().type());
        // Global set: empty specs ride it, explicit specs win.
        RemotePosts::setGlobalProxy(QStringLiteral("socks5h://127.0.0.1:9050"));
        const QNetworkProxy g = proxyFromSpec(QString());
        QCOMPARE(g.type(), QNetworkProxy::Socks5Proxy);
        QCOMPARE(g.hostName(), QStringLiteral("127.0.0.1"));
        QCOMPARE(g.port(), 9050);
        const QNetworkProxy site =
            proxyFromSpec(QStringLiteral("http://127.0.0.1:8080"));
        QCOMPARE(site.type(), QNetworkProxy::HttpProxy);
        QCOMPARE(site.port(), 8080);
        // "direct" opts one entry back out of a set global.
        // (QNetworkProxy() default-constructs to DefaultProxy,
        // which QNAM treats as direct.)
        QCOMPARE(proxyFromSpec(QStringLiteral("direct")).type(),
                 QNetworkProxy().type());
        QCOMPARE(proxyFromSpec(QStringLiteral("NONE")).type(),
                 QNetworkProxy().type());
        RemotePosts::setGlobalProxy(QString());
    }

    void torProxyLooksLike() {
        using RemotePosts::proxyLooksLikeTor;
        using RemotePosts::setGlobalProxy;
        setGlobalProxy(QString());
        QVERIFY(!proxyLooksLikeTor(QString()));
        QVERIFY(!proxyLooksLikeTor(QStringLiteral("direct")));
        QVERIFY(!proxyLooksLikeTor(QStringLiteral("http://127.0.0.1:9050")));
        QVERIFY(!proxyLooksLikeTor(QStringLiteral("socks5h://127.0.0.1:1080")));
        QVERIFY(!proxyLooksLikeTor(QStringLiteral("socks5h://proxy.example:9050")));
        QVERIFY(proxyLooksLikeTor(QStringLiteral("socks5h://127.0.0.1:9050")));
        QVERIFY(proxyLooksLikeTor(QStringLiteral("socks5://localhost:9150")));
        setGlobalProxy(QStringLiteral("socks5h://127.0.0.1:9050"));
        QVERIFY(proxyLooksLikeTor(QString())); // global fallback applies
        setGlobalProxy(QString());
    }

    void webEngineProxyFlag() {
        using RemotePosts::chromiumProxyServer;
        // Unusable specs map to empty (WebEngine stays direct).
        QCOMPARE(chromiumProxyServer(QString()), QString());
        QCOMPARE(chromiumProxyServer(QStringLiteral("direct")), QString());
        QCOMPARE(chromiumProxyServer(QStringLiteral("NONE")), QString());
        QCOMPARE(chromiumProxyServer(QStringLiteral("ftp://h:21")), QString());
        QCOMPARE(chromiumProxyServer(QStringLiteral("socks5h://host:1080")),
                 QStringLiteral("socks5://host:1080"));
        QCOMPARE(chromiumProxyServer(QStringLiteral("socks://host:1080")),
                 QStringLiteral("socks5://host:1080"));
        QCOMPARE(chromiumProxyServer(QStringLiteral("http://127.0.0.1:8080")),
                 QStringLiteral("http://127.0.0.1:8080"));
        QCOMPARE(chromiumProxyServer(QStringLiteral("socks5h://u:p@127.0.0.1:9050")),
                 QStringLiteral("socks5://u:p@127.0.0.1:9050"));
        // Env plumbing: stamps --proxy-server once, never duplicates,
        // never overrides an explicit user flag. Restored afterwards.
        const QByteArray saved = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS", QByteArray());
        RemotePosts::applyWebEngineProxy(QStringLiteral("socks5h://127.0.0.1:9050"), {});
        QVERIFY(qgetenv("QTWEBENGINE_CHROMIUM_FLAGS")
                    .contains("--proxy-server=socks5://127.0.0.1:9050"));
        RemotePosts::applyWebEngineProxy(QStringLiteral("http://127.0.0.1:8080"), {});
        QCOMPARE(qgetenv("QTWEBENGINE_CHROMIUM_FLAGS").count("--proxy-server"), 1);
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS",
                QByteArray("--proxy-server=socks5://127.0.0.1:9051"));
        RemotePosts::applyWebEngineProxy(QStringLiteral("socks5h://127.0.0.1:9050"), {});
        QVERIFY(!qgetenv("QTWEBENGINE_CHROMIUM_FLAGS").contains("9050"));
        BooruSite entry;
        entry.key = QStringLiteral("hiddenbooru");
        entry.proxy = QStringLiteral("socks5h://127.0.0.1:9050");
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS", QByteArray());
        RemotePosts::applyWebEngineProxy(QString(), {entry});
        QVERIFY(qgetenv("QTWEBENGINE_CHROMIUM_FLAGS")
                    .contains("--proxy-server=socks5://127.0.0.1:9050"));
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS", saved);
    }

    void displayFileName() {
        // Real filenames pass through untouched (even decoded).
        Post plain;
        plain.isRemote = true;
        plain.fileUrl =
            QStringLiteral("https://cdn.donmai.us/original/a1/b2/ab123.jpg");
        QCOMPARE(RemotePosts::displayFileName(plain),
                 QStringLiteral("ab123.jpg"));
        // Extensionless endpoints get id - host - tags.ext.
        Post nuuru;
        nuuru.isRemote = true;
        nuuru.id = 241849;
        nuuru.fileUrl = QStringLiteral("https://soybooru.com/api/booru/posts/241849/file");
        nuuru.ext = QStringLiteral("png");
        nuuru.tags = QStringLiteral("avengers beanie blue_hair dress");
        QCOMPARE(RemotePosts::displayFileName(nuuru),
                 QStringLiteral("241849 - soybooru.com - avengers beanie blue_hair dress.png"));
        // Nothing known: empty (callers fall back to #id).
        Post bare;
        bare.isRemote = true;
        QVERIFY(RemotePosts::displayFileName(bare).isEmpty());
    }

    void proxyForUrl() {        BooruSite proxied;
        proxied.key = QStringLiteral("proxied");
        proxied.label = QStringLiteral("Proxied");
        proxied.baseUrl = QStringLiteral("https://booru.example");
        proxied.engine = BooruEngine::Danbooru;
        proxied.proxy = QStringLiteral("http://127.0.0.1:8080");
        BooruSite plain;
        plain.key = QStringLiteral("plain");
        plain.label = QStringLiteral("Plain");
        plain.baseUrl = QStringLiteral("https://other.example");
        plain.engine = BooruEngine::Danbooru;
        RemoteSource::setConfiguredBoorus({proxied, plain});
        QCOMPARE(RemotePosts::proxyForUrl(
                     QStringLiteral("https://booru.example/posts.json")),
                 QStringLiteral("http://127.0.0.1:8080"));
        // Subdomains (media CDNs) inherit the entry's proxy.
        QCOMPARE(RemotePosts::proxyForUrl(
                     QStringLiteral("https://cdn.booru.example/a.jpg")),
                 QStringLiteral("http://127.0.0.1:8080"));
        // No proxy configured: direct.
        QVERIFY(RemotePosts::proxyForUrl(
                    QStringLiteral("https://other.example/x")).isEmpty());
        QVERIFY(RemotePosts::proxyForUrl(
                    QStringLiteral("https://unknown.example/x")).isEmpty());
        // Known sibling media CDNs inherit the entry proxy too.
        BooruSite dan;
        dan.key = QStringLiteral("dan");
        dan.label = QStringLiteral("Dan");
        dan.baseUrl = QStringLiteral("https://danbooru.donmai.us");
        dan.engine = BooruEngine::Danbooru;
        dan.proxy = QStringLiteral("http://127.0.0.1:8081");
        BooruSite derp;
        derp.key = QStringLiteral("derp");
        derp.label = QStringLiteral("Derp");
        derp.baseUrl = QStringLiteral("https://derpibooru.org");
        derp.engine = BooruEngine::Philomena;
        derp.proxy = QStringLiteral("http://127.0.0.1:8082");
        RemoteSource::setConfiguredBoorus({proxied, plain, dan, derp});
        QCOMPARE(RemotePosts::proxyForUrl(
                     QStringLiteral("https://cdn.donmai.us/a.jpg")),
                 QStringLiteral("http://127.0.0.1:8081"));
        QCOMPARE(RemotePosts::proxyForUrl(
                     QStringLiteral("https://derpicdn.net/img/a.jpg")),
                 QStringLiteral("http://127.0.0.1:8082"));
        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void harvestCookies() {
        using RemotePosts::harvestCookies;
        QList<QNetworkCookie> jar;
        QNetworkCookie cf(QStringLiteral("cf_clearance").toUtf8(), "abc123");
        cf.setDomain(QStringLiteral(".booru.example"));
        jar << cf;
        QNetworkCookie sess(QStringLiteral("sess").toUtf8(), "xyz");
        sess.setDomain(QStringLiteral("booru.example"));
        jar << sess;
        // Later arrivals win.
        QNetworkCookie sess2(QStringLiteral("sess").toUtf8(), "new");
        sess2.setDomain(QStringLiteral("booru.example"));
        jar << sess2;
        // Wrong host + garbage are dropped.
        QNetworkCookie other(QStringLiteral("x").toUtf8(), "1");
        other.setDomain(QStringLiteral("other.example"));
        jar << other;
        QNetworkCookie noname(QByteArray(), "v");
        noname.setDomain(QStringLiteral("booru.example"));
        jar << noname;
        QNetworkCookie noval(QStringLiteral("n").toUtf8(), QByteArray());
        noval.setDomain(QStringLiteral("booru.example"));
        jar << noval;
        const QStringList out =
            harvestCookies(jar, QStringLiteral("booru.example"));
        QVERIFY(out.contains(QStringLiteral("cf_clearance=abc123")));
        QVERIFY(out.contains(QStringLiteral("sess=new")));
        QVERIFY(!out.join(u';').contains(QStringLiteral("sess=xyz")));
        QVERIFY(!out.join(u';').contains(QStringLiteral("x=1")));
        // Subdomain cookies cover the exact host too.
        QNetworkCookie sub(QStringLiteral("s").toUtf8(), "1");
        sub.setDomain(QStringLiteral("cdn.booru.example"));
        QVERIFY(harvestCookies({sub}, QStringLiteral("booru.example"))
                    .contains(QStringLiteral("s=1")));
        // Host-only session cookies (empty domain) are kept.
        QNetworkCookie hostOnly(QStringLiteral("h").toUtf8(), "1");
        QVERIFY(harvestCookies({hostOnly}, QStringLiteral("booru.example"))
                    .contains(QStringLiteral("h=1")));
        QVERIFY(harvestCookies({}, QStringLiteral("booru.example")).isEmpty());
        QVERIFY(harvestCookies(jar, QString()).isEmpty());
    }

    void cookieHostScoping() {
        using RemotePosts::cookieHeaderValueForHost;
        const QStringList jar = {
            QStringLiteral("site=1"),
            QStringLiteral("cf_clearance=site"),
            QStringLiteral("cdn.donmai.us!cf_clearance=cdn"),
            QStringLiteral("donmai.us!__cf_bm=dom"),
        };
        // Site request: unscoped + its own domain cookie, never the CDN's.
        const QString site = cookieHeaderValueForHost(
            jar, QStringLiteral("danbooru.donmai.us"),
            QStringLiteral("danbooru.donmai.us"));
        QVERIFY(site.contains(QStringLiteral("cf_clearance=site")));
        QVERIFY(site.contains(QStringLiteral("__cf_bm=dom")));
        QVERIFY(!site.contains(QStringLiteral("cf_clearance=cdn")));
        // The sibling CDN gets clearance cookies only (never the site
        // session), and its own scoped clearance overrides the site one
        // (the actual 403 fix).
        const QString cdn = cookieHeaderValueForHost(
            jar, QStringLiteral("cdn.donmai.us"),
            QStringLiteral("danbooru.donmai.us"));
        QVERIFY(!cdn.contains(QStringLiteral("site=1")));
        QVERIFY(cdn.contains(QStringLiteral("cf_clearance=cdn")));
        QVERIFY(!cdn.contains(QStringLiteral("cf_clearance=site")));
        QVERIFY(cdn.contains(QStringLiteral("__cf_bm=dom")));
        // Known same-operator CDN for Philomena too.
        const QString derpi = cookieHeaderValueForHost(
            jar, QStringLiteral("derpicdn.net"),
            QStringLiteral("derpibooru.org"));
        QVERIFY(!derpi.contains(QStringLiteral("site=1")));
        QVERIFY(!derpi.contains(QStringLiteral("cf_clearance=cdn")));
        QVERIFY(!derpi.contains(QStringLiteral("__cf_bm=dom")));
        const QStringList derpiJar = {
            QStringLiteral("site=2"),
            QStringLiteral("derpicdn.net!cf_clearance=derpi"),
        };
        const QString derpiCdn = cookieHeaderValueForHost(
            derpiJar, QStringLiteral("derpicdn.net"),
            QStringLiteral("derpibooru.org"));
        QVERIFY(!derpiCdn.contains(QStringLiteral("site=2")));
        QVERIFY(derpiCdn.contains(QStringLiteral("cf_clearance=derpi")));
        QVERIFY(cookieHeaderValueForHost(
                    jar, QStringLiteral("unrelated.example"),
                    QStringLiteral("danbooru.donmai.us"))
                    .isEmpty());
    }

    void harvestScopedCookies() {
        using RemotePosts::harvestScopedCookies;
        QList<QNetworkCookie> jar;
        QNetworkCookie cf(QStringLiteral("cf_clearance").toUtf8(), "cdn123");
        cf.setDomain(QStringLiteral("cdn.donmai.us"));
        jar << cf;
        QNetworkCookie dom(QStringLiteral("__cf_bm").toUtf8(), "dom123");
        dom.setDomain(QStringLiteral(".donmai.us"));
        jar << dom;
        QNetworkCookie hostOnly(QStringLiteral("h").toUtf8(), "1");
        jar << hostOnly;
        QNetworkCookie other(QStringLiteral("x").toUtf8(), "1");
        other.setDomain(QStringLiteral("other.example"));
        jar << other;
        const QStringList out = harvestScopedCookies(
            jar, QStringLiteral("cdn.donmai.us"));
        QVERIFY(out.contains(
            QStringLiteral("cdn.donmai.us!cf_clearance=cdn123")));
        QVERIFY(out.contains(QStringLiteral("donmai.us!__cf_bm=dom123")));
        QVERIFY(out.contains(QStringLiteral("cdn.donmai.us!h=1")));
        QVERIFY(!out.join(u';').contains(QStringLiteral("x=1")));
        QVERIFY(harvestScopedCookies(jar, QString()).isEmpty());
        // Capturing on the site keeps its clearance entry-level: one
        // browser captcha unlocks the CDN, so the app must forward it.
        QList<QNetworkCookie> siteJar;
        QNetworkCookie siteCf(QStringLiteral("cf_clearance").toUtf8(),
                              "site123");
        siteJar << siteCf;
        QNetworkCookie sess(QStringLiteral("sess").toUtf8(), "s");
        siteJar << sess;
        QNetworkCookie siteDom(QStringLiteral("__cf_bm").toUtf8(), "dom");
        siteDom.setDomain(QStringLiteral(".donmai.us"));
        siteJar << siteDom;
        const QStringList siteOut = harvestScopedCookies(
            siteJar, QStringLiteral("danbooru.donmai.us"),
            QStringLiteral("danbooru.donmai.us"));
        QVERIFY(siteOut.contains(QStringLiteral("cf_clearance=site123")));
        QVERIFY(siteOut.contains(
            QStringLiteral("danbooru.donmai.us!sess=s")));
        QVERIFY(siteOut.contains(QStringLiteral("donmai.us!__cf_bm=dom")));
        // A CDN capture stays scoped so it cannot clobber the site value.
        const QStringList cdnOut = harvestScopedCookies(
            siteJar, QStringLiteral("cdn.donmai.us"),
            QStringLiteral("danbooru.donmai.us"));
        QVERIFY(cdnOut.contains(
            QStringLiteral("cdn.donmai.us!cf_clearance=site123")));
        QVERIFY(!cdnOut.join(u';').contains(QStringLiteral("sess=")));
    }

    void fsTagForPostCases() {
        // src/remote/remotesource.cpp:1045
        BooruSite a;
        a.key = QStringLiteral("testa");
        a.label = QStringLiteral("Test A");
        a.baseUrl = QStringLiteral("https://DanBooru.Donmai.US/path");
        BooruSite b;
        b.key = QStringLiteral("testb");
        b.label = QStringLiteral("Test B");
        b.baseUrl = QStringLiteral("http://localhost:8080");
        BooruSite c;
        c.key = QStringLiteral("testc");
        c.label = QStringLiteral("Test C");
        c.baseUrl = QStringLiteral("https://example.org:443");
        RemoteSource::setConfiguredBoorus({a, b, c});

        Post stray;
        stray.siteName = QStringLiteral("_Stray");
        QCOMPARE(RemotePosts::fsTagForPost(stray), QStringLiteral("_Stray"));

        Post p;
        p.siteKey = QStringLiteral("testa");
        p.siteName = QStringLiteral("Test A");
        QCOMPARE(RemotePosts::fsTagForPost(p), QStringLiteral("danbooru.donmai.us"));

        p.siteKey = QStringLiteral("testb");
        QCOMPARE(RemotePosts::fsTagForPost(p), QStringLiteral("localhost_8080"));

        p.siteKey = QStringLiteral("testc");
        QCOMPARE(RemotePosts::fsTagForPost(p), QStringLiteral("example.org")); // default https 443 dropped

        Post unknown;
        unknown.siteKey = QString();
        unknown.siteName = QStringLiteral("Legacy Label");
        QCOMPARE(RemotePosts::fsTagForPost(unknown), QStringLiteral("Legacy Label"));

        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void labelAndHostFallbacks() {
        // Favourites rows persist only a display label; a renamed/odd label
        // ("Yande.re") must still resolve, and a label the entry no longer
        // uses resolves through the post/file URL host.
        BooruSite y;
        y.key = QStringLiteral("yandere");
        y.label = QStringLiteral("Yande.re");
        y.shortName = QStringLiteral("YAN");
        y.baseUrl = QStringLiteral("https://yande.re");
        y.engine = BooruEngine::Moebooru;
        RemoteSource::setConfiguredBoorus({y});

        QCOMPARE(RemotePosts::keyForLabel(QStringLiteral("Yande.re")),
                 QStringLiteral("yandere"));
        QCOMPARE(RemotePosts::keyForLabel(QStringLiteral("yandere")),
                 QStringLiteral("yandere"));
        QCOMPARE(RemotePosts::keyForLabel(QStringLiteral("Yandere")),
                 QStringLiteral("yandere"));
        QCOMPARE(RemotePosts::entryForHost(QStringLiteral("files.yande.re"))
                     ->key,
                 QStringLiteral("yandere"));

        Post p; // label-stamped favourite with its URLs
        p.isRemote = true;
        p.siteName = QStringLiteral("Yandere");
        p.fileUrl = QStringLiteral("https://files.yande.re/image/x.jpg");
        p.postUrl = QStringLiteral("https://yande.re/post/show/123");
        const BooruSite *e = RemotePosts::entryForPost(p);
        QVERIFY(e != nullptr);
        QCOMPARE(e->key, QStringLiteral("yandere"));
        QCOMPARE(RemotePosts::fsTagForPost(p), QStringLiteral("yande.re"));

        // Unknown label, no configured entry: the host still wins over a
        // legacy display label, so files never land in "Yandere/".
        RemoteSource::setConfiguredBoorus({});
        Post q;
        q.isRemote = true;
        q.siteName = QStringLiteral("Yandere");
        q.postUrl = QStringLiteral("https://yande.re/post/show/9");
        QCOMPARE(RemotePosts::fsTagForPost(q), QStringLiteral("yande.re"));
        QVERIFY(RemotePosts::entryForPost(q) == nullptr);

        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void badgeHostFallbacks() {
        // Konachan mirrors and a self-hosted Szuru (glegle.gallery) must
        // still resolve their origin badge through host fallbacks, even when
        // the configured entry key/label differs from the shipped alias.
        BooruSite kon;
        kon.key = QStringLiteral("mykon");
        kon.label = QStringLiteral("My Konachan");
        kon.shortName = QStringLiteral("MKN");
        kon.baseUrl = QStringLiteral("https://konachan.net");
        kon.engine = BooruEngine::Moebooru;

        BooruSite glegle;
        glegle.key = QStringLiteral("glegle");
        glegle.label = QStringLiteral("Glegle");
        glegle.shortName = QStringLiteral("GLE");
        glegle.baseUrl = QStringLiteral("https://www.glegle.gallery");
        glegle.engine = BooruEngine::Szurubooru;
        glegle.rootIdPosts = true;

        RemoteSource::setConfiguredBoorus({kon, glegle});

        Post kp;
        kp.isRemote = true;
        kp.siteName = QStringLiteral("Szurubooru");
        kp.postUrl = QStringLiteral("https://konachan.com/post/show/1");
        const BooruSite *ke = RemotePosts::entryForPost(kp);
        QVERIFY(ke != nullptr);
        QCOMPARE(ke->key, QStringLiteral("mykon"));

        Post gp;
        gp.isRemote = true;
        gp.siteName = QStringLiteral("Szurubooru");
        gp.postUrl = QStringLiteral("https://glegle.gallery/42");
        const BooruSite *ge = RemotePosts::entryForPost(gp);
        QVERIFY(ge != nullptr);
        QCOMPARE(ge->key, QStringLiteral("glegle"));

        // Same favourite after its download links the row to disk: the row
        // is local now and keeps only the generic engine label, but the
        // post URL must still resolve the origin badge.
        Post gl = gp;
        gl.isRemote = false;
        gl.category = QStringLiteral("Szurubooru");
        gl.postUrl = QStringLiteral("https://glegle.gallery/42");
        gl.fileUrl = QStringLiteral("https://glegle.gallery/storage/42.jpg");
        const BooruSite *gle = RemotePosts::entryForPost(gl);
        QVERIFY(gle != nullptr);
        QCOMPARE(gle->key, QStringLiteral("glegle"));

        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void localOriginIgnoresMediaHost() {
        // A soybooru/Nuuru video can be served from a host that another
        // configured booru owns; the media URL must never decide the
        // badge/post link (it labelled soybooru downloads as glegle).
        BooruSite soy;
        soy.key = QStringLiteral("soybooru");
        soy.label = QStringLiteral("Soybooru");
        soy.shortName = QStringLiteral("SOY");
        soy.baseUrl = QStringLiteral("https://soybooru.com");
        soy.engine = BooruEngine::Nuuru;

        BooruSite glegle;
        glegle.key = QStringLiteral("glegle");
        glegle.label = QStringLiteral("Glegle");
        glegle.shortName = QStringLiteral("GLE");
        glegle.baseUrl = QStringLiteral("https://glegle.gallery");
        glegle.engine = BooruEngine::Szurubooru;
        RemoteSource::setConfiguredBoorus({soy, glegle});

        Post p;
        p.isRemote = false;
        p.category = QStringLiteral("soybooru.com");
        p.postUrl = QStringLiteral("https://soybooru.com/post/view/123");
        p.fileUrl = QStringLiteral("https://glegle.gallery/media/123.mp4");
        const BooruSite *e = RemotePosts::entryForPost(p);
        QVERIFY(e != nullptr);
        QCOMPARE(e->key, QStringLiteral("soybooru"));

        // Folder-only provenance still wins over a foreign media host.
        Post q = p;
        q.postUrl.clear();
        const BooruSite *qe = RemotePosts::entryForPost(q);
        QVERIFY(qe != nullptr);
        QCOMPARE(qe->key, QStringLiteral("soybooru"));

        // With no page and an unknown folder, do not invent an origin
        // from the CDN/media URL.
        Post r = q;
        r.category = QStringLiteral("unknown");
        QVERIFY(RemotePosts::entryForPost(r) == nullptr);

        // A Nuuru-shaped downloaded sidecar carries engine provenance even
        // when an old build poisoned page/folder with glegle.gallery: the
        // configured Nuuru instance must win so the badge/link are soybooru.
        Post poisoned;
        poisoned.isRemote = false;
        poisoned.engineHint = QStringLiteral("nuuru");
        poisoned.category = QStringLiteral("glegle.gallery");
        poisoned.postUrl = QStringLiteral("https://glegle.gallery/123");
        poisoned.id = 123;
        const BooruSite *pe = RemotePosts::entryForPost(poisoned);
        QVERIFY(pe != nullptr);
        QCOMPARE(pe->key, QStringLiteral("soybooru"));

        // Favourite rows store the engine label ("Nuuru") rather than the
        // configured key: a poisoned glegle page must still resolve to the
        // Nuuru entry so the badge/link are rebuilt as soybooru.
        Post nf;
        nf.isRemote = true;
        nf.siteName = QStringLiteral("Nuuru");
        nf.id = 123;
        nf.postUrl = QStringLiteral("https://glegle.gallery/123");
        nf.fileUrl =
            QStringLiteral("https://soybooru.com/api/booru/posts/123/file");
        const BooruSite *nfe = RemotePosts::entryForPost(nf);
        QVERIFY(nfe != nullptr);
        QCOMPARE(nfe->key, QStringLiteral("soybooru"));
        QCOMPARE(RemotePosts::postPageUrlFor(*nfe, nf.id),
                 QStringLiteral("https://soybooru.com/post/view/123"));

        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void nuuruProvenanceWithoutConfiguredSoybooru() {
        // The reported setup: soybooru is not in the booru list, only a
        // Szurubooru instance (glegle.gallery) is. A Nuuru-shaped download
        // used to fall through to the poisoned glegle page host (or to
        // "nowhere" once glegle was removed); the engine itself names the
        // soybooru family, so the shipped entry must resolve it.
        BooruSite glegle;
        glegle.key = QStringLiteral("glegle");
        glegle.label = QStringLiteral("Glegle");
        glegle.shortName = QStringLiteral("GLE");
        glegle.baseUrl = QStringLiteral("https://glegle.gallery");
        glegle.engine = BooruEngine::Szurubooru;
        RemoteSource::setConfiguredBoorus({glegle});

        Post p;
        p.isRemote = false;
        p.engineHint = QStringLiteral("nuuru");
        p.id = 45707;
        p.category = QStringLiteral("soybooru.com");
        p.postUrl = QStringLiteral("https://soybooru.com/post/view/45707");
        const BooruSite *e = RemotePosts::entryForPost(p);
        QVERIFY(e != nullptr);
        QCOMPARE(e->key, QStringLiteral("soybooru"));
        QVERIFY(e->engine == BooruEngine::Nuuru);
        QCOMPARE(RemotePosts::fsTagForPost(p), QStringLiteral("soybooru.com"));

        // Legacy heal-poisoned page/folder still resolves to soybooru,
        // never to the configured glegle instance.
        Post poisoned = p;
        poisoned.postUrl = QStringLiteral("https://glegle.gallery/45707");
        poisoned.category = QStringLiteral("glegle.gallery");
        const BooruSite *pe = RemotePosts::entryForPost(poisoned);
        QVERIFY(pe != nullptr);
        QCOMPARE(pe->key, QStringLiteral("soybooru"));

        // Favourite rows carry the engine label instead of a key.
        Post fav = poisoned;
        fav.isRemote = true;
        fav.siteName = QStringLiteral("Nuuru");
        const BooruSite *fe = RemotePosts::entryForPost(fav);
        QVERIFY(fe != nullptr);
        QCOMPARE(fe->key, QStringLiteral("soybooru"));

        // A real glegle/Szurubooru row keeps its own origin.
        Post gleglePost;
        gleglePost.isRemote = true;
        gleglePost.siteName = QStringLiteral("Szurubooru");
        gleglePost.postUrl = QStringLiteral("https://glegle.gallery/1");
        const BooruSite *ge = RemotePosts::entryForPost(gleglePost);
        QVERIFY(ge != nullptr);
        QCOMPARE(ge->key, QStringLiteral("glegle"));

        // With glegle removed, folder-only provenance still resolves to
        // the shipped soybooru entry (used to badge nothing).
        RemoteSource::setConfiguredBoorus({});
        Post folderOnly;
        folderOnly.isRemote = false;
        folderOnly.id = 45707;
        folderOnly.category = QStringLiteral("soybooru.com");
        const BooruSite *fo = RemotePosts::entryForPost(folderOnly);
        QVERIFY(fo != nullptr);
        QCOMPARE(fo->key, QStringLiteral("soybooru"));

        RemoteSource::setConfiguredBoorus(RemoteSource::presetBoorus());
    }

    void engineHelperGaps() {
        // src/engines/booruengine.cpp
        // isTransientSearchError:552
        QVERIFY(!RemotePosts::isTransientSearchError(500, QString()));
        QVERIFY(RemotePosts::isTransientSearchError(408, QStringLiteral("timeout")));
        QVERIFY(RemotePosts::isTransientSearchError(429, QStringLiteral("rate")));
        QVERIFY(RemotePosts::isTransientSearchError(503, QStringLiteral("unavailable")));
        QVERIFY(RemotePosts::isTransientSearchError(0, QStringLiteral("network error")));
        QVERIFY(!RemotePosts::isTransientSearchError(0, QStringLiteral("Operation cancelled")));
        QVERIFY(!RemotePosts::isTransientSearchError(404, QStringLiteral("not found")));

        // uniqueBooruKey:564
        QSet<QString> taken;
        QCOMPARE(RemotePosts::uniqueBooruKey(QStringLiteral("My Booru"), taken),
                 QStringLiteral("mybooru"));
        taken.insert(QStringLiteral("mybooru"));
        QCOMPARE(RemotePosts::uniqueBooruKey(QStringLiteral("My Booru"), taken),
                 QStringLiteral("mybooru2"));
        taken.insert(QStringLiteral("mybooru2"));
        QCOMPARE(RemotePosts::uniqueBooruKey(QStringLiteral("My Booru"), taken),
                 QStringLiteral("mybooru3"));
        QCOMPARE(RemotePosts::uniqueBooruKey(QStringLiteral("!!!"), QSet<QString>{}),
                 QStringLiteral("booru"));

        // displayFileName:683
        Post p;
        p.fileUrl = QStringLiteral("https://x/path/image.png");
        QCOMPARE(RemotePosts::displayFileName(p), QStringLiteral("image.png"));
        p.fileUrl = QStringLiteral("https://nuuru.example/file");
        p.id = 42;
        p.ext = QStringLiteral("webp");
        p.tags = QStringLiteral("tag1 tag2");
        const QString dn = RemotePosts::displayFileName(p);
        QVERIFY(dn.contains(QStringLiteral("42")));
        QVERIFY(dn.contains(QStringLiteral("nuuru.example")));
        QVERIFY(dn.contains(QStringLiteral("tag1")));
        QVERIFY(dn.endsWith(QStringLiteral(".webp")));

        // isNativeNuuruSort:386 (nuuruSortValues)
        QVERIFY(RemotePosts::isNativeNuuruSort(QStringLiteral("date")));
        QVERIFY(RemotePosts::isNativeNuuruSort(QStringLiteral("score_desc")));
        QVERIFY(RemotePosts::isNativeNuuruSort(QStringLiteral(" DATE_ASC ")));
        QVERIFY(RemotePosts::isNativeNuuruSort(QStringLiteral("random")));
        QVERIFY(RemotePosts::isNativeNuuruSort(QStringLiteral("tagcount_desc")));
        QVERIFY(!RemotePosts::isNativeNuuruSort(QStringLiteral("bogus")));
        QVERIFY(!RemotePosts::isNativeNuuruSort(QString()));
    }

    void bucketDisabledGaps() {
        // src/engines/booruengine.cpp:770,774,780
        RemotePosts::setDisabledBuckets({});
        QVERIFY(!RemotePosts::bucketDisabled(BooruEngine::Danbooru,
                                             QStringLiteral("artist")));
        QVERIFY(!RemotePosts::bucketDisabled(BooruEngine::Danbooru,
                                             QStringLiteral("general"))); // never disabled
        RemotePosts::setDisabledBuckets({QStringLiteral("danbooru:artist"),
                                         QStringLiteral("example.com:copyright")});
        QVERIFY(RemotePosts::bucketDisabled(BooruEngine::Danbooru,
                                            QStringLiteral("artist")));
        QVERIFY(!RemotePosts::bucketDisabled(BooruEngine::Gelbooru,
                                             QStringLiteral("artist")));
        QVERIFY(!RemotePosts::bucketDisabled(BooruEngine::Danbooru,
                                             QStringLiteral("general")));
        QVERIFY(RemotePosts::bucketDisabledFor(QStringLiteral("Example.COM"),
                                               QStringLiteral("copyright")));
        QVERIFY(!RemotePosts::bucketDisabledFor(QStringLiteral("example.com"),
                                                QStringLiteral("general")));
        QVERIFY(!RemotePosts::bucketDisabledFor(QString(), QStringLiteral("artist")));
        RemotePosts::setDisabledBuckets({});
    }

    void postFiletypeAndMediaHelpers() {
        // src/post.h
        QCOMPARE(danbooruMediaTags(mediaAnimatedToken()),
                 QStringList({QStringLiteral("animated")}));
        QCOMPARE(danbooruMediaTags(mediaGifToken()),
                 QStringList({QStringLiteral("animated"), QStringLiteral("-video")}));
        QCOMPARE(danbooruMediaTags(mediaVideoToken()),
                 QStringList({QStringLiteral("video")}));
        QCOMPARE(danbooruMediaTags(mediaStillsToken()),
                 QStringList({QStringLiteral("-animated"), QStringLiteral("-video")}));
        QVERIFY(danbooruMediaTags(QStringLiteral("filetype:png")).isEmpty());
        QVERIFY(danbooruMediaTags(QStringLiteral("-filetype:gif,webp,jxl")).isEmpty());

        QVERIFY(isFiletypeToken(QStringLiteral("filetype:png,jpg")));
        QVERIFY(isFiletypeToken(QStringLiteral("-filetype:gif")));
        QVERIFY(!isFiletypeToken(QStringLiteral("rating:safe")));
        QCOMPARE(filetypeExtSet(QStringLiteral("-filetype: GIF, WebP ")),
                 (QSet<QString>{QStringLiteral("gif"), QStringLiteral("webp")}));

        QVERIFY(filetypeExtOk(QStringLiteral("PNG"),
                              {filetypeExtSet(QStringLiteral("filetype:png,jpg"))}, {}));
        QVERIFY(!filetypeExtOk(QStringLiteral("gif"),
                               {filetypeExtSet(QStringLiteral("filetype:png,jpg"))}, {}));
        QVERIFY(!filetypeExtOk(QStringLiteral("gif"), {},
                               {filetypeExtSet(QStringLiteral("filetype:gif,webp"))}));
        QVERIFY(filetypeExtOk(QStringLiteral("png"), {}, {}));

        const QStringList ai = aiContentTags();
        QVERIFY(!ai.isEmpty());
        QVERIFY(ai.contains(QStringLiteral("ai_generated")));
        QVERIFY(ai.contains(QStringLiteral("ai_assisted"))); // underscore (src/post.h)

        SzuruSplit s;
        szuruPlace(s, QStringLiteral("a1"), QStringLiteral("artist"));
        szuruPlace(s, QStringLiteral("c1"), QStringLiteral("character"));
        szuruPlace(s, QStringLiteral("cr1"), QStringLiteral("series"));
        szuruPlace(s, QStringLiteral("cr2"), QStringLiteral("studio"));
        szuruPlace(s, QStringLiteral("m1"), QStringLiteral("meta"));
        szuruPlace(s, QStringLiteral("g1"), QStringLiteral("general"));
        szuruPlace(s, QStringLiteral("g2"), QStringLiteral("default"));
        szuruPlace(s, QStringLiteral("g3"), QString());
        szuruPlace(s, QStringLiteral("o1"), QStringLiteral("oc"));
        QCOMPARE(s.artist, QStringList({QStringLiteral("a1")}));
        QCOMPARE(s.character, QStringList({QStringLiteral("c1")}));
        QCOMPARE(s.copyright, QStringList({QStringLiteral("cr1"), QStringLiteral("cr2")}));
        QCOMPARE(s.meta, QStringList({QStringLiteral("m1")}));
        QCOMPARE(s.general, QStringList({QStringLiteral("g1"), QStringLiteral("g2"), QStringLiteral("g3")}));
        QCOMPARE(s.custom.value(QStringLiteral("oc")), QStringList({QStringLiteral("o1")}));
    }

    void browserUrlsPerEngine() {
        auto site = [](BooruEngine e, const QString &base) {
            BooruSite s;
            s.engine = e;
            s.baseUrl = base;
            return s;
        };
        BooruSite d = site(BooruEngine::Danbooru, QStringLiteral("https://danbooru.donmai.us/"));
        QCOMPARE(RemotePosts::browserFrontUrl(d),
                 QStringLiteral("https://danbooru.donmai.us/"));
        QUrl du(RemotePosts::browserSearchUrl(d, {QStringLiteral("a"), QStringLiteral("b")}));
        QCOMPARE(du.path(), QStringLiteral("/posts"));
        QCOMPARE(QUrlQuery(du).queryItemValue(QStringLiteral("tags")),
                 QStringLiteral("a b"));
        QCOMPARE(QUrl(RemotePosts::browserSearchUrl(d, {})).path(),
                 QStringLiteral("/posts"));

        BooruSite g = site(BooruEngine::Gelbooru, QStringLiteral("https://gelbooru.com"));
        QUrl gu(RemotePosts::browserSearchUrl(g, {QStringLiteral("rating:safe")}));
        QCOMPARE(gu.path(), QStringLiteral("/index.php"));
        QCOMPARE(QUrlQuery(gu).queryItemValue(QStringLiteral("page")),
                 QStringLiteral("post"));
        QCOMPARE(QUrlQuery(gu).queryItemValue(QStringLiteral("s")),
                 QStringLiteral("list"));
        QCOMPARE(QUrlQuery(gu).queryItemValue(QStringLiteral("tags")),
                 QStringLiteral("rating:general"));

        BooruSite m = site(BooruEngine::Moebooru, QStringLiteral("https://yande.re/"));
        QUrl mu(RemotePosts::browserSearchUrl(m, {QStringLiteral("sky")}));
        QCOMPARE(mu.path(), QStringLiteral("/post"));
        QCOMPARE(QUrlQuery(mu).queryItemValue(QStringLiteral("tags")),
                 QStringLiteral("sky"));

        BooruSite sz = site(BooruEngine::Szurubooru,
                            QStringLiteral("https://booru.example/booru"));
        QUrl su(RemotePosts::browserSearchUrl(sz, {QStringLiteral("cat")}));
        QCOMPARE(su.path(), QStringLiteral("/booru/posts"));
        QCOMPARE(QUrlQuery(su).queryItemValue(QStringLiteral("query")),
                 QStringLiteral("cat"));

        BooruSite sh = site(BooruEngine::Shimmie, QStringLiteral("https://sh.example"));
        QVERIFY(RemotePosts::browserSearchUrl(sh, {}).endsWith(
            QStringLiteral("/post/list")));
        const QString shSearch = RemotePosts::browserSearchUrl(
            sh, {QStringLiteral("a"), QStringLiteral("b")});
        QVERIFY(shSearch.contains(QStringLiteral("/post/list/")));
        QVERIFY(QUrl::fromPercentEncoding(shSearch.toUtf8())
                    .contains(QStringLiteral("a+b")));

        BooruSite ph = site(BooruEngine::Philomena, QStringLiteral("https://derpibooru.org"));
        QUrl pu(RemotePosts::browserSearchUrl(ph, {QStringLiteral("a"), QStringLiteral("b")}));
        QCOMPARE(pu.path(), QStringLiteral("/search"));
        QCOMPARE(QUrlQuery(pu).queryItemValue(QStringLiteral("q")),
                 QStringLiteral("a,b"));
        QCOMPARE(QUrlQuery(QUrl(RemotePosts::browserSearchUrl(ph, {})))
                     .queryItemValue(QStringLiteral("q")),
                 QStringLiteral("*"));
    }

    void seedAndCookieBelongsToGaps() {
        using RemotePosts::seedQuirkCookies;
        using RemotePosts::cookieBelongsTo;
        // no quirk -> empty
        QVERIFY(seedQuirkCookies({}, QStringLiteral("example.com")).isEmpty());
        QVERIFY(seedQuirkCookies({QStringLiteral("a=1")}, QStringLiteral("example.com")).isEmpty());
        // cookieBelongsTo
        QNetworkCookie c;
        c.setName(QStringLiteral("x").toUtf8());
        c.setValue(QStringLiteral("1").toUtf8());
        // empty host -> false
        QVERIFY(!cookieBelongsTo(c, QString()));
        // empty name -> false
        QNetworkCookie noname;
        noname.setValue(QStringLiteral("1").toUtf8());
        QVERIFY(!cookieBelongsTo(noname, QStringLiteral("example.com")));
        // host-only session cookie (no domain) -> true
        QNetworkCookie sess;
        sess.setName(QStringLiteral("s").toUtf8());
        sess.setValue(QStringLiteral("v").toUtf8());
        QVERIFY(cookieBelongsTo(sess, QStringLiteral("example.com")));
    }
};

int main(int argc, char *argv[]) {
    // QCoreApplication (not appless): QSqlDatabase and friends
    // require an application instance. Still no display needed.
    QCoreApplication app(argc, argv);
    TestRemoteSource tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_remotesource.moc"
