#include "bulktagedit.h"

#include <QCoreApplication>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>

namespace {
struct Tr {
    Q_DECLARE_TR_FUNCTIONS(BulkTagEdit)
};
} // namespace

BulkTagEditMode askBulkTagEditMode(QWidget *parent, const QString &title,
                                   int postCount) {
    QMessageBox box(parent);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(title);
    box.setText(Tr::tr("Edit tags for %1 selected posts?").arg(postCount));
    box.setInformativeText(
        Tr::tr("Edit every post applies the same tag set to all selected "
               "posts. One by one opens a separate editor for each post."));
    QPushButton *allBtn =
        box.addButton(Tr::tr("Edit every post"), QMessageBox::ActionRole);
    QPushButton *oneBtn =
        box.addButton(Tr::tr("One by one"), QMessageBox::AcceptRole);
    QPushButton *cancelBtn = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(oneBtn);
    box.setEscapeButton(cancelBtn);
    box.exec();
    if (box.clickedButton() == allBtn)
        return BulkTagEditMode::AllAtOnce;
    if (box.clickedButton() == oneBtn)
        return BulkTagEditMode::OneByOne;
    return BulkTagEditMode::Cancel;
}

QStringList commonTags(const QVector<QStringList> &tagLists) {
    if (tagLists.isEmpty())
        return {};
    QSet<QString> required;
    for (const QString &tag : tagLists.first())
        required.insert(tag);
    for (int i = 1; i < tagLists.size(); ++i) {
        QSet<QString> present;
        for (const QString &tag : tagLists.at(i))
            present.insert(tag);
        required.intersect(present);
    }
    QStringList out;
    QSet<QString> seen;
    for (const QString &tag : tagLists.first()) {
        if (required.contains(tag) && !seen.contains(tag)) {
            seen.insert(tag);
            out << tag;
        }
    }
    return out;
}
