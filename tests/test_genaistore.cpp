#include "genaistore.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

namespace {

GenAiStore::Record sampleRecord() {
    GenAiStore::Record r;
    r.sha256 = QString(64, u'a');
    r.fileName = r.sha256 + QStringLiteral(".png");
    r.ext = QStringLiteral("png");
    r.bytes = 1234;
    r.width = 832;
    r.height = 1216;
    r.addedMs = 1700000000000LL;
    r.source = QStringLiteral("/tmp/source.png");
    r.software = QStringLiteral("sd-webui");
    r.model = QStringLiteral("ponyDiffusionV6XL");
    r.sampler = QStringLiteral("Euler a");
    r.steps = 28;
    r.cfg = 7.0;
    r.seed = QStringLiteral("123456789");
    r.prompt = QStringLiteral("1girl, izumi konata");
    r.negativePrompt = QStringLiteral("lowres");
    r.parseStatus = QStringLiteral("success");
    r.tags = {QStringLiteral("model:ponydiffusionv6xl"),
              QStringLiteral("lora:detail_tweaker"),
              QStringLiteral("artist:wlop"),
              QStringLiteral("character:izumi_konata"),
              QStringLiteral("copyright:lucky_star"),
              QStringLiteral("meta:best_quality"),
              QStringLiteral("1girl"),
              QStringLiteral("masterpiece"),
              QStringLiteral("style:sketch")};
    r.searchTokens = {QStringLiteral("konata"),
                      QStringLiteral("software:sd-webui"),
                      QStringLiteral("steps:28")};
    return r;
}

GenAi::Result sampleParsed() {
    GenAi::Result p;
    p.status = GenAi::Status::Success;
    p.metadata.software = QStringLiteral("sd-webui");
    p.metadata.prompt = QStringLiteral("1girl, izumi konata");
    p.metadata.negativePrompt = QStringLiteral("lowres");
    p.metadata.width = 832;
    p.metadata.height = 1216;
    p.metadata.modelName = QStringLiteral("ponyDiffusionV6XL");
    p.metadata.sampler = QStringLiteral("Euler a");
    p.metadata.steps = 28;
    p.metadata.cfg = 7;
    p.metadata.seed = QStringLiteral("123456789");
    p.raw.insert(QStringLiteral("format"), QStringLiteral("png"));
    return p;
}

} // namespace

class TestGenAiStore : public QObject {
    Q_OBJECT

private slots:
    void toPostBuckets();
    void toPostInfersRating();
    void dbRoundTrip();
    void updateParsedKeepsManualTags();
    void sidecarRoundTrip();
};

void TestGenAiStore::toPostBuckets() {
    const GenAiStore::Record r = sampleRecord();
    const Post p = r.toPost(QStringLiteral("/media"));
    QCOMPARE(p.sha256, r.sha256); // record lookup for View/Edit metadata
    QCOMPARE(p.file, r.fileName);
    QCOMPARE(p.absFile, QStringLiteral("/media/") + r.fileName);
    QCOMPARE(p.siteKey, QStringLiteral("genai"));
    QCOMPARE(p.ext, QStringLiteral("png"));
    QCOMPARE(p.width, 832);
    QCOMPARE(p.height, 1216);
    QVERIFY(p.hasMeta);
    // GenAI has no artist role: old artist rows display in General.
    QVERIFY(p.tagsArtist.isEmpty());
    QVERIFY(p.tagsGeneral.contains(QStringLiteral("wlop")));
    QVERIFY(p.tagsCharacter.contains(QStringLiteral("izumi_konata")));
    QVERIFY(p.tagsCopyright.contains(QStringLiteral("lucky_star")));
    QVERIFY(p.tagsMeta.contains(QStringLiteral("best_quality")));
    QVERIFY(p.tagsGeneral.contains(QStringLiteral("1girl")));
    QVERIFY(p.customTags.value(QStringLiteral("model"))
                .contains(QStringLiteral("ponydiffusionv6xl")));
    QVERIFY(p.customTags.value(QStringLiteral("lora"))
                .contains(QStringLiteral("detail_tweaker")));
    QVERIFY(p.customTags.value(QStringLiteral("style"))
                .contains(QStringLiteral("sketch")));
    const QStringList search =
        p.tags.split(QChar::Space, Qt::SkipEmptyParts);
    QVERIFY(search.contains(QStringLiteral("character:izumi_konata")));
    QVERIFY(search.contains(QStringLiteral("izumi_konata")));
    QVERIFY(search.contains(QStringLiteral("konata")));
    QVERIFY(search.contains(QStringLiteral("software:sd-webui")));
    QVERIFY(search.contains(QStringLiteral("steps:28")));
}

void TestGenAiStore::toPostInfersRating() {
    GenAiStore::Record r;
    r.fileName = QStringLiteral("x.png");
    r.tags = {QStringLiteral("1girl"), QStringLiteral("nsfw")};
    Post p = r.toPost(QStringLiteral("/media"));
    QCOMPARE(p.rating, QStringLiteral("explicit"));
    QVERIFY(p.ratingInferred);

    r.tags = {QStringLiteral("1girl"), QStringLiteral("questionable")};
    p = r.toPost(QStringLiteral("/media"));
    QCOMPARE(p.rating, QStringLiteral("questionable"));
    QVERIFY(p.ratingInferred);

    r.tags = {QStringLiteral("1girl"), QStringLiteral("swimsuit")};
    p = r.toPost(QStringLiteral("/media"));
    QCOMPARE(p.rating, QStringLiteral("sensitive"));
    QVERIFY(p.ratingInferred);
}

void TestGenAiStore::dbRoundTrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    GenAiStore::Db db;
    QVERIFY(db.open(dir.filePath(QStringLiteral("genai.db"))));
    QCOMPARE(db.count(), 0);
    const GenAiStore::Record r = sampleRecord();
    QVERIFY(db.insert(r));
    QCOMPARE(db.count(), 1);
    QVERIFY(db.contains(r.sha256));
    const GenAiStore::Record got = db.record(r.sha256);
    QCOMPARE(got.sha256, r.sha256);
    QCOMPARE(got.fileName, r.fileName);
    QCOMPARE(got.steps, 28);
    QCOMPARE(got.tags, r.tags);
    QCOMPARE(got.searchTokens, r.searchTokens);
    const QVector<GenAiStore::Record> rows = db.list();
    QCOMPARE(rows.size(), 1);
    QVERIFY(db.remove(r.sha256));
    QCOMPARE(db.count(), 0);
    QVERIFY(!db.remove(r.sha256));
}

void TestGenAiStore::updateParsedKeepsManualTags() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    GenAiStore::Db db;
    QVERIFY(db.open(dir.filePath(QStringLiteral("genai.db"))));
    GenAiStore::Record r = sampleRecord();
    QVERIFY(db.insert(r));
    QVERIFY(db.updateManualTags(r.sha256, {QStringLiteral("artist:manual")}));
    GenAiStore::Record after = db.record(r.sha256);
    QVERIFY(after.manualOverride);
    QCOMPARE(after.tags, QStringList{QStringLiteral("artist:manual")});

    GenAiStore::Record parsed = sampleRecord();
    parsed.sampler = QStringLiteral("DPM++ 2M");
    parsed.prompt = QStringLiteral("new prompt");
    parsed.searchTokens = {QStringLiteral("new")};
    QVERIFY(db.updateParsed(r.sha256, parsed, false));
    after = db.record(r.sha256);
    QVERIFY(after.manualOverride);
    QCOMPARE(after.tags, QStringList{QStringLiteral("artist:manual")});
    QCOMPARE(after.sampler, QStringLiteral("DPM++ 2M"));
    QCOMPARE(after.prompt, QStringLiteral("new prompt"));
    QCOMPARE(after.searchTokens, QStringList{QStringLiteral("new")});

    QVERIFY(db.updateParsed(r.sha256, parsed, true));
    after = db.record(r.sha256);
    QCOMPARE(after.tags, parsed.tags);
}

void TestGenAiStore::sidecarRoundTrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    GenAiStore::Record r = sampleRecord();
    GenAi::Result parsed = sampleParsed();
    QString error;
    QVERIFY2(GenAiStore::writeSidecar(dir.path(), r, parsed, &error),
             qPrintable(error));
    const QString sidecar =
        GenAiStore::sidecarPathFor(dir.path(), r.fileName);
    QVERIFY(QFile::exists(sidecar));
    QCOMPARE(GenAiStore::readSidecarTags(sidecar), r.tags);
    const QJsonObject box = GenAiStore::readSidecar(sidecar);
    QCOMPARE(box.value(QStringLiteral("software")).toString(),
             QStringLiteral("sd-webui"));
    QCOMPARE(box.value(QStringLiteral("metadata"))
                 .toObject()
                 .value(QStringLiteral("sampler"))
                 .toString(),
             QStringLiteral("Euler a"));
    QVERIFY(!box.value(QStringLiteral("manual_override")).toBool());

    r.manualOverride = true;
    QVERIFY(GenAiStore::writeSidecar(dir.path(), r, parsed, &error));
    bool manual = false;
    QCOMPARE(GenAiStore::readSidecarTags(sidecar, &manual), r.tags);
    QVERIFY(manual);
}

QTEST_GUILESS_MAIN(TestGenAiStore)
#include "test_genaistore.moc"
