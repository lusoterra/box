#include "genaitagdialog.h"

#include "genaitags.h"
#include "mediapreview.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QVBoxLayout>

namespace {
QStringList tokensOf(const QString &text) {
    QStringList out;
    for (const QString &raw :
         text.split(QRegularExpression(QStringLiteral("[\\s,]+")),
                    Qt::SkipEmptyParts)) {
        const QString t = raw.trimmed();
        if (!t.isEmpty())
            out << t;
    }
    return out;
}

QSet<QString> tagSet(const QStringList &tags) {
    QSet<QString> out;
    for (const QString &t : tags) {
        const QString v = GenAiTags::normalizeTag(t);
        if (!v.isEmpty())
            out.insert(v);
    }
    return out;
}
} // namespace

GenAiTagDialog::GenAiTagDialog(const QString &title, const QString &fileName,
                               const QString &summary,
                               const QString &prompt,
                               const QStringList &autoTags,
                               const QStringList &currentTags,
                               bool reviewMode, const QString &previewPath,
                               bool bulkEdit, QWidget *parent)
    : QDialog(parent), m_autoTags(autoTags), m_initialTags(currentTags) {
    setWindowTitle(title);
    setModal(true);
    resize(720, 700);
    auto *outer = new QVBoxLayout(this);

    auto *head = new QLabel(
        QStringLiteral("<b>%1</b><br>%2").arg(fileName.toHtmlEscaped(),
                                              summary.toHtmlEscaped()),
        this);
    head->setWordWrap(true);
    outer->addWidget(head);

    auto *content = new QWidget(this);
    auto *cl = new QVBoxLayout(content);
    cl->setContentsMargins(0, 0, 0, 0);
    if (!prompt.trimmed().isEmpty()) {
        auto *promptBox = new QGroupBox(tr("Prompt"), content);
        auto *pl = new QVBoxLayout(promptBox);
        auto *edit = new QPlainTextEdit(prompt, promptBox);
        edit->setReadOnly(true);
        edit->setMaximumHeight(110);
        edit->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        pl->addWidget(edit);
        cl->addWidget(promptBox);
    }

    auto *boxes = new QGridLayout();
    boxes->setHorizontalSpacing(8);
    boxes->setVerticalSpacing(6);
    auto addBox = [this, boxes, content](const QString &label,
                                         QPlainTextEdit **out, bool small,
                                         int row, int col) {
        auto *l = new QLabel(label, content);
        l->setStyleSheet(QStringLiteral(
            "color:#4a5068;font-size:10px;font-weight:bold;"));
        boxes->addWidget(l, row, col);
        *out = makeBox(content, small);
        boxes->addWidget(*out, row + 1, col);
    };
    addBox(tr("MODEL"), &m_model, true, 0, 0);
    addBox(tr("LORA"), &m_lora, true, 0, 1);
    addBox(tr("CHARACTER"), &m_character, false, 2, 0);
    addBox(tr("COPYRIGHT"), &m_copyright, false, 2, 1);
    addBox(tr("GENERAL"), &m_general, false, 4, 0);
    addBox(tr("META"), &m_meta, false, 4, 1);
    boxes->setColumnStretch(0, 1);
    boxes->setColumnStretch(1, 1);
    cl->addLayout(boxes, 1);

    if (!previewPath.isEmpty()) {
        auto *preview = new MediaPreview(this);
        preview->setFile(previewPath);
        auto *body = new QVBoxLayout();
        body->addWidget(preview);
        body->addWidget(content, 1);
        outer->addLayout(body, 1);
        installResponsivePreviewLayout(preview, body, content);
    } else {
        outer->addWidget(content, 1);
    }

    auto *bottom = new QHBoxLayout();
    if (!bulkEdit) {
        auto *reextract = new QPushButton(tr("Re-extract automatic tags"), this);
        reextract->setToolTip(
            tr("Reset the boxes to the tags extracted from the prompt."));
        connect(reextract, &QPushButton::clicked, this,
                &GenAiTagDialog::reextract);
        bottom->addWidget(reextract);
    }
    m_status = new QLabel(this);
    m_status->setStyleSheet(QStringLiteral("color:#4a5068;"));
    bottom->addWidget(m_status, 1);
    if (reviewMode) {
        m_saveAll = new QCheckBox(tr("Save all remaining automatically"),
                                  this);
        m_saveAll->setToolTip(
            tr("Stop asking for this import; the remaining files are saved "
               "with their extracted tags."));
        bottom->addWidget(m_saveAll);
    }
    outer->addLayout(bottom);

    auto *buttons = new QHBoxLayout();
    auto *cancel = new QPushButton(reviewMode ? tr("Cancel import")
                                                    : tr("Cancel"),
                                   this);
    connect(cancel, &QPushButton::clicked, this, [this] {
        m_action = Action::Cancel;
        reject();
    });
    buttons->addWidget(cancel);
    buttons->addStretch(1);
    if (reviewMode) {
        auto *skip = new QPushButton(tr("Skip file"), this);
        connect(skip, &QPushButton::clicked, this, [this] {
            m_action = Action::Skip;
            accept();
        });
        buttons->addWidget(skip);
    }
    auto *save = new QPushButton(tr("Save"), this);
    save->setDefault(true);
    connect(save, &QPushButton::clicked, this, [this] {
        m_action = Action::Save;
        accept();
    });
    buttons->addWidget(save);
    outer->addLayout(buttons);

    loadTags(currentTags);
    if (!reviewMode)
        m_status->setText(tr("Editing stored tags"));
    else
        m_status->clear();
}

QPlainTextEdit *GenAiTagDialog::makeBox(QWidget *parent, bool small) const {
    auto *e = new QPlainTextEdit(parent);
    e->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    e->setTabChangesFocus(true);
    e->setMinimumHeight(small ? 42 : 56);
    e->setMaximumHeight(small ? 52 : 90);
    e->setPlaceholderText(tr("space-separated tags"));
    return e;
}

void GenAiTagDialog::loadTags(const QStringList &flat) {
    QStringList model, lora, character, copyright, general, meta;
    for (const QString &raw : flat) {
        const QString tag = GenAiTags::normalizeTag(raw);
        if (tag.isEmpty())
            continue;
        const qsizetype colon = tag.indexOf(u':');
        if (colon <= 0) {
            general << tag;
            continue;
        }
        const QString ns = tag.left(colon);
        const QString value = tag.mid(colon + 1);
        if (ns == QStringLiteral("model"))
            model << value;
        else if (ns == QStringLiteral("lora"))
            lora << value;
        else if (ns == QStringLiteral("artist"))
            general << tag; // no artist box; keep it as typed in General
        else if (ns == QStringLiteral("character"))
            character << value;
        else if (ns == QStringLiteral("copyright"))
            copyright << value;
        else if (ns == QStringLiteral("meta"))
            meta << value;
        else
            general << tag; // preserve custom namespaces in the flat box
    }
    m_model->setPlainText(model.join(u' '));
    m_lora->setPlainText(lora.join(u' '));
    m_character->setPlainText(character.join(u' '));
    m_copyright->setPlainText(copyright.join(u' '));
    m_general->setPlainText(general.join(u' '));
    m_meta->setPlainText(meta.join(u' '));
}

QStringList GenAiTagDialog::collectTags() const {
    QStringList out;
    QSet<QString> seen;
    auto add = [&out, &seen](const QString &ns, const QString &text) {
        for (const QString &raw : tokensOf(text)) {
            const QString normalized = GenAiTags::normalizeTag(raw);
            if (normalized.isEmpty())
                continue;
            QString token = normalized;
            if (!ns.isEmpty()) {
                const qsizetype colon = normalized.indexOf(u':');
                const QString value =
                    colon >= 0 ? normalized.mid(colon + 1) : normalized;
                token = ns + u':' + value;
            }
            if (seen.contains(token))
                continue;
            seen.insert(token);
            out << token;
        }
    };
    add(QStringLiteral("model"), m_model->toPlainText());
    add(QStringLiteral("lora"), m_lora->toPlainText());
    add(QStringLiteral("character"), m_character->toPlainText());
    add(QStringLiteral("copyright"), m_copyright->toPlainText());
    add(QString(), m_general->toPlainText());
    add(QStringLiteral("meta"), m_meta->toPlainText());
    return out;
}

QStringList GenAiTagDialog::tags() const {
    return collectTags();
}

bool GenAiTagDialog::saveAllRemaining() const {
    return m_saveAll && m_saveAll->isChecked();
}

bool GenAiTagDialog::changed() const {
    return tagSet(collectTags()) != tagSet(m_initialTags);
}

void GenAiTagDialog::reextract() {
    loadTags(m_autoTags);
    m_status->setText(tr("Reset to extracted tags"));
}
