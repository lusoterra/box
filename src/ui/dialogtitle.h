#pragma once

// Window-title guard for every QDialog (QMessageBox, QProgressDialog,
// QInputDialog, custom dialogs). A dialog narrower than its title makes
// the window manager elide it ("my very b... title"), so on show and on
// title changes grow the minimum width to fit the bold title text plus
// the frame/close-button allowance. Purely presentational.
#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QLayout>
#include <QPointer>
#include <QScreen>
#include <QScrollArea>
#include <QTimer>
#include <QWidget>

#include <algorithm>

class DialogTitleFilter : public QObject {
public:
    explicit DialogTitleFilter(QObject *parent = nullptr) : QObject(parent) {}

    static int requiredWidthForTitle(const QWidget *w, const QString &title) {
        if (!w || title.trimmed().isEmpty())
            return 0;
        QFont titleFont = w->font();
        titleFont.setBold(true); // most window managers bold the title
        const int text =
            QFontMetrics(titleFont).horizontalAdvance(title);
        // Window icon + close/help buttons + frame margins.
        int need = std::max(360, text + 96);
        if (QScreen *screen = w->screen())
            need = std::min(need, screen->availableGeometry().width() - 40);
        return std::max(0, need);
    }

    // Width the dialog needs so its controls are not clipped. Settings
    // pages live in a QScrollArea with horizontal scrolling disabled:
    // the narrow dialog + hidden scrollbar silently cut the right edge
    // (the Browse page's Booru manager buttons were the worst case).
    static int requiredWidthForContent(const QWidget *w) {
        if (!w)
            return 0;
        int need = 0;
        if (const QLayout *l = w->layout())
            need = std::max(need, l->minimumSize().width());
        for (const QScrollArea *scroll : w->findChildren<QScrollArea *>()) {
            if (scroll->horizontalScrollBarPolicy() != Qt::ScrollBarAlwaysOff)
                continue;
            const QWidget *page = scroll->widget();
            if (!page || !page->layout())
                continue;
            need = std::max(need, page->layout()->minimumSize().width() + 40);
        }
        if (QScreen *screen = w->screen())
            need = std::min(need, screen->availableGeometry().width() - 40);
        return std::max(0, need);
    }

    static void ensureTitleFits(QWidget *w) {
        if (!w)
            return;
        const int need = std::max(
            requiredWidthForTitle(w, w->windowTitle()),
            requiredWidthForContent(w));
        if (need <= 0)
            return;
        // QMessageBox/QProgressDialog can lock themselves to a fixed
        // width during their own showEvent; free the maximum first.
        if (w->maximumWidth() < need)
            w->setMaximumWidth(QWIDGETSIZE_MAX);
        if (w->minimumWidth() < need)
            w->setMinimumWidth(need);
        if (w->width() < need)
            w->resize(need, std::max(w->height(), w->sizeHint().height()));
    }

    bool eventFilter(QObject *o, QEvent *e) override {
        if (e->type() == QEvent::Show || e->type() == QEvent::WindowTitleChange ||
            e->type() == QEvent::Resize) {
            if (auto *dlg = qobject_cast<QDialog *>(o)) {
                ensureTitleFits(dlg);
                if (e->type() != QEvent::Resize) {
                    // Run once more after the dialog's own showEvent/layout
                    // has applied its preferred fixed width.
                    QPointer<QDialog> guard(dlg);
                    QTimer::singleShot(0, dlg, [guard] {
                        if (guard)
                            ensureTitleFits(guard);
                    });
                }
            }
        }
        return false;
    }
};
