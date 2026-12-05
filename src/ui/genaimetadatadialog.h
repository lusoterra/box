#pragma once

// Structured inspector for a GenAI image: generation parameters, prompts,
// extracted tags and the raw embedded metadata/sidecar JSON.
#include "genaistore.h"

#include <QDialog>
#include <QJsonObject>

class QWidget;

class GenAiMetadataDialog : public QDialog {
    Q_OBJECT
public:
    GenAiMetadataDialog(const GenAiStore::Record &record,
                        const QJsonObject &sidecar, QWidget *parent = nullptr);
};
