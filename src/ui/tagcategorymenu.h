#pragma once

// Shared checkable "Categorize tag as" menu for sidebar/viewer tag menus.
// The checked entry is the current manual pin; clicking it again clears the
// pin (the caller maps an empty bucket to the cached/natural bucket).
#include "genaitags.h"
#include "settings.h"
#include "uicons.h"

#include <QAction>
#include <QCoreApplication>
#include <QList>
#include <QMenu>
#include <QPair>
#include <QString>

#include <functional>

namespace TagCategoryMenu {

inline QString pinnedBucket(const AppSettings &s, bool genai,
                            const QString &tag) {
    const QString clean = tag.trimmed().toLower();
    if (clean.isEmpty())
        return {};
    auto it = s.manualTagTypes.constFind(clean);
    if (it != s.manualTagTypes.constEnd())
        return it.value();
    // GenAI sidebar rows carry their namespace token (`character:foo`);
    // the manual override map stores the bare normalized tag value.
    if (genai) {
        QString value = clean;
        const qsizetype colon = value.indexOf(u':');
        if (colon > 0)
            value = value.mid(colon + 1);
        value = GenAiTags::normalizeValue(value);
        if (!value.isEmpty()) {
            it = s.manualTagTypes.constFind(value);
            if (it != s.manualTagTypes.constEnd())
                return it.value();
        }
    }
    return {};
}

inline void add(QMenu *menu, const QString &tag, const QString &pinned,
                QObject *context,
                std::function<void(const QString &, const QString &)> choose) {
    if (!menu || !choose)
        return;
    QMenu *categorize = menu->addMenu(
        UiIcons::icon(QStringLiteral("tag")),
        QCoreApplication::translate("MainWindow", "Categorize tag as"));
    const QList<QPair<QString, QString>> buckets = {
        {QCoreApplication::translate("MainWindow", "Artist"),
         QStringLiteral("artist")},
        {QCoreApplication::translate("MainWindow", "Character"),
         QStringLiteral("character")},
        {QCoreApplication::translate("MainWindow", "Copyright"),
         QStringLiteral("copyright")},
        {QCoreApplication::translate("MainWindow", "Meta"),
         QStringLiteral("meta")},
        {QCoreApplication::translate("MainWindow", "General"),
         QStringLiteral("general")}};
    for (const auto &[label, key] : buckets) {
        QAction *a = categorize->addAction(label);
        a->setCheckable(true);
        a->setChecked(pinned == key);
        QObject::connect(a, &QAction::triggered, context,
                         [tag, key, pinned, choose] {
                             // Clicking the checked entry unchecks it and
                             // clears the manual pin.
                             choose(tag, pinned == key ? QString() : key);
                         });
    }
}

} // namespace TagCategoryMenu
