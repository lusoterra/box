#include "genaitags.h"

#include "post.h"

#include <QTest>

namespace {

GenAi::Metadata sampleMetadata() {
    GenAi::Metadata m;
    m.software = QStringLiteral("sd-webui");
    m.modelName = QStringLiteral("ponyDiffusionV6XL.safetensors");
    m.sampler = QStringLiteral("Euler a");
    m.scheduler = QStringLiteral("Karras");
    m.steps = 28;
    m.cfg = 7;
    m.seed = QStringLiteral("123456789");
    m.width = 832;
    m.height = 1216;
    m.prompt = QStringLiteral(
        "masterpiece, (best quality:1.2), 1girl, lucky star izumi konata, "
        "artist:wlop, style:sketch, (smile:0.8), <lora:detail_tweaker:0.8>");
    m.negativePrompt = QStringLiteral("lowres, bad anatomy");
    GenAi::Lora l;
    l.name = QStringLiteral("detail_tweaker.safetensors");
    l.weight = 0.8;
    l.hasWeight = true;
    m.loras.append(l);
    return m;
}

GenAiTags::Vocabulary sampleVocabulary() {
    QHash<QString, QString> cached;
    cached.insert(QStringLiteral("lucky_star"), QStringLiteral("copyright"));
    cached.insert(QStringLiteral("izumi_konata"), QStringLiteral("character"));
    cached.insert(QStringLiteral("1girl"), QStringLiteral("general"));
    cached.insert(QStringLiteral("masterpiece"), QStringLiteral("general"));
    cached.insert(QStringLiteral("best_quality"), QStringLiteral("meta"));
    cached.insert(QStringLiteral("smile"), QStringLiteral("general"));
    return GenAiTags::buildVocabulary(cached, {}, {});
}

} // namespace

class TestGenAiTags : public QObject {
    Q_OBJECT

private slots:
    void normalize();
    void extractBuckets();
    void phraseSegmentation();
    void loraAndModel();
    void negativePromptIgnored();
    void dedupe();
    void searchTokens();
    void dropArtistOption();
    void promptCandidatesKeepPhrases();
    void emptyMetadata();
};

void TestGenAiTags::normalize() {
    QCOMPARE(GenAiTags::normalizeValue(QStringLiteral("Lucky  Star")),
             QStringLiteral("lucky_star"));
    QCOMPARE(GenAiTags::normalizeValue(QStringLiteral("(name)")),
             QStringLiteral("(name)"));
    QCOMPARE(GenAiTags::normalizeValue(QStringLiteral("name)")),
             QStringLiteral("name"));
    QCOMPARE(GenAiTags::normalizeTag(QStringLiteral("Artist: Wlop")),
             QStringLiteral("artist:wlop"));
    QCOMPARE(GenAiTags::normalizeTag(QStringLiteral("1girl")),
             QStringLiteral("1girl"));
    QCOMPARE(GenAiTags::displayTag(QStringLiteral("izumi_konata")),
             QStringLiteral("izumi konata"));
}

void TestGenAiTags::extractBuckets() {
    const GenAiTags::TagSet t =
        GenAiTags::extract(sampleMetadata(), sampleVocabulary());
    QVERIFY(t.model.contains(QStringLiteral("ponydiffusionv6xl")));
    QVERIFY(t.lora.contains(QStringLiteral("detail_tweaker")));
    QVERIFY(t.artist.contains(QStringLiteral("wlop")));
    QVERIFY(t.character.contains(QStringLiteral("izumi_konata")));
    QVERIFY(t.copyright.contains(QStringLiteral("lucky_star")));
    QVERIFY(t.general.contains(QStringLiteral("1girl")));
    QVERIFY(t.general.contains(QStringLiteral("masterpiece")));
    QVERIFY(t.general.contains(QStringLiteral("smile")));
    QVERIFY(t.meta.contains(QStringLiteral("best_quality")));
    QVERIFY(t.custom.contains(QStringLiteral("style")));
    QVERIFY(t.custom.value(QStringLiteral("style"))
                .contains(QStringLiteral("sketch")));
    // The A1111 LoRA tag was consumed by metadata.loras, not by prompt tags.
    QVERIFY(!t.general.join(u' ').contains(QStringLiteral("lora")));
}

void TestGenAiTags::phraseSegmentation() {
    GenAi::Metadata m;
    m.prompt = QStringLiteral("lucky star izumi konata");
    QHash<QString, QString> cached;
    cached.insert(QStringLiteral("izumi_konata"), QStringLiteral("character"));
    const GenAiTags::TagSet t =
        GenAiTags::extract(m, GenAiTags::buildVocabulary(cached, {}, {}));
    QVERIFY(t.character.contains(QStringLiteral("izumi_konata")));
    QVERIFY(t.general.contains(QStringLiteral("lucky_star")));
    QVERIFY(t.search.contains(QStringLiteral("konata")));
    QVERIFY(t.search.contains(QStringLiteral("izumi")));
}

void TestGenAiTags::loraAndModel() {
    GenAi::Metadata m;
    m.modelName = QStringLiteral("C:/models/AnythingV5.safetensors");
    GenAi::Lora l;
    l.name = QStringLiteral("add_detail.safetensors");
    m.loras.append(l);
    m.prompt = QStringLiteral("1girl, konata");
    const GenAiTags::TagSet t =
        GenAiTags::extract(m, GenAiTags::buildVocabulary({}, {}, {}));
    QVERIFY(t.model.contains(QStringLiteral("anythingv5")));
    QVERIFY(t.lora.contains(QStringLiteral("add_detail")));
    const QStringList flat = t.flatTags();
    QVERIFY(flat.contains(QStringLiteral("model:anythingv5")));
    QVERIFY(flat.contains(QStringLiteral("lora:add_detail")));
}

void TestGenAiTags::negativePromptIgnored() {
    GenAi::Metadata m;
    m.prompt = QStringLiteral("1girl");
    m.negativePrompt = QStringLiteral("lowres, bad anatomy, ugly");
    const GenAiTags::TagSet t =
        GenAiTags::extract(m, GenAiTags::buildVocabulary({}, {}, {}));
    const QString all = t.flatTags().join(u' ');
    QVERIFY(!all.contains(QStringLiteral("lowres")));
    QVERIFY(!all.contains(QStringLiteral("bad_anatomy")));
    QVERIFY(!all.contains(QStringLiteral("ugly")));
}

void TestGenAiTags::dedupe() {
    GenAi::Metadata m;
    m.prompt = QStringLiteral("konata, konata, KONATA");
    const GenAiTags::TagSet t =
        GenAiTags::extract(m, GenAiTags::buildVocabulary({}, {}, {}));
    QCOMPARE(t.general.count(QStringLiteral("konata")), 1);
}

void TestGenAiTags::searchTokens() {
    const GenAiTags::TagSet t =
        GenAiTags::extract(sampleMetadata(), sampleVocabulary());
    const QStringList all = t.allSearchTokens();
    const QString joined = all.join(u' ');
    QVERIFY(joined.contains(QStringLiteral("software:sd-webui")));
    QVERIFY(joined.contains(QStringLiteral("model:ponydiffusionv6xl")));
    QVERIFY(joined.contains(QStringLiteral("lora:detail_tweaker")));
    QVERIFY(joined.contains(QStringLiteral("sampler:euler_a")));
    QVERIFY(joined.contains(QStringLiteral("scheduler:karras")));
    QVERIFY(joined.contains(QStringLiteral("steps:28")));
    QVERIFY(joined.contains(QStringLiteral("cfg:7")));
    QVERIFY(joined.contains(QStringLiteral("seed:123456789")));
    QVERIFY(joined.contains(QStringLiteral("size:832x1216")));
    // Prompt words are searchable even when only a phrase is stored.
    QVERIFY(all.contains(QStringLiteral("konata")));
    QVERIFY(all.contains(QStringLiteral("star")));
    // Every token passes the app's tag hygiene.
    for (const QString &token : all) {
        QVERIFY2(tagTokenOk(token),
                 qPrintable(QStringLiteral("bad token: %1").arg(token)));
    }
}

void TestGenAiTags::emptyMetadata() {
    const GenAiTags::TagSet t =
        GenAiTags::extract(GenAi::Metadata(), GenAiTags::Vocabulary());
    QVERIFY(t.isEmpty());
    QVERIFY(t.flatTags().isEmpty());
    QVERIFY(t.allSearchTokens().isEmpty());
}

void TestGenAiTags::dropArtistOption() {
    GenAi::Metadata m;
    m.prompt = QStringLiteral("artist:wlop, 1girl");
    QHash<QString, QString> cached;
    cached.insert(QStringLiteral("wlop"), QStringLiteral("artist"));
    GenAiTags::Options o;
    o.dropArtist = true;
    const GenAiTags::TagSet t =
        GenAiTags::extract(m, GenAiTags::buildVocabulary(cached, {}, {}), o);
    QVERIFY(t.artist.isEmpty());
    QVERIFY(t.general.contains(QStringLiteral("wlop")));
    QVERIFY(t.general.contains(QStringLiteral("1girl")));
}

void TestGenAiTags::promptCandidatesKeepPhrases() {
    GenAi::Metadata m;
    m.prompt = QStringLiteral("1girl, hatsune miku, artist:wlop, <lora:x:0.5>");
    const QStringList candidates = GenAiTags::promptCandidates(m);
    QVERIFY(candidates.contains(QStringLiteral("hatsune_miku")));
    QVERIFY(candidates.contains(QStringLiteral("1girl")));
    // Explicit namespaces are already bucketed, LoRA tags are metadata.
    QVERIFY(!candidates.contains(QStringLiteral("wlop")));
    QVERIFY(!candidates.contains(QStringLiteral("x")));

    // Even when the words are known separately, the phrase remains a
    // classifier candidate; once it is known as a character, extraction
    // prefers the longest phrase.
    QHash<QString, QString> cached;
    cached.insert(QStringLiteral("hatsune"), QStringLiteral("general"));
    cached.insert(QStringLiteral("miku"), QStringLiteral("general"));
    cached.insert(QStringLiteral("hatsune_miku"), QStringLiteral("character"));
    const GenAiTags::TagSet t =
        GenAiTags::extract(m, GenAiTags::buildVocabulary(cached, {}, {}));
    QVERIFY(t.character.contains(QStringLiteral("hatsune_miku")));
}

QTEST_MAIN(TestGenAiTags)
#include "test_genaitags.moc"
