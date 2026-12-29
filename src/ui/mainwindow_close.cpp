#include "mainwindow.h"
#include "appinfo.h"
#include "cache.h"
#include "cachejanitor.h"
#include "cachepolicy.h"
#include "cookiegrab.h"
#include "downloadmanager.h"
#include "filehash.h"
#include "gallerydl.h"
#include "imagecache.h"
#include "losnimport.h"
#include "metaparser.h"
#include "prefsdlg.h"
#include "progressbar.h"
#include "queryor.h"
#include "remotesource.h"
#include "scanner.h"
#include "settingsexport.h"
#include "shareserver.h"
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
#include <QAbstractItemView>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFocusEvent>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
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

void MainWindow::closeEvent(QCloseEvent *e) {
    // Never drop an in-flight batch silently: a hard quit is exactly when
    // half-written images used to survive. Offer abort / finish current /
    // finish all. "Keep downloading" leaves the window open.
    if (!m_quitBypassPrompt && m_downloads && m_downloads->isActive()) {
        e->ignore();
        if (m_quitWhenDownloadsDone) {
            statusBar()->showMessage(
                tr("Box will quit when the remaining download(s) finish."),
                6000);
            return;
        }
        showDownloadQuitPrompt();
        return;
    }
    // Fast close (X / Alt+Q): unmap and blank the UI first so the window
    // manager responds instantly, then tear down workers without ever
    // blocking this event. Destruction-time waits (pool drains, player
    // shutdown) happen after the window is already gone.
    e->accept();
    hide();
    if (m_stage)
        m_stage->setCurrentIndex(0); // release media widgets, show home
    if (m_viewer)
        m_viewer->stopPlayback();
    cancelScan();
    if (m_sidecarCheckCancel)
        m_sidecarCheckCancel->store(true);
    m_downloads->shutdown(); // keep the journal for the next launch
    m_fetcher->cancel();
    m_browseFetcher->cancel();
    m_suggester->cancel();
    if (m_refresher)
        m_refresher->cancel();
    for (RemoteSource *s : m_sources) {
        if (s)
            s->cancel();
    }
    if (m_thumbs)
        m_thumbs->cancel(); // drop queued decodes (pool wait is bounded)
    if (m_videoThumbs)
        m_videoThumbs->cancel();
    m_settings.geometry = saveGeometry();
    if (m_sideSplit)
        m_settings.sideSplitter = m_sideSplit->saveState();
    // Hydrus: stop network lookups and the gallery-dl flight, then let a
    // staged copy finish on its own (the worker only touches files).
    if (m_hydrusLookupClient)
        m_hydrusLookupClient->cancel();
    if (m_hydrusDlRunner) {
        m_hydrusDlCancelled = true;
        m_hydrusDlRunner->cancel();
    }
    // LAN sharing is ephemeral: stop accepting requests immediately and
    // drop an in-flight snapshot build. The scan worker finishes on its
    // own but its result is discarded.
    ++m_shareGeneration;
    if (m_shareProgress) {
        m_shareProgress->hide();
        m_shareProgress->deleteLater();
        m_shareProgress = nullptr;
    }
    if (m_shareScanner) {
        m_shareScanner->requestCancel();
        m_shareScanner.reset();
    }
    if (m_shareWatcher) {
        m_shareWatcher->deleteLater();
        m_shareWatcher = nullptr;
    }
    if (m_shareServer) {
        m_shareServer->stop();
        m_shareServer->deleteLater();
        m_shareServer = nullptr;
    }
    m_hydrusDb.close();
    m_genaiDb.close();
    flushSavedTabs(); // includes saveSettings
    QMainWindow::closeEvent(e);
}

void MainWindow::showDownloadQuitPrompt() {
    QMessageBox mb(this);
    mb.setIcon(QMessageBox::Warning);
    mb.setWindowTitle(tr("Downloads in progress"));
    mb.setText(tr("%1 file(s) are still downloading.")
                   .arg(m_downloads->pendingCount()));
    mb.setInformativeText(
        tr("Choose how Box should stop. Unfinished entries stay in the\n"
           "download journal so the next launch can continue them;\n"
           "aborting deletes the partial files."));
    QAbstractButton *abortBtn =
        mb.addButton(tr("Abort and quit"), QMessageBox::DestructiveRole);
    QAbstractButton *currentBtn =
        mb.addButton(tr("Finish current, then quit"),
                     QMessageBox::AcceptRole);
    QAbstractButton *allBtn =
        mb.addButton(tr("Finish all, then quit"), QMessageBox::AcceptRole);
    QAbstractButton *keepBtn =
        mb.addButton(tr("Keep downloading"), QMessageBox::RejectRole);
    mb.setDefaultButton(qobject_cast<QPushButton *>(currentBtn));
    mb.exec();
    if (mb.clickedButton() == abortBtn) {
        // Explicit abort: drop partial files and forget the batch.
        m_downloads->cancel();
        m_quitBypassPrompt = true;
        close();
    } else if (mb.clickedButton() == currentBtn) {
        m_quitWhenDownloadsDone = true;
        m_downloads->stopAfterCurrent();
        statusBar()->showMessage(
            tr("Finishing the current download(s), then quitting…"), 10000);
    } else if (mb.clickedButton() == allBtn) {
        m_quitWhenDownloadsDone = true;
        statusBar()->showMessage(
            tr("Downloading the remaining queue, then quitting…"), 10000);
    }
    // keepBtn / dismissed: stay open, downloads untouched.
    Q_UNUSED(keepBtn);
}

void MainWindow::maybeResumeDownloads() {
    const QList<DownloadJob> pending =
        m_downloads ? m_downloads->persistedJobs() : QList<DownloadJob>();
    if (pending.isEmpty()) {
        relinkFavourites();
        checkDownloadFolderSidecars();
        return;
    }
    const QString dest =
        pending.isEmpty()
            ? QString()
            : QDir::toNativeSeparators(
                  QFileInfo(pending.first().filePath).absolutePath());
    QMessageBox mb(this);
    mb.setIcon(QMessageBox::Question);
    mb.setWindowTitle(tr("Unfinished downloads"));
    mb.setText(tr("%1 file(s) from a previous session were not finished.")
                   .arg(pending.size()));
    mb.setInformativeText(
        tr("Destination: %1\n\nContinue resumes the queue (already "
           "completed files are skipped). Removing the history leaves the "
           "files already on disk alone but forgets the rest.")
            .arg(dest));
    QAbstractButton *contBtn =
        mb.addButton(tr("Continue downloads"), QMessageBox::AcceptRole);
    QAbstractButton *forgetBtn =
        mb.addButton(tr("Remove history and continue"),
                     QMessageBox::DestructiveRole);
    QAbstractButton *closeBtn =
        mb.addButton(tr("Close Box"), QMessageBox::RejectRole);
    mb.setDefaultButton(qobject_cast<QPushButton *>(contBtn));
    mb.exec();
    if (mb.clickedButton() == closeBtn) {
        // Leave the journal untouched so the next launch asks again.
        m_quitBypassPrompt = true;
        close();
        return;
    }
    if (mb.clickedButton() == forgetBtn)
        m_downloads->discardPersistedQueue();
    else if (mb.clickedButton() == contBtn) {
        allowNetwork();
        ensureWebBackend();
        m_downloads->resumePersistedQueue();
    }
    relinkFavourites();
    checkDownloadFolderSidecars();
}

bool MainWindow::eventFilter(QObject *o, QEvent *e) {
    // Spoiler focus rules: leaving the window starts the re-blur timer; a
    // click anywhere off a post re-blurs immediately (grid and viewer).
    if (e->type() == QEvent::WindowDeactivate && o == this) {
        if (m_spoilerRevealTimer)
            m_spoilerRevealTimer->start(qMax(0, m_settings.blurRevealDelay));
    } else if (e->type() == QEvent::MouseButtonPress) {
        auto *w = qobject_cast<QWidget *>(o);
        if (w && w->window() == this) {
            auto *me = static_cast<QMouseEvent *>(e);
            bool onPost = false;
            if (m_grid && w == m_grid->viewport() &&
                m_grid->viewport()->rect().contains(me->pos()) &&
                m_grid->indexAt(me->pos()).isValid()) {
                onPost = true;
            } else if (m_pages && m_pages->currentIndex() == 1 && m_viewer &&
                       m_viewer->isMediaWidget(w)) {
                onPost = true;
            }
            if (!onPost) {
                blurGridSpoilers(true);
                if (m_pages && m_pages->currentIndex() == 1 && m_viewer &&
                    !m_viewer->isMediaWidget(w))
                    m_viewer->reblurSpoiler(true);
            }
        }
    }
    // Dropping local files anywhere in this window (grid, sidebar, viewer,
    // even the omnibar) opens the same stray/Hydrus chooser. The app-level
    // filter runs before the target widget can turn the URL list into text.
    if (e->type() == QEvent::DragEnter || e->type() == QEvent::DragMove ||
        e->type() == QEvent::Drop) {
        auto *w = qobject_cast<QWidget *>(o);
        auto *de = static_cast<QDropEvent *>(e);
        if (w && w->window() == this && de->mimeData() &&
            de->mimeData()->hasUrls()) {
            QStringList paths;
            bool localOnly = true;
            for (const QUrl &u : de->mimeData()->urls()) {
                if (!u.isLocalFile()) {
                    localOnly = false;
                    break;
                }
                const QString p = u.toLocalFile();
                if (!p.isEmpty())
                    paths << p;
            }
            if (localOnly && !paths.isEmpty()) {
                if (e->type() == QEvent::Drop)
                    handleDroppedLocalPaths(paths);
                de->acceptProposedAction();
                return true;
            }
        }
    }
    // Omnibar: an empty box offers the favourite tags (no typing needed).
    // Clicking a suggestion appends it and keeps the dropdown open so a
    // whole query can be assembled with the mouse.
    if (o == m_searchEdit && m_searchEdit) {
        // Enter with the suggestion dropdown open must commit exactly the
        // highlighted row. Letting both the popup and QLineEdit handle the
        // key committed twice (the typed prefix as a pill, then the picked
        // tag) - "Enter selects multiple tags".
        if (e->type() == QEvent::KeyPress && m_completer &&
            m_completer->popup() && m_completer->popup()->isVisible()) {
            const auto *ke = static_cast<QKeyEvent *>(e);
            if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
                const QString picked = highlightedSuggestion();
                if (!picked.isEmpty()) {
                    m_completer->popup()->hide();
                    onCompleterActivated(picked);
                    return true; // consumed: no returnPressed second commit
                }
            }
        }
        const bool empty = m_searchEdit->text().trimmed().isEmpty();
        // Only a real user action opens the favourite list: focus bouncing
        // back from the completer's popup (ActiveWindow/PopupFocusReason)
        // used to pop it open again right after Enter committed a query.
        Qt::FocusReason reason = Qt::OtherFocusReason;
        if (e->type() == QEvent::FocusIn)
            reason = static_cast<QFocusEvent *>(e)->reason();
        const bool userFocus =
            e->type() == QEvent::FocusIn &&
            (reason == Qt::MouseFocusReason || reason == Qt::TabFocusReason ||
             reason == Qt::BacktabFocusReason ||
             reason == Qt::ShortcutFocusReason);
        if (userFocus || (e->type() == QEvent::MouseButtonPress && empty))
            showFavSuggestions();
    } else if (m_completer && m_completer->popup() &&
               (o == m_completer->popup() ||
                o == m_completer->popup()->viewport())) {
        QAbstractItemView *popup = m_completer->popup();
        if (e->type() == QEvent::MouseButtonPress) {
            auto *me = static_cast<QMouseEvent *>(e);
            if (me->button() == Qt::LeftButton &&
                popup->viewport()->rect().contains(me->pos())) {
                // Decide on release, and only if it is the same row.
                const QModelIndex idx = popup->indexAt(me->pos());
                m_suggestionPressRow = idx.isValid() ? idx.row() : -1;
                return true;
            }
        } else if (e->type() == QEvent::MouseButtonRelease) {
            auto *me = static_cast<QMouseEvent *>(e);
            if (me->button() == Qt::LeftButton) {
                const int pressed = m_suggestionPressRow;
                m_suggestionPressRow = -1;
                const QModelIndex idx = popup->indexAt(me->pos());
                if (pressed >= 0 && idx.isValid() && idx.row() == pressed)
                    acceptSuggestion(idx.data(Qt::DisplayRole).toString());
                return true; // no completer activation: stay open
            }
        } else if (e->type() == QEvent::KeyPress) {
            const int key = static_cast<QKeyEvent *>(e)->key();
            // Rows are real unless they are a synthetic QCompleter prefix
            // row. An exact match typed by the user is a real suggestion
            // (order:score), so it must stay selectable.
            auto realRow = [&](int from) -> int {
                if (!popup->model())
                    return -1;
                const int rows = popup->model()->rowCount();
                for (int r = qMax(0, from); r < rows; ++r) {
                    const QString text = popup->model()
                                             ->index(r, 0)
                                             .data(Qt::DisplayRole)
                                             .toString();
                    if (suggestionAllowed(text))
                        return r;
                }
                return -1;
            };
            auto selectRow = [&](int row) {
                if (row < 0)
                    return;
                m_suggestionRow = row;
                const QModelIndex idx = popup->model()->index(row, 0);
                popup->setCurrentIndex(idx);
                popup->scrollTo(idx, QAbstractItemView::PositionAtCenter);
            };
            if (key == Qt::Key_Return || key == Qt::Key_Enter) {
                QModelIndex idx;
                const int row = realRow(m_suggestionRow >= 0 ? m_suggestionRow : 0);
                if (row >= 0)
                    idx = popup->model()->index(row, 0);
                if (!idx.isValid())
                    idx = m_completer->currentIndex();
                if (!idx.isValid())
                    idx = popup->currentIndex();
                const QString text =
                    idx.isValid()
                        ? idx.data(Qt::DisplayRole).toString()
                        : QString();
                if (suggestionAllowed(text)) {
                    popup->hide();
                    onCompleterActivated(text);
                    return true;
                }
            } else if (key == Qt::Key_Down) {
                selectRow(realRow(m_suggestionRow < 0 ? 0
                                                      : m_suggestionRow + 1));
                return true; // one row per press, visual = committed row
            } else if (key == Qt::Key_Up) {
                selectRow(realRow(qMax(0, m_suggestionRow - 1)));
                return true;
            } else if (key == Qt::Key_Escape) {
                popup->hide();
                return true;
            }
        }
    }
    if (o == statusBar() && e->type() == QEvent::MouseButtonPress &&
        m_statusProbeValid) {
        RemotePosts::showProbeDialog(this, m_statusProbeTitle, m_statusProbeText);
        return true;
    }
    return QMainWindow::eventFilter(o, e);
}

void MainWindow::clearStatusProbe() {
    m_statusProbeValid = false;
    m_statusProbeTitle.clear();
    m_statusProbeText.clear();
    statusBar()->setCursor(Qt::ArrowCursor);
    statusBar()->setToolTip(QString());
}

void MainWindow::setStatusProbe(const QString &title, const QString &text) {
    m_statusProbeTitle = title;
    m_statusProbeText = text;
    m_statusProbeValid = true;
    statusBar()->setCursor(Qt::PointingHandCursor);
    statusBar()->setToolTip(tr("Click to see the full server response"));
}

void MainWindow::onGridActivated(const QModelIndex &index) {
    // Enter opens a single post. With a multi-selection the user is still
    // assembling a batch, so the key must not navigate away.
    if (m_selectAllLogical)
        return;
    const QModelIndexList sel = m_grid->selectionModel()->selectedRows();
    if (sel.size() > 1)
        return;
    int row = sel.size() == 1 ? sel.first().row() : -1;
    if (row < 0 && index.isValid())
        row = index.row();
    if (row < 0)
        row = m_grid->currentIndex().row();
    if (row < 0 || row >= m_current.size())
        return;
    showViewer(row);
}

QVector<Post> MainWindow::keyboardTargets() const {
    QVector<Post> posts;
    if (m_pages && m_pages->currentIndex() == 1 && m_viewer &&
        m_viewer->hasCurrent()) {
        posts << m_viewer->currentPost();
        return posts;
    }
    if (!m_grid || !m_grid->selectionModel())
        return posts;
    posts = selectedPosts();
    if (!posts.isEmpty())
        return posts;
    const int row = m_grid->currentIndex().row();
    if (row >= 0 && row < m_current.size())
        posts << m_current.at(row);
    return posts;
}

void MainWindow::downloadCurrentOrSelection() {
    if (isHydrusTab() || isGenAiTab()) {
        statusBar()->showMessage(
            isGenAiTab()
                ? tr("GenAI media is already stored in the GenAI library")
                : tr("Hydrus media is already stored in the Hydrus library"),
            4000);
        return;
    }
    const QVector<Post> posts = keyboardTargets();
    if (posts.isEmpty()) {
        statusBar()->showMessage(tr("Select a post to download first"), 3000);
        return;
    }
    for (const Post &p : posts) {
        const auto [site, pid] = favIdentity(p);
        m_unfavVeto.remove(favVetoKey(site, pid));
    }
    downloadPosts(posts);
}

void MainWindow::focusOmniBar() {
    if (m_pages && m_pages->currentIndex() == 1)
        backToGrid(); // the omnibar only exists on the grid
    m_searchEdit->setFocus();
    m_searchEdit->selectAll();
}

void MainWindow::openCurrentPostInBrowser() {
    const QVector<Post> posts = keyboardTargets();
    if (posts.isEmpty()) {
        statusBar()->showMessage(tr("No post selected"), 3000);
        return;
    }
    const QString url = posts.first().postUrl;
    if (!RemotePosts::isHttpUrl(url)) {
        statusBar()->showMessage(tr("This post has no web page link"), 4000);
        return;
    }
    QDesktopServices::openUrl(QUrl(url));
}

void MainWindow::openCurrentPostExternally() {
    const QVector<Post> posts = keyboardTargets();
    if (posts.isEmpty()) {
        statusBar()->showMessage(tr("No post selected"), 3000);
        return;
    }
    m_viewer->openExternally(posts.first());
}

void MainWindow::downloadSelected() {
    const BrowserTab *t = currentTab();
    if (!isBrowse() && !(t && t->isFavourites))
        return;
    QVector<Post> posts = selectedPosts();
    if (posts.isEmpty()) {
        statusBar()->showMessage(tr("Select posts first"), 3000);
        return;
    }
    // Explicit download lifts the veto (see m_unfavVeto).
    for (const Post &p : posts) {
        const auto [site, pid] = favIdentity(p);
        m_unfavVeto.remove(favVetoKey(site, pid));
    }
    downloadPosts(posts);
}

void MainWindow::updateDownloadButton() {
    const qsizetype n = (m_selectAllLogical && localPagingEnabled())
                            ? m_allPosts.size()
                            : (m_grid && m_grid->selectionModel()
                                   ? m_grid->selectionModel()->selectedRows().size()
                                   : 0);
    m_downloadSelBtn->setText(tr("Download (%1)").arg(n));
    const BrowserTab *t = currentTab();
    const bool downloadable = isBrowse() || (t && t->isFavourites);
    // Always visible where downloads apply (disabled when empty): hiding
    // it on Select/selection changes shuffles the whole omnibar.
    m_downloadSelBtn->setVisible(downloadable);
    m_downloadSelBtn->setEnabled(n > 0);
}

void MainWindow::searchVariants(const Post &post) {
    if (!post.isRemote || post.id <= 0)
        return;
    qint64 parentId = 0;
    for (const char *key : {"parent_id", "parent"}) {
        const QJsonValue v = post.rawJson.value(QLatin1String(key));
        if (v.isNull() || v.isUndefined())
            continue;
        parentId = v.toVariant().toLongLong();
        if (parentId > 0)
            break;
    }
    QStringList alts = {QStringLiteral("parent:") + QString::number(post.id),
                        QStringLiteral("child:") + QString::number(post.id),
                        QStringLiteral("id:") + QString::number(post.id)};
    if (parentId > 0) {
        alts << QStringLiteral("parent:") + QString::number(parentId)
             << QStringLiteral("id:") + QString::number(parentId);
    }
    QStringList unique;
    for (const QString &a : std::as_const(alts))
        if (!unique.contains(a))
            unique << a;
    // Open the family in a NEW tab: the post's own tab keeps its results
    // and the open post (switching back reopens it), so both can be
    // browsed side by side.
    QStringList sites;
    if (const BrowserTab *src = currentTab(); src && src->isRemote)
        sites = src->sites;
    if (sites.isEmpty()) {
        if (!post.siteKey.isEmpty())
            sites << post.siteKey;
        else if (const BooruSite *entry = RemotePosts::entryForPost(post))
            sites << entry->key;
    }
    if (sites.isEmpty())
        sites = m_settings.browseSites;
    QStringList clean;
    for (const QString &s : std::as_const(sites))
        if (!isVirtualSource(s) && !clean.contains(s))
            clean << s;
    auto *t = new BrowserTab();
    t->isRemote = true;
    t->sites = clean;
    t->rating = m_rating;
    t->sort = m_sort;
    t->searchQuery = canonicalQuery({}, {unique});
    t->activeTags.clear();
    t->page = 1;
    m_tabs.append(t);
    m_tabBar->addTab(QString());
    updateTabTitle(static_cast<int>(m_tabs.size()) - 1);
    m_tabBar->setCurrentIndex(static_cast<int>(m_tabs.size()));
    saveTabsNow();
    statusBar()->showMessage(
        tr("Variants of #%1 opened in a new tab").arg(post.id), 5000);
}

void MainWindow::addTagToSearch(const QString &tag) {
    mergeActiveTags({tag}); // "-tag" flips the pill, duplicates are no-ops
    if (isBrowse()) {
        commitSearch();
    } else {
        rebuildSidebar();
        applyFilter();
    }
    backToGrid();
}

void MainWindow::showViewerTagMenu(const QString &tag, const QPoint &globalPos) {
    QMenu menu;
    const bool fav = isFavTag(tag);
    QAction *favAct = menu.addAction(
        UiIcons::icon(QStringLiteral("star")),
        fav ? tr("Remove from favourite tags")
            : tr("Add to favourite tags"));
    connect(favAct, &QAction::triggered, this,
            [this, tag] { toggleFavTag(tag); });
    menu.addSeparator();
    QAction *addAct = menu.addAction(
        UiIcons::icon(QStringLiteral("search")), tr("Add to search"));
    connect(addAct, &QAction::triggered, this,
            [this, tag] { addTagToSearch(tag); });
    QMenu *newTab = menu.addMenu(
        UiIcons::icon(QStringLiteral("search")), tr("Search in new tab"));
    // One entry per configured booru: opens a fresh browse tab limited to
    // that site with the tag already filled in.
    for (const BooruSite &site : m_settings.boorus) {
        if (!site.enabled || site.key.isEmpty())
            continue;
        const QString label =
            site.label.isEmpty() ? site.key : site.label;
        QAction *a = newTab->addAction(label);
        connect(a, &QAction::triggered, this, [this, key = site.key, tag] {
            addRemoteTab({key}, {tag});
        });
    }
    if (newTab->isEmpty())
        newTab->setEnabled(false);
    QMenu *categorize = menu.addMenu(
        UiIcons::icon(QStringLiteral("tag")), tr("Categorize tag as"));
    const QList<QPair<QString, QString>> buckets = {
        {tr("Artist"), QStringLiteral("artist")},
        {tr("Character"), QStringLiteral("character")},
        {tr("Copyright"), QStringLiteral("copyright")},
        {tr("Meta"), QStringLiteral("meta")},
        {tr("General"), QStringLiteral("general")}};
    for (const auto &[label, key] : buckets) {
        QAction *a = categorize->addAction(label);
        connect(a, &QAction::triggered, this,
                [this, tag, key] { categorizeTagManually(tag, key); });
    }
    menu.exec(globalPos);
}

