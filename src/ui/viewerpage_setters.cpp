#include "viewerpage.h"

#include "imagecache.h"
#include "remotesource.h"
#include "uicons.h"
#include "webdlbackend.h"

#include <QAbstractItemModel>
#include <QAction>
#include <QLayout>
#include <QPixmap>
#include <QEasingCurve>
#include <QSet>
#include <QSplitter>
#include <QVariantAnimation>

void ViewerPage::setPosts(QVector<Post> posts) {
    m_posts = std::move(posts);
}

bool ViewerPage::spoilerRating(const QString &rating) const {
    if (!m_spoilerEnabled ||
        (m_spoilerStrength <= 0 && m_spoilerDim <= 0))
        return false;
    const QString r = rating.toLower();
    if (r == QStringLiteral("general"))
        return m_spoilerGeneral;
    if (r == QStringLiteral("sensitive"))
        return m_spoilerSensitive;
    if (r == QStringLiteral("questionable"))
        return m_spoilerQuestionable;
    if (r == QStringLiteral("explicit"))
        return m_spoilerExplicit;
    return false;
}

void ViewerPage::updateSpoilerMix(qreal mix) {
    m_spoilerMix = qBound<qreal>(0.0, mix, 1.0);
    const bool on = m_spoilerMix > 0.001;
    const qreal blur = m_spoilerStrength * m_spoilerMix;
    const int dim = qRound(static_cast<qreal>(m_spoilerDim) * m_spoilerMix);
    m_image->setSpoiler(on, blur, dim);
    m_gif->setSpoiler(on, blur, dim);
    m_video->setSpoiler(on, blur, dim);
}

void ViewerPage::animateSpoilerMix(qreal target) {
    target = qBound<qreal>(0.0, target, 1.0);
    if (!m_spoilerAnimate ||
        qFuzzyCompare(m_spoilerMix + 1.0, target + 1.0)) {
        if (m_spoilerAnim)
            m_spoilerAnim->stop();
        updateSpoilerMix(target);
        return;
    }
    if (!m_spoilerAnim) {
        m_spoilerAnim = new QVariantAnimation(this);
        m_spoilerAnim->setDuration(160);
        m_spoilerAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_spoilerAnim, &QVariantAnimation::valueChanged, this,
                [this](const QVariant &value) {
                    updateSpoilerMix(value.toReal());
                });
    }
    m_spoilerAnim->stop();
    m_spoilerAnim->setStartValue(m_spoilerMix);
    m_spoilerAnim->setEndValue(target);
    m_spoilerAnim->start();
}

void ViewerPage::applySpoilerToMedia(bool instant) {
    const bool blur =
        m_spoilerEnabled && !m_spoilerRevealed && hasCurrent() &&
        spoilerRating(m_posts.at(m_row).rating);
    const qreal target = blur ? 1.0 : 0.0;
    if (instant) {
        if (m_spoilerAnim)
            m_spoilerAnim->stop();
        updateSpoilerMix(target);
        return;
    }
    animateSpoilerMix(target);
}

void ViewerPage::revealCurrentSpoiler() {
    if (m_spoilerRevealed)
        return;
    m_spoilerRevealed = true;
    applySpoilerToMedia(); // click-reveal keeps the fade
}

void ViewerPage::reblurSpoiler(bool instant) {
    if (!hasCurrent() || m_row < 0 || m_row >= m_posts.size() ||
        !spoilerRating(m_posts.at(m_row).rating) || !m_spoilerRevealed)
        return;
    m_spoilerRevealed = false;
    applySpoilerToMedia(instant);
}

bool ViewerPage::isMediaWidget(const QWidget *w) const {
    if (!w)
        return false;
    for (const QWidget *cur = w; cur; cur = cur->parentWidget()) {
        if (cur == m_image || cur == m_gif || cur == m_video ||
            cur == m_stack)
            return true;
    }
    return false;
}

void ViewerPage::setSpoiler(bool enabled, bool generalOn, bool sensitiveOn,
                            bool questionableOn, bool explicitOn, qreal blur,
                            int dim, bool animate) {
    m_spoilerEnabled = enabled;
    m_spoilerGeneral = generalOn;
    m_spoilerSensitive = sensitiveOn;
    m_spoilerQuestionable = questionableOn;
    m_spoilerExplicit = explicitOn;
    m_spoilerStrength = qBound(0.0, blur, 64.0);
    m_spoilerDim = qBound(0, dim, 255);
    m_spoilerAnimate = animate;
    // A settings change while viewing must not slap a blur over what the
    // user is already looking at; the next navigation uses the new rule.
    m_spoilerRevealed = true;
    applySpoilerToMedia(true);
}

void ViewerPage::setPlaybackDefaults(bool muted, bool loop, int volume,
                                     bool pitch) {
    m_video->setDefaults(muted, loop, volume, pitch);
}

void ViewerPage::setImmersive(bool on) {
    if (m_toolbarBox)
        m_toolbarBox->setVisible(!on);
    if (m_sidePanel)
        m_sidePanel->setVisible(!on);
    if (auto *l = layout())
        l->setContentsMargins(on ? 0 : 8, on ? 0 : 8, on ? 0 : 8,
                              on ? 0 : 8);
}

void ViewerPage::stopPlayback() {
    if (m_video)
        m_video->stop();
}

void ViewerPage::setMetaCreds(const QString &danUser, const QString &danKey,
                              const QString &gelUser, const QString &gelKey) {
    if (m_meta)
        m_meta->setCreds(danUser, danKey, gelUser, gelKey);
}

void ViewerPage::setThumbModel(QAbstractItemModel *model) {
    m_thumbModel = model;
}

void ViewerPage::setWebBackend(WebDownloadBackend *backend) {
    m_video->setWebBackend(backend);
    if (m_stillWeb == backend)
        return;
    m_stillWeb = backend;
    if (m_stillWeb) {
        connect(m_stillWeb, &WebDownloadBackend::finished, this,
                &ViewerPage::onStillWebFinished);
        connect(m_stillWeb, &WebDownloadBackend::finished, this,
                &ViewerPage::onOpenWebFinished);
    }
}

void ViewerPage::setPanelSplitterState(const QByteArray &state) {
    if (m_bodySplit && !state.isEmpty())
        m_bodySplit->restoreState(state);
}

void ViewerPage::setCategoryMerges(
    const QList<TagCategoryMerge> &merges) {
    m_categoryMerges = merges;
}

void ViewerPage::setCustomTagCategories(
    const QMap<QString, QString> &tags) {
    m_customTagCategories = tags;
}

void ViewerPage::setImageCache(ImageCache *cache) {
    if (m_imgCache)
        disconnect(m_imgCache, nullptr, this, nullptr);
    m_imgCache = cache;
    if (m_video)
        m_video->setImageCache(cache);
    if (!m_imgCache)
        return;
    connect(m_imgCache, &ImageCache::ready, this, &ViewerPage::onCacheReady);
    connect(m_imgCache, &ImageCache::failed, this, &ViewerPage::onCacheFailed);
    connect(m_imgCache, &ImageCache::downloadProgress, this,
            &ViewerPage::onCacheProgress);
}


bool ViewerPage::hasCurrent() const {
    return m_row >= 0 && m_row < m_posts.size();
}

int ViewerPage::currentRow() const {
    return m_row;
}

void ViewerPage::setStatusBadges(bool ai, bool faved, bool downloaded) {
    if (m_aiBadge)
        m_aiBadge->setVisible(ai);
    if (m_favBadge)
        m_favBadge->setVisible(faved);
    if (m_dlBadge)
        m_dlBadge->setVisible(downloaded);
}

void ViewerPage::setFaved(bool faved) {
    if (faved)
        m_favBtn->setIcon(UiIcons::heart(UiIcons::favRed(), true));
    else
        m_favBtn->setIcon(UiIcons::heart(QColor(0x78, 0x80, 0xa0), false));
}

void ViewerPage::setHydrusMode(bool on) {
    m_hydrusMode = on;
    m_favBtn->setVisible(!on);
    m_downloadBtn->setVisible(!on);
    m_commentsBtn->setVisible(!on);
    m_refreshBtn->setVisible(!on);
}

void ViewerPage::setGenAiMode(bool on) {
    m_genaiMode = on;
    if (QAction *postAct =
            findChild<QAction *>(QStringLiteral("viewerOpenPostAction")))
        postAct->setVisible(!on);
    if (on) {
        m_favBtn->setVisible(false);
        m_downloadBtn->setVisible(false);
        m_commentsBtn->setVisible(false);
        m_refreshBtn->setVisible(false);
    }
}

void ViewerPage::setDownloaded(bool downloaded) {
    m_downloaded = downloaded;
    // Keep the snapshot's cache-policy hint in sync: a post downloaded
    // while its viewer is open becomes cacheable (SFW-only exception) on
    // the next reload/step without rebuilding the grid.
    if (m_row >= 0 && m_row < m_posts.size())
        m_posts[m_row].downloaded = downloaded;
    if (downloaded)
        m_downloadBtn->setIcon(
            UiIcons::icon(QStringLiteral("download"), QColor(0x2e, 0x8b, 0x6e)));
    else
        m_downloadBtn->setIcon(UiIcons::icon(QStringLiteral("download")));
    m_downloadBtn->setToolTip(
        downloaded ? tr("Delete downloaded file from disk")
                   : tr("Save full quality to the download folder"));
}

void ViewerPage::setRefreshable(bool ok, const QString &reason) {
    m_refreshBtn->setEnabled(ok);
    m_refreshBtn->setToolTip(ok ? tr("Re-fetch tags from the source booru")
                                : reason);
}

void ViewerPage::showThumbPreview(const QPixmap &thumb) {
    m_pendingThumb = thumb;
}

QPixmap ViewerPage::currentPixmap() const {
    if (m_stack->currentWidget() == m_image && m_image)
        return m_image->currentPixmap();
    if (m_stack->currentWidget() == m_gif && m_gif)
        return m_gif->currentPixmap();
    return {}; // video, blank, or nothing on screen
}

