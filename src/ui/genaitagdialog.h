#pragma once

// Tag review/editor for the GenAI tab. Used before an import is committed
// (one dialog per file) and later from `Edit AI tags…`. Tags are stored as
// booru-style underscore tokens; each box is a space-separated list.
#include <QDialog>
#include <QStringList>

class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QWidget;

class GenAiTagDialog : public QDialog {
    Q_OBJECT
public:
    enum class Action { Save, Skip, Cancel };

    // `autoTags` is what the prompt heuristics produced (Re-extract resets
    // to it); `currentTags` is the editable starting set. `reviewMode`
    // shows the Skip/Cancel actions and the save-all-remaining checkbox.
    // `bulkEdit` is one shared editor for several posts: no prompt/re-extract
    // button, the title/summary explain that every post gets this tag set.
    GenAiTagDialog(const QString &title, const QString &fileName,
                   const QString &summary, const QString &prompt,
                   const QStringList &autoTags, const QStringList &currentTags,
                   bool reviewMode, const QString &previewPath = {},
                   bool bulkEdit = false, QWidget *parent = nullptr);

    QStringList tags() const;
    Action action() const { return m_action; }
    bool saveAllRemaining() const;
    bool changed() const;

private:
    void loadTags(const QStringList &flat);
    QStringList collectTags() const;
    QPlainTextEdit *makeBox(QWidget *parent, bool small) const;
    void reextract();

    QStringList m_autoTags;
    QStringList m_initialTags;
    QPlainTextEdit *m_model = nullptr;
    QPlainTextEdit *m_lora = nullptr;
    QPlainTextEdit *m_character = nullptr;
    QPlainTextEdit *m_copyright = nullptr;
    QPlainTextEdit *m_general = nullptr;
    QPlainTextEdit *m_meta = nullptr;
    QCheckBox *m_saveAll = nullptr;
    QLabel *m_status = nullptr;
    Action m_action = Action::Cancel;
};
