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

const QByteArray kInvokeAi = R"({
  "positive_prompt": "1girl, hatsune miku",
  "negative_prompt": "lowres",
  "width": 1024,
  "height": 768,
  "seed": 123456789,
  "cfg_scale": 6.5,
  "steps": 24,
  "scheduler": "euler_a",
  "model": {"name": "waiIllustrious_v160", "hash": "blake3:abcd"},
  "loras": [
    {"model": {"name": "LECO_GoodHands", "hash": "blake3:1111"},
     "weight": -0.8}
  ],
  "upscale_model": {"name": "RealESRGAN_x4plus_anime_6B"},
  "upscale_scale": 2
})";

const QByteArray kSwarmUi = R"({
  "sui_image_params": {
    "prompt": "1girl, hatsune miku",
    "negativeprompt": "lowres",
    "model": "waiIllustrious.safetensors",
    "seed": 555,
    "steps": 20,
    "cfgscale": 4.5,
    "width": 1024,
    "height": 1024,
    "sampler": "euler_ancestral",
    "scheduler": "karras",
    "refinerupscale": 1.5,
    "refinerupscalemethod": "model-RealESRGAN.pth",
    "refinercontrolpercentage": 0.3,
    "loras": ["LECO_BadHands", "Smooth_Booster"],
    "loraweights": ["-0.5", "0.6"]
  },
  "sui_models": [
    {"name": "LECO_BadHands.safetensors", "param": "loras",
     "hash": "0xabc"}
  ]
})";

const QByteArray kTensorArtData = R"({
  "prompt": "tensor prompt, 1girl",
  "negativePrompt": "tensor negative",
  "baseModel": {"modelFileName": "WAI-16", "hash": "MODELHASH"},
  "models": [
    {"type": "LORA", "modelFileName": "lora.by_tusi", "weight": 0.2,
     "hash": "LORAHASH"}
  ]
})";

const QByteArray kStabilityMatrix = R"({
  "PositivePrompt": "stability prompt",
  "NegativePrompt": "stability negative",
  "ModelName": "waiIllustrious.safetensors",
  "ModelHash": "SMHASH",
  "Steps": 20,
  "CfgScale": 6.5,
  "Seed": 395309383,
  "Width": 1024,
  "Height": 1024
})";

const QByteArray kFooocus = R"json({
  "prompt": "raw prompt",
  "negative_prompt": "raw negative",
  "full_prompt": ["style one 1girl", "1girl, hatsune miku"],
  "full_negative_prompt": ["lowres, bad anatomy"],
  "resolution": "(1024, 768)",
  "base_model": "waiIllustrious_v170",
  "base_model_hash": "45add30a71",
  "vae": "Default (model)",
  "sampler": "dpmpp_2m_sde_gpu",
  "scheduler": "karras",
  "seed": "7100816951239959675",
  "guidance_scale": 4,
  "steps": 30,
  "clip_skip": 2,
  "loras": [["LECO_GoodHands", -0.48, "ba19c53aee"]]
})json";

const QByteArray kRuinedFooocus = R"json({
  "Prompt": "ruined prompt",
  "Negative": "ruined negative",
  "steps": 30,
  "cfg": 8,
  "width": 1024,
  "height": 768,
  "seed": 2020047614,
  "sampler_name": "dpmpp_2m_sde_gpu",
  "scheduler": "karras",
  "base_model_name": "waiNSFWIllustrious.safetensors",
  "base_model_hash": "BEFC694A",
  "clip_skip": 1,
  "loras": [[
    "FED2FF2E",
    "0.75 - Lora\\8be1e5d2cc7cd938037337603fb51565.safetensors"
  ]],
  "software": "RuinedFooocus"
})json";

const QByteArray kKusArt = R"({
  "prompt": "1girl, hatsune_miku",
  "negative_prompt": "lowres",
  "size": {"height": 768, "width": 1024},
  "style_id": "14",
  "task_type": "text_to_image"
})";

const QByteArray kDezgo = R"({
  "JobId": "343c51ab",
  "Function": "text2image_sdxl",
  "Input": {
    "prompt": "dezgo prompt",
    "negative_prompt": "dezgo negative",
    "model": "illustrious_hassaku_xl_1024px",
    "width": 768,
    "height": 768,
    "guidance": 5.5,
    "steps": 20,
    "sampler": "euler_a",
    "seed": 732102538,
    "lora1": "LORAHASH",
    "lora1_strength": 0.6
  }
})";

const QByteArray kDezgoYaml = "JobId: abc\n"
                              "Function: text2image_sdxl\n"
                              "Input:\n"
                              "  prompt: 'masterpiece, 1girl'\n"
                              "  negative_prompt: ''\n"
                              "  model: illustrious_hassaku_xl_1024px\n"
                              "  width: 768\n"
                              "  height: 768\n"
                              "  guidance: 3.9\n"
                              "  steps: 20\n"
                              "  sampler: dpmpp_2m_karras\n"
                              "  seed: 1387424452\n";

const QByteArray kDrawThingsJson =
    R"({"c":"draw prompt, 1girl","uc":"lowres","model":"animagine_xl_v3.1_f16.ckpt","sampler":"LCM","scale":1.3999999761581421,"seed":1656867057,"steps":8,"strength":1,"size":"1024x768","v2":{"loras":[{"file":"surprised_look_slider_lora_f16.ckpt","weight":0.30000001192092896}]}})";

QByteArray drawThingsXmp() {
    QByteArray xmp =
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
        "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
        "<rdf:Description xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
        "xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" "
        "xmlns:exif=\"http://ns.adobe.com/exif/1.0/\">"
        "<xmp:CreatorTool>Draw Things</xmp:CreatorTool>"
        "<exif:UserComment><rdf:Alt><rdf:li xml:lang=\"x-default\">";
    xmp += kDrawThingsJson;
    xmp +=
        "</rdf:li></rdf:Alt></exif:UserComment>"
        "</rdf:Description></rdf:RDF></x:xmpmeta>";
    return xmp;
}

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
    void pngInvokeAi();
    void pngSwarmUi();
    void pngTensorArt();
    void pngStabilityMatrix();
    void pngFooocus();
    void pngRuinedFooocus();
    void pngEasyDiffusion();
    void pngDrawThings();
    void pngKusArt();
    void pngDezgo();
    void jpegDezgoYaml();
    void pngCivitai();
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

void TestGenAiMetadata::pngInvokeAi() {
    const QByteArray png = pngWithText(
        {{"iTXt", itextChunk("invokeai_metadata", kInvokeAi, false)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("invokeai"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("1girl, hatsune miku"));
    QCOMPARE(r.metadata.negativePrompt, QStringLiteral("lowres"));
    QCOMPARE(r.metadata.width, 1024);
    QCOMPARE(r.metadata.height, 768);
    QCOMPARE(r.metadata.cfg, 6.5);
    QCOMPARE(r.metadata.steps, 24);
    QCOMPARE(r.metadata.seed, QStringLiteral("123456789"));
    QCOMPARE(r.metadata.sampler, QStringLiteral("euler_a"));
    QCOMPARE(r.metadata.modelName, QStringLiteral("waiIllustrious_v160"));
    QCOMPARE(r.metadata.modelHash, QStringLiteral("blake3:abcd"));
    QCOMPARE(r.metadata.loras.size(), 1);
    QCOMPARE(r.metadata.loras.first().name,
             QStringLiteral("LECO_GoodHands"));
    QCOMPARE(r.metadata.loras.first().weight, -0.8);
    QCOMPARE(r.metadata.extraSettings.value(QStringLiteral("upscale_model")),
             QStringLiteral("RealESRGAN_x4plus_anime_6B"));
    QCOMPARE(r.metadata.extraSettings.value(QStringLiteral("upscale_scale")),
             QStringLiteral("2"));
}

void TestGenAiMetadata::pngSwarmUi() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("parameters", kSwarmUi)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("swarmui"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("1girl, hatsune miku"));
    QCOMPARE(r.metadata.negativePrompt, QStringLiteral("lowres"));
    QCOMPARE(r.metadata.width, 1024);
    QCOMPARE(r.metadata.height, 1024);
    QCOMPARE(r.metadata.cfg, 4.5);
    QCOMPARE(r.metadata.steps, 20);
    QCOMPARE(r.metadata.seed, QStringLiteral("555"));
    QCOMPARE(r.metadata.sampler, QStringLiteral("euler_ancestral"));
    QCOMPARE(r.metadata.scheduler, QStringLiteral("karras"));
    QCOMPARE(r.metadata.modelName,
             QStringLiteral("waiIllustrious.safetensors"));
    QCOMPARE(r.metadata.hiresScale, 1.5);
    QCOMPARE(r.metadata.upscaler,
             QStringLiteral("model-RealESRGAN.pth"));
    QCOMPARE(r.metadata.denoise, 0.3);
    QCOMPARE(r.metadata.loras.size(), 2);
    QCOMPARE(r.metadata.loras.at(0).name, QStringLiteral("LECO_BadHands"));
    QCOMPARE(r.metadata.loras.at(0).weight, -0.5);
    QCOMPARE(r.metadata.loras.at(0).hash, QStringLiteral("0xabc"));
    QCOMPARE(r.metadata.loras.at(1).name, QStringLiteral("Smooth_Booster"));
    QCOMPARE(r.metadata.loras.at(1).weight, 0.6);
}

void TestGenAiMetadata::pngTensorArt() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("generation_data", kTensorArtData)},
         {"tEXt", textChunk("prompt", comfyGraph())}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("tensorart"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("tensor prompt, 1girl"));
    QCOMPARE(r.metadata.negativePrompt, QStringLiteral("tensor negative"));
    QCOMPARE(r.metadata.width, 1024);
    QCOMPARE(r.metadata.height, 1536);
    QCOMPARE(r.metadata.cfg, 6.5);
    QCOMPARE(r.metadata.steps, 30);
    QCOMPARE(r.metadata.seed, QStringLiteral("42"));
    QCOMPARE(r.metadata.modelName, QStringLiteral("WAI-16"));
    QCOMPARE(r.metadata.modelHash, QStringLiteral("MODELHASH"));
    QCOMPARE(r.metadata.loras.size(), 1);
    QCOMPARE(r.metadata.loras.first().name, QStringLiteral("lora.by_tusi"));
    QCOMPARE(r.metadata.loras.first().weight, 0.2);
    QCOMPARE(r.metadata.loras.first().hash, QStringLiteral("LORAHASH"));
}

void TestGenAiMetadata::pngStabilityMatrix() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("smproj", "{}")},
         {"tEXt", textChunk("prompt", comfyGraph())},
         {"tEXt", textChunk("parameters-json", kStabilityMatrix)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("stability-matrix"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("stability prompt"));
    QCOMPARE(r.metadata.negativePrompt,
             QStringLiteral("stability negative"));
    QCOMPARE(r.metadata.cfg, 6.5);
    QCOMPARE(r.metadata.steps, 30);
    QCOMPARE(r.metadata.seed, QStringLiteral("42"));
    QCOMPARE(r.metadata.modelName,
             QStringLiteral("waiIllustrious.safetensors"));
    QCOMPARE(r.metadata.modelHash, QStringLiteral("SMHASH"));
}

void TestGenAiMetadata::pngFooocus() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("parameters", kFooocus)},
         {"tEXt", textChunk("fooocus_scheme", "fooocus")}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("fooocus"));
    QCOMPARE(r.metadata.prompt,
             QStringLiteral("style one 1girl, 1girl, hatsune miku"));
    QCOMPARE(r.metadata.negativePrompt,
             QStringLiteral("lowres, bad anatomy"));
    QCOMPARE(r.metadata.width, 1024);
    QCOMPARE(r.metadata.height, 768);
    QCOMPARE(r.metadata.cfg, 4.0);
    QCOMPARE(r.metadata.steps, 30);
    QCOMPARE(r.metadata.seed, QStringLiteral("7100816951239959675"));
    QCOMPARE(r.metadata.clipSkip, 2.0);
    QCOMPARE(r.metadata.modelName,
             QStringLiteral("waiIllustrious_v170"));
    QCOMPARE(r.metadata.modelHash, QStringLiteral("45add30a71"));
    QCOMPARE(r.metadata.loras.size(), 1);
    QCOMPARE(r.metadata.loras.first().name,
             QStringLiteral("LECO_GoodHands"));
    QCOMPARE(r.metadata.loras.first().weight, -0.48);
    QCOMPARE(r.metadata.loras.first().hash, QStringLiteral("ba19c53aee"));
    QCOMPARE(r.metadata.extraSettings.value(QStringLiteral("vae")),
             QStringLiteral("Default (model)"));
}

void TestGenAiMetadata::pngRuinedFooocus() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("parameters", kRuinedFooocus)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("ruined-fooocus"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("ruined prompt"));
    QCOMPARE(r.metadata.negativePrompt, QStringLiteral("ruined negative"));
    QCOMPARE(r.metadata.width, 1024);
    QCOMPARE(r.metadata.height, 768);
    QCOMPARE(r.metadata.cfg, 8.0);
    QCOMPARE(r.metadata.steps, 30);
    QCOMPARE(r.metadata.seed, QStringLiteral("2020047614"));
    QCOMPARE(r.metadata.clipSkip, 1.0);
    QCOMPARE(r.metadata.modelName,
             QStringLiteral("waiNSFWIllustrious.safetensors"));
    QCOMPARE(r.metadata.loras.size(), 1);
    QCOMPARE(r.metadata.loras.first().name,
             QStringLiteral("Lora\\8be1e5d2cc7cd938037337603fb51565.safetensors"));
    QCOMPARE(r.metadata.loras.first().weight, 0.75);
    QCOMPARE(r.metadata.loras.first().hash, QStringLiteral("FED2FF2E"));
}

void TestGenAiMetadata::pngEasyDiffusion() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("prompt", "masterpiece, 1girl")},
         {"tEXt", textChunk("negative_prompt", "lowres")},
         {"tEXt", textChunk("use_stable_diffusion_model",
                            "path\\\\to\\\\waiIllustrious.safetensors")},
         {"tEXt", textChunk("sampler_name", "euler_a")},
         {"tEXt", textChunk("scheduler_name", "None")},
         {"tEXt", textChunk("width", "1024")},
         {"tEXt", textChunk("height", "768")},
         {"tEXt", textChunk("num_inference_steps", "21")},
         {"tEXt", textChunk("guidance_scale", "5.1")},
         {"tEXt", textChunk("seed", "514675176")},
         {"tEXt", textChunk("clip_skip", "True")},
         {"tEXt", textChunk("use_lora_model",
                            "['LECO_GoodHands', '8be1e5d2']")},
         {"tEXt", textChunk("lora_alpha", "[-0.72, 0.58]")},
         {"tEXt", textChunk("use_upscale", "latent_upscaler")},
         {"tEXt", textChunk("upscale_amount", "2")},
         {"tEXt", textChunk("latent_upscaler_steps", "16")}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("easydiffusion"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("masterpiece, 1girl"));
    QCOMPARE(r.metadata.negativePrompt, QStringLiteral("lowres"));
    QCOMPARE(r.metadata.width, 1024);
    QCOMPARE(r.metadata.height, 768);
    QCOMPARE(r.metadata.cfg, 5.1);
    QCOMPARE(r.metadata.steps, 21);
    QCOMPARE(r.metadata.seed, QStringLiteral("514675176"));
    QCOMPARE(r.metadata.sampler, QStringLiteral("euler_a"));
    QCOMPARE(r.metadata.modelName,
             QStringLiteral("waiIllustrious.safetensors"));
    QCOMPARE(r.metadata.clipSkip, 2.0);
    QCOMPARE(r.metadata.hiresScale, 2.0);
    QCOMPARE(r.metadata.upscaler, QStringLiteral("latent_upscaler"));
    QCOMPARE(r.metadata.hiresSteps, 16);
    QCOMPARE(r.metadata.loras.size(), 2);
    QCOMPARE(r.metadata.loras.at(0).name, QStringLiteral("LECO_GoodHands"));
    QCOMPARE(r.metadata.loras.at(0).weight, -0.72);
    QCOMPARE(r.metadata.loras.at(1).name, QStringLiteral("8be1e5d2"));
    QCOMPARE(r.metadata.loras.at(1).weight, 0.58);
}

void TestGenAiMetadata::pngDrawThings() {
    const QByteArray png = pngWithText(
        {{"iTXt", itextChunk("XML:com.adobe.xmp", drawThingsXmp(), false)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("draw-things"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("draw prompt, 1girl"));
    QCOMPARE(r.metadata.negativePrompt, QStringLiteral("lowres"));
    QCOMPARE(r.metadata.width, 1024);
    QCOMPARE(r.metadata.height, 768);
    QCOMPARE(r.metadata.cfg, 1.4);
    QCOMPARE(r.metadata.steps, 8);
    QCOMPARE(r.metadata.seed, QStringLiteral("1656867057"));
    QCOMPARE(r.metadata.sampler, QStringLiteral("LCM"));
    QCOMPARE(r.metadata.modelName,
             QStringLiteral("animagine_xl_v3.1_f16.ckpt"));
    QCOMPARE(r.metadata.denoise, 1.0);
    QCOMPARE(r.metadata.loras.size(), 1);
    QCOMPARE(r.metadata.loras.first().name,
             QStringLiteral("surprised_look_slider_lora_f16.ckpt"));
    QCOMPARE(r.metadata.loras.first().weight, 0.3);
}

void TestGenAiMetadata::pngKusArt() {
    const QByteArray png = pngWithText(
        {{"iTXt", itextChunk("Copyright", "Generated by KusArt", false)},
         {"iTXt", itextChunk("extra", kKusArt, false)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("kusart"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("1girl, hatsune_miku"));
    QCOMPARE(r.metadata.negativePrompt, QStringLiteral("lowres"));
    QCOMPARE(r.metadata.width, 1024);
    QCOMPARE(r.metadata.height, 768);
    QCOMPARE(r.metadata.modelName, QStringLiteral("Kusa-XL"));
    QCOMPARE(r.metadata.loras.size(), 1);
    QCOMPARE(r.metadata.loras.first().name, QStringLiteral("Style 14"));
    QVERIFY(!r.metadata.loras.first().hasWeight);
}

void TestGenAiMetadata::pngDezgo() {
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("GenInfo", kDezgo)}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("dezgo"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("dezgo prompt"));
    QCOMPARE(r.metadata.negativePrompt, QStringLiteral("dezgo negative"));
    QCOMPARE(r.metadata.width, 768);
    QCOMPARE(r.metadata.height, 768);
    QCOMPARE(r.metadata.cfg, 5.5);
    QCOMPARE(r.metadata.steps, 20);
    QCOMPARE(r.metadata.seed, QStringLiteral("732102538"));
    QCOMPARE(r.metadata.sampler, QStringLiteral("euler_a"));
    QCOMPARE(r.metadata.modelName,
             QStringLiteral("illustrious_hassaku_xl_1024px"));
    QCOMPARE(r.metadata.loras.size(), 1);
    QCOMPARE(r.metadata.loras.first().name, QStringLiteral("LORAHASH"));
    QCOMPARE(r.metadata.loras.first().weight, 0.6);
}

void TestGenAiMetadata::jpegDezgoYaml() {
    const QByteArray exif = exifBlock("Dezgo", kDezgoYaml);
    QByteArray app1("Exif\0\0", 6);
    app1.append(exif);
    const QByteArray jpeg = jpegWithSegments({{0xE1, app1}});
    const GenAi::Result r = GenAi::parseBytes(jpeg);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("dezgo"));
    QCOMPARE(r.metadata.prompt, QStringLiteral("masterpiece, 1girl"));
    QCOMPARE(r.metadata.width, 768);
    QCOMPARE(r.metadata.height, 768);
    QCOMPARE(r.metadata.cfg, 3.9);
    QCOMPARE(r.metadata.steps, 20);
    QCOMPARE(r.metadata.seed, QStringLiteral("1387424452"));
    QCOMPARE(r.metadata.sampler, QStringLiteral("dpmpp_2m_karras"));
}

void TestGenAiMetadata::pngCivitai() {
    QByteArray graph = comfyGraph();
    graph.chop(1);
    graph += ", \"extraMetadata\": {} }";
    const QByteArray png = pngWithText(
        {{"tEXt", textChunk("prompt", graph)},
         {"tEXt", textChunk("workflow", "{}")}});
    const GenAi::Result r = GenAi::parseBytes(png);
    QCOMPARE(r.status, GenAi::Status::Success);
    QCOMPARE(r.metadata.software, QStringLiteral("civitai"));
    QCOMPARE(r.metadata.steps, 30);
    QCOMPARE(r.metadata.prompt,
             QStringLiteral("masterpiece, 1girl, izumi konata"));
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
