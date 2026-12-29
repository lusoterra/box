#pragma once

#include "post.h"
#include "postmeta.h"
#include "tagcategories.h"

#include <QByteArray>
#include <QHash>
#include <QMap>
#include <QLabel>
#include <QMovie>
#include <QProgressBar>
#include <QScrollArea>
#include <QSet>
#include <QVector>
#include <QWidget>

#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>

#include <QAudioOutput>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QMediaPlayer>
#include <QPushButton>
#include <QSlider>
#include <QStackedWidget>
#include <QVideoFrame>

class QBoxLayout;
class QAbstractItemModel;
class QCheckBox;
class QFrame;
class QSplitter;
class QTimer;
class QVariantAnimation;

class ImageCache;
class PostMetaFetcher;
class PostMetaFetcher;

// Zoomable/pannable still-image view: wheel zooms at cursor, drag pans,
// double-click asks the viewer for fullscreen.
class ImageView : public QGraphicsView {
    Q_OBJECT
public:
    explicit ImageView(QWidget *parent = nullptr);
    void setImage(const QImage &img, bool applyNotes = true);
    void fit();
    void zoom100();
    // Annotation boxes (danbooru notes): rects in ORIGINAL image pixels;
    // refSize maps them onto whatever pixmap is actually displayed.
    // Hovering a box shows its body. Toggleable via setNotesVisible
    // (YouTube-2012-style overlays, on by default).
    void setNotes(const QVector<PostNote> &notes, const QSize &refSize);
    void setNotesVisible(bool visible);
    void setDragUrl(const QString &url) { m_dragUrl = url; }
    void setSpoiler(bool on, qreal blur, int dim);
    QPixmap currentPixmap() const; // displayed frame (placeholder across reloads)
    double zoomFactor() const { return m_zoom; }

signals:
    void fullscreenToggleRequested();
    void contextMenuRequested(const QPoint &globalPos);
    void noteActivated(const QString &body, const QPoint &globalPos);
    void zoomChanged(double factor);
    void spoilerRevealRequested();

protected:
    void wheelEvent(QWheelEvent *e) override;
    bool viewportEvent(QEvent *e) override; // wheel zooms only, never scrolls
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    void applyZoom(double f, const QPoint &at);
    void applySpoiler();
    QString m_dragUrl;
    bool m_spoiler = false;
    qreal m_spoilerBlur = 0;
    int m_spoilerDim = 0;
    QPoint m_dragPress;
    bool m_dragMaybe = false;
    void applyPendingNotes();
    QGraphicsScene *m_scene;
    QGraphicsPixmapItem *m_item = nullptr;
    QVector<PostNote> m_notes; // staged, scaled onto m_item on apply
    QSize m_refSize;
    QList<QGraphicsRectItem *> m_noteBoxes; // live overlays (zoom with image)
    bool m_notesVisible = true; // overlay toggle (toolbar Notes button)
    double m_zoom = 1.0;
    bool m_fitted = true;
};

// Zoomable/pannable gif view: same QGraphicsView machinery as stills
// (frames land on a pixmap item, the view transform zooms), so wheel,
// drag and anchors behave identically - no label/scrollbar fighting.
class GifView : public QGraphicsView {
    Q_OBJECT
public:
    explicit GifView(QWidget *parent = nullptr);
    void setFile(const QString &path);
    // Ugoira zip (Danbooru/Pixiv original): list frames from animation.json
    // and decode one at a time so big archives never sit fully in memory.
    // No animation.json -> 83 ms per frame (12 fps, 24 fps on twos).
    void setUgoiraZip(const QString &path, int defaultDelayMs = 83);
    void setPlaceholder(const QPixmap &pm); // grid thumb until 1st frame lands
    QPixmap currentPixmap() const; // displayed frame (placeholder across reloads)
    void clear();
    void setDragUrl(const QString &url) { m_dragUrl = url; }
    void setSpoiler(bool on, qreal blur, int dim);
    void fit();
    void zoom100();
    double zoomFactor() const { return m_zoom; }

signals:
    void fullscreenToggleRequested();
    void contextMenuRequested(const QPoint &globalPos);
    void zoomChanged(double factor);
    void spoilerRevealRequested();

protected:
    void wheelEvent(QWheelEvent *e) override;
    bool viewportEvent(QEvent *e) override; // wheel zooms only, never scrolls
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    void applyZoom(double f);
    void applyFrame(const QPixmap &pm);
    void applySpoiler();
    void showUgoiraFrame(int index);
    void stopUgoira();
    QString m_dragUrl;
    bool m_spoiler = false;
    qreal m_spoilerBlur = 0;
    int m_spoilerDim = 0;
    QPoint m_dragPress;
    bool m_dragMaybe = false;
    QGraphicsScene *m_scene;
    QGraphicsPixmapItem *m_item = nullptr;
    QMovie *m_movie = nullptr;
    QTimer *m_ugoiraTimer = nullptr;
    QString m_ugoiraZip;
    QStringList m_ugoiraNames;
    QVector<int> m_ugoiraDelays;
    int m_ugoiraIndex = 0;
    double m_zoom = 1.0;
    bool m_fitted = true;
};

// Frame-driven video item: sizes itself from the decoded frames it
// actually receives. Player metadata / nativeSizeChanged stay silent
// for some containers, but frames always carry dimensions - so a
// rendering video can never be stuck sizeless (tiny top-left).
class VideoFrameItem : public QGraphicsItem {
public:
    explicit VideoFrameItem(QGraphicsItem *parent = nullptr);
    // An invalid frame clears the image (used by resetSize).
    void setFrame(const QVideoFrame &frame);
    QRectF boundingRect() const override;
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
               QWidget *widget) override;

private:
    QImage m_image;
    QSizeF m_size; // display size (pixel-aspect honored)
};

class QVideoSink;

// mp4/webm playback via Qt Multimedia (FFmpeg backend). No libmpv needed.
// Zoomable/pannable like stills and gifs: frames land on a graphics item
// fed by a video sink, so wheel-zoom-at-cursor, drag-pan and double-click
// fit<->100% behave identically across all three.
class VideoView : public QGraphicsView {
    Q_OBJECT
public:
    explicit VideoView(QWidget *parent = nullptr);
    QVideoSink *videoSink() const { return m_sink; }
    // True once frames have sized the scene (i.e. the stream renders).
    bool hasFrames() const;
    // Pristine state for a new video: drops the frame, any stale scene
    // rect + zoom so the next frames fit cleanly instead of inheriting
    // the previous video's geometry (small/corner/big flashes).
    void resetSize();
    void setDragUrl(const QString &url) { m_dragUrl = url; }
    void setSpoiler(bool on, qreal blur, int dim);
    bool spoilerActive() const { return m_spoiler && (m_spoilerBlur > 0 || m_spoilerDim > 0); }
    void fit();
    void zoom100();
    double zoomFactor() const { return m_zoom; }

signals:
    void fullscreenToggleRequested();
    void contextMenuRequested(const QPoint &globalPos);
    void zoomChanged(double factor);
    void spoilerRevealRequested();

protected:
    void wheelEvent(QWheelEvent *e) override;
    bool viewportEvent(QEvent *e) override; // wheel zooms only, never scrolls
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    void applyZoom(double f);
    void applySpoiler();
    QString m_dragUrl;
    bool m_spoiler = false;
    qreal m_spoilerBlur = 0;
    int m_spoilerDim = 0;
    QPoint m_dragPress;
    bool m_dragMaybe = false;
    QGraphicsScene *m_scene;
    VideoFrameItem *m_item = nullptr;
    QVideoSink *m_sink = nullptr;
    double m_zoom = 1.0;
    bool m_fitted = true;
};

// Progressive playback for videos that are still downloading to a temp
// file (browser-backed/walled hosts). Only containers that can be read
// forward from a growing file qualify: WebM/Matroska, or MP4/MOV whose
// `moov` atom is complete and sits before the media payload. Fragile MP4
// (moov at the end) still waits for the full download.
namespace VideoProgress {
bool canStreamPartial(const QString &path, qint64 receivedBytes);
}

class VideoPane : public QWidget {
    Q_OBJECT
public:
    explicit VideoPane(QWidget *parent = nullptr);
    void setFile(const QString &path);
    void setUrl(const QUrl &url, const Post &post = {});
    void stop();
    void setDefaults(bool muted, bool loop, int volume, bool pitch = true);
    // Playback rate for the session (sticks across videos until changed).
    void setRate(double rate);
    void setSpoiler(bool on, qreal blur, int dim);
    void setDragUrl(const QString &url) {
        if (m_view)
            m_view->setDragUrl(url);
    }
    // Zoom controls for the toolbar (route to the live video view).
    void fitView();
    void zoom100View();
    double zoomFactor() const;
    // Buffering label/bar are mounted in ViewerPage's toolbar next to
    // Fit/100% (the VideoPane control row no longer carries them).
    QLabel *bufferLabel() const { return m_buf; }
    QProgressBar *bufferBar() const { return m_bufBar; }
    // Browser backend for fingerprint-walled video (null = stream direct).
    void setWebBackend(class WebDownloadBackend *backend);
    // QNAM-backed fetch for remote videos: used up front when a
    // global proxy is set (the player stack would bypass it) and as
    // a fallback when direct streaming errors out (referer/wall/
    // redirect cases the player cannot ride through itself).
    void setImageCache(class ImageCache *cache);

signals:
    // A fetch the player cannot recover from: surfaces in the status
    // probe (clickable) with the redacted URL + reason.
    void mediaFailed(const QString &url, const QString &error);
    // The red in-pane error label was clicked: show request diagnostics.
    void errorDetailsRequested(const QString &url, const QString &error);
    void fullscreenToggleRequested();
    void contextMenuRequested(const QPoint &globalPos);
    // The speed popup's pitch-correction toggle changed: persist it.
    void pitchCompensationChanged(bool on);
    // Live zoom factor for the viewer's percentage button.
    void zoomChanged(double factor);
    void spoilerRevealRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *e) override; // click video = pause/resume

private:
    void togglePlayPause();
    void showRatePopup();
    void applyPitchCompensation(bool on);
    // Follow the desktop's default output device (Plasma/PipeWire sink
    // switches happen while the app runs; the device captured at startup
    // must not pin playback to stale speakers).
    void followDefaultAudioDevice();
    void onWebFinished(qint64 id, bool ok, const QString &error);
    void onWebProgress(qint64 id, qint64 received, qint64 total);
    QString partialSourcePath() const;
    void setBufferText(const QString &text);
    void maybeStreamPartial(qint64 received);
    void reopenPartialAt(qint64 positionMs);
    void restoreLoopSetting();
    void startCacheFetch(const QUrl &url, const Post &post);
    void onCacheReady(const QString &url, const QString &localPath);
    void onCacheFailed(const QString &url, const QString &error);
    void onPlayerError(const QString &error);
    void dropTemp();
    VideoView *m_view;
    QMediaPlayer *m_player;
    QAudioOutput *m_audio;
    QPushButton *m_playBtn;
    QPushButton *m_muteBtn;
    // Click-vs-pan disambiguation for pause-on-click (see eventFilter).
    QPoint m_pressPos;
    bool m_pressed = false;
    // True only while this pane is the visible media and playback was
    // requested. Stale LoadedMedia ticks from a previous/stopped source
    // must never call play() (that replayed the old video's audio from
    // 0:00 when switching posts or returning to the grid).
    bool m_wanted = false;
    QUrl m_expectedSource;
    QSlider *m_slider;
    class ImageCache *m_imgCache = nullptr;
    QString m_cacheUrl;   // remote fetch currently being buffered
    Post m_cachePost;     // post behind that fetch (referer)
    bool m_fallbackTried = false; // one cache retry per video max
    bool m_errorShown = false; // sticky red error currently up
    int m_errorGen = 0;         // cancels deferred error text on nav/stop/frames
    QString m_lastRemoteUrl;      // direct-stream URL (for retry)
    Post m_lastRemotePost;
    QSlider *m_vol;
    QPushButton *m_rateBtn = nullptr;
    QFrame *m_ratePopup = nullptr;
    QSlider *m_rateSlider = nullptr;
    QLabel *m_rateVal = nullptr;
    QCheckBox *m_pitchBox = nullptr;
    double m_rate = 1.0; // session playback rate, applied on every load
    bool m_pitch = true; // preserve pitch at non-1× rates
    QLabel *m_time;
    QLabel *m_buf;
    QProgressBar *m_bufBar;
    bool m_muteDefault = true;
    bool m_loop = true; // remembered loop default (restored after partial)
    class WebDownloadBackend *m_webBackend = nullptr;
    qint64 m_webId = -1; // in-flight browser download, if any
    QString m_tmpPath;   // buffered video file, removed on stop()
    // Partial playback of a still-growing browser download.
    bool m_webPartial = false;
    bool m_partialEof = false;
    QString m_partialPath; // growing temp file (may be Chromium's .crdownload)
    qint64 m_partialResumeMs = 0;
    qint64 m_partialSeenBytes = 0;
    qint64 m_pendingSeekMs = 0; // seek applied once LoadedMedia lands
    qint64 m_webTotal = 0;
};

// Seek bar that jumps to the click (plain QSlider only drags the knob or
// page-steps). Click-drag keeps scrubbing with live seeks.
class SeekSlider : public QSlider {
    Q_OBJECT
public:
    using QSlider::QSlider;

protected:
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;

private:
    void jumpTo(const QPoint &pos);
    bool m_scrubbing = false;
};

// Same-window post viewer: replaces the old popup dialog. Toolbar with
// back/prev/next + open-post/open-file actions, media area, metadata panel
// with clickable tags.
struct ViewerMeta {
    QVector<PostNote> notes;
    QVector<PostComment> comments;
    QVector<PostComment> commentary;
};

class ViewerPage : public QWidget {
    Q_OBJECT
public:
    explicit ViewerPage(QWidget *parent = nullptr);

    void setPosts(QVector<Post> posts);
    void showRow(int row, bool fromNavigation = false);
    // Re-render the open post's tag/meta panel in place (classification
    // verdicts land after the viewer snapshot was taken). Media untouched.
    void refreshCurrentPost();
    // The post on screen (default Post when the viewer is empty).
    Post currentPost() const;
    bool hasCurrent() const;
    int currentRow() const;
    // Launch the post's media in the configured default viewer. Local
    // files/disk cache go straight through; remote-only rows are fetched
    // into the shared temp folder first.
    void openExternally(const Post &post);
    void setFaved(bool faved);
    // Hydrus posts are local library rows: no favourite/download/comment
    // toolbar concepts, so hide those buttons entirely.
    void setHydrusMode(bool on);
    // Mature-content spoiler: navigation blurs; opening or clicking reveals.
    void setSpoiler(bool enabled, bool generalOn, bool sensitiveOn,
                    bool questionableOn, bool explicitOn, qreal blur, int dim,
                    bool animate);
    void reblurSpoiler(bool instant = false);
    bool isMediaWidget(const QWidget *w) const;
    void setGenAiMode(bool on);
    void setDownloaded(bool downloaded); // green toggle when on disk
    // Status marks next to the title: AI-generated / favourited /
    // downloaded. Refreshed live while the viewer stays open.
    void setStatusBadges(bool ai, bool faved, bool downloaded);
    void setRefreshable(bool ok, const QString &reason);
    // Instant prerender: show the (cached) grid thumbnail while the full
    // file downloads. Replaced by the real media when it arrives.
    void showThumbPreview(const QPixmap &thumb);
    // A single-post refresh landed: update the matching snapshot and, when
    // it is the post on screen, repaint only the tag panel (media stays).
    void applyRefreshedPost(const Post &post);
    // The lazy HyBooru detail fetch failed: allow a retry on a later open.
    void detailFetchFailed(const Post &post);
    // Displayed still/gif frame (null for video/black): refresh re-shows
    // feed it back as the pending thumb so the media never blanks.
    QPixmap currentPixmap() const;
    void onStillWebFinished(qint64 id, bool ok, const QString &error);
    void onOpenWebFinished(qint64 id, bool ok, const QString &error);
    void dropStillWeb(); // cancel a browser-backed still/gif fetch
    void setPlaybackDefaults(bool muted, bool loop, int volume,
                             bool pitch = true);
    // Hide toolbar/sidebar so the media fills the window (fullscreen).
    void setImmersive(bool on);
    // Drag payload policy for remote posts (per-booru overrides applied
    // inside dragUrlFor).
    void setDragLinkMode(DragLinkMode mode) { m_dragLinkMode = mode; }
    // Quit path: halt video playback (and its buffered fetch) now so the
    // player teardown never holds the close event open.
    void stopPlayback();
    // HyBooru summaries carry no tags: fetch the detail object the first
    // time such a post opens (normal refresh path paints tags on arrival).
    void maybeFetchHybooruDetail();
    void setMaxSide(int px) { m_maxSide = qMax(512, px); }
    void setImageCache(ImageCache *cache);
    // Per-booru category merge/rename rules (Preferences → Taxonomies).
    void setCategoryMerges(const QList<TagCategoryMerge> &merges);
    // User-created groups: lowercase tag -> category label.
    void setCustomTagCategories(const QMap<QString, QString> &tags);
    // Media/metadata splitter state (QSplitter::saveState()).
    void setPanelSplitterState(const QByteArray &state);
    void setWebBackend(class WebDownloadBackend *backend);
    // Grid model for instant stepping: the target row's thumbnail shows
    // the moment navigation lands, before its full file arrives.
    void setThumbModel(QAbstractItemModel *model);
    void setMetaCreds(const QString &danUser, const QString &danKey,
                      const QString &gelUser, const QString &gelKey);
    // Force a fresh online notes fetch for the post on screen (downloaded
    // rows use the sidecar by default). The result is cached back into the
    // sidecar via cachedNotesReady.
    void refreshNotes();
    // Downloaded copies by "site#id": favourites rows keep isRemote but
    // their notes live in the local sidecar. Called by the shell before
    // showing posts (DB-linked local paths).
    void setLocalPathIndex(const QHash<QString, QString> &paths);

signals:
    void back();
    void tagActivated(const QString &tag);
    // Right-click on a tag button (globalPos for the menu).
    void tagContextRequested(const QString &tag, const QPoint &globalPos);
    void downloadRequested(const Post &post);
    void variantsRequested(const Post &post); // search parent/child family
    void deleteRequested(const Post &post); // button acts as delete toggle
    void metadataRequested(const Post &post); // viewer Metadata button
    void favouriteRequested(const Post &post);
    void refreshRequested(const Post &post);
    void pastEnd(); // nav stepped past the last loaded post
    // Post on screen changed (initial open or arrow/wheel step): the grid
    // follows so Esc/back lands where the viewer left off.
    void currentRowChanged(int row);
    // Media the viewer cannot play (stills, GIFs, videos): surfaces in
    // the status probe (clickable) with the redacted URL + reason.
    void mediaFailed(const QString &url, const QString &error);
    // Meta (comments/notes) fetch failed: open the diagnostics dialog
    // directly from the in-viewer warning link.
    void probeRequested(const QString &title, const QString &text);
    // Notes/comments arrived for a post: the grid ORs these into its pills
    // (parse-time stamps miss posts whose meta only the viewer fetched).
    void metaMarksChanged(const QString &siteKey, qint64 postId,
                          bool hasComments, bool hasNotes);
    // Freshly fetched notes for a local/downloaded post: the shell merges
    // them into the sidecar (download dir only; archive roots are
    // read-only).
    void cachedNotesReady(const Post &post, const QVector<PostNote> &notes);
    // Double-click / menu / F11: the shell owns the window state.
    void fullscreenToggleRequested();
    // Right-click on the media: shell shows the post action menu.
    void postContextRequested(const Post &post, const QPoint &globalPos);
    // Pitch-correction toggle moved: the shell stores it in settings.
    void videoPitchCompensationChanged(bool on);
    void panelSplitterStateChanged(const QByteArray &state);

protected:
    void keyPressEvent(QKeyEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    bool eventFilter(QObject *watched, QEvent *e) override;

private slots:
    void onCacheReady(const QString &url, const QString &localPath);
    void onCacheFailed(const QString &url, const QString &error);
    void onCacheProgress(const QString &url, qint64 received, qint64 total);
    void showCommentsPopup(); // thread dialog for the current post
    void showCommentaryPopup(); // large, formatted artist commentary
    QWidget *commentCard(const PostComment &c, QWidget *parent);
    void reloadCurrent(); // tags + comments/notes + media bytes, fresh
    void onMetaDone(const QString &site, qint64 postId, QVector<PostNote> notes,
                    QVector<PostComment> comments,
                    QVector<PostComment> commentary, bool ok,
                    const QString &error);
    // Re-run the meta fetch for a post whose cache entry is missing or
    // failed (popup Retry, reopen). No-op when nothing remote applies.
    void refetchMeta(const Post &p);

private:
    void step(int d);
    void showCurrent();
    void stageNotes();
    // Drop the notes/comments tail and re-render it (comment toggle,
    // fetch arrival); tag groups above stay untouched.
    void rebuildMetaTail();
    void primeThumb(int row);      // instant grid thumbnail on navigation
    void preloadNeighbours();      // full files for row-1/row+1 into cache
    QString metaKey() const;
    QString metaProbeText() const;
    // Downloaded copy for a post (absFile, else the shell's DB index).
    QString localPathForPost(const Post &p) const;
    // Read box_notes from the sidecar into m_posts[row] once (returns true
    // when something was loaded).
    bool loadSidecarNotes(); // post URL + failure reason (redacted)
    void renderMetaSections();
    void renderTags(); // rebuild just the tag groups from m_posts[m_row]
    void showNote(const QString &text);
    void showErrorNote(const QString &url, const QString &text);
    void showNotePopup(const QString &body, const QPoint &globalPos);
    void loadLocalImage(const QString &path, int row);
    void launchExternalPath(const Post &post, const QString &path);
    void addTagGroup(QBoxLayout *lay, const QString &name, const QString &tags,
                     const QString &color);
    bool spoilerRating(const QString &rating) const;
    void applySpoilerToMedia(bool instant = false);
    void animateSpoilerMix(qreal target);
    void updateSpoilerMix(qreal mix);
    void revealCurrentSpoiler();

    QVector<Post> m_posts;
    bool m_spoilerEnabled = false;
    bool m_spoilerGeneral = false;
    bool m_spoilerSensitive = false;
    bool m_spoilerQuestionable = false;
    bool m_spoilerExplicit = true;
    qreal m_spoilerStrength = 14.0;
    int m_spoilerDim = 102;
    bool m_spoilerAnimate = true;
    qreal m_spoilerMix = 0.0;
    QVariantAnimation *m_spoilerAnim = nullptr;
    bool m_spoilerRevealed = true;
    QList<TagCategoryMerge> m_categoryMerges;
    QMap<QString, QString> m_customTagCategories;
    int m_row = 0;
    QLabel *m_aiBadge = nullptr;
    QLabel *m_favBadge = nullptr;
    QLabel *m_dlBadge = nullptr;
    QStackedWidget *m_stack;
    QSplitter *m_bodySplit = nullptr;
    ImageView *m_image;
    GifView *m_gif;
    VideoPane *m_video;
    QLabel *m_posLabel;
    QLabel *m_idLabel, *m_titleLabel, *m_dateLabel, *m_pathLabel;
    QLabel *m_scoreLabel, *m_ratingLabel, *m_sizeLabel, *m_extLabel, *m_srcLabel;
    QPushButton *m_prevBtn, *m_nextBtn, *m_postBtn, *m_metaBtn, *m_openExtBtn, *m_fitBtn, *m_zoomBtn;
    QPushButton *m_imgSearchBtn = nullptr; // reverse image search menu
    QPushButton *m_downloadBtn = nullptr;
    QPushButton *m_favBtn = nullptr;
    QPushButton *m_refreshBtn = nullptr;
    // Hydrus tab posts render their native namespaces verbatim (no booru
    // taxonomy/merges, no favourite/download buttons).
    bool m_hydrusMode = false;
    bool m_genaiMode = false;
    bool m_downloaded = false; // current post is on disk
    QPushButton *m_variantsBtn = nullptr; // parent/child family search
    QPushButton *m_commentsBtn = nullptr; // popup with the post's thread
    QLabel *m_note = nullptr;
    QString m_noteUrl;   // backing the clickable error note (empty = plain)
    QString m_noteError;
    QWidget *m_toolbarBox = nullptr; // hidden while immersive
    QWidget *m_sidePanel = nullptr;  // hidden while immersive
    QProgressBar *m_loadBar;
    QLabel *m_loadInfo; // "X.YMB / 12MB  ·  3.4MB/s" next to the bar
    QElapsedTimer m_loadTimer; // download speed sampling
    qint64 m_loadLastReceived = 0; // bytes at last speed sample
    qint64 m_loadLastTime = 0; // ms at last speed sample
    QScrollArea *m_tagScroll = nullptr;
    // "Loading notes and comments…" strip under the TAGS header while the
    // per-post meta fetch is outstanding.
    QWidget *m_metaBusy = nullptr;
    QWidget *m_tagHost = nullptr;
    QBoxLayout *m_tagLayout = nullptr;
    int m_maxSide = 2560;
    DragLinkMode m_dragLinkMode = DragLinkMode::PostPage;
    ImageCache *m_imgCache = nullptr;
    // Browser-backed fetch for fingerprint-walled stills/GIFs (same
    // backend the videos use): QNAM first, one browser retry on walls.
    class WebDownloadBackend *m_stillWeb = nullptr;
    qint64 m_stillWebId = -1;
    QString m_stillTmp;
    int m_stillRow = -1;
    bool m_webRetried = false; // one browser retry per post max
    // "Open externally" browser fallback (separate from the on-screen
    // media fetch so it never blanks the viewer).
    qint64 m_openWebId = -1;
    QString m_openWebTmp;
    Post m_openWebPost;
    PostMetaFetcher *m_meta = nullptr;
    // (site#id) -> notes+comments, so back/forth never refetches.
    QHash<QString, ViewerMeta> m_metaCache;
    // Keys with a fetch currently outstanding (drives the visible
    // "Loading notes and comments…" row while slow hosts answer).
    QSet<QString> m_metaInFlight;
    // Meta fetches that failed (never cached as definitive-empty):
    // reopening refetches, and the thread UI offers a retry.
    QSet<QString> m_metaFailed;
    // Local post fetches that were forced by Refresh notes: their result
    // is persisted to the sidecar and must not wipe cached comments.
    QSet<QString> m_notesRefreshKeys;
    // Fetches that included the notes leg: a successful (even empty)
    // result is cached into the sidecar so the next open stays offline.
    QSet<QString> m_metaNotesRequested;
    // "site#id" -> downloaded media path (favourites rows keep isRemote).
    QHash<QString, QString> m_localPaths;
    // Failure reason per key (status-line safe, no URLs/secrets).
    QHash<QString, QString> m_metaFailureReason;
    // Comments collapse state: long threads show the first few behind a
    // show-all toggle (reset on every post change).
    bool m_commentsExpanded = false;
    // Layout index where the notes/comments sections start (toggle
    // rebuilds from here without touching the tag groups above).
    int m_metaSectionStart = 0;
    // HyBooru details already fetched this session (site#id): genuinely
    // tagless posts must not refetch on every open.
    QSet<QString> m_detailFetched;
    QSet<QString> m_detailInFlight; // guard duplicate opens, retried on failure
    QString m_pendingUrl; // remote file currently being fetched
    int m_pendingRow = -1;
    bool m_sampleFallback = false; // full failed, sample fetch in flight
    QPixmap m_pendingThumb; // grid thumbnail shown until the full file lands
    QAbstractItemModel *m_thumbModel = nullptr; // grid model (thumb source)
};
