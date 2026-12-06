#pragma once

// Embedded generation metadata for AI-generated images.
//
// Independent C++ implementation of the formats documented by sd-metadata
// (MIT, https://github.com/enslo/sd-metadata); no code is copied. Readers
// cover PNG (tEXt / zTXt / iTXt / eXIf), JPEG (COM / EXIF) and WebP (EXIF).
//
// Parsers cover the A1111 text family, NovelAI JSON, the ComfyUI graph,
// HuggingFace Space JSON, InvokeAI, SwarmUI, TensorArt, Stability Matrix,
// Fooocus/Ruined Fooocus JSON, Easy Diffusion, Draw Things, KusArt and
// Dezgo. Anything else is reported as Unrecognized with its raw entries
// preserved so the sidecar/inspector can still show it.
#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

namespace GenAi {

struct Lora {
    QString name;
    QString hash;
    double weight = 0;
    double clipWeight = 0;
    bool hasWeight = false;
    bool hasClipWeight = false;
};

struct CharacterPrompt {
    QString prompt;
    double x = 0;
    double y = 0;
    bool hasCenter = false;
};

struct Metadata {
    QString software; // sd-webui | forge | reforge | sd-next | fooocus | civitai |
                      // novelai | comfyui | hf-space | invokeai | swarmui |
                      // tensorart | stability-matrix | easydiffusion |
                      // draw-things | ruined-fooocus | kusart | dezgo
    QString prompt;
    QString negativePrompt;
    int width = 0;
    int height = 0;
    QString modelName;
    QString modelHash;
    QString sampler;
    QString scheduler;
    int steps = 0;
    double cfg = 0;
    QString seed;
    double denoise = 0;
    double clipSkip = 0;
    // Hires/upscale settings when the tool recorded them.
    double hiresScale = 0;
    QString upscaler;
    int hiresSteps = 0;
    QList<Lora> loras;
    QList<CharacterPrompt> characterPrompts;
    // Every key/value from an A1111 settings line (and other tool extras):
    // the inspector shows these even when they are not modelled above.
    QMap<QString, QString> extraSettings;
};

enum class Status {
    Success,      // recognised generation metadata
    Unrecognized, // metadata exists, no known parser
    Empty,        // no metadata at all
    Invalid,      // unreadable/corrupt image
};

struct Result {
    Status status = Status::Empty;
    Metadata metadata;
    QJsonObject raw; // format + raw entries / parsed tool object
    QString message;
};

// Read and parse one image file. Never throws; missing/unreadable files are
// Invalid.
Result parseFile(const QString &path);
// Parse image bytes. The format is detected from magic bytes.
Result parseBytes(const QByteArray &data);

// Display name for a software key ("sd-webui" -> "Stable Diffusion WebUI").
QString softwareLabel(const QString &key);
// True when the metadata carries something worth importing (prompt/model/
// settings), even if it is not one of the supported tools.
bool hasGenerationData(const Metadata &m);

// Stable JSON form for sidecars and the inspector.
QJsonObject metadataToJson(const Metadata &m);

} // namespace GenAi
