#pragma once

#include "flowlayout.h"
#include "favdb.h"
#include "genaistore.h"
#include "hydrusstore.h"
#include "index.h"
#include "remotesource.h"
#include "settings.h"
#include "sidecarintegrity.h"
#include "sidecarrefresh.h"
#include "faviconcache.h"
#include "straydialog.h"
#include "tagcountcache.h"
#include "tagsuggest.h"

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHash>
#include <QImage>
#include <QListView>
#include <QMainWindow>
#include <QPointer>
#include <QPixmap>
#include <QProgressBar>
#include <QSharedPointer>
#include <QStandardItemModel>
#include <QStringList>
#include <QStyledItemDelegate>
#include <QVector>

#include <functional>
#include <memory>
#include <atomic>

class QComboBox;
class QDialog;
class QCompleter;
class QDrag;
class QDragEnterEvent;
class QDropEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressDialog;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QStringListModel;
class QStandardItemModel;
class QSplitter;
class QTimer;
class GridLoadingOverlay;
class LosnImportDialog;
class TagTypeFetcher;
class MarqueeTabBar;
class RemoteSource;
class PostRefresher;
struct SiteCreds;
class DownloadManager;
class WebEngineDownloadBackend;
class ImageCache;
class GalleryDlRunner;
class GalleryDlDialog;
class QUrl;
class ShareCatalog;
class ShareServer;
class Scanner;
struct ShareOptions;
struct ShareItem;

namespace Hydrus {
class Client;
}
class HydrusFetch;

std::pair<QString, qint64> favIdentity(const Post &p);
// Cross-view post identity tokens: canonical local path, normalized post
// URL, content md5, and site-qualified post id. Used to keep Favourites
// and Downloads rows/metadata in sync even when their DB links drifted.
QStringList postSyncKeys(const Post &post);
QString favVetoKey(const QString &site, qint64 pid);
extern const QString kSrcDownloads;
extern const QString kSrcFavourites;
QString viewerKeyFor(const Post &post);
// Map a raw API object through the engine that owns the refresh target.
Post remapFresh(const QJsonObject &raw, const RefreshTarget &t);
bool isVirtualSource(const QString &key);
// Browse tabs are booru-only: drops Favourites/Downloads virtual sources
// from a site list (multibooru real sites are kept).
QStringList realBooruSites(const QStringList &sites);
bool blacklisted(const Post &p, const QSet<QString> &banned);
void splitIncExc(const QStringList &tokens, QStringList &inc, QStringList &exc);
bool matchesTokens(const Post &p, const QStringList &inc, const QStringList &exc);
bool isRatingToken(const QString &tok);
constexpr int kBoxW = 184;
bool groupsMatch(const Post &p, const QList<QStringList> &groups);
QString dedupeKeyFor(const Post &post);

// One tab = one session: a local archive or a remote multi-booru search.
// UI widgets are shared; switching tabs saves/restores this state.
struct BrowserTab {
    QString title;
    bool isRemote = false;
    bool isFavourites = false;
    // Hydrus tab: a local, isolated library (hydrus.db + hydrus media
    // folder), never a booru session and never the main favourites DB.
    bool isHydrus = false;
    bool hydrusOnlyMissing = false; // "Not on Hydrus" grid filter
    // GenAI tab: isolated local AI-generated image library (genai.db +
    // its own media folder), never a booru session and never Hydrus.
    bool isGenAi = false;
    bool genaiOnlyNoMeta = false; // "No metadata" grid filter
    QString root;              // local
    QStringList sites;         // remote site keys
    QStringList activeTags;
    QSet<QString> droppedDefaults; // entry defaultTags disabled via pill x
    QString searchQuery;
    QString rating = QStringLiteral("all");
    QString category;
    // Favourites, Downloads and local tabs default to arrival order;
    // browse tabs send no sort (the API's native newest-first order).
    QString sort = QStringLiteral("added");
    // Downloads-only media filter (file-extension based: all/images/gifs/
    // animated/videos). Other tabs ignore it and keep the combo hidden.
    QString mediaFilter = QStringLiteral("all");
    int page = 1;              // remote (highest loaded)
    QVector<Post> localPosts;  // local index cache (+ favourites list)
    // Favourites list decoded (even empty): stops an empty DB from
    // scheduling the async load over and over.
    bool favouritesLoaded = false;
    QVector<Post> browseMerged; // remote fetched (unfiltered)
    // Query the cached rows were fetched with. Tag/rating/sort filtering
    // is server-side, so a changed filter set must refetch instead of
    // reusing rows that answer the old query.
    QString browseFilterKey;
    QString viewerKey; // open post identity (site#id or file); empty = grid
    int scrollRow = -1; // first visible grid row (restored on tab/session)
};
class ThumbLoader;
class VideoThumbGrabber;
class ViewerPage;
class WelcomePage;

// Per-card thumbnail progress shown on black cards: queued (waiting for
// a pool thread) or downloading (byte progress; percent < 0 when the
// server sends no Content-Length).
struct ThumbLoadState {
    enum Phase { Idle = 0, Queued = 1, Downloading = 2 };
    int phase = Idle;
    int percent = -1;
};

// Grid delegate: uniform-aspect thumbnail + one info card per entry
// ([G] +12 #11984812) + filename line.
class GalleryDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit GalleryDelegate(QObject *parent = nullptr);
    void setAspect(int num, int den);
    void setBoxW(int w) { m_boxW = qBound(96, w, 384); }
    int boxW() const { return m_boxW; }
    void setCardRadius(int r) { m_cardRadius = qBound(0, r, 32); }
    // Brick-staggered rows: odd columns paint half a card lower.
    void setStaggered(bool on) { m_staggered = on; }
    bool staggered() const { return m_staggered; }
    // Live load state (owned by MainWindow) + animation angle for the
    // muted spinner/indeterminate bar over a not-yet-painted card.
    void setLoadStates(const QHash<QString, ThumbLoadState> *states) {
        m_loadStates = states;
    }
    void setSpinAngle(int deg) { m_spinAngle = deg; }
    // Mature-content spoiler. `revealed` is owned by MainWindow and keyed
    // by the model's stable card key (UserRole+4).
    void setSpoiler(bool enabled, bool generalOn, bool sensitiveOn,
                    bool questionableOn, bool explicitOn, qreal blur, int dim,
                    bool animate, const QSet<QString> *revealed);
    void startSpoilerAnimation(const QString &key, bool blurred,
                               bool instant = false);
    void clearSpoilerAnimation();
    // Geometry of the filename line under the info card, in viewport
    // coordinates for one item (same math as paint; used for the hover
    // tooltip that shows the untruncated name).
    QRect fileNameRect(const QStyleOptionViewItem &option) const;
    QRect paintRect(const QStyleOptionViewItem &option) const;
    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option,
                   const QModelIndex &index) const override;

signals:
    void spoilerRepaintRequested();

private:
    struct SpoilerAnim {
        qreal from = 0;
        qreal to = 0;
        QElapsedTimer clock;
    };
    void tickSpoiler();
    int m_num = 1;
    int m_den = 1;
    int m_boxW = 184; // default grid width (kBoxW in mainwindow.cpp)
    int m_cardRadius = 6;
    bool m_staggered = false;
    const QHash<QString, ThumbLoadState> *m_loadStates = nullptr;
    int m_spinAngle = 0;
    bool m_blurEnabled = false;
    bool m_blurGeneral = false;
    bool m_blurSensitive = false;
    bool m_blurQuestionable = false;
    bool m_blurExplicit = true;
    qreal m_blurRadius = 14.0;
    int m_blurDim = 102;
    bool m_blurAnimate = true;
    const QSet<QString> *m_revealed = nullptr;
    QHash<QString, qreal> m_blurProgress; // 1 = fully blurred
    QHash<QString, SpoilerAnim> m_blurAnims;
    mutable QHash<QString, QPixmap> m_blurCache;
    QTimer *m_spoilerTimer = nullptr;
};

// Grid with drag-out: drag thumbnails to other applications as file URLs.
class GridView : public QListView {
    Q_OBJECT
public:
    explicit GridView(QWidget *parent = nullptr);
    void refreshLayout() { scheduleDelayedItemsLayout(); }
    void setScrollRows(double r) { m_scrollRows = qBound(0.1, r, 3.0); }
    int rowPitch() const; // visual row height in px (item + spacing)

signals:
    void viewportResized();
    // Ctrl+A on the grid: local paged sources select the full logical
    // list, not only the rows currently mounted in the model.
    void selectAllRequested();
    // Wheel past an edge: load the next/previous local page (the window
    // keeps the model size stable, so the scrollbar value cannot change).
    void scrolledPastTop();
    void scrolledPastBottom();
    // Spoiler interaction: hover reveals in hover mode; the click guard
    // lets MainWindow consume the first click when click-to-reveal is on.
    void spoilerHovered(const QModelIndex &index);
    void spoilerClicked(const QModelIndex &index, bool *consumed);
    void spoilerClearRequested();

protected:
    void startDrag(Qt::DropActions supportedActions) override;
    void mousePressEvent(QMouseEvent *e) override;
    bool viewportEvent(QEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override; // Space toggles selection
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;

signals:
    // Local files/folders dropped on the grid (Hydrus tab import).
    void localPathsDropped(const QStringList &paths);

private:
    double m_scrollRows = 0.5; // grid rows per wheel notch (0.1-3.0)
    double m_wheelPxAccum = 0.0; // fractional scroll carried across events
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const QString &root, bool rootExplicit = true,
                        QWidget *parent = nullptr);

    // Sequential gallery-dl batch state (one flight per pasted URL so
    // every file attributes to the page it came from). Chain-shared, no
    // cycles: the finished handler either recurses or lets it drop.
    struct GalleryChain {
        QString binary;
        QString dest;
        QStringList all;
        QStringList pending;
        GalleryDlRunner *runner = nullptr;
        GalleryDlDialog *dlg = nullptr;
        int files = 0;
        int sidecars = 0;
        QStringList errors;
        bool cancelled = false;
    };

    // One sequential Hydrus hash lookup (import verification or refresh).
    struct HydrusLookupJob {
        QString sha256;
        bool promptMissing = false; // import fallback to manual tags
        bool refresh = false;       // update an existing row
        bool force = false;         // include manual-override rows
    };

protected:
    void closeEvent(QCloseEvent *e) override;
    void changeEvent(QEvent *e) override;
    bool eventFilter(QObject *o, QEvent *e) override;

private slots:
    void openFolder();
    void openPath(const QString &path);
    void showWelcome();
    void openPreferences();
    void applyPreferences(const AppSettings &app);
    void offerRestartForLanguage(const QString &previous);
    void showAbout();
    void showStatistics(); // Info menu: library/cache/tag stats popup
    void runClassifyPopup();
    void reload();
    void relinkFavourites(); // match unlinked favs to files on disk
    // Launch hygiene for the download root: orphan sidecars prompt
    // Redownload / Delete / Keep; media with no sidecar gets one rebuilt.
    void checkDownloadFolderSidecars();
    void offerOrphanSidecars(
        const QList<SidecarIntegrity::OrphanSidecar> &orphans);
    void rebuildMissingSidecars(
        const QList<SidecarIntegrity::MissingSidecar> &missing);
    // Manual re-pull of favourited files deleted outside the app
    // (File menu; moves already healed by relinkFavourites). No schema
    // needed: local_path is the was-downloaded flag, the fav row the
    // isFavourite.
    void redownloadMissingFiles();
    void onClassifyProgress(int done, int total);
    bool classifyUiTick(int done, int total); // progress UI throttle
    // Waterfall: streaming verdicts land here, accumulate, and flush to
    // the sidebar on a throttle timer (see m_partialTimer).
    void onClassifyPartial(const QHash<QString, QString> &buckets);
    void onBrowseClassifyPartial(const QHash<QString, QString> &buckets);
    void flushClassifyPartials();
    void onClassifyFinished(const QHash<QString, QString> &buckets);
    void onManualFetchDone(const QHash<QString, QString> &buckets);
    // (re)run for popup target + tag verdict DB. force skips cached
    // verdicts (the "Update tag categories now" button promises that).
    void startManualClassify(bool force = false);
    void applyManualBuckets(BrowserTab *t, const QHash<QString, QString> &buckets,
                            bool autoVerdicts);
    // Local (offline) Hydrus namespace dictionary: stripped tag -> bucket.
    QHash<QString, QString> hydrusNamespaceBuckets();
    QHash<QString, QString> hydrusBucketsFor(const QSet<QString> &tags);
    // Push the configured backend into both fetchers (startup + prefs).
    void applyClassifySettings();
    // Right-click "Categorize tag as…": a manual override, no network.
    void categorizeTagManually(const QString &tag, const QString &bucket);
    void persistFavBuckets(const QVector<Post> &posts); // tag splits -> favdb
    void maybeClassifyBrowse(BrowserTab *t);
    // Re-push classified posts into the open viewer (its snapshot is a
    // copy; without this a post opened while the batch ran stayed general).
    void refreshViewerTags(const BrowserTab *t);
    void onBrowseClassifyFinished(const QHash<QString, QString> &buckets);
    void onTabChanged(int index);
    void onTabClosed(int index);
    void closeCurrentTab();   // Ctrl+W
    void openDefaultTab();    // Ctrl+T: default source (boorus/local/Hydrus)
    void reopenClosedTab();   // Ctrl+Shift+T (LIFO closed-tab stack)
    void downloadCurrentOrSelection(); // Ctrl+D
    void focusOmniBar();      // Ctrl+L (leaves the viewer first)
    void openCurrentPostInBrowser();    // Ctrl+O
    void openCurrentPostExternally();   // Ctrl+Shift+O
    void showKeyboardHelp();  // F1 / Help menu
    void showViewerTagMenu(const QString &tag, const QPoint &globalPos);
    void onTabMoved(int from, int to); // drag-reorder: keep m_tabs parallel
    void saveTabs();   // persist open tabs (coalesced; for switches/edits)
    void saveTabsNow(); // same, but synchronous (tab add/close/move: no crash window)
    void stageTabs();  // in-memory snapshot; the ini write is coalesced
    void flushSavedTabs(); // immediate settings.ini write (quit/restart)
    // Skeleton-first activation: activateTab paints the switch now,
    // finishActivateTab rebuilds content on the next event-loop turn.
    void finishActivateTab(int tabIdx);
    // Drop the activation veil once content lands. `owner` is the tab the
    // finishing work belongs to: a stale scan/search from a tab the user
    // already left must not clear the new tab's busy state.
    void hideTabLoading(const BrowserTab *owner);
    bool restoreTabs(); // "last session" startup; false when nothing saved
    void clearStatusProbe(); // drop the clickable error diagnostics
    void setStatusProbe(const QString &title, const QString &text);
    void onSitesChanged();
    void syncSitesMenu();
    void rebuildSitesMenu(); // configured boorus changed (prefs)
    // Open the default-deny network gate once, after the first explicit
    // browse/download/hydrus action, then start the opportunistic work
    // (site icons, Chromium profile) that stayed idle on a fresh profile.
    void allowNetwork();
    void ensureWebBackend();
    void prefetchFavicons(); // queue site icons after registry changes
    void refreshFavicons();  // drop cached icons and fetch them again
    void showPlusMenu();     // + button: home, specials, booru picker
    void updateDownloadSidecars(); // refresh every downloaded sidecar
    // Bulk refresh worker for an explicit site scope (progress + rescan).
    void runSidecarJobs(const QString &dest, const QSet<QString> &scope,
                        QList<SidecarRefresh::Job> jobs);
    void applyBooruCreds();  // classifier + notes fetchers follow the registry
    void loadNextPage();
    void onViewerPastEnd();
    // Fav/dl paging: `m_allPosts` is the full filtered list; `m_current`
    // holds the page window mounted in the model.
    bool localPagingEnabled() const;
    void presentLocalPage(QVector<Post> all);
    // `force` skips the scroll cooldown: viewer stepping must never be
    // told "no more posts" just because the wheel loaded a page <250 ms
    // ago.
    void appendLocalPage(bool force = false);
    void prependLocalPage();
    void updateLocalPageLabel();
    QVector<Post> selectedPosts() const; // logical Ctrl+A included
    void selectAllPosts();
    void onRemoteFinished();
    void toggleFavourite(const Post &post);
    void openFavTab();
    void openLastPlace(); // home resume button: restore the last session
    void startFreshSession(); // close every tab, forget the session, go home
    QString describeLastPlace() const; // short label for the resume button
    void updateHomeButtons(); // home quick actions follow Preferences
    void applySpoilerSettings();
    void applyViewerSidebarVisibility();
    bool spoilerRating(const QString &rating) const;
    bool spoilerPointerOnPost() const;
    void revealGridSpoiler(const QModelIndex &index);
    void blurGridSpoilers(bool instant = false);
    void expireGridSpoilerTrail();
    void refreshFavTabs(); // re-list the DB into every open fav tab
    // Auto-refresh visible/cached views after a file was deleted from disk.
    void refreshAfterDelete(const QStringList &removedFiles);
    // In-place unfavourite: drop these DB identities from every open
    // favourites tab and remove the visible rows without a grid refill.
    void removeFavRows(const QSet<QString> &removedKeys);
    // Download links (site, id) -> local_path, inverted: local scanned
    // posts carry ("local", file-hash) identities that never match their
    // ("Site", id) favourite rows, so grid fav/delete actions resolve by
    // canonical path instead of identity alone.
    QHash<QString, QList<QPair<QString, qint64>>> favKeysByPath(
        const QHash<QPair<QString, qint64>, QString> &recorded) const;
    // Every DB identity a grid post answers to: its own, plus the
    // recorded download links behind its path.
    QList<QPair<QString, qint64>>
    favKeysFor(const Post &p,
               const QHash<QString, QList<QPair<QString, qint64>>> &byPath) const;
    // A grid post counts as favourited when any of its identities has a
    // row (covers Downloads cards behind ("Site", id) rows).
    bool isFavMarked(const Post &p,
                     const QHash<QPair<QString, qint64>, QString> &favLocal,
                     const QHash<QString, QList<QPair<QString, qint64>>> &byPath) const;
    // Recompute the current tab's favourite/download marks in place (bulk
    // fav/unfav must not wait for the next refill) and refresh the viewer
    // badges.
    void repaintFavMarks();
    // Viewer-fetched notes/comments OR into the grid pills in place.
    void onMetaMarksChanged(const QString &siteKey, qint64 postId,
                            bool hasComments, bool hasNotes);
    void showGridMenu(const QPoint &pos); // right-click actions on posts
    void showTabContextMenu(int tabBarIndex, const QPoint &globalPos);
    void duplicateTab(int tabIdx);
    void addRatingOverrideMenu(QMenu *menu, const QVector<Post> &targets);
    void setPostRatingOverride(const QVector<Post> &targets,
                               const QString &rating);
    QString maybeDeleteUnfavFile(const Post &post); // unfav-deletes-file option
    void importLosnBackup();
    void exportLibraryCsv(); // File menu: favourites + downloads -> CSV
    void importLibraryCsv(); // File menu: restore a CSV backup
    void launchImportDialog(LosnImportDialog *dlg); // shared post-launch wiring
    void exportSettingsBackup(); // File menu: settings+favs -> JSON file
    void importSettingsBackup(); // File menu: merge a JSON backup back in
    void openStrayDialog();
    void setAsMascot(const Post &post); // home mascot from a grid file
    void runGalleryDl(const QStringList &urls);
    void startGalleryFlight(QSharedPointer<GalleryChain> chain);
    void importStrayFiles(const QStringList &paths);
    // Files/folders dropped anywhere on the window: ask stray vs Hydrus,
    // warn on audio/binary, then import.
    void handleDroppedLocalPaths(const QStringList &paths);
    void editStrayTags(const Post &post);
    void applyStrayTagEdits(const QVector<StrayTagEdit> &edits);
    // Push freshly written sidecar tags into every in-memory row (index,
    // tabs, favourites DB links) and refresh the UI/classifier.
    void applyStrayTagUpdates(
        const QVector<QPair<QString, QJsonObject>> &written);
    void refreshPost(const Post &post);
    QString refreshReason(const Post &post);
    void onRefreshDone(qint64 reqId, const QJsonObject &raw);
    void onRefreshFailed(qint64 reqId, const QString &error);
    // Per-post tag override actions (grid/viewer context menu, bulk-safe).
    QString localMediaForPost(const Post &post);
    void overrideTagsFromHydrus(const QVector<Post> &targets);
    void redownloadTagsFromBooru(const QVector<Post> &targets);
    bool postHasHydrusOverrideTarget(const Post &post, bool *readOnly = nullptr);
    bool postHasBooruRefreshTarget(const Post &post, bool *readOnly = nullptr);
    void loadStylesheet();
    void applyFilter();
    void onSearchEdited(const QString &text);
    void onRemoteSuggest(const QString &siteKey, const QString &prefix,
                         QVector<TagSuggestion> suggestions);
    void onLocalSuggest(const QString &siteKey, const QString &prefix,
                        QVector<TagSuggestion> suggestions);
    void applySuggestions(const QString &siteKey, const QString &prefix,
                          QVector<TagSuggestion> suggestions, bool learn);
    // Site whose tag API drives this tab's suggestions (first configured
    // entry with a URL, else the last one).
    const BooruSite *suggestionSite();
    void fillSuggestModel(const QStringList &tags, const QStringList &buckets,
                          const QVector<int> &counts = {});
    // Empty omnibar: the popup becomes the favourite-tag picker (ranked by
    // post count, no network).
    void showFavSuggestions();
    // Mouse pick: append the tag as a query token, keep the popup open.
    void acceptSuggestion(const QString &tag);
    // Seed the persistent tag cache with the archive vocabulary.
    void syncTagCacheFromIndex();
    void onFaviconReady(const QString &key, QIcon icon);
    void onSearchReturn();
    // Append committed query tokens as pills: negated tokens flip the
    // matching positive pill, repeats are ignored.
    void mergeActiveTags(const QStringList &tokens);
    void onCompleterActivated(const QString &text);
    // Tag highlighted with Up/Down in the suggestion popup. Empty when
    // none. Exact matches for the typed token are valid suggestions when
    // they come from our model (e.g. order:score); only a synthetic
    // QCompleter prefix row is skipped.
    QString highlightedSuggestion() const;
    bool suggestionAllowed(const QString &text) const;
    void removeQueryGroup(int gi); // drop one OR-group card, keep the rest
    static QString canonicalQuery(const QStringList &andTokens,
                                  const QList<QStringList> &groups);
    void onRatingChanged();
    void onCategoryChanged();
    void onMediaChanged();
    // Media-kind box follows the committed filetype: tags (single-select
    // shortcut like the rating box): exact token match selects, else All.
    void syncMediaBox();
    void normalizeTypedFiletype();
    void onTagClicked();
    void onTagContextMenu(const QPoint &pos); // sidebar right-click: fav toggle
    // Starred tags (lowercased) for suggestion priority + tag menus.
    QSet<QString> favTagSet() const;
    bool isFavTag(const QString &tag) const;
    void toggleFavTag(const QString &tag);
    // HyBooru summaries carry no tags: hydrate the loaded page in the
    // background so the sidebar fills like every other engine.
    void scheduleHybooruHydration();
    void pumpHybooruHydration(); // omnibar suggestions: click adds to search
    void onGridActivated(const QModelIndex &index);
    void onThumbnailReady(const QString &key, const QImage &image);
    void onThumbQueued(const QString &key);
    void onThumbStarted(const QString &key);
    void onThumbProgress(const QString &key, qint64 received, qint64 total);
    void onThumbFailed(const QString &key);
    // Repaint only the visible cards in m_thumbLoad (spinner/progress).
    void updateThumbLoadPaint();
    void syncThumbSpinTimer();
    // A grid thumbnail hit a challenge wall: register the media wall and
    // start one capture pass per site (not one dialog per black card).
    void onThumbWall(const QString &siteKey, const QString &url);
    void onScanFinished(const QString &scannedRoot,
                        const QVector<Post> &scanned);
    void onScanProgress(int n, int total);
    void onCacheStats(int hits, int misses);
    void requestVisibleThumbs();
    // Visible model rows via item geometry (indexAt misses IconMode
    // margins/ragged edges). Drives thumb requests + pixmap windowing.
    void visibleRowRange(int &lo, int &hi) const;
    void backToGrid(bool keepViewerState = false);
    // Fullscreen post view: shell chrome + viewer toolbar hide, media fills.
    void toggleViewerFullscreen();
    void setViewerFullscreen(bool on);
    bool viewerFullscreen() const { return m_viewerFullscreen; }
    // Right-click menu for one post (grid card or media surface).
    void showViewerContextMenu(const Post &post, const QPoint &globalPos);
    // Metadata sidecar for a post (local media, downloaded favourite) or
    // empty when only the in-memory API object exists.
    QString postJsonSidecar(const Post &post);
    // Summary + raw JSON dialog (grid/viewer context menu).
    void showPostMetadata(const Post &post);
    // Right-click "Hydrus tags…": read-only tag view for any post with a
    // local file (SHA-256) or a booru md5; never edits Hydrus.
    void showHydrusTags(const Post &post);
    // ── Hydrus tab ─────────────────────────────────────────────
    void openHydrusTab();
    bool isHydrusTab();
    bool ensureHydrusDb();
    void loadHydrusTab(BrowserTab *t);
    void rebuildHydrusSidebar();
    void applyHydrusFilter();
    void showHydrusImportMenu();
    void importHydrusFiles();
    void importHydrusFolder();
    void importHydrusUrls();
    // Stage + copy into the hydrus media folder, then look tags up.
    void importHydrusPaths(const QStringList &paths, const QString &source,
                           bool allowUnusual = false);
    void startHydrusLookups(const QList<HydrusLookupJob> &jobs);
    void nextHydrusLookup();
    // Store one fetched tag set (after optional hydd count masking),
    // respecting the force-refresh preview.
    void applyHydrusFetched(const QStringList &tags);
    void finishHydrusLookups();
    // Files already in the media folder but absent from hydrus.db.
    void maybeScanHydrusOrphans(bool force = false);
    void showHydrusGridMenu(const QPoint &pos);
    void showHydrusViewerMenu(const Post &post, const QPoint &globalPos);
    // Delete Box's Hydrus media copy + hydrus.db row (never the Hydrus
    // client's own library, which stays read-only).
    void deleteHydrusPosts(const QVector<Post> &posts);
    void editHydrusTags(const QVector<Post> &posts);
    void refreshHydrusTags(const QVector<Post> &posts, bool force);
    HydrusStore::Record hydrusRecordFor(const Post &p) const;
    void showHydrusSuggestions(const QString &prefix);
    void setHydrusMissingOnly(bool on);
    void startNextHydrusGallery();
    void finishHydrusGallery();
    // ── GenAI tab ──────────────────────────────────────────────
    void openGenAiTab();
    bool isGenAiTab();
    bool ensureGenAiDb();
    void loadGenAiTab(BrowserTab *t);
    void rebuildGenAiSidebar();
    void applyGenAiFilter();
    void showGenAiImportMenu();
    void importGenAiFiles();
    void importGenAiFolder();
    void importGenAiPaths(const QStringList &paths, const QString &source);
    void classifyGenAiStaged();
    void applyGenAiBucketsAndReview(const QHash<QString, QString> &buckets);
    void onGenAiClassifyFinished(const QHash<QString, QString> &buckets);
    void startGenAiReview();
    void commitGenAiApproved();
    void finishGenAiImport();
    void maybeScanGenAiOrphans(bool force = false);
    void showGenAiGridMenu(const QPoint &pos);
    void showGenAiViewerMenu(const Post &post, const QPoint &globalPos);
    void deleteGenAiPosts(const QVector<Post> &posts);
    void editGenAiTags(const QVector<Post> &posts);
    void refreshGenAiMetadata(const QVector<Post> &posts);
    GenAiStore::Record genAiRecordFor(const Post &p) const;
    void showGenAiSuggestions(const QString &prefix);
    void setGenAiNoMetaOnly(bool on);
    void showGenAiMetadata(const Post &post);
    void recategorizeGenAiTag(const QString &tag, const QString &bucket);
    GenAiTags::Vocabulary genAiVocabulary();
    GenAiTags::Options genAiTagOptions() const;
    QHash<QString, QString> genAiCachedBuckets(const QStringList &tags);
    GenAiTags::TagSet genAiExtractTags(const GenAi::Metadata &metadata,
                                       const GenAiTags::Vocabulary &vocab);
    QString genAiSummary(const GenAi::Metadata &m) const;
    // ── LAN sharing ────────────────────────────────────────────
    void openShareDialog(); // LIVE badge: keep the remembered mode
    void openShareDialogApiOnly(); // Tools: Danbooru API only
    void openShareDialogWeb(); // Tools: browser gallery + API
    void showShareAddresses(); // post-start URL picker
    // ── Duplicate media ────────────────────────────────────────
    void openDedupDialog();
    void onDedupFilesDeleted(const QStringList &paths,
                             const QStringList &archiveRoots);

private:
    void startScan(const QString &root);
    void cancelScan(); // stop any running archive scan (quit, rescan)
    bool maybeClassify(bool force = false); // true when a fetch started
    void applyThemeFromSettings();
    void setAspect(int num, int den);
    void setBoxW(int w); // grid post size from the size slider
    // ── LAN sharing (private helpers, not moc slots) ───────────
    void openShareDialogWithMode(bool webUi);
    void startShareBuild(const ShareOptions &opts);
    void finishShareBuild(const std::shared_ptr<ShareCatalog> &catalog,
                          const ShareOptions &opts);
    void stopShareServer();
    void updateShareStatus();
    void resolveShareMedia(
        const ShareItem &item,
        std::function<void(const QString &localPath, const QUrl &remoteUrl,
                           const QString &error)> done);
    void rebuildSidebar();
    // Tabs
    void saveCurrentTab();
    void activateTab(int tabIdx);
    void addLocalTab(const QString &root);
    void addRemoteTab(const QStringList &sites, const QStringList &tags);
    // Dedicated Downloads tab (one virtual source). Favourites/Hydrus/local
    // have their own creators; browse tabs are booru-only, multibooru
    // allowed. Mixing these sources is not supported.
    void openDownloadsTab();
    void updateTabTitle(int tabIdx);
    void updateDots(); // · separators only between two shown strings
    // User-visible site names for keys (custom boorus show their label,
    // never the "newbooru" slug). Virtual sources included.
    QStringList siteDisplayNames(const QStringList &sites) const;
    // Browse
    bool isBrowse() const;
    // True for tabs backed by the download folder: the local `Browse
    // Downloads` tab and browse tabs whose sources include the virtual
    // `Downloads` entry.
    bool isDownloadsTab();
    BrowserTab *currentTab();
    // Identity of the server-side query behind a browse tab's cached rows.
    QString browseFilterKeyFor(const BrowserTab *t) const;
    void doBrowseSearch(bool append = false);
    // Virtual sources (Downloads/Favourites) list a whole folder or DB:
    // collect the rows off the UI thread so the loading veil keeps
    // animating instead of freezing on the scan.
    void startVirtualSearch(BrowserTab *t, const QString &key);
    void startFavouritesLoad(BrowserTab *t);
    // Let the busy veil animate while a long local filter/sidebar pass
    // runs on the UI thread (timers + paints only, never user input).
    void pumpBusyUi();
    void pumpSiteSearch(const QString &key); // next queued OR-alternative
    // Captcha/PoW wall menu for wall-blocked sites: solve in the capture
    // browser, or drop the booru (deselect in multibooru, close tab solo).
    void showWallMenu(const QStringList &wallSites);
    void solveWallInBrowser(const QString &siteKey,
                                const QString &wallKind = {},
                                const QUrl &startUrl = {});
    // Start page for the solve browser: the failing request URL when the
    // wall was observed, else a media-wall file URL, else empty (homepage).
    QUrl wallStartUrl(const QString &siteKey) const;
    void dropWallSites(const QStringList &siteKeys);
    void applyBrowseFilter();
    void sortPosts(QVector<Post> &posts, const QString &sort);
    void fillModel();
    void rebuildBrowseSidebar();
    // Fill in missing booru post URLs on scanned downloads (site + id ->
    // post page), except strays. Runs on the UI thread after each scan.
    void healLocalPosts(QVector<Post> &posts);
    // Favourite rows: replace a page written by an old CDN-folder bug with
    // the canonical page of the resolved entry (Nuuru label -> soybooru).
    void healFavOrigins(QVector<Post> &posts);
    // True when the media actually exists under the download folder:
    // local posts by path, remote posts by content md5 (or the planned
    // host-folder filename when the post has no hash). Purely filesystem
    // based, so stale DB local_paths never fake or hide a download badge.
    bool isPostDownloaded(const Post &post);
    // Download-folder scan backing isPostDownloaded(): md5 stems and
    // complete file stems. Rescans when the folder's mtime changes or
    // invalidateDownloadIndex() says so.
    struct DownloadedIndex {
        QSet<QString> md5s;
        QSet<QString> stems;
        QHash<QString, QString> md5Paths;
        QHash<QString, QString> stemPaths;
        QString root;
        qint64 stamp = -1;
    };
    const DownloadedIndex &downloadDiskIndex();
    void invalidateDownloadIndex() { m_dlIndex.stamp = -1; }
    // Refresh the viewer AI/favourite/downloaded marks for its current
    // post (call after fav/download changes while the viewer is open).
    void updateViewerBadges();
    // Re-point an open viewer at the rebuilt grid (see fillModel).
    void syncViewerToGrid();
    void setBrowseUi(bool browse);
    RemoteSource *sourceFor(const QString &key);
    struct SiteCreds credsFor(const QString &key) const;
    // confirmBulk=false for callers that already asked (e.g. redownload
    // missing files); every multi-post request otherwise gets a warning.
    void downloadPosts(const QVector<Post> &posts, bool confirmBulk = true);
    void addTagToSearch(const QString &tag); // viewer tag click/menu
    void searchVariants(const Post &post); // parent/child family search
    void downloadSelected();
    // Keyboard targets: viewer post when open, else the grid selection,
    // else the current grid row (empty when nothing is available).
    QVector<Post> keyboardTargets() const;
    // Files for a menu action: local copies straight from disk, remote
    // rows fetched into the shared temp folder (TempMedia) first.
    void copyPostFilesToClipboard(const QVector<Post> &posts);
    void showDlDialog();
    // Quit/startup download guards: warn before dropping a batch, and
    // offer to continue a journal left by a previous session.
    void showDownloadQuitPrompt();
    void maybeResumeDownloads();
    void updateDownloadButton();
    void rebuildCombos();
    // Sidebar section fill: entries render in the section's bucket colour
    // (same palette as the filter pills and the suggest popup).
    void rebuildTagTab(QListWidget *list, const QVector<QPair<QString, int>> &entries,
                       const QString &bucket,
                       const QString &sourceCategory = QString());
    void commitSearch();
    void commitFilter();
    // Typed rating:/safety: tags own the filter (the rating box is only a
    // shortcut): a committed typed token clears the box to "All" so the
    // two can never AND each other into an empty grid.
    void normalizeTypedRating();
    void saveTabState();
    void updateResultLabel();
    // Sort-box enablement follows the tab: order-preserving sorts are
    // always on; the rest need every tab site to translate them
    // server-side (else infinite scroll re-sorts on every append).
    void updateSortBox();
    void showViewer(int row);
    bool m_viewerFullscreen = false;
    Qt::WindowStates m_preFullscreenState = Qt::WindowNoState;
    bool m_preFullscreenMaximized = false;
    // Set while a fullscreen exit is restoring a maximized window. KWin
    // answers the unfullscreen by restoring the last normal geometry and
    // dropping the maximize flag, so the request has to be repeated once
    // the compositor's configure has landed (changeEvent).
    bool m_pendingFullscreenMaximize = false;

    QString m_root;
    Index m_index;
    QVector<Post> m_current; // rows mounted in the model (a page window
                             // for local paged lists, the full list otherwise)
    // Fav/dl paging: full filtered vector and mounted window state.
    QVector<Post> m_allPosts;
    int m_localWindowStart = 0;
    int m_localWindowEnd = 0;
    qint64 m_lastLocalPageMs = 0;
    bool m_selectAllLogical = false;
    static constexpr int kLocalPageSize = 120;
    static constexpr int kLocalMaxMounted = kLocalPageSize * 4;
    AppSettings m_settings;

    QStringList m_activeTags;
    QString m_searchQuery;
    QString m_rating = QStringLiteral("all");
    QString m_category;
    QString m_sort = QStringLiteral("added");
    int m_requestedBoxW = 184; // user-requested size (pre-snap)
    void applyGridSnap();      // fill the viewport when gridSnap is on
    int m_aspectNum = 1;
    int m_aspectDen = 1;

    // UI
    QWidget *m_omniBar = nullptr; // search row: hidden in post view
    QLineEdit *m_searchEdit = nullptr;
    QCompleter *m_completer = nullptr;
    QStandardItemModel *m_completeModel = nullptr; // DisplayRole tag, UserRole bucket
    // Row pressed inside the suggestion popup. A click on the omnibar can
    // have its RELEASE grabbed by the just-shown popup (row 0 sat under
    // the cursor), committing the top tag without the user clicking it.
    // Selection requires press+release on the same row.
    int m_suggestionPressRow = -1;
    // One Enter arrives twice when the completer popup is open (the
    // completer re-fills the box with the raw prefix after the accepted
    // suggestion). The duplicate is swallowed.
    bool m_suppressNextReturn = false;
    // Row highlighted with Up/Down in the suggestion popup (QCompleter's
    // own current index is not always mirrored into the view). -1 = none.
    int m_suggestionRow = -1;
    TagSuggester *m_suggester = nullptr;
    // Persistent tag vocabulary (tag + bucket + post count) learned from
    // tag-API answers: instant, popularity-ranked omnibar answers.
    TagCountCache m_tagCache;
    FaviconCache *m_favicons = nullptr;
    // One icon per site, side by side (titled tabs show the query text,
    // untagged tabs fall back to "booru1 + booru2" text + these marks).
    QIcon sitesIcon(const QStringList &sites) const;
    QTimer *m_completeTimer = nullptr;
    QTimer *m_thumbTimer = nullptr;
    QComboBox *m_ratingBox = nullptr;
    QComboBox *m_categoryBox = nullptr;
    QComboBox *m_mediaBox = nullptr; // downloads-only extension filter
    QComboBox *m_sortBox = nullptr;
    QSlider *m_sizeSlider = nullptr;
    QLabel *m_countLabel = nullptr;
    QLabel *m_resultLabel = nullptr;
    QLabel *m_dotPage = nullptr;  // separators in the right status cluster
    QLabel *m_dotCount = nullptr;
    QWidget *m_pillBar = nullptr;
    QWidget *m_sideBar = nullptr; // sidebar column (hidden in fullscreen)
    QLabel *m_sideBusy = nullptr; // "Loading tags…" while a tab switches
    // Swap the sidebar between the busy placeholder and the real sections.
    void setSidebarLoading(bool busy);
    FlowLayout *m_pills = nullptr;
    QProgressBar *m_scanBar = nullptr;
    GridLoadingOverlay *m_gridLoading = nullptr; // tab-activation busy veil
    QListWidget *m_copyList = nullptr;
    QListWidget *m_charList = nullptr;
    QListWidget *m_artistList = nullptr;
    QListWidget *m_tagList = nullptr;
    QListWidget *m_metaList = nullptr;
    // Dynamic browse-sidebar sections for native custom categories
    // (Nuuru flags, Szuru categories…): fixed five keep indices 0-4,
    // these append after. Hidden when their category leaves the page.
    struct CustomSidebarSection {
        QWidget *box = nullptr;
        QLabel *title = nullptr;
        QListWidget *list = nullptr;
    };
    QMap<QString, CustomSidebarSection> m_customSections;
    QList<QLabel *> m_sideHeaders; // fixed 5, same order as m_sideSplit
    QStackedWidget *m_pages = nullptr;
    QStackedWidget *m_stage = nullptr; // 0 = welcome, 1 = browser
    WelcomePage *m_welcome = nullptr;
    QSplitter *m_sideSplit = nullptr; // resizable tag sections
    QScrollArea *m_sideScroll = nullptr; // wraps splitter in single-scroll mode
    void applySidebarScrollMode(); // per-category vs one-big-scrollbar
    GridView *m_grid = nullptr;
    ViewerPage *m_viewer = nullptr;
    GalleryDelegate *m_delegate = nullptr;
    QSet<QString> m_spoilerRevealed; // grid card keys revealed this session
    QHash<QString, qint64> m_spoilerTrailExpiry; // trail key -> deadline ms
    QTimer *m_spoilerRevealTimer = nullptr; // off-post/window -> re-blur
    QTimer *m_spoilerTrailTimer = nullptr; // per-card trail expiry
    QStandardItemModel *m_model = nullptr;
    ThumbLoader *m_thumbs = nullptr;
    VideoThumbGrabber *m_videoThumbs = nullptr;
    TagTypeFetcher *m_fetcher = nullptr;
    TagTypeFetcher *m_browseFetcher = nullptr; // remote untyped tags
    TagTypeFetcher *m_genaiFetcher = nullptr;  // GenAI prompt tags
    qint64 m_lastClassifyUi = 0; // progress-UI throttle stamp (ms)
    QPointer<QDialog> m_classifyPop; // update-tags progress popup
    BrowserTab *m_manualTab = nullptr; // popup classify target (validated)
    QString m_manualDb;                // tag DB the popup run uses
    bool m_manualActive = false;       // suppress auto finish handlers
    // Local Hydrus namespace dictionary cache (rebuilt when hydrus.db
    // changes, not on every browse/scan).
    QString m_hydrusBucketsPath;
    qint64 m_hydrusBucketsStamp = -1;
    QHash<QString, QString> m_hydrusBuckets;
    // Tab a browse classify run belongs to (raw: verified against m_tabs
    // on finish, since tabs can close mid-fetch). -1 = local run / none.
    BrowserTab *m_classifyTab = nullptr;
    // Regeneration attempts this session (site#id): favourited strays
    // with a source URL re-download once, then never nag again.
    QSet<QString> m_regenTried;
    // relinkFavourites stats every linked file and can walk the whole
    // download tree: once per launch is enough (downloads/strays store
    // their new paths directly, imports link their own rows).
    bool m_favRelinked = false;
    // Download-folder inventory for the download badge (see downloadDiskIndex).
    DownloadedIndex m_dlIndex;
    // Startup sidecar hygiene workers (scan, then rebuild).
    QFutureWatcher<SidecarIntegrity::Report> *m_sidecarCheckWatcher = nullptr;
    QFutureWatcher<SidecarIntegrity::RebuildResult> *m_sidecarRebuildWatcher =
        nullptr;
    std::shared_ptr<std::atomic<bool>> m_sidecarCheckCancel =
        std::make_shared<std::atomic<bool>>(false);
    // Explicit-unfavourite vetoes (site#pid): an in-flight or future
    // download finishing must not re-favourite the row. Cleared by an
    // explicit favourite or an explicit download request for the post.
    // Session-only: a fresh launch restores the automatic coupling.
    QSet<QString> m_unfavVeto;
    // Media wall auto-heals already attempted (siteKey#id, session-only):
    // one silent clearance re-ride per post, then the error stands.
    QSet<QString> m_wallRefreshed;
    // Coalesced settings.ini flush (tab switches come in bursts; the
    // registry serialization is the slowest part of a switch).
    QTimer *m_saveTimer = nullptr;
    ImageCache *m_imgCache = nullptr;
    PostRefresher *m_refresher = nullptr;
    PostRefresher *m_hybooruFetch = nullptr;
    QVector<Post> m_hybooruQueue;
    QSet<QString> m_hybooruTried;
    bool m_hybooruBusy = false;
    bool m_hybooruDeferring = false;
    RefreshTarget m_hybooruTarget;
    Post m_hybooruCurrent;
    DownloadManager *m_downloads = nullptr;
    WebEngineDownloadBackend *m_webDownloads = nullptr;
    class DownloadsDialog *m_dlDialog = nullptr;
    // Close flow: set when the quit prompt was already answered (or a
    // drain was requested), so the second close() goes straight through.
    bool m_quitBypassPrompt = false;
    bool m_quitWhenDownloadsDone = false;
    // Download destinations written since their tab last scanned
    // (canonical paths): landing on a dirty local tab rescans it, so new
    // files show up without a manual F5. Cleared once consumed.
    QSet<QString> m_dirtyRoots;
    FavDb m_favDb;
    // Hydrus tab: isolated DB + media folder, import/lookup state.
    HydrusStore::Db m_hydrusDb;
    QSet<QString> m_hydrusMissing; // rows whose last lookup found nothing
    bool m_hydrusOrphanScanDone = false;
    QFutureWatcher<QVector<HydrusStore::Record>> *m_hydrusOrphanWatcher =
        nullptr;
    QProgressDialog *m_hydrusProgress = nullptr;
    QFutureWatcher<QVector<HydrusStore::StagedFile>> *m_hydrusStageWatcher =
        nullptr;
    QList<HydrusLookupJob> m_hydrusLookupQueue;
    HydrusLookupJob m_hydrusCurrentJob;
    Hydrus::Client *m_hydrusLookupClient = nullptr;
    bool m_hydrusLookupRefresh = false;
    int m_hydrusLookupDone = 0;
    int m_hydrusLookupTotal = 0;
    int m_hydrusLookupMissing = 0;
    int m_hydrusLookupManual = 0;
    int m_hydrusLookupErrors = 0;
    int m_hydrusLookupSkipped = 0;
    int m_hydrusImportNew = 0;
    int m_hydrusImportDup = 0;
    int m_hydrusImportFail = 0;
    int m_hydrusMaskedTags = 0;
    bool m_hydrusCountsUnavailable = false; // hydd extension missing (404)
    bool m_hydrusCountsSkipBatch = false;   // counts unavailable this batch
    bool m_hydrusCountsWarned = false;      // explain once per batch
    QString m_hydrusCountsWhy;              // last failure reason
    bool m_hydrusAwaitingCounts = false;
    QStringList m_hydrusCurrentRawTags;
    qint64 m_hydrusCurrentFileId = 0;
    bool m_hydrusLookupActive = false;
    bool m_hydrusSkipMissingPrompts = false;
    QString m_hydrusImportCleanupDir;
    // Gallery-dl URL import (Hydrus tab) runs one flight at a time and
    // stages every downloaded media file at the end.
    QStringList m_hydrusDlUrls;
    QString m_hydrusDlDir;
    QString m_hydrusDlFirst;
    GalleryDlRunner *m_hydrusDlRunner = nullptr;
    GalleryDlDialog *m_hydrusDlDialog = nullptr;
    bool m_hydrusDlCancelled = false;
    QPushButton *m_hydrusImportBtn = nullptr;
    QPushButton *m_hydrusRefreshBtn = nullptr;
    QPushButton *m_hydrusMissingBtn = nullptr;
    QPushButton *m_aiBtn = nullptr;
    // GenAI tab: isolated DB, import/review state.
    GenAiStore::Db m_genaiDb;
    bool m_genaiOrphanScanDone = false;
    QFutureWatcher<QVector<GenAiStore::Record>> *m_genaiOrphanWatcher =
        nullptr;
    QFutureWatcher<QVector<GenAiStore::StagedFile>> *m_genaiStageWatcher =
        nullptr;
    QFutureWatcher<QVector<GenAiStore::CommittedFile>> *m_genaiCommitWatcher =
        nullptr;
    QProgressDialog *m_genaiProgress = nullptr;
    QVector<GenAiStore::StagedFile> m_genaiStaged;
    QVector<GenAiStore::StagedFile> m_genaiApproved;
    QHash<QString, QString> m_genaiClassifyKnown;
    int m_genaiReviewIndex = 0;
    bool m_genaiAutoApprove = false;
    int m_genaiImportNew = 0;
    int m_genaiImportDup = 0;
    int m_genaiImportSkip = 0;
    int m_genaiImportFail = 0;
    int m_genaiImportNoMeta = 0;
    QString m_genaiImportSource;
    QString m_genaiImportDir;
    QPushButton *m_genaiImportBtn = nullptr;
    QPushButton *m_genaiRefreshBtn = nullptr;
    QPushButton *m_genaiNoMetaBtn = nullptr;
    // Read-only LAN sharing state.
    ShareServer *m_shareServer = nullptr;
    std::shared_ptr<const ShareCatalog> m_shareCatalog;
    QFutureWatcher<QVector<Post>> *m_shareWatcher = nullptr;
    QSharedPointer<Scanner> m_shareScanner;
    QPointer<QProgressDialog> m_shareProgress;
    qint64 m_shareGeneration = 0;
    QPushButton *m_shareStatusBtn = nullptr;
    QPointer<QWidget> m_dedupDialog;
    // Last browse error with its raw request/response attached. The status
    // bar shows a one-liner; clicking it opens the full inspector.
    QString m_statusProbeTitle;
    QString m_statusProbeText;
    bool m_statusProbeValid = false;
    QPushButton *m_wallSolveBtn = nullptr; // status-bar one-click wall solver
    QStringList m_wallSites; // walled sites from the last finished search
    QHash<QString, QString> m_wallKinds; // site key -> pow/captcha/challenge
    QHash<QString, QUrl> m_wallFailUrls; // site key -> failing request URL
    // Media walls (downloaded HTML instead of bytes): (siteKey, file URL).
    // Kept apart from search walls (no auto-popup, no drop/close actions);
    // the Solve button covers the union of both.
    QList<QPair<QString, QString>> m_mediaWalls;
    QHash<QString, qint64> m_lastWallPopup; // site key -> last auto-popup
                                           // (loop breaker: a solve that
                                           // doesn't stick must not summon
                                           // the browser on every retry)
    void updateWallButton(); // visibility + label follow m_wallSites
    void solveWallFromButton(); // first site, or a menu when several
    Post m_refreshPost; // post currently being tag-refreshed
    RefreshTarget m_refreshTarget;
    qint64 m_refreshReq = 0; // refresh generation: stale completions drop
    // Bulk Hydrus tag override queue.
    struct TagOverrideJob {
        Post post;
        QString mediaPath;
        QString sidecar;
    };
    QVector<TagOverrideJob> m_tagOverrideJobs;
    HydrusFetch *m_tagOverrideFetch = nullptr;
    QVector<QPair<QString, QJsonObject>> m_tagOverrideWritten;
    int m_tagOverrideTotal = 0;
    int m_tagOverrideDone = 0;
    int m_tagOverrideOk = 0;
    int m_tagOverrideMissing = 0;
    int m_tagOverrideErrors = 0;
    int m_tagOverrideSkipped = 0;
    void startNextTagOverrideJob();
    void finishTagOverrides();
    // Bulk booru tag redownload queue (3 flights).
    struct TagBooruJob {
        Post post;
        RefreshTarget target;
        QString mediaPath;
        QString sidecar;
        bool clearRating = false;
    };
    QVector<TagBooruJob> m_tagBooruPending;
    QVector<PostRefresher *> m_tagBooruFlights;
    QHash<qint64, TagBooruJob> m_tagBooruActive;
    qint64 m_tagBooruNextId = 1;
    QVector<QPair<QString, QJsonObject>> m_tagBooruWritten;
    QVector<QPair<Post, Post>> m_tagBooruRemoteUpdates; // orig, merged
    int m_tagBooruTotal = 0;
    int m_tagBooruDone = 0;
    int m_tagBooruUpdated = 0;
    int m_tagBooruFailed = 0;
    int m_tagBooruSkipped = 0;
    void startTagBooruFlights();
    void onTagBooruRefreshed(qint64 reqId, const QJsonObject &raw);
    void onTagBooruFailed(qint64 reqId, const QString &error);
    void finishTagBooruRefetch();
    BrowserTab *m_searchTab = nullptr; // tab that owns the in-flight search
    // Tabs (tabbar index 0 = welcome, m_tabs[i] <-> tabbar i+1)
    MarqueeTabBar *m_tabBar = nullptr;
    QList<BrowserTab *> m_tabs;
    // Ctrl+Shift+T history: newest first, capped (browser-like reopen).
    // Heavy rows are dropped on close; activation rescans/re-searches.
    QList<BrowserTab *> m_closedTabs;
    int m_curTab = -1;
    // Browse state
    QHash<QString, RemoteSource *> m_sources;
    QVector<Post> m_browseMerged;
    // Fan-out state for OR-group searches: each site works through its
    // queued AND-queries one at a time; completions accumulate below.
    struct PendingSite {
        BooruEngine engine = BooruEngine::Danbooru;
        QList<QStringList> queriesLeft; // token lists, head is in flight
        QVector<Post> posts;           // raw accumulated results
        QString error;                 // first error text (if any)
        QString probe;                 // its raw diagnostics section
        bool transientError = false;   // any completion looked retryable
        bool wall = false; // any completion died on a captcha/PoW wall
        QString wallKind; // pow | captcha | challenge (first wins)
        QUrl failUrl;   // exact request URL that walled (dialog start page)
    };
    QHash<QString, PendingSite> m_pendingSites;
    // Fetched classify verdicts, applied per host group so buckets a host
    // disables fold to general instead of re-separating (manual overrides
    // bypass this: explicit per-tag intent wins over host taxonomy).
    static int applyHostBuckets(QVector<Post> &work,
                                const QHash<QString, QString> &buckets);
    // Unflushed streaming classify verdicts (waterfall sidebar). Cleared
    // by flushClassifyPartials and by the finished handlers.
    QHash<QString, QString> m_pendingBuckets;
    QHash<QString, QString> m_pendingBrowseBuckets;
    QTimer *m_partialTimer = nullptr; // throttles waterfall sidebar refreshes
    int m_pendingSearches = 0;
    bool m_appendResults = false;
    bool m_searchRetried = false; // one automatic retry per search at most
    bool m_loadingPage = false;
    qint64 m_lastPageLoadMs = 0;
    bool m_advanceOnLoad = false; // viewer asked past the end: go there after load
    int m_advanceRow = 0;
    QPushButton *m_sitesBtn = nullptr;
    QPushButton *m_plusBtn = nullptr;
    QMenu *m_sitesMenu = nullptr;
    QLabel *m_pageLabel = nullptr;
    QPushButton *m_downloadSelBtn = nullptr;
    QPushButton *m_dlBtn = nullptr;
    QProgressBar *m_dlBar = nullptr; // feedbar: quiet download progress
    QTimer *m_dlHide = nullptr;
    QHash<QString, QPixmap> m_thumbCache; // request key -> pixmap
    QList<QString> m_cacheOrder;
    // Per-card veil state + a calm animation tick shared by all cards.
    QHash<QString, ThumbLoadState> m_thumbLoad;
    QTimer *m_thumbSpinTimer = nullptr;
    int m_thumbSpinAngle = 0;
    QPixmap m_placeholder;
    class ScanWatcher : public QFutureWatcher<QVector<Post>> {};
    class Scanner *m_scanner = nullptr; // current archive scan (cancellable)
    ScanWatcher *m_scanWatcher = nullptr;
    // Virtual Downloads/Favourites loaders (one at a time).
    QFutureWatcher<QVector<Post>> *m_virtualWatcher = nullptr;
    QString m_virtualKey;
    QVector<Post> m_virtualPosts;
    bool m_virtualPostsReady = false;
    QFutureWatcher<QVector<Post>> *m_favLoadWatcher = nullptr;
};
