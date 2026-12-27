#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

class QWidget;

// Multi-post tag editing: one shared editor for every selected post or the
// classic one-editor-per-post sequence.
enum class BulkTagEditMode { Cancel, OneByOne, AllAtOnce };

// Asks the user which mode to use. One by one is the default button, so
// Enter keeps the historical behaviour. Cancel returns Cancel.
BulkTagEditMode askBulkTagEditMode(QWidget *parent, const QString &title,
                                   int postCount);

// Tags present in every list, preserving the first list's order. Callers
// normalize tags before passing them in (Hydrus vs GenAI rules differ).
QStringList commonTags(const QVector<QStringList> &tagLists);
