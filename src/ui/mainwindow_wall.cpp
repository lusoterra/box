#include "mainwindow.h"
#include "appinfo.h"
#include "cache.h"
#include "cachejanitor.h"
#include "cachepolicy.h"
#include "cookiegrab.h"
#include "downloadmanager.h"
#include "filehash.h"
#include "imagecache.h"
#include "losnimport.h"
#include "metaparser.h"
#include "prefsdlg.h"
#include "progressbar.h"
#include "queryor.h"
#include "remotesource.h"
#include "scanner.h"
#include "settingsexport.h"
#include "stray.h"
#include "straydialog.h"
#include "strayresolve.h"
#include "tabbar.h"
#include "faviconcache.h"
#include "sidecarrefresh.h"
#include "tagsuggest.h"
#include "theme.h"
#include "uicons.h"
#include "scanner.h"
#include "tagtypes.h"
#include "theme.h"
#include "thumbloader.h"
#include "viewerpage.h"
#include "welcomepage.h"
#include <QAbstractItemView>
#include <QApplication>
#include <QActionGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QCompleter>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDrag>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QWidgetAction>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QProgressBar>
#include <QProgressDialog>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStringListModel>
#include <QStyledItemDelegate>
#include <QTemporaryFile>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtConcurrent>
#include <climits>
#include <functional>
#include <utility>
#include <algorithm>

void MainWindow::showWallMenu(const QStringList &wallSites) {
    BrowserTab *t = currentTab();
    if (!t || !t->isRemote || wallSites.isEmpty())
        return;
    QMenu menu(this);
    for (const QString &key : wallSites) {
        const BooruSite *cfg = RemoteSource::siteFor(key);
        const QString label = cfg ? cfg->label : key;
        QAction *solve = menu.addAction(
            UiIcons::icon(QStringLiteral("globe")),
            tr("Solve %1 challenge in browser…").arg(label));
        connect(solve, &QAction::triggered, this,
                [this, key] {
                    solveWallInBrowser(key, m_wallKinds.value(key),
                                       wallStartUrl(key));
                });
    }
    menu.addSeparator();
    const int liveSites = static_cast<int>(t->sites.size());
    if (liveSites <= 1) {
        QAction *close = menu.addAction(
            UiIcons::icon(QStringLiteral("x")), tr("Close tab"));
        connect(close, &QAction::triggered, this, [this] {
            if (m_curTab >= 0)
                onTabClosed(m_curTab + 1); // bar index 0 is welcome
        });
    } else if (wallSites.size() == 1) {
        const BooruSite *cfg = RemoteSource::siteFor(wallSites.first());
        QAction *drop = menu.addAction(
            UiIcons::icon(QStringLiteral("x")),
            tr("Search without %1").arg(cfg ? cfg->label : wallSites.first()));
        connect(drop, &QAction::triggered, this,
                [this, wallSites] { dropWallSites(wallSites); });
    } else {
        QAction *drop = menu.addAction(
            UiIcons::icon(QStringLiteral("x")),
            tr("Search without blocked boorus"));
        connect(drop, &QAction::triggered, this,
                [this, wallSites] { dropWallSites(wallSites); });
    }
    menu.exec(QCursor::pos());
}

void MainWindow::solveWallInBrowser(const QString &siteKey,
                                      const QString &wallKind,
                                      const QUrl &startUrl) {
    int idx = -1;
    for (int i = 0; i < m_settings.boorus.size(); ++i) {
        if (m_settings.boorus.at(i).key == siteKey) {
            idx = i;
            break;
        }
    }
    if (idx < 0)
        return;
    BooruSite &entry = m_settings.boorus[idx];
    if (entry.baseUrl.isEmpty()) {
        statusBar()->showMessage(
            tr("%1 needs an instance URL first").arg(entry.label), 6000);
        return;
    }
    QUrl start = startUrl;
    const QString siteHost = QUrl(entry.baseUrl).host().toLower();
    // PoW/captcha challenges only fire where site JS runs: an API JSON
    // URL (ATF 449s, soybooru pow_required) loads bare data with no
    // worker and no challenge, so start at the entry root instead and
    // let the guidance send the user searching in-page. Media/file URLs
    // keep the failing address when they live on the entry host (the
    // wall lives there), but a sibling CDN (cdn.donmai.us) can serve the
    // image with no challenge at all - no cookies would be minted - so
    // those start on the site root instead: one site clearance unlocks
    // its media CDN. The exception is a browser-only Cloudflare entry:
    // its CDN is walled independently, so the failing media URL is the
    // only place that mints its own clearance.
    const bool challengeKind =
        wallKind.isEmpty() || wallKind == QStringLiteral("pow") ||
        wallKind == QStringLiteral("captcha") ||
        wallKind == QStringLiteral("challenge");
    if (!start.isValid())
        start = QUrl(entry.baseUrl);
    const QString startHost = start.host().toLower();
    const RemotePosts::SiteQuirk *siteQuirk =
        RemotePosts::quirkForUrl(entry.baseUrl);
    const bool browserApiHost = siteQuirk && siteQuirk->browserApi;
    if (challengeKind && !startHost.isEmpty() && startHost != siteHost &&
        !(browserApiHost &&
          RemotePosts::isKnownMediaHost(siteHost, startHost))) {
        start = QUrl(entry.baseUrl);
    } else if ((wallKind == QStringLiteral("pow") ||
                wallKind == QStringLiteral("captcha")) &&
               start.isValid()) {
        const QString path = start.path().toLower();
        if (path.contains(QStringLiteral("/api/")) ||
            path.endsWith(QStringLiteral(".json")))
            start = QUrl(entry.baseUrl);
    }
    CookieGrabDialog dlg(entry.label, entry.baseUrl,
                         effectiveDataDir(m_settings) +
                             QStringLiteral("/webprofile"),
                         this, wallKind, start);
    if (dlg.exec() == QDialog::Accepted && !dlg.cookies().isEmpty()) {
        // A solved media wall clears too (same entry, file-host page).
        for (qsizetype i = m_mediaWalls.size() - 1; i >= 0; --i) {
            if (m_mediaWalls.at(i).first == siteKey)
                m_mediaWalls.removeAt(i);
        }
        updateWallButton();
        // Merge, never replace: a media-host capture must not drop the
        // site login/clearance (and vice versa). mergeCookies refreshes
        // the same name+scope in place and drops stale challenge state
        // instead of appending another copy every capture.
        entry.cookies = RemotePosts::mergeCookies(entry.cookies,
                                                  dlg.cookies());
        saveSettings(m_settings);
        RemoteSource::setConfiguredBoorus(m_settings.boorus);
        applyBooruCreds();
        statusBar()->showMessage(
            tr("%1: %2 cookie(s) captured - retrying")
                .arg(entry.label)
                .arg(entry.cookies.size()),
            6000);
        if (BrowserTab *t = currentTab(); t && t->isRemote)
            doBrowseSearch(false);
        // Favourites tabs run no search: retry every grid thumbnail now
        // (failed cards were never cached, so the same keys re-request and
        // ride the fresh clearance through the browser backend).
        if (m_thumbTimer)
            m_thumbTimer->start(0);
        // If the wall was hit by the open viewer, reload its media too.
        if (m_pages && m_pages->currentIndex() == 1 && m_viewer &&
            m_viewer->hasCurrent()) {
            const Post cur = m_viewer->currentPost();
            const QString curKey =
                !cur.siteKey.isEmpty()
                    ? cur.siteKey
                    : RemotePosts::keyForLabel(cur.siteName);
            if (curKey == siteKey)
                m_viewer->showRow(m_viewer->currentRow());
        }
    }
}

QUrl MainWindow::wallStartUrl(const QString &siteKey) const {
    if (m_wallFailUrls.contains(siteKey))
        return m_wallFailUrls.value(siteKey);
    for (const auto &wt : m_mediaWalls) {
        if (wt.first == siteKey)
            return QUrl(wt.second);
    }
    return {};
}

static QStringList wallKeysOf(const QStringList &search,
                              const QList<QPair<QString, QString>> &media) {
    QStringList keys = search;
    for (const auto &wt : media) {
        if (!keys.contains(wt.first))
            keys.append(wt.first);
    }
    return keys;
}

void MainWindow::updateWallButton() {
    if (!m_wallSolveBtn)
        return;
    const QStringList keys = wallKeysOf(m_wallSites, m_mediaWalls);
    if (keys.isEmpty()) {
        m_wallSolveBtn->setVisible(false);
        return;
    }
    if (keys.size() == 1) {
        const BooruSite *cfg = RemoteSource::siteFor(keys.first());
        m_wallSolveBtn->setText(
            tr("Solve %1 in browser…")
                .arg(cfg ? cfg->label : keys.first()));
    } else {
        m_wallSolveBtn->setText(
            tr("Solve walls (%1)…").arg(keys.size()));
    }
    m_wallSolveBtn->setToolTip(
        tr("Open the capture browser: grab cookies, ride PoW, solve "
           "the challenge"));
    m_wallSolveBtn->setVisible(true);
}

void MainWindow::solveWallFromButton() {
    const QStringList keys = wallKeysOf(m_wallSites, m_mediaWalls);
    if (keys.isEmpty())
        return;
    if (keys.size() == 1) {
        solveWallInBrowser(keys.first(), m_wallKinds.value(keys.first()),
                           wallStartUrl(keys.first()));
        return;
    }
    QMenu menu(this);
    for (const QString &key : keys) {
        const BooruSite *cfg = RemoteSource::siteFor(key);
        QAction *solve = menu.addAction(
            UiIcons::icon(QStringLiteral("globe")),
            tr("Solve %1 challenge in browser…")
                .arg(cfg ? cfg->label : key));
        connect(solve, &QAction::triggered, this,
                [this, key] {
                    solveWallInBrowser(key, m_wallKinds.value(key),
                                       wallStartUrl(key));
                });
    }
    menu.exec(QCursor::pos());
}

void MainWindow::dropWallSites(const QStringList &siteKeys) {
    BrowserTab *t = currentTab();
    if (!t || !t->isRemote)
        return;
    for (const QString &key : siteKeys)
        t->sites.removeAll(key);
    if (t->sites.isEmpty()) {
        // Nothing left to search: close instead of idling on an empty tab.
        if (m_curTab >= 0)
            onTabClosed(m_curTab + 1); // bar index 0 is welcome
        return;
    }
    updateTabTitle(m_curTab);
    saveTabsNow();
    doBrowseSearch(false);
}

