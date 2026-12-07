// Download-folder sidecar hygiene: orphan detection, sidecar-less media
// collection, rebuild shape round-trips and the no-overwrite rule.
#include "metaparser.h"
#include "sidecarintegrity.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

namespace {
void writeFile(const QString &path, const QByteArray &bytes = "x") {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(bytes);
}

void writeJson(const QString &path, const QJsonObject &o) {
    writeFile(path, QJsonDocument(o).toJson(QJsonDocument::Indented));
}

QJsonObject validSidecar(const QString &fileUrl = QStringLiteral(
                             "https://img.example/a.jpg")) {
    QJsonObject o;
    o[QStringLiteral("id")] = 42;
    o[QStringLiteral("file_url")] = fileUrl;
    o[QStringLiteral("file_ext")] = QStringLiteral("jpg");
    o[QStringLiteral("md5")] = QStringLiteral("516e1f01a05ea895b33316bd28bfd27f");
    o[QStringLiteral("tag_string")] = QStringLiteral("1girl solo");
    return o;
}
} // namespace

class TestSidecarIntegrity : public QObject {
    Q_OBJECT
private slots:
    void scanSeparatesOrphansAndMissing() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString site = dir.path() + QStringLiteral("/Site");
        const QString stray = dir.path() + QStringLiteral("/_Stray");
        // Healthy stem + flat layouts.
        writeFile(site + QStringLiteral("/healthy.jpg"));
        writeJson(site + QStringLiteral("/healthy.json"), validSidecar());
        writeFile(site + QStringLiteral("/flat.png"));
        writeJson(site + QStringLiteral("/flat.png.json"), validSidecar());
        // Orphan sidecar: no media in either layout.
        writeJson(site + QStringLiteral("/orphan.json"), validSidecar());
        // Unrelated JSON is not a sidecar.
        QJsonObject unrelated;
        unrelated[QStringLiteral("foo")] = 1;
        writeJson(site + QStringLiteral("/notes.json"), unrelated);
        // Media with no sidecar.
        writeFile(site + QStringLiteral("/loose.webp"));
        // Stray layouts: healthy + an extra extension that still needs a
        // sidecar, and the stray JSON itself is never "media".
        writeFile(stray + QStringLiteral("/_Stray_aaaa.jpg"));
        writeJson(stray + QStringLiteral("/_Stray_aaaa.json"), validSidecar());
        writeFile(stray + QStringLiteral("/_Stray_bbbb.bin"));

        const SidecarIntegrity::Report r =
            SidecarIntegrity::scan(dir.path());
        QCOMPARE(r.orphans.size(), 1);
        QCOMPARE(r.orphans.first().jsonPath,
                 site + QStringLiteral("/orphan.json"));
        QCOMPARE(r.missing.size(), 2);
        QStringList missing;
        for (const SidecarIntegrity::MissingSidecar &m : r.missing)
            missing << m.mediaPath;
        QVERIFY(missing.contains(site + QStringLiteral("/loose.webp")));
        QVERIFY(missing.contains(stray + QStringLiteral("/_Stray_bbbb.bin")));
    }

    void postFromSidecarNeedsMediaUrl() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("orphan.json"));
        QJsonObject noUrl = validSidecar();
        noUrl.remove(QStringLiteral("file_url"));
        noUrl[QStringLiteral("post_url")] =
            QStringLiteral("https://booru.example/posts/42");
        writeJson(path, noUrl);
        Post p;
        QString why;
        QVERIFY(!SidecarIntegrity::postFromSidecar(path, p, &why));
        QVERIFY(!why.isEmpty());

        writeJson(path, validSidecar());
        QVERIFY(SidecarIntegrity::postFromSidecar(path, p, &why));
        QVERIFY(p.isRemote);
        QCOMPARE(p.fileUrl, QStringLiteral("https://img.example/a.jpg"));
        QCOMPARE(p.id, 42);
    }

    void buildSidecarRoundTripsBuckets() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString strayPath =
            dir.path() + QStringLiteral("/_Stray/_Stray_516e1f01a05ea895b33316bd28bfd27f.jpg");
        Post meta;
        meta.id = 7;
        meta.rating = QStringLiteral("questionable");
        meta.tagsArtist = QStringLiteral("artist_a");
        meta.tagsCharacter = QStringLiteral("char_a");
        meta.tagsCopyright = QStringLiteral("series_a");
        meta.tagsGeneral = QStringLiteral("1girl solo");
        meta.tagsMeta = QStringLiteral("highres");
        meta.md5 = QStringLiteral("516e1f01a05ea895b33316bd28bfd27f");
        meta.postUrl = QStringLiteral("https://booru.example/posts/7");
        meta.fileUrl = QStringLiteral("https://img.example/7.jpg");

        const QJsonObject stray = SidecarIntegrity::buildSidecar(strayPath, &meta);
        Post post;
        QVERIFY(MetaParser::parse(stray, post));
        QVERIFY(post.tagsArtist.contains(QStringLiteral("artist_a")));
        QVERIFY(post.tagsCharacter.contains(QStringLiteral("char_a")));
        QVERIFY(post.tagsCopyright.contains(QStringLiteral("series_a")));
        QVERIFY(post.tagsGeneral.contains(QStringLiteral("1girl")));
        QVERIFY(post.tagsMeta.contains(QStringLiteral("highres")));
        QCOMPARE(post.postUrl, meta.postUrl);
        QCOMPARE(stray.value(QStringLiteral("md5")).toString(), meta.md5);

        const QString sitePath =
            dir.path() + QStringLiteral("/Site/Site_516e1f01a05ea895b33316bd28bfd27f.jpg");
        const QJsonObject site = SidecarIntegrity::buildSidecar(sitePath, &meta);
        QVERIFY(!site.value(QStringLiteral("stray")).toBool());
        QCOMPARE(site.value(QStringLiteral("post_url")).toString(), meta.postUrl);
        Post parsed;
        QVERIFY(MetaParser::parse(site, parsed));
        QCOMPARE(parsed.id, 7);
        QVERIFY(parsed.tagsGeneral.contains(QStringLiteral("solo")));
        QCOMPARE(site.value(QStringLiteral("md5")).toString(), meta.md5);
    }

    void rebuildWritesThenSkips() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString media =
            dir.path() + QStringLiteral("/Site/Site_516e1f01a05ea895b33316bd28bfd27f.jpg");
        writeFile(media);
        Post meta;
        meta.tagsGeneral = QStringLiteral("recovered_tag");
        meta.md5 = QStringLiteral("516e1f01a05ea895b33316bd28bfd27f");
        meta.postUrl = QStringLiteral("https://booru.example/posts/9");
        SidecarIntegrity::Sources sources;
        sources.byPath.insert(QFileInfo(media).absoluteFilePath(), meta);
        sources.byMd5.insert(meta.md5, meta);

        const SidecarIntegrity::Report r =
            SidecarIntegrity::scan(dir.path());
        QCOMPARE(r.missing.size(), 1);
        const SidecarIntegrity::RebuildResult first =
            SidecarIntegrity::rebuild(r.missing, sources, dir.path());
        QCOMPARE(first.written, 1);
        QCOMPARE(first.failed, 0);
        const QString sidecar = dir.filePath(
            QStringLiteral("Site/Site_516e1f01a05ea895b33316bd28bfd27f.json"));
        QVERIFY(QFileInfo::exists(sidecar));
        QFile f(sidecar);
        QVERIFY(f.open(QIODevice::ReadOnly));
        Post parsed;
        QVERIFY(MetaParser::parse(
            QJsonDocument::fromJson(f.readAll()).object(), parsed));
        QVERIFY(parsed.tagsGeneral.contains(QStringLiteral("recovered_tag")));

        const SidecarIntegrity::Report again =
            SidecarIntegrity::scan(dir.path());
        QVERIFY(again.missing.isEmpty());
        const SidecarIntegrity::RebuildResult second =
            SidecarIntegrity::rebuild(r.missing, sources, dir.path());
        QCOMPARE(second.written, 0);
        QCOMPARE(second.skipped, 1);
    }

    void md5StemOnlyFromHexSuffix() {
        QCOMPARE(SidecarIntegrity::md5FromStem(
                     QStringLiteral("Site_516E1F01A05EA895B33316BD28BFD27F")),
                 QStringLiteral("516e1f01a05ea895b33316bd28bfd27f"));
        QVERIFY(SidecarIntegrity::md5FromStem(
                    QStringLiteral("Site_losn123")).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestSidecarIntegrity)
#include "test_sidecarintegrity.moc"
