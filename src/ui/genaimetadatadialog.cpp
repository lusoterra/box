#include "genaimetadatadialog.h"

#include "genaimetadata.h"
#include "genaitags.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTabWidget>
#include <QVBoxLayout>

namespace {
QString num(double v) {
    return QString::number(v, 'g', 6);
}

QString groupedTags(const QStringList &tags) {
    QStringList model, lora, artist, character, copyright, general, meta;
    QStringList custom;
    for (const QString &raw : tags) {
        const QString t = GenAiTags::normalizeTag(raw);
        if (t.isEmpty())
            continue;
        const qsizetype colon = t.indexOf(u':');
        if (colon <= 0) {
            general << GenAiTags::displayTag(t);
            continue;
        }
        const QString ns = t.left(colon);
        const QString value = GenAiTags::displayTag(t.mid(colon + 1));
        if (ns == QStringLiteral("model"))
            model << value;
        else if (ns == QStringLiteral("lora"))
            lora << value;
        else if (ns == QStringLiteral("artist"))
            artist << value;
        else if (ns == QStringLiteral("character"))
            character << value;
        else if (ns == QStringLiteral("copyright"))
            copyright << value;
        else if (ns == QStringLiteral("meta"))
            meta << value;
        else
            custom << t;
    }
    QStringList out;
    const auto add = [&out](const QString &label, const QStringList &v) {
        if (!v.isEmpty())
            out << label + QStringLiteral(": ") + v.join(QStringLiteral(", "));
    };
    add(QStringLiteral("MODEL"), model);
    add(QStringLiteral("LORA"), lora);
    add(QStringLiteral("ARTIST"), artist);
    add(QStringLiteral("CHARACTER"), character);
    add(QStringLiteral("COPYRIGHT"), copyright);
    add(QStringLiteral("GENERAL"), general);
    add(QStringLiteral("META"), meta);
    add(QStringLiteral("OTHER"), custom);
    return out.join(QStringLiteral("\n"));
}

QPlainTextEdit *readOnlyEdit(const QString &text, QWidget *parent,
                             int maxHeight) {
    auto *e = new QPlainTextEdit(text, parent);
    e->setReadOnly(true);
    e->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    if (maxHeight > 0)
        e->setMaximumHeight(maxHeight);
    return e;
}
} // namespace

GenAiMetadataDialog::GenAiMetadataDialog(const GenAiStore::Record &record,
                                         const QJsonObject &sidecar,
                                         QWidget *parent)
    : QDialog(parent) {
    setWindowTitle(tr("AI metadata - %1").arg(record.fileName));
    setModal(true);
    resize(760, 720);

    auto *outer = new QVBoxLayout(this);
    auto *tabs = new QTabWidget(this);
    tabs->setDocumentMode(true);
    outer->addWidget(tabs, 1);
    const auto scrollPage = [this](QWidget *page) {
        auto *s = new QScrollArea(this);
        s->setWidgetResizable(true);
        s->setFrameShape(QFrame::NoFrame);
        s->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        s->setWidget(page);
        return s;
    };

    // ── Summary ──
    auto *summary = new QWidget(this);
    auto *form = new QFormLayout(summary);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const auto add = [this, form](const QString &label, const QString &value) {
        if (value.trimmed().isEmpty())
            return;
        auto *l = new QLabel(value, this);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->setWordWrap(true);
        form->addRow(label + u':', l);
    };
    add(tr("File"), record.fileName);
    add(tr("Software"),
        GenAi::softwareLabel(record.software) +
            (record.software.isEmpty()
                 ? QString()
                 : QStringLiteral(" (%1)").arg(record.software)));
    add(tr("Parse status"), record.parseStatus);
    add(tr("Model"), record.model);
    add(tr("Sampler"), record.sampler);
    if (record.steps > 0)
        add(tr("Steps"), QString::number(record.steps));
    if (record.cfg > 0)
        add(tr("CFG"), num(record.cfg));
    add(tr("Seed"), record.seed);
    if (record.width > 0 && record.height > 0)
        add(tr("Size"), QStringLiteral("%1 x %2")
                            .arg(record.width)
                            .arg(record.height));
    if (record.bytes > 0)
        add(tr("File size"), QStringLiteral("%1 MB")
                                .arg(num(record.bytes / 1024.0 / 1024.0)));
    if (record.addedMs > 0)
        add(tr("Added"), QDateTime::fromMSecsSinceEpoch(record.addedMs)
                             .toString(Qt::ISODate));
    add(tr("SHA-256"), record.sha256);
    add(tr("Source"), record.source);

    const QJsonObject meta =
        sidecar.value(QStringLiteral("metadata")).toObject();
    if (!meta.isEmpty()) {
        add(tr("Model hash"), meta.value(QStringLiteral("modelHash")).toString());
        add(tr("Scheduler"),
            meta.value(QStringLiteral("scheduler")).toString());
        const double denoise = meta.value(QStringLiteral("denoise")).toDouble();
        if (denoise > 0)
            add(tr("Denoise"), num(denoise));
        const double clipSkip =
            meta.value(QStringLiteral("clipSkip")).toDouble();
        if (clipSkip > 0)
            add(tr("Clip skip"), num(clipSkip));
        const double hires =
            meta.value(QStringLiteral("hiresScale")).toDouble();
        const QString upscaler =
            meta.value(QStringLiteral("upscaler")).toString();
        if (hires > 0 || !upscaler.isEmpty())
            add(tr("Hires"),
                QStringLiteral("%1x %2")
                    .arg(hires > 0 ? num(hires) : QStringLiteral("?"),
                         upscaler));
        const QJsonArray loras = meta.value(QStringLiteral("loras")).toArray();
        if (!loras.isEmpty()) {
            QStringList lines;
            for (const QJsonValue &v : loras) {
                const QJsonObject l = v.toObject();
                QString line = l.value(QStringLiteral("name")).toString();
                const QString weight =
                    num(l.value(QStringLiteral("weight")).toDouble());
                if (l.contains(QStringLiteral("weight")) &&
                    weight != QStringLiteral("0"))
                    line += QStringLiteral(" (%1)").arg(weight);
                lines << line;
            }
            add(tr("LoRAs"), lines.join(QStringLiteral(", ")));
        }
        const QJsonObject extras =
            meta.value(QStringLiteral("settings")).toObject();
        QStringList extraLines;
        for (auto it = extras.begin(); it != extras.end(); ++it)
            extraLines << it.key() + QStringLiteral(": ") + it.value().toString();
        if (!extraLines.isEmpty())
            add(tr("Other settings"),
                extraLines.join(QStringLiteral(", ")));
    }
    tabs->addTab(scrollPage(summary), tr("Summary"));

    // ── Prompts ──
    auto *prompts = new QWidget(this);
    auto *pl = new QVBoxLayout(prompts);
    auto addPrompt = [this, &pl](const QString &label, const QString &text) {
        if (text.trimmed().isEmpty())
            return;
        auto *row = new QHBoxLayout();
        auto *l = new QLabel(label, this);
        l->setStyleSheet(QStringLiteral(
            "color:#4a5068;font-size:10px;font-weight:bold;"));
        row->addWidget(l);
        row->addStretch(1);
        auto *copy = new QPushButton(tr("Copy"), this);
        copy->setToolTip(tr("Copy %1 to the clipboard").arg(label.toLower()));
        connect(copy, &QPushButton::clicked, this, [text] {
            QApplication::clipboard()->setText(text);
        });
        row->addWidget(copy);
        pl->addLayout(row);
        pl->addWidget(readOnlyEdit(text, this, 220), 1);
    };
    addPrompt(tr("POSITIVE PROMPT"), meta.value(QStringLiteral("prompt")).toString());
    addPrompt(tr("NEGATIVE PROMPT"),
              meta.value(QStringLiteral("negativePrompt")).toString());
    QStringList chars;
    for (const QJsonValue &v :
         meta.value(QStringLiteral("characterPrompts")).toArray()) {
        const QString p = v.toObject().value(QStringLiteral("prompt")).toString();
        if (!p.isEmpty())
            chars << p;
    }
    addPrompt(tr("CHARACTER PROMPTS"), chars.join(QStringLiteral("\n\n")));
    if (pl->count() == 0)
        pl->addWidget(new QLabel(tr("No prompt metadata"), this));
    pl->addStretch(0);
    tabs->addTab(scrollPage(prompts), tr("Prompts"));

    // ── Tags ──
    auto *tags = new QWidget(this);
    auto *tl = new QVBoxLayout(tags);
    tl->addWidget(readOnlyEdit(groupedTags(record.tags), tags, 0), 1);
    tabs->addTab(tags, tr("Tags"));

    // ── Raw ──
    QJsonObject rawRoot;
    rawRoot.insert(QStringLiteral("metadata"), meta);
    rawRoot.insert(QStringLiteral("raw"), sidecar.value(QStringLiteral("raw")));
    rawRoot.insert(QStringLiteral("sidecar"), sidecar);
    auto *raw = new QWidget(this);
    auto *rl = new QVBoxLayout(raw);
    rl->addWidget(readOnlyEdit(
                      QString::fromUtf8(
                          QJsonDocument(rawRoot).toJson(QJsonDocument::Indented)),
                      raw, 0),
                  1);
    auto *copyRaw = new QPushButton(tr("Copy JSON"), raw);
    connect(copyRaw, &QPushButton::clicked, this, [rawRoot] {
        QApplication::clipboard()->setText(QString::fromUtf8(
            QJsonDocument(rawRoot).toJson(QJsonDocument::Indented)));
    });
    rl->addWidget(copyRaw);
    tabs->addTab(raw, tr("Raw"));

    auto *closeRow = new QHBoxLayout();
    closeRow->addStretch(1);
    auto *close = new QPushButton(tr("Close"), this);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    closeRow->addWidget(close);
    outer->addLayout(closeRow);
}
