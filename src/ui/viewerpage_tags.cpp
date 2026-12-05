#include "viewerpage.h"

#include "flowlayout.h"
#include "remotesource.h"
#include "uicons.h"

#include <QBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QSizePolicy>
#include <QStringList>
#include <QVBoxLayout>

namespace {
// Native Hydrus namespace -> app colour bucket. Unknown namespaces stay
// visible with the accent colour; nothing is folded into a booru bucket.
QString hydrusNamespaceBucket(const QString &ns) {
    const QString n = ns.toLower();
    if (n.isEmpty())
        return QStringLiteral("general");
    if (n == QStringLiteral("creator") || n == QStringLiteral("artist") ||
        n == QStringLiteral("person"))
        return QStringLiteral("artist");
    if (n == QStringLiteral("character") || n == QStringLiteral("char"))
        return QStringLiteral("character");
    if (n == QStringLiteral("series") || n == QStringLiteral("copyright") ||
        n == QStringLiteral("studio") || n == QStringLiteral("franchise"))
        return QStringLiteral("copyright");
    if (n == QStringLiteral("species"))
        return QStringLiteral("species");
    if (n == QStringLiteral("rating"))
        return QStringLiteral("rating");
    if (n == QStringLiteral("model"))
        return QStringLiteral("model");
    if (n == QStringLiteral("lora"))
        return QStringLiteral("lora");
    if (n == QStringLiteral("meta") || n == QStringLiteral("title") ||
        n == QStringLiteral("filename") || n == QStringLiteral("source"))
        return QStringLiteral("meta");
    return QStringLiteral("custom");
}

QString hydrusNamespaceLabel(const QString &ns) {
    QString s = ns;
    s.replace(u'_', u' ');
    if (!s.isEmpty())
        s[0] = s[0].toUpper();
    return s;
}
} // namespace

void ViewerPage::refreshCurrentPost() {
    if (m_row < 0 || m_row >= m_posts.size())
        return;
    renderTags(); // tags + meta tail; never touches the media widgets
}

void ViewerPage::renderTags() {    if (m_row < 0 || m_row >= m_posts.size())
        return;
    const Post &p = m_posts.at(m_row);

    // Rebuild the tag panel from scratch: take the old host out of the
    // scroll area (ownership transfers back to us) and delete it once.
    // Deleting it directly first left QScrollArea with a stale pointer;
    // setWidget() then deleted it again - a double free that surfaced as
    // a corrupt m_tagLayout when a notes/comments fetch landed right
    // after switching posts.
    m_tagLayout = nullptr;
    if (QWidget *old = m_tagScroll->takeWidget()) {
        m_tagHost = nullptr;
        delete old;
    }
    m_tagHost = new QWidget(this);
    // Let the scroll area shrink the host to the viewport width even when
    // one tag is wider than the panel; QScrollArea otherwise honors the
    // layout's minimum width and shows a horizontal scrollbar.
    m_tagHost->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_tagLayout = new QVBoxLayout(m_tagHost);
    m_tagLayout->setContentsMargins(0, 0, 0, 0);
    m_tagScroll->setWidget(m_tagHost);

    if (!p.hasMeta) {
        auto *l = new QLabel(tr("No metadata"), this);
        l->setStyleSheet(QStringLiteral("color:#4a5068;"));
        m_tagLayout->addWidget(l);
    } else if (m_genaiMode) {
        // AI library: MODEL and LORA lead, then the classic buckets. The
        // booru classifier/merge rules never rewrite these.
        const auto add = [this, &p](const QString &label, const QString &ns,
                                    const QString &blob) {
            if (blob.trimmed().isEmpty())
                return;
            QString bucket = hydrusNamespaceBucket(ns);
            addTagGroup(m_tagLayout, label, blob,
                        UiIcons::tagBucketColor(bucket).name());
        };
        add(tr("Model"), QStringLiteral("model"),
            p.customTags.value(QStringLiteral("model")).join(u' '));
        add(tr("LoRA"), QStringLiteral("lora"),
            p.customTags.value(QStringLiteral("lora")).join(u' '));
        add(tr("Artist"), QStringLiteral("artist"), p.tagsArtist);
        add(tr("Character"), QStringLiteral("character"), p.tagsCharacter);
        add(tr("Copyright"), QStringLiteral("copyright"), p.tagsCopyright);
        add(tr("General"), QString(), p.tagsGeneral);
        add(tr("Meta"), QStringLiteral("meta"), p.tagsMeta);
        for (auto it = p.customTags.begin(); it != p.customTags.end(); ++it) {
            if (it.key() == QStringLiteral("model") ||
                it.key() == QStringLiteral("lora") || it.value().isEmpty())
                continue;
            addTagGroup(m_tagLayout, hydrusNamespaceLabel(it.key()),
                        it.value().join(u' '),
                        UiIcons::tagBucketColor(
                            hydrusNamespaceBucket(it.key()))
                            .name());
        }
    } else if (m_hydrusMode) {
        // Native Hydrus namespaces, exactly as stored. The booru
        // classifier, custom categories and merge rules never apply here.
        if (!p.tagsGeneral.isEmpty()) {
            addTagGroup(m_tagLayout, tr("General"), p.tagsGeneral,
                        UiIcons::tagBucketColor(QStringLiteral("general")).name());
        }
        for (auto it = p.customTags.begin(); it != p.customTags.end(); ++it) {
            if (it.value().isEmpty())
                continue;
            addTagGroup(m_tagLayout, hydrusNamespaceLabel(it.key()),
                        it.value().join(QChar::Space),
                        UiIcons::tagBucketColor(hydrusNamespaceBucket(it.key()))
                            .name());
        }
    } else {
        const QString siteKey =
            !p.siteKey.isEmpty() ? p.siteKey
                                 : RemotePosts::keyForLabel(p.siteName);
        QMap<QString, QStringList> groups; // classic bucket -> tags
        QMap<QString, QStringList> customGroups;
        QMap<QString, QString> labels; // bucket/key -> display label
        // A tag lives in exactly one group even when a stale row still
        // carries it in two buckets: no duplicate chips, no split counts.
        QSet<QString> seenTag;
        auto appendGroup = [&](const QString &target,
                               const QStringList &tagsIn) {
            if (tagsIn.isEmpty())
                return;
            QStringList tags;
            for (const QString &t : tagsIn) {
                if (seenTag.contains(t))
                    continue;
                seenTag.insert(t);
                const auto custom =
                    m_customTagCategories.constFind(t.toLower());
                if (custom == m_customTagCategories.constEnd()) {
                    tags << t;
                    continue;
                }
                const QString key = TagCategories::normalizeKey(custom.value());
                customGroups[key] << t;
                labels.insert(key, custom.value());
            }
            if (tags.isEmpty())
                return;
            const QString bucket = TagCategories::classicBucket(target);
            if (!bucket.isEmpty()) {
                groups[bucket] << tags;
                labels.insert(bucket, TagCategories::displayTarget(target));
                return;
            }
            const QString key = TagCategories::targetKey(target);
            if (key.isEmpty())
                return;
            customGroups[key] << tags;
            labels.insert(key, TagCategories::displayTarget(target));
        };
        auto appendBlob = [&](const QString &blob, const QString &bucket) {
            const TagCategoryMerge *m = TagCategories::mergeFor(
                m_categoryMerges, siteKey, bucket);
            appendGroup(m ? m->target : bucket,
                        blob.split(QChar::Space, Qt::SkipEmptyParts));
        };
        appendBlob(p.tagsArtist, QStringLiteral("artist"));
        appendBlob(p.tagsCharacter, QStringLiteral("character"));
        appendBlob(p.tagsCopyright, QStringLiteral("copyright"));
        appendBlob(p.tagsMeta, QStringLiteral("meta"));
        appendBlob(p.tagsGeneral, QStringLiteral("general"));
        // Tags still waiting for a category verdict stay visible in
        // General instead of vanishing from the post panel.
        appendBlob(p.untyped, QStringLiteral("general"));
        for (auto it = p.customTags.begin(); it != p.customTags.end();
             ++it) {
            if (it.value().isEmpty())
                continue;
            const TagCategoryMerge *m = TagCategories::mergeFor(
                m_categoryMerges, siteKey, it.key());
            if (m) {
                appendGroup(m->target, it.value());
                continue;
            }
            const QString key = TagCategories::normalizeKey(it.key());
            customGroups[key] << it.value();
            labels.insert(key, TagCategories::displayTarget(it.key()));
        }
        // Fixed order (Artist, Character, Copyright, General, Meta) even
        // when a merge renames or combines them; native custom categories
        // (weird boorus) follow after.
        const QList<QPair<QString, QString>> order = {
            {QStringLiteral("artist"), tr("Artist")},
            {QStringLiteral("character"), tr("Character")},
            {QStringLiteral("copyright"), tr("Copyright")},
            {QStringLiteral("general"), tr("General")},
            {QStringLiteral("meta"), tr("Meta")},
        };
        for (const auto &[bucket, fallback] : order) {
            const QStringList tags = groups.value(bucket);
            if (tags.isEmpty())
                continue;
            addTagGroup(m_tagLayout, labels.value(bucket, fallback),
                        tags.join(QChar::Space),
                        UiIcons::tagBucketColor(bucket).name());
        }
        for (auto it = customGroups.begin(); it != customGroups.end();
             ++it) {
            addTagGroup(m_tagLayout,
                        labels.value(it.key(),
                                     TagCategories::displayTarget(it.key())),
                        it.value().join(QChar::Space),
                        UiIcons::tagBucketColor(QStringLiteral("custom"))
                            .name());
        }
    }
    if (p.isRemote || p.notesCached || !p.cachedNotes.isEmpty())
        renderMetaSections();
    else
        m_metaSectionStart = m_tagLayout->count(); // tail starts empty
    m_tagLayout->addStretch(1);
}

QString ViewerPage::metaKey() const {
    if (m_row < 0 || m_row >= m_posts.size())
        return {};
    const Post &p = m_posts[m_row];
    // Key form (stamped entry key wins): the fetcher caches under the key
    // it was given, never the display label - lookups must match it or
    // cached comments are invisible and every view refetches.
    QString key =
        !p.siteKey.isEmpty() ? p.siteKey : RemotePosts::keyForLabel(p.siteName);
    if (key.isEmpty()) {
        // Downloaded rows: MetaParser keeps no site label, but the folder
        // name/post URL still resolves the entry. Comments stay online for
        // those rows, so they need the same key as remote ones.
        if (const BooruSite *e = RemotePosts::entryForPost(p))
            key = e->key;
    }
    if (key.isEmpty() || p.id == 0)
        return {};
    return key + u'#' + QString::number(p.id);
}

QString ViewerPage::metaProbeText() const {
    // Post page + failure reason, no URLs/secrets leak (redact first).
    if (m_row < 0 || m_row >= m_posts.size())
        return {};
    const Post &p = m_posts.at(m_row);
    const QString why = m_metaFailureReason.value(metaKey());
    return QStringLiteral("Post: %1\n\n%2")
        .arg(RemotePosts::redactSecrets(p.postUrl.isEmpty() ? p.fileUrl
                                                            : p.postUrl),
             why.isEmpty() ? QStringLiteral("(no reason reported)")
                           : why);
}


void ViewerPage::addTagGroup(QBoxLayout *lay, const QString &name, const QString &tags,
                             const QString &color) {
    const QStringList list = tags.split(QChar::Space, Qt::SkipEmptyParts);
    if (list.isEmpty())
        return; // no header for empty groups (was: `Name (0)`)
    auto *hl = new QLabel(QStringLiteral("%1 (%2)").arg(name).arg(list.size()), this);
    hl->setStyleSheet(QStringLiteral("color:#4a5068;font-size:10px;"));
    lay->addWidget(hl);
    auto *flow = new FlowLayout(nullptr, 0, 3, 3);
    for (const QString &t : list) {
        QString label = t;
        auto *b = new QPushButton(label.replace(u'_', u' '), this);
        b->setFlat(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setStyleSheet(
            QStringLiteral("text-align:left;color:%1;padding:2px 6px;").arg(color));
        connect(b, &QPushButton::clicked, this, [this, t] { emit tagActivated(t); });
        b->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(b, &QPushButton::customContextMenuRequested, this,
                [this, t, b](const QPoint &pos) {
                    emit tagContextRequested(t, b->mapToGlobal(pos));
                });
        flow->addWidget(b);
    }
    lay->addLayout(flow);
}

