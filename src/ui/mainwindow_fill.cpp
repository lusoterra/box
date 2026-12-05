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

bool MainWindow::localPagingEnabled() const {
    const BrowserTab *t =
        (m_curTab >= 0 && m_curTab < m_tabs.size()) ? m_tabs.at(m_curTab)
                                                    : nullptr;
    if (!t)
        return false;
    if (t->isFavourites)
        return true;
    if (t->isHydrus)
        return false;
    if (t->isGenAi)
        return true;
    if (t->isRemote) {
        bool realSite = false;
        for (const QString &key : t->sites) {
            if (!isVirtualSource(key)) {
                realSite = true;
                break;
            }
        }
        // Pure Downloads (or Favourites) virtual source: paging is local.
        // Mixing any online booru keeps the online append semantics.
        return !realSite &&
               (t->sites.contains(kSrcDownloads) ||
                t->sites.contains(kSrcFavourites));
    }
    // A local tab pointed exactly at the download folder is a DL view.
    const QString dl =
        QDir(effectiveDownloadDir(m_settings)).canonicalPath();
    const QString root = QDir(t->root).canonicalPath();
    return !dl.isEmpty() && !root.isEmpty() && root == dl;
}

void MainWindow::presentLocalPage(QVector<Post> all) {
    m_allPosts = std::move(all);
    m_selectAllLogical = false;
    m_localWindowStart = 0;
    m_localWindowEnd = qMin(static_cast<int>(m_allPosts.size()),
                            kLocalPageSize);
    m_current = m_allPosts.mid(m_localWindowStart,
                               m_localWindowEnd - m_localWindowStart);
    fillModel();
    updateLocalPageLabel();
}

void MainWindow::appendLocalPage(bool force) {
    if (!localPagingEnabled())
        return;
    const int total = static_cast<int>(m_allPosts.size());
    if (m_localWindowEnd >= total)
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!force && now - m_lastLocalPageMs < 250)
        return; // smooth scrolling: one page per gesture
    m_lastLocalPageMs = now;
    const bool keepAll = m_selectAllLogical;
    m_selectAllLogical = false; // model clear fires selectionChanged
    int end = qMin(total, m_localWindowEnd + kLocalPageSize);
    int start = m_localWindowStart;
    if (end - start > kLocalMaxMounted)
        start = end - kLocalMaxMounted; // unload far pages
    m_localWindowStart = start;
    m_localWindowEnd = end;
    m_current = m_allPosts.mid(start, end - start);
    // fillModel() clears the model, which resets the scrollbar to the
    // top. Appending must feel like scrolling, not like a jump back to
    // the first card: restore the pixel offset after the relayout.
    const int keep = m_grid->verticalScrollBar()
                         ? m_grid->verticalScrollBar()->value()
                         : 0;
    fillModel();
    if (keepAll && m_grid && m_grid->selectionModel()) {
        m_selectAllLogical = true;
        m_grid->selectAll();
    }
    if (m_grid && m_grid->verticalScrollBar()) {
        QTimer::singleShot(0, this, [this, keep] {
            if (m_grid && m_grid->verticalScrollBar())
                m_grid->verticalScrollBar()->setValue(keep);
        });
    }
    updateLocalPageLabel();
    updateResultLabel();
}

void MainWindow::prependLocalPage() {
    if (!localPagingEnabled() || m_localWindowStart <= 0)
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastLocalPageMs < 250)
        return;
    m_lastLocalPageMs = now;
    const bool keepAll = m_selectAllLogical;
    m_selectAllLogical = false;
    const int oldStart = m_localWindowStart;
    int start = qMax(0, m_localWindowStart - kLocalPageSize);
    int end = m_localWindowEnd;
    if (end - start > kLocalMaxMounted)
        end = start + kLocalMaxMounted;
    m_localWindowStart = start;
    m_localWindowEnd = end;
    m_current = m_allPosts.mid(start, end - start);
    fillModel();
    if (keepAll && m_grid && m_grid->selectionModel()) {
        m_selectAllLogical = true;
        m_grid->selectAll();
    }
    updateLocalPageLabel();
    updateResultLabel();
    // Anchor the old first card at the bottom of the viewport: the page
    // just prepended then fills the screen above it, so scrolling up
    // never appears to jump forward.
    const int boundary = oldStart - start;
    if (m_grid && boundary > 0) {
        QTimer::singleShot(0, this, [this, boundary] {
            if (!m_grid || !m_model || boundary >= m_model->rowCount())
                return;
            m_grid->scrollTo(m_model->index(boundary, 0),
                             QAbstractItemView::PositionAtBottom);
        });
    }
}

void MainWindow::updateLocalPageLabel() {
    if (!m_pageLabel)
        return;
    if (!localPagingEnabled())
        return;
    const int total = static_cast<int>(m_allPosts.size());
    const int shown = m_localWindowEnd - m_localWindowStart;
    m_pageLabel->setText(
        tr("Showing %1-%2 of %3")
            .arg(total > 0 ? m_localWindowStart + 1 : 0)
            .arg(m_localWindowEnd)
            .arg(total));
    m_pageLabel->setToolTip(tr("Scroll for more; far pages are unloaded"));
    m_pageLabel->setVisible(shown > 0);
}

QVector<Post> MainWindow::selectedPosts() const {
    if (m_selectAllLogical && localPagingEnabled())
        return m_allPosts;
    QVector<Post> posts;
    if (!m_grid || !m_grid->selectionModel())
        return posts;
    const QModelIndexList sel = m_grid->selectionModel()->selectedRows();
    posts.reserve(sel.size());
    for (const QModelIndex &i : sel) {
        if (i.row() >= 0 && i.row() < m_current.size())
            posts.append(m_current.at(i.row()));
    }
    return posts;
}

void MainWindow::selectAllPosts() {
    if (!m_grid || !m_grid->selectionModel())
        return;
    m_selectAllLogical = localPagingEnabled() && !m_allPosts.isEmpty();
    m_grid->selectAll();
    updateDownloadButton();
    if (m_selectAllLogical)
        updateResultLabel(); // show the logical total, not just mounted rows
}

void MainWindow::fillModel() {
    // Twins (remote/local copies of one post) card twice and make
    // viewer stepping stutter on "the same post", so collapse them
    // here at the single funnel every grid rebuild passes through.
    // Favourites come from a PK-unique table (one row per identity), so
    // the dedupe key work is skipped there - only blank rows whose file
    // vanished are dropped.
    const BrowserTab *fillTab = currentTab();
    const bool favRows = fillTab && fillTab->isFavourites;
    const bool hydrusRows = fillTab && fillTab->isHydrus;
    const bool genaiRows = fillTab && fillTab->isGenAi;
    {
        QSet<QString> seen;
        QVector<Post> unique;
        unique.reserve(m_current.size());
        for (const Post &post : m_current) {
            if (!post.isRemote &&
                (post.absFile.isEmpty() || !QFileInfo::exists(post.absFile)))
                continue;
            if (favRows) {
                unique.append(post);
                continue;
            }
            const QString k = dedupeKeyFor(post);
            if (k.isEmpty() || !seen.contains(k)) {
                if (!k.isEmpty())
                    seen.insert(k);
                unique.append(post);
            }
        }
        m_current.swap(unique);
    }

    m_model->clear();
    m_model->blockSignals(true); // one relayout at the end, not per append
    // One query per refill (not per row): favourite links back the
    // downloaded/favourited marks below. The Hydrus tab has neither
    // concept and stays out of the favourites DB entirely.
    const QHash<QPair<QString, qint64>, QString> favLocal =
        (m_favDb.isOpen() && !hydrusRows && !genaiRows)
            ? m_favDb.localPaths()
            : QHash<QPair<QString, qint64>, QString>();
    const auto favByPath = favKeysByPath(favLocal);
    // Stamp the download state once per refill: the cache policy lets
    // explicitly downloaded NSFW media persist under "SFW only" (a bare
    // favourite does not), and the thumbnail queue + viewer copies below
    // must carry the same flag.
    for (Post &p : m_current)
        p.downloaded =
            (hydrusRows || genaiRows) ? false : isPostDownloaded(p);
    // Origin badges only earn their space when the tab does not already
    // answer "where from?": a single-booru tab omits them, while
    // favourites, downloads/library tabs and multibooru tabs keep them.
    // Hydrus and GenAI are their own sources: no booru badge at all.
    bool showOrigin = !hydrusRows && !genaiRows;
    if (const BrowserTab *tab = currentTab();
        tab && tab->isRemote && !tab->isFavourites) {
        // Exactly one site and no merged virtual source = plain
        // single-booru browsing. Anything else (multibooru, or a booru
        // merged with favourites/downloads) keeps the badges.
        if (tab->sites.size() == 1 && !tab->sites.first().startsWith(u'@'))
            showOrigin = false;
    }
    // Badge icons repeat per entry: resolve/scale each one once per fill
    // instead of paying a QIcon -> QPixmap conversion on every card.
    QHash<QString, QPixmap> badgePix;
    QHash<QString, const BooruSite *> entryCache;
    for (const Post &p : m_current) {
        auto *item = new QStandardItem();
        QString key;
        if (p.isRemote) {
            // The info card already shows #id: display the file name here
            // so the two lines never duplicate each other. Extensionless
            // endpoints (Nuuru /file) get a synthesized readable name;
            // downloads are unaffected (they keep site_md5 naming).
            QString name = RemotePosts::displayFileName(p);
            if (name.isEmpty() && p.id)
                name = QStringLiteral("#%1").arg(p.id);
            item->setData(name, Qt::DisplayRole);
            key = QStringLiteral("url|") + RemotePosts::thumbUrlFor(p);
        } else {
            item->setData(QFileInfo(p.file).fileName(), Qt::DisplayRole);
            const QFileInfo fi(p.absFile);
            key = p.absFile + u'|' + QString::number(fi.lastModified().toMSecsSinceEpoch());
        }
        // Pixmaps window with the viewport (see requestVisibleThumbs):
        // every row starts on the shared placeholder; the ensure pass
        // below paints cached thumbs onto near-visible rows only.
        item->setData(m_placeholder, Qt::DecorationRole);
        item->setData(p.rating, Qt::UserRole + 1);
        QString kind;
        if (isVideoExt(p.ext))
            kind = QStringLiteral("video");
        else if (p.ext == QStringLiteral("gif"))
            kind = QStringLiteral("GIF");
        else if (!isGalleryDisplayableExt(p.ext)) {
            kind = p.ext.isEmpty() ? QStringLiteral("FILE")
                                   : p.ext.toUpper().left(4);
            item->setToolTip(
                tr("%1 file - Box cannot render this format. Open it "
                   "externally from the post view.")
                    .arg(p.ext.isEmpty() ? tr("Unrecognised")
                                         : p.ext.toUpper()));
        }
        item->setData(kind, Qt::UserRole + 2);
        item->setData(QStringLiteral("%1%2")
                          .arg(p.score > 0 ? QStringLiteral("+") : QStringLiteral(""))
                          .arg(p.score),
                      Qt::UserRole + 3);
        item->setData(key, Qt::UserRole + 4);
        item->setData(p.isRemote ? QString() : p.absFile, Qt::UserRole + 5);
        // Drag payload: remote stills/GIFs carry the configured
        // direct/post URL (per-booru override included); local stills/GIFs
        // drag their own file. Videos are excluded on purpose.
        QString dragUrl;
        if (!isVideoExt(p.ext)) {
            dragUrl = p.isRemote
                          ? RemotePosts::dragUrlFor(p, m_settings.dragLinkMode)
                          : (p.absFile.isEmpty()
                                 ? QString()
                                 : QUrl::fromLocalFile(p.absFile).toString());
        }
        item->setData(dragUrl, Qt::UserRole + 20);
        // Local posts carry a hash id, not a booru number: show a dash.
        item->setData(p.isRemote && p.id ? QStringLiteral("#%1").arg(p.id)
                                         : QStringLiteral("-"),
                      Qt::UserRole + 6);
        // Origin badge: the configured entry's text + color (never the
        // engine-family code) plus its favicon. Browsed posts carry
        // their entry key; favourites and older rows resolve by label
        // instead.
        QString badge, badgeColor, badgeKey;
        QPixmap badgeFav;
        if (showOrigin) {
            const BooruSite *entry = nullptr;
            // Rows sharing a label but not an origin (self-hosted Szuru
            // vs a configured one) resolve through their URL host, so the
            // memo key includes both hosts.
            const QString entryKey =
                (p.isRemote ? (p.siteKey.isEmpty() ? p.siteName : p.siteKey)
                            : p.category) +
                u'|' + p.siteName + u'|' +
                QUrl(p.postUrl).host().toLower() + u'|' +
                QUrl(p.fileUrl).host().toLower();
            auto cachedEntry = entryCache.constFind(entryKey);
            if (cachedEntry == entryCache.constEnd())
                cachedEntry = entryCache.insert(
                    entryKey, RemotePosts::entryForPost(p));
            entry = cachedEntry.value();
            if (entry) {
                badge = entry->shortName.isEmpty() ? p.siteShort
                                                   : entry->shortName;
                // A blank short name must not erase the badge: derive one
                // from the entry label like browse rows do.
                if (badge.isEmpty())
                    badge = RemotePosts::shortFor(entry->label);
                if (badge.isEmpty())
                    badge = entry->label.left(3).toUpper();
                badgeColor = entry->badgeColor;
                badgeKey = entry->key;
                // Sync hit from memory/disk; a miss queues a fetch and
                // lands via onFaviconReady (rows update in place).
                auto cached = badgePix.constFind(entry->key);
                if (cached == badgePix.constEnd()) {
                    cached = badgePix.insert(
                        entry->key,
                        m_favicons->iconFor(entry->key, entry->baseUrl)
                            .pixmap(16, 16));
                }
                badgeFav = cached.value();
            } else if (p.isRemote) {
                badge = p.siteShort;
            }
        }
        item->setData(badge, Qt::UserRole + 7);
        item->setData(badgeColor, Qt::UserRole + 8);
        if (!badgeFav.isNull())
            item->setData(badgeFav, Qt::UserRole + 10);
        item->setData(badgeKey, Qt::UserRole + 11);
        item->setData(isAiPost(p) && !genaiRows, Qt::UserRole + 9); // grid "AI" chip
        // Comments/annotations pills (parsed where the engine exposes
        // counts/stamps/flags; viewer meta ORs in on arrival).
        item->setData(p.hasComments || p.commentCount > 0, Qt::UserRole + 14);
        item->setData(p.hasNotes, Qt::UserRole + 15);
        // Downloaded (under the download folder / linked favourite
        // file) and favourited marks, next to the AI chip. The Hydrus tab
        // has neither concept: imported media is simply there.
        item->setData(!hydrusRows && !genaiRows &&
                          isFavMarked(p, favLocal, favByPath),
                      Qt::UserRole + 12);
        item->setData(!hydrusRows && !genaiRows && p.downloaded,
                      Qt::UserRole + 13);
        item->setEditable(false);
        // The tooltip stays on the post page even after a download
        // links the row to disk; strays (no post URL) keep the file.
        // Unsupported formats keep the "open externally" hint above.
        if (isGalleryDisplayableExt(p.ext))
            item->setToolTip(!p.postUrl.isEmpty() ? p.postUrl : p.file);
        m_model->appendRow(item);
    }
    m_model->blockSignals(false);
    emit m_model->layoutChanged();
    syncViewerToGrid();
    requestVisibleThumbs();
}

// The grid behind an open viewer changed (unfavourite, delete,
// filter): point the viewer at the same post in the new list so
// deleted rows stop showing as blank ghosts and twins stop making
// stepping stutter. Untouched when the current post sits at the
// same index, so playback never restarts for unrelated refills.
