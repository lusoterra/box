#include "genaimetadata.h"

#include "miniz.h"

#include <QTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {

void appendBe32(QByteArray &out, quint32 v) {
    out.append(static_cast<char>((v >> 24) & 0xff));
    out.append(static_cast<char>((v >> 16) & 0xff));
    out.append(static_cast<char>((v >> 8) & 0xff));
    out.append(static_cast<char>(v & 0xff));
}
void appendLe16(QByteArray &out, quint16 v) {
    out.append(static_cast<char>(v & 0xff));
    out.append(static_cast<char>((v >> 8) & 0xff));
}
void appendLe32(QByteArray &out, quint32 v) {
    out.append(static_cast<char>(v & 0xff));
    out.append(static_cast<char>((v >> 8) & 0xff));
    out.append(static_cast<char>((v >> 16) & 0xff));
    out.append(static_cast<char>((v >> 24) & 0xff));
}
void appendBe16(QByteArray &out, quint16 v) {
    out.append(static_cast<char>((v >> 8) & 0xff));
    out.append(static_cast<char>(v & 0xff));
}

QByteArray compressZlib(const QByteArray &in) {
    mz_ulong bound = mz_compressBound(static_cast<mz_ulong>(in.size()));
    QByteArray out(static_cast<int>(bound), '\0');
    mz_ulong len = bound;
    if (mz_compress(reinterpret_cast<unsigned char *>(out.data()), &len,
                    reinterpret_cast<const unsigned char *>(in.constData()),
                    static_cast<mz_ulong>(in.size())) != MZ_OK)
        return {};
    out.resize(static_cast<int>(len));
    return out;
}

void pngChunk(QByteArray &png, const QByteArray &type,
              const QByteArray &data) {
    appendBe32(png, static_cast<quint32>(data.size()));
    png.append(type);
    png.append(data);
    const quint32 crc = static_cast<quint32>(
        mz_crc32(0, reinterpret_cast<const unsigned char *>(type.constData()),
                 static_cast<size_t>(type.size())));
    const quint32 crc2 = static_cast<quint32>(mz_crc32(
        crc, reinterpret_cast<const unsigned char *>(data.constData()),
        static_cast<size_t>(data.size())));
    appendBe32(png, crc2);
}

QByteArray pngWithText(const QList<QPair<QByteArray, QByteArray>> &chunks,
                       int w = 64, int h = 96) {
    QByteArray png("\x89PNG\r\n\x1a\n", 8);
    QByteArray ihdr;
    appendBe32(ihdr, static_cast<quint32>(w));
    appendBe32(ihdr, static_cast<quint32>(h));
    ihdr.append(char(8));  // bit depth
    ihdr.append(char(6));  // RGBA
    ihdr.append(char(0));
    ihdr.append(char(0));
    ihdr.append(char(0));
    pngChunk(png, "IHDR", ihdr);
    for (const auto &[type, data] : chunks)
        pngChunk(png, type, data);
    pngChunk(png, "IEND", {});
    return png;
}

QByteArray textChunk(const QByteArray &key, const QByteArray &value) {
    QByteArray data = key;
    data.append('\0');
    data.append(value);
    return data;
}

QByteArray ztextChunk(const QByteArray &key, const QByteArray &value) {
    QByteArray data = key;
    data.append('\0');
    data.append(char(0)); // compression method
    data.append(compressZlib(value));
    return data;
}

QByteArray itextChunk(const QByteArray &key, const QByteArray &value,
                      bool compressed) {
    QByteArray data = key;
    data.append('\0');
    data.append(char(compressed ? 1 : 0));
    data.append(char(0));
    data.append('\0'); // language
    data.append('\0'); // translated keyword
    data.append(compressed ? compressZlib(value) : value);
    return data;
}

// Build a little-endian TIFF/EXIF block with IFD0 Software + an Exif IFD
// carrying UserComment.
QByteArray exifBlock(const QByteArray &software, const QByteArray &userComment,
                     bool asciiPrefix = true) {
    QByteArray uc = userComment;
    if (asciiPrefix) {
        QByteArray pref("ASCII\0\0\0", 8);
        uc = pref + uc;
    }
    const int ifd0Count = 2; // Software + ExifIFD pointer
    const int exifCount = 1; // UserComment
    const int ifd0Off = 8;
    const int ifd0Size = 2 + ifd0Count * 12 + 4;
    const int exifOff = ifd0Off + ifd0Size;
    const int exifSize = 2 + exifCount * 12 + 4;
    const int dataOff = exifOff + exifSize;

    const int softwareOff = dataOff;
    const int commentOff = softwareOff + software.size() + 1;

    QByteArray tiff;
    tiff.append("II");
    appendLe16(tiff, 42);
    appendLe32(tiff, static_cast<quint32>(ifd0Off));

    appendLe16(tiff, static_cast<quint16>(ifd0Count));
    // Software (ASCII)
    appendLe16(tiff, 0x0131);
    appendLe16(tiff, 2);
    appendLe32(tiff, static_cast<quint32>(software.size() + 1));
    appendLe32(tiff, static_cast<quint32>(softwareOff));
    // Exif IFD pointer
    appendLe16(tiff, 0x8769);
    appendLe16(tiff, 4);
    appendLe32(tiff, 1);
    appendLe32(tiff, static_cast<quint32>(exifOff));
    appendLe32(tiff, 0); // next IFD

    appendLe16(tiff, static_cast<quint16>(exifCount));
    appendLe16(tiff, 0x9286);
    appendLe16(tiff, 7); // UNDEFINED
    appendLe32(tiff, static_cast<quint32>(uc.size()));
    appendLe32(tiff, static_cast<quint32>(commentOff));
    appendLe32(tiff, 0);

    tiff.append(software);
    tiff.append('\0');
    tiff.append(uc);
    return tiff;
}

QByteArray jpegWithSegments(const QList<QPair<quint8, QByteArray>> &segments,
                            int w = 32, int h = 48) {
    QByteArray jpeg;
    jpeg.append(char(0xFF));
    jpeg.append(char(0xD8));
    for (const auto &[marker, data] : segments) {
        jpeg.append(char(0xFF));
        jpeg.append(char(marker));
        appendBe16(jpeg, static_cast<quint16>(data.size() + 2));
        jpeg.append(data);
    }
    // SOF0
    jpeg.append(char(0xFF));
    jpeg.append(char(0xC0));
    appendBe16(jpeg, 11);
    jpeg.append(char(8));
    appendBe16(jpeg, static_cast<quint16>(h));
    appendBe16(jpeg, static_cast<quint16>(w));
    jpeg.append(char(1));
    jpeg.append(char(1));
    jpeg.append(char(0x11));
    jpeg.append(char(0));
    jpeg.append(char(0xFF));
    jpeg.append(char(0xD9));
    return jpeg;
}

QByteArray webpWithExif(const QByteArray &exif, int w = 40, int h = 60) {
    QByteArray vp8x;
    vp8x.append(char(0)); // flags
    vp8x.append(char(0));
    vp8x.append(char(0));
    vp8x.append(char(0));
    const quint32 wm = static_cast<quint32>(w - 1);
    const quint32 hm = static_cast<quint32>(h - 1);
    vp8x.append(static_cast<char>(wm & 0xff));
    vp8x.append(static_cast<char>((wm >> 8) & 0xff));
    vp8x.append(static_cast<char>((wm >> 16) & 0xff));
    vp8x.append(static_cast<char>(hm & 0xff));
    vp8x.append(static_cast<char>((hm >> 8) & 0xff));
    vp8x.append(static_cast<char>((hm >> 16) & 0xff));

    QByteArray body;
    auto chunk = [&body](const QByteArray &fourcc, const QByteArray &data) {
        body.append(fourcc);
        appendLe32(body, static_cast<quint32>(data.size()));
        body.append(data);
        if (data.size() & 1)
            body.append('\0');
    };
    chunk("VP8X", vp8x);
    chunk("EXIF", exif);

    QByteArray riff;
    riff.append("RIFF");
    appendLe32(riff, static_cast<quint32>(4 + body.size()));
    riff.append("WEBP");
    riff.append(body);
    return riff;
}

const QByteArray kA1111 =
    "masterpiece, best quality, 1girl, izumi konata\n"
    "Negative prompt: lowres, bad anatomy\n"
    "Steps: 28, Sampler: Euler a, Schedule type: Karras, CFG scale: 7, "
    "Seed: 1234567890123, Size: 832x1216, Model: ponyDiffusionV6XL, "
    "Model hash: abc12345, Clip skip: 2, Version: v1.10.1";

const QByteArray kHfSpace = R"({
  "prompt": "masterpiece, best quality, amazing quality, izumi_konata, suzumiya_haruhi, hirasawa_yui",
  "negative_prompt": "sensitive, nsfw, explicit, bad quality, worst quality, worst detail, sketch, censor",
  "resolution": "1248 x 1824",
  "guidance_scale": 7,
  "num_inference_steps": 28,
  "seed": 476833141,
  "sampler": "Euler a",
  "Model": "WAI NSFW illustrious SDXL v17",
  "Model hash": "BDB59BAC77D94AE7A55FF893170F9554C3F349E48A1B73C0C17C0B7C6F4D41A2",
  "use_upscaler": null
})";

const QByteArray kHfSpaceUpscaler = R"({
  "prompt": "1girl, izumi_konata",
  "negative_prompt": "lowres",
  "resolution": "1024 x 1024",
  "guidance_scale": 5.5,
  "num_inference_steps": 30,
  "style_preset": "anime",
  "seed": "123456789",
  "sampler": "DPM++ 2M",
  "Model": "Animagine XL 4.0",
  "Model hash": "ABCD1234",
  "use_upscaler": {
    "upscale_method": "nearest-exact",
    "upscaler_strength": 0.35,
    "upscale_by": 1.5,
    "upscale_steps": 10,
    "new_resolution": "1536 x 1536"
  }
})";

const QByteArray kNovelAi = R"({
  "prompt": "1girl, konata",
  "uc": "lowres",
  "steps": 28,
  "scale": 5.5,
  "seed": 987654321,
  "sampler": "k_euler",
  "noise_schedule": "karras",
  "width": 832,
  "height": 1216,
  "v4_prompt": {
    "caption": {
      "base_caption": "1girl, izumi konata",
      "char_captions": [
        {"char_caption": "izumi konata", "centers": [{"x": 0.5, "y": 0.4}]}
      ]
    }
  },
  "v4_negative_prompt": {"caption": {"base_caption": "lowres, bad anatomy"}}
})";

QByteArray comfyGraph() {
    QJsonObject nodes;
    QJsonObject ckpt;
    ckpt["class_type"] = "CheckpointLoaderSimple";
    QJsonObject ckptIn;
    ckptIn["ckpt_name"] = "ponyDiffusionV6XL.safetensors";
    ckpt["inputs"] = ckptIn;
    nodes["1"] = ckpt;

    QJsonObject lora;
    lora["class_type"] = "LoraLoader";
    QJsonObject loraIn;
    loraIn["lora_name"] = "detail_tweaker.safetensors";
    loraIn["strength_model"] = 0.8;
    loraIn["strength_clip"] = 0.7;
    QJsonArray modelLink;
    modelLink.append("1");
    modelLink.append(0);
    loraIn["model"] = modelLink;
    lora["inputs"] = loraIn;
    nodes["2"] = lora;

    QJsonObject pos;
    pos["class_type"] = "CLIPTextEncode";
    QJsonObject posIn;
    posIn["text"] = "masterpiece, 1girl, izumi konata";
    pos["inputs"] = posIn;
    nodes["3"] = pos;

    QJsonObject neg;
    neg["class_type"] = "CLIPTextEncode";
    QJsonObject negIn;
    negIn["text"] = "lowres, bad anatomy";
    neg["inputs"] = negIn;
    nodes["4"] = neg;

    QJsonObject latent;
    latent["class_type"] = "EmptyLatentImage";
    QJsonObject latIn;
    latIn["width"] = 1024;
    latIn["height"] = 1536;
    latent["inputs"] = latIn;
    nodes["5"] = latent;

    QJsonObject sampler;
    sampler["class_type"] = "KSampler";
    QJsonObject sIn;
    sIn["steps"] = 30;
    sIn["cfg"] = 6.5;
    sIn["sampler_name"] = "euler_ancestral";
    sIn["scheduler"] = "normal";
    sIn["seed"] = 42;
    QJsonArray posLink;
    posLink.append("3");
    posLink.append(0);
    sIn["positive"] = posLink;
    QJsonArray negLink;
    negLink.append("4");
    negLink.append(0);
    sIn["negative"] = negLink;
    QJsonArray modelLink2;
    modelLink2.append("2");
    modelLink2.append(0);
    sIn["model"] = modelLink2;
    QJsonArray latLink;
    latLink.append("5");
    latLink.append(0);
    sIn["latent_image"] = latLink;
    sampler["inputs"] = sIn;
    nodes["6"] = sampler;

    return QJsonDocument(nodes).toJson(QJsonDocument::Compact);
}

} // namespace

class TestGenAiMetadata : public QObject {
    Q_OBJECT

private slots:
    void pngA1111();
    void pngNovelAi();
    void pngComfyUi();
    void pngZtxtAndItxt();
    void pngHfSpace();
    void hfSpaceUpscaler();
    void jpegComHfSpace();
    void jpegExifA1111();
    void jpegComA1111();
    void webpExifA1111();
    void emptyAndInvalid();
    void novelAiSourceModel();
};

void TestGenAiMetadata::pngA1111() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("parameters", kA1111)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("sd-webui"));
    QCOMPARE(r.metadata.prompt,
             QStringLiteral("masterpiece, best quality, 1girl, izumi konata"));
    QCOMPARE(r.metadata.negativePrompt,
             QStringLiteral("lowres, bad anatomy"));
    QCOMPARE(r.metadata.steps, 28);
    QCOMPARE(r.metadata.sampler, QStringLiteral("Euler a"));
    QCOMPARE(r.metadata.scheduler, QStringLiteral("Karras"));
    QCOMPARE(r.metadata.cfg, 7.0);
    QCOMPARE(r.metadata.seed, QStringLiteral("1234567890123"));
    QCOMPARE(r.metadata.width, 832);
    QCOMPARE(r.metadata.height, 1216);
    QCOMPARE(r.metadata.modelName, QStringLiteral("ponyDiffusionV6XL"));
    QCOMPARE(r.metadata.modelHash, QStringLiteral("abc12345"));
    QCOMPARE(r.metadata.clipSkip, 2.0);
}

void TestGenAiMetadata::pngNovelAi() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("Software", "NovelAI")},
         {"tEXt", textChunk("Comment", kNovelAi)},
         {"tEXt", textChunk("Source", "NovelAI Diffusion V4 1234ABCD")}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("novelai"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("1girl, izumi konata"));
    QCOMPARE(r.metadata.negativePrompt,
             QStringLiteral("lowres, bad anatomy"));
    QCOMPARE(r.metadata.steps, 28);
    QCOMPARE(r.metadata.cfg, 5.5);
    QCOMPARE(r.metadata.seed, QStringLiteral("987654321"));
    QCOMPARE(r.metadata.sampler, QStringLiteral("k_euler"));
    QCOMPARE(r.metadata.scheduler, QStringLiteral("karras"));
    QCOMPARE(r.metadata.width, 832);
    QCOMPARE(r.metadata.height, 1216);
    QCOMPARE(r.metadata.characterPrompts.size(), 1);
    QCOMPARE(r.metadata.characterPrompts.first().prompt,
             QStringLiteral("izumi konata"));
    QVERIFY(r.metadata.characterPrompts.first().hasCenter);
    QCOMPARE(r.metadata.modelName, QStringLiteral("NovelAI Diffusion V4"));
    QCOMPARE(r.metadata.modelHash, QStringLiteral("1234ABCD"));
}

void TestGenAiMetadata::pngComfyUi() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("prompt", comfyGraph())},
         {"tEXt", textChunk("workflow", "{}")}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("comfyui"));
    QCOMPARE(r.metadata.prompt,
             QStringLiteral("masterpiece, 1girl, izumi konata"));
    QCOMPARE(r.metadata.negativePrompt,
             QStringLiteral("lowres, bad anatomy"));
    QCOMPARE(r.metadata.steps, 30);
    QCOMPARE(r.metadata.cfg, 6.5);
    QCOMPARE(r.metadata.sampler, QStringLiteral("euler_ancestral"));
    QCOMPARE(r.metadata.scheduler, QStringLiteral("normal"));
    QCOMPARE(r.metadata.seed, QStringLiteral("42"));
    QCOMPARE(r.metadata.width, 1024);
    QCOMPARE(r.metadata.height, 1536);
    QCOMPARE(r.metadata.modelName,
             QStringLiteral("ponyDiffusionV6XL.safetensors"));
    QCOMPARE(r.metadata.loras.size(), 1);
    QCOMPARE(r.metadata.loras.first().name,
             QStringLiteral("detail_tweaker.safetensors"));
    QCOMPARE(r.metadata.loras.first().weight, 0.8);
    QCOMPARE(r.metadata.loras.first().clipWeight, 0.7);
}

void TestGenAiMetadata::pngZtxtAndItxt() {
    const QByteArray ztxt = pngWithText(
        {{"zTXt", ztextChunk("parameters", kA1111)}});
    GenAi::Result r = GenAi::parseBytes(ztxt);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.steps, 28);

    const QByteArray itxt = pngWithText(
        {{"iTXt", itextChunk("parameters", kA1111, true)}});
    r = GenAi::parseBytes(itxt);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.sampler, QStringLiteral("Euler a"));

    const QByteArray itxtPlain = pngWithText(
        {{"iTXt", itextChunk("parameters", kA1111, false)}});
    r = GenAi::parseBytes(itxtPlain);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.cfg, 7.0);
}

void TestGenAiMetadata::pngHfSpace() {
    const QByteArray png =
        pngWithText({{"tEXt", textChunk("parameters", kHfSpace)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("hf-space"));
    QCOMPARE(r.metadata.prompt,
             QStringLiteral("masterpiece, best quality, amazing quality, "
                            "izumi_konata, suzumiya_haruhi, hirasawa_yui"));
    QCOMPARE(r.metadata.negativePrompt,
             QStringLiteral("sensitive, nsfw, explicit, bad quality, worst "
                            "quality, worst detail, sketch, censor"));
    QCOMPARE(r.metadata.width, 1248);
    QCOMPARE(r.metadata.height, 1824);
    QCOMPARE(r.metadata.cfg, 7.0);
    QCOMPARE(r.metadata.steps, 28);
    QCOMPARE(r.metadata.seed, QStringLiteral("476833141"));
    QCOMPARE(r.metadata.sampler, QStringLiteral("Euler a"));
    QCOMPARE(r.metadata.modelName,
             QStringLiteral("WAI NSFW illustrious SDXL v17"));
    QCOMPARE(r.metadata.modelHash,
             QStringLiteral("BDB59BAC77D94AE7A55FF893170F9554C3F349E48A1B73C0"
                            "C17C0B7C6F4D41A2"));
    QCOMPARE(r.metadata.hiresScale, 0.0);
    QCOMPARE(GenAi::softwareLabel(r.metadata.software),
             QStringLiteral("HuggingFace Space"));
}

void TestGenAiMetadata::hfSpaceUpscaler() {
    const QByteArray png =
        pngWithText({{"tEXt", textChunk("parameters", kHfSpaceUpscaler)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.width, 1024);
    QCOMPARE(r.metadata.height, 1024);
    QCOMPARE(r.metadata.cfg, 5.5);
    QCOMPARE(r.metadata.steps, 30);
    QCOMPARE(r.metadata.seed, QStringLiteral("123456789"));
    QCOMPARE(r.metadata.upscaler, QStringLiteral("nearest-exact"));
    QCOMPARE(r.metadata.denoise, 0.35);
    QCOMPARE(r.metadata.hiresScale, 1.5);
    QCOMPARE(r.metadata.hiresSteps, 10);
    QCOMPARE(r.metadata.extraSettings.value(QStringLiteral("style_preset")),
             QStringLiteral("anime"));
    QCOMPARE(r.metadata.extraSettings.value(QStringLiteral("new_resolution")),
             QStringLiteral("1536 x 1536"));
}

void TestGenAiMetadata::jpegComHfSpace() {
    const QByteArray jpeg = jpegWithSegments({{0xFE, kHfSpace}});
    const GenAi::Result r = GenAi::parseBytes(jpeg);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("hf-space"));
    QCOMPARE(r.metadata.steps, 28);
    QCOMPARE(r.metadata.width, 1248);
    QCOMPARE(r.metadata.height, 1824);
}

void TestGenAiMetadata::jpegExifA1111() {
    const QByteArray exif = exifBlock("A1111", kA1111);
    QByteArray app1("Exif\0\0", 6);
    app1.append(exif);
    const QByteArray jpeg = jpegWithSegments({{0xE1, app1}});
    const GenAi::Result r = GenAi::parseBytes(jpeg);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.steps, 28);
    QCOMPARE(r.metadata.prompt,
             QStringLiteral("masterpiece, best quality, 1girl, izumi konata"));
    QCOMPARE(r.metadata.width, 832);
    QCOMPARE(r.metadata.height, 1216);
}

void TestGenAiMetadata::jpegComA1111() {
    const QByteArray jpeg = jpegWithSegments({{0xFE, kA1111}});
    const GenAi::Result r = GenAi::parseBytes(jpeg);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("sd-webui"));
    QCOMPARE(r.metadata.steps, 28);
    QCOMPARE(r.metadata.modelName, QStringLiteral("ponyDiffusionV6XL"));
}

void TestGenAiMetadata::webpExifA1111() {
    const QByteArray exif = exifBlock("A1111", kA1111);
    const QByteArray webp = webpWithExif(exif);
    const GenAi::Result r = GenAi::parseBytes(webp);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.steps, 28);
    QCOMPARE(r.metadata.width, 832);
    QCOMPARE(r.metadata.height, 1216);
}

void TestGenAiMetadata::emptyAndInvalid() {
    QCOMPARE(GenAi::parseBytes({}).status, GenAi::Status::Invalid);
    QCOMPARE(GenAi::parseBytes("not an image").status, GenAi::Status::Invalid);

    const QByteArray emptyPng = pngWithText({});
    QCOMPARE(GenAi::parseBytes(emptyPng).status, GenAi::Status::Empty);

    // Unknown text metadata is preserved as Unrecognized, not dropped.
    const QByteArray unknown =
        pngWithText({{"tEXt", textChunk("some_tool", "hello")}});
    const GenAi::Result r = GenAi::parseBytes(unknown);
    QCOMPARE(r.status, GenAi::Status::Unrecognized);
    QCOMPARE(r.raw.value(QStringLiteral("entries"))
                 .toObject()
                 .value(QStringLiteral("some_tool"))
                 .toString(),
             QStringLiteral("hello"));
}

void TestGenAiMetadata::novelAiSourceModel() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("Software", "NovelAI Diffusion V4 1234ABCD")},
         {"tEXt", textChunk("Comment", kNovelAi)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.modelName, QStringLiteral("NovelAI Diffusion V4"));
    QCOMPARE(r.metadata.modelHash, QStringLiteral("1234ABCD"));
}

QTEST_MAIN(TestGenAiMetadata)
#include "test_genaimetadata.moc"
