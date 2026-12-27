#include "mainwindow.h"

#include "bulktagedit.h"
#include "desktopfiles.h"
#include "filehash.h"
#include "genaimetadata.h"
#include "genaimetadatadialog.h"
#include "genaistore.h"
#include "genaitagdialog.h"
#include "genaitags.h"
#include "queryor.h"
#include "tabbar.h"
#include "tagtypes.h"
#include "uicons.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCompleter>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>

namespace {

const QStringList &genAiMediaExtensions() {
    static const QStringList exts = {
        QStringLiteral("png"), QStringLiteral("jpg"),
        QStringLiteral("jpeg"), QStringLiteral("webp")};
    return exts;
}

bool isGenAiMedia(const QString &path) {
    return genAiMediaExtensions().contains(
        QFileInfo(path).suffix().toLower());
}

QStringList collectGenAiFiles(const QStringList &paths) {
    QStringList files;
    QSet<QString> seen;
    for (const QString &raw : paths) {
        const QFileInfo fi(raw);
        if (fi.isDir()) {
            QDirIterator it(fi.absoluteFilePath(), QDir::Files,
                            QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString p = it.next();
                if (!isGenAiMedia(p) || seen.contains(p))
                    continue;
                seen.insert(p);
                files << p;
            }
        } else if (fi.isFile() && isGenAiMedia(raw) && !seen.contains(raw)) {
            seen.insert(raw);
            files << raw;
        }
    }
    return files;
}

QString genaiBucket(const QString &ns) {
    if (ns.isEmpty())
        return QStringLiteral("general");
    const QString n = ns.toLower();
    if (n == QStringLiteral("model"))
        return QStringLiteral("model");
    if (n == QStringLiteral("lora"))
        return QStringLiteral("lora");
    if (n == QStringLiteral("artist") || n == QStringLiteral("creator"))
        return QStringLiteral("artist");
    if (n == QStringLiteral("character") || n == QStringLiteral("char"))
        return QStringLiteral("character");
    if (n == QStringLiteral("copyright") || n == QStringLiteral("series") ||
        n == QStringLiteral("studio") || n == QStringLiteral("franchise"))
        return QStringLiteral("copyright");
    if (n == QStringLiteral("meta") || n == QStringLiteral("title"))
        return QStringLiteral("meta");
    return QStringLiteral("custom");
}

QString genaiTitle(const QString &ns) {
    if (ns.isEmpty())
        return QStringLiteral("GENERAL");
    QString s = ns;
    s.replace(u'_', u' ');
    return s.toUpper();
}

QString shortFile(const GenAiStore::StagedFile &s) {
    return QFileInfo(s.source).fileName();
}

QVector<GenAiStore::StagedFile> stageGenAiFiles(
    const QStringList &paths, const GenAiTags::Vocabulary &vocab,
    const GenAiTags::Options &options, const QSet<QString> &known) {
    QVector<GenAiStore::StagedFile> out;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const QString &src : paths) {
        const QFileInfo fi(src);
        GenAiStore::StagedFile s;
        s.source = src;
        s.ext = fi.suffix().toLower();
        s.bytes = fi.size();
        s.addedMs = now;
        s.sha256 = fileContentSha256(src);
        if (s.sha256.isEmpty()) {
            s.error = QObject::tr("Cannot read file");
            out << s;
            continue;
        }
        if (known.contains(s.sha256)) {
            s.duplicate = true;
            out << s;
            continue;
        }
        s.parsed = GenAi::parseFile(src);
        s.tags = GenAiTags::extract(s.parsed.metadata, vocab, options);
        out << s;
    }
    return out;
}

QVector<GenAiStore::CommittedFile> commitGenAiFiles(
    const QVector<GenAiStore::StagedFile> &approved, const QString &destDir) {
    QVector<GenAiStore::CommittedFile> out;
    QDir().mkpath(destDir);
    for (const GenAiStore::StagedFile &s : approved) {
        GenAiStore::CommittedFile c;
        c.sha256 = s.sha256;
        if (!s.error.isEmpty()) {
            c.error = s.error;
            out << c;
            continue;
        }
        const QString name =
            s.ext.isEmpty() ? s.sha256 : s.sha256 + u'.' + s.ext;
        const QString target = QDir(destDir).filePath(name);
        c.target = target;
        if (QFileInfo::exists(target)) {
            c.error = QObject::tr("Already in the GenAI folder");
            out << c;
            continue;
        }
        const QString part = target + QStringLiteral(".part");
        QFile::remove(part);
        if (!QFile::copy(s.source, part)) {
            c.error = QObject::tr("Cannot copy into the GenAI folder");
            out << c;
            continue;
        }
        QFile::remove(target);
        if (!QFile::rename(part, target)) {
            QFile::remove(part);
            c.error = QObject::tr("Cannot move the copy into place");
            out << c;
            continue;
        }
        GenAiStore::Record rec = GenAiStore::fromParsed(
            s.sha256, name, s.ext, s.bytes, s.source, s.parsed, s.tags,
            s.addedMs);
        if (!s.reviewedTags.isEmpty())
            rec.tags = s.reviewedTags;
        rec.manualOverride = s.manualOverride;
        QString sidecarError;
        if (!GenAiStore::writeSidecar(destDir, rec, s.parsed,
                                      &sidecarError)) {
            // The media is already there; the orphan scan can rebuild the
            // sidecar later. Report but keep the import.
            c.error = sidecarError;
        }
        c.ok = true;
        out << c;
    }
    return out;
}

QVector<GenAiStore::Record> scanGenAiOrphans(
    const QString &dir, const QSet<QString> &known,
    const GenAiTags::Vocabulary &vocab, const GenAiTags::Options &options) {
    QVector<GenAiStore::Record> out;
    if (dir.isEmpty() || !QDir(dir).exists())
        return out;
    QDirIterator it(dir, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (!isGenAiMedia(path))
            continue;
        const QFileInfo fi(path);
        const QString stem = fi.completeBaseName();
        QString hash = HydrusStore::isSha256Hex(stem) ? stem.toLower()
                                                       : fileContentSha256(path);
        if (hash.isEmpty() || known.contains(hash))
            continue;
        const GenAi::Result parsed = GenAi::parseFile(path);
        GenAiTags::TagSet tags =
            GenAiTags::extract(parsed.metadata, vocab, options);
        bool manual = false;
        const QString sidecar =
            GenAiStore::sidecarPathFor(dir, fi.fileName());
        const QStringList sidecarTags =
            GenAiStore::readSidecarTags(sidecar, &manual);
        GenAiStore::Record r = GenAiStore::fromParsed(
            hash, fi.fileName(), fi.suffix().toLower(), fi.size(), QString(),
            parsed, tags, fi.lastModified().toMSecsSinceEpoch());
        if (manual) {
            r.tags = sidecarTags;
            r.manualOverride = true;
        } else if (!QFileInfo::exists(sidecar)) {
            // Keep the library self-describing even for files copied in
            // by hand; an existing sidecar is never overwritten here.
            GenAiStore::writeSidecar(dir, r, parsed);
        }
        out << r;
    }
    return out;
}

} // namespace

bool MainWindow::isGenAiTab() {
    const BrowserTab *t = currentTab();
    return t && t->isGenAi;
}

bool MainWindow::ensureGenAiDb() {
    const QString dbPath = effectiveGenAiDbPath(m_settings);
    if (m_genaiDb.isOpen() && m_genaiDb.path() == dbPath)
        return true;
    m_genaiDb.close();
    const QString dir = effectiveGenAiDir(m_settings);
    if (!QDir().mkpath(dir)) {
        QMessageBox::warning(
            this, tr("GenAI"),
            tr("Cannot create the GenAI media folder:\n%1").arg(dir));
        return false;
    }
    if (!m_genaiDb.open(dbPath)) {
        QMessageBox::warning(
            this, tr("GenAI"),
            tr("Cannot open the GenAI database:\n%1").arg(dbPath));
        return false;
    }
    return true;
}

void MainWindow::openGenAiTab() {
    if (!m_settings.genaiTab) {
        QMessageBox::information(
            this, tr("GenAI"),
            tr("Enable the GenAI tab in Preferences → GenAI first."));
        return;
    }
    if (!ensureGenAiDb())
        return;
    auto *t = new BrowserTab();
    t->isGenAi = true;
    t->sort = QStringLiteral("added");
    t->title = tr("GenAI");
    m_tabs.append(t);
    m_tabBar->addTab(QString());
    updateTabTitle(static_cast<int>(m_tabs.size()) - 1);
    m_tabBar->setCurrentIndex(static_cast<int>(m_tabs.size()));
    saveTabsNow();
}

void MainWindow::loadGenAiTab(BrowserTab *t) {
    if (!t || !t->isGenAi)
        return;
    if (!ensureGenAiDb()) {
        m_scanBar->setVisible(false);
        hideTabLoading(t);
        return;
    }
    const QString dir = effectiveGenAiDir(m_settings);
    const QVector<GenAiStore::Record> rows = m_genaiDb.list();
    t->localPosts.clear();
    t->localPosts.reserve(rows.size());
    int n = 0;
    for (const GenAiStore::Record &r : rows) {
        if ((++n & 0xFF) == 0)
            pumpBusyUi();
        t->localPosts.append(r.toPost(dir));
    }
    m_scanBar->setVisible(false);
    setSidebarLoading(false);
    m_countLabel->setText(tr("%1 posts").arg(t->localPosts.size()));
    updateDots();
    rebuildGenAiSidebar();
    applyGenAiFilter();
    hideTabLoading(t);
    maybeScanGenAiOrphans(false);
}

GenAiTags::Vocabulary MainWindow::genAiVocabulary() {
    QHash<QString, QString> hydrus;
    if (m_settings.hydrusTagLookups || m_settings.hydrusTab)
        hydrus = hydrusNamespaceBuckets();
    const QHash<QString, QString> cached = m_tagCache.isOpen()
                                               ? m_tagCache.bucketMap(0)
                                               : QHash<QString, QString>();
    QHash<QString, QString> manual;
    for (auto it = m_settings.manualTagTypes.begin();
         it != m_settings.manualTagTypes.end(); ++it)
        manual.insert(it.key(), it.value());
    return GenAiTags::buildVocabulary(cached, hydrus, manual);
}

GenAiTags::Options MainWindow::genAiTagOptions() const {
    GenAiTags::Options o;
    o.useVocabulary = m_settings.genaiUseVocabulary;
    o.includePromptWords = m_settings.genaiExtractTags;
    o.extractPromptTags = m_settings.genaiExtractTags;
    // A generated image has no artist role; keep those tags searchable in
    // General instead of growing an Artist section.
    o.dropArtist = true;
    return o;
}

QHash<QString, QString> MainWindow::genAiCachedBuckets(const QStringList &tags) {
    QHash<QString, QString> out;
    if (tags.isEmpty())
        return out;
    const QString backend = classifyBackendKey(m_settings.classifyBackend);
    if (backend == QStringLiteral("hydrus")) {
        if (!m_settings.hydrusTagLookups && !m_settings.hydrusTab)
            return out;
        QSet<QString> set;
        for (const QString &t : tags)
            set.insert(t);
        return hydrusBucketsFor(set);
    }
    TagTypeCache cache;
    if (!cache.open(effectiveTagTypesDbPath(m_settings)))
        return out;
    for (const QString &tag : tags) {
        int type = TagTypes::kTransientFailure;
        if (!cache.get(tag, type))
            continue;
        if (type != TagTypes::kUnknownTag)
            out.insert(tag, TagTypes::bucketForType(type));
    }
    cache.close();
    return out;
}

GenAiTags::TagSet MainWindow::genAiExtractTags(
    const GenAi::Metadata &metadata, const GenAiTags::Vocabulary &vocab) {
    const GenAiTags::Options options = genAiTagOptions();
    GenAiTags::TagSet tags = GenAiTags::extract(metadata, vocab, options);
    QStringList candidates = GenAiTags::promptCandidates(metadata, options);
    for (const QString &tag : tags.general) {
        if (!candidates.contains(tag))
            candidates << tag;
    }
    const QHash<QString, QString> cached = genAiCachedBuckets(candidates);
    if (cached.isEmpty())
        return tags;
    GenAiTags::Vocabulary aug = vocab;
    for (auto it = cached.begin(); it != cached.end(); ++it) {
        const QString bucket = it.value() == QStringLiteral("artist")
                                   ? QStringLiteral("general")
                                   : it.value();
        aug.bucketByTag.insert(it.key(), bucket);
        aug.known.insert(it.key());
    }
    return GenAiTags::extract(metadata, aug, options);
}

void MainWindow::classifyGenAiStaged() {
    if (m_genaiStaged.isEmpty()) {
        startGenAiReview();
        return;
    }
    const GenAiTags::Options options = genAiTagOptions();
    QStringList candidates;
    QSet<QString> seen;
    for (const GenAiStore::StagedFile &s : m_genaiStaged) {
        if (s.duplicate || !s.error.isEmpty())
            continue;
        // Query whole prompt clauses too: the local vocabulary can split a
        // common multiword character into known single words, which would
        // otherwise never reach the backend.
        QStringList tags = GenAiTags::promptCandidates(s.parsed.metadata, options);
        for (const QString &tag : s.tags.general) {
            if (!tags.contains(tag))
                tags << tag;
        }
        for (const QString &tag : tags) {
            if (seen.contains(tag))
                continue;
            seen.insert(tag);
            candidates << tag;
        }
    }
    QHash<QString, QString> known = genAiCachedBuckets(candidates);
    m_genaiClassifyKnown = known;
    QStringList missing;
    for (const QString &tag : candidates) {
        if (!known.contains(tag))
            missing << tag;
    }
    const QString backend = classifyBackendKey(m_settings.classifyBackend);
    // Import is an explicit action, so an online backend is used even when
    // the browsing/scanning auto switch is off. Cached verdicts still answer
    // first, and only misses are fetched.
    if (missing.isEmpty() || !classifyBackendIsOnline(backend)) {
        applyGenAiBucketsAndReview(m_genaiClassifyKnown);
        m_genaiClassifyKnown.clear();
        return;
    }
    missing.sort();
    statusBar()->showMessage(
        tr("Classifying %1 AI prompt tag(s)…").arg(missing.size()));
    m_genaiFetcher->setBackend(backend, m_settings.classifyCustomUrl,
                               m_settings.classifyCustomFormat);
    m_genaiFetcher->fetch(missing, effectiveTagTypesDbPath(m_settings));
}

void MainWindow::applyGenAiBucketsAndReview(
    const QHash<QString, QString> &buckets) {
    if (buckets.isEmpty()) {
        startGenAiReview();
        return;
    }
    GenAiTags::Vocabulary vocab = genAiVocabulary();
    for (auto it = buckets.begin(); it != buckets.end(); ++it) {
        const QString bucket = it.value() == QStringLiteral("artist")
                                   ? QStringLiteral("general")
                                   : it.value();
        vocab.bucketByTag.insert(it.key(), bucket);
        vocab.known.insert(it.key());
    }
    const GenAiTags::Options options = genAiTagOptions();
    for (GenAiStore::StagedFile &s : m_genaiStaged) {
        if (s.duplicate || !s.error.isEmpty())
            continue;
        s.tags = GenAiTags::extract(s.parsed.metadata, vocab, options);
    }
    startGenAiReview();
}

void MainWindow::onGenAiClassifyFinished(
    const QHash<QString, QString> &buckets) {
    m_scanBar->setVisible(false);
    QHash<QString, QString> all = m_genaiClassifyKnown;
    m_genaiClassifyKnown.clear();
    for (auto it = buckets.begin(); it != buckets.end(); ++it)
        all.insert(it.key(), it.value());
    const QString backendError = m_genaiFetcher->backendError();
    const int failed = m_genaiFetcher->failures();
    if (!backendError.isEmpty())
        statusBar()->showMessage(backendError, 12000);
    else if (failed > 0)
        statusBar()->showMessage(
            tr("AI prompt tag classification: %1 failed (network), will "
               "retry next import")
                .arg(failed),
            10000);
    applyGenAiBucketsAndReview(all);
}

QString MainWindow::genAiSummary(const GenAi::Metadata &m) const {
    QStringList parts;
    if (!m.software.isEmpty())
        parts << GenAi::softwareLabel(m.software);
    if (!m.modelName.isEmpty())
        parts << m.modelName;
    if (!m.sampler.isEmpty())
        parts << m.sampler;
    if (m.steps > 0)
        parts << tr("%1 steps").arg(m.steps);
    if (m.cfg > 0)
        parts << tr("CFG %1").arg(QString::number(m.cfg, 'g', 4));
    if (!m.seed.isEmpty())
        parts << tr("seed %1").arg(m.seed);
    if (m.width > 0 && m.height > 0)
        parts << QStringLiteral("%1x%2").arg(m.width).arg(m.height);
    return parts.join(QStringLiteral(" · "));
}

void MainWindow::applyGenAiFilter() {
    BrowserTab *t = currentTab();
    if (!t || !t->isGenAi)
        return;
    const QueryOr::ParsedQuery pq = QueryOr::parse(t->searchQuery);
    QStringList inc, exc;
    splitIncExc(t->activeTags + pq.andTokens, inc, exc);
    QVector<Post> out;
    int n = 0;
    for (const Post &p : t->localPosts) {
        if ((++n & 0xFF) == 0)
            pumpBusyUi();
        if (t->genaiOnlyNoMeta && p.hasMeta)
            continue;
        if (!matchesTokens(p, inc, exc))
            continue;
        if (!groupsMatch(p, pq.groups))
            continue;
        out.append(p);
    }
    const auto tagCount = [](const Post &p) {
        int n = 0;
        for (auto it = p.customTags.begin(); it != p.customTags.end(); ++it)
            n += static_cast<int>(it.value().size());
        n += static_cast<int>(
            p.tagsGeneral.split(QChar::Space, Qt::SkipEmptyParts).size());
        return n;
    };
    if (t->sort == QStringLiteral("id-asc")) {
        std::stable_sort(out.begin(), out.end(),
                         [](const Post &a, const Post &b) {
                             return a.date < b.date;
                         });
    } else if (t->sort == QStringLiteral("id-desc")) {
        std::stable_sort(out.begin(), out.end(),
                         [](const Post &a, const Post &b) {
                             return a.date > b.date;
                         });
    } else if (t->sort == QStringLiteral("score-desc")) {
        std::stable_sort(out.begin(), out.end(),
                         [&tagCount](const Post &a, const Post &b) {
                             return tagCount(a) > tagCount(b);
                         });
    } else if (t->sort == QStringLiteral("score-asc")) {
        std::stable_sort(out.begin(), out.end(),
                         [&tagCount](const Post &a, const Post &b) {
                             return tagCount(a) < tagCount(b);
                         });
    } else if (t->sort == QStringLiteral("random")) {
        sortPosts(out, QStringLiteral("random"));
    }
    presentLocalPage(out);
    updateResultLabel();
    updateTabTitle(m_curTab);
}

void MainWindow::rebuildGenAiSidebar() {
    BrowserTab *t = currentTab();
    if (!t || !t->isGenAi)
        return;
    setSidebarLoading(false);
    for (int i = 0; i < 5 && i < m_sideSplit->count(); ++i)
        m_sideSplit->widget(i)->setVisible(false);
    for (auto it = m_customSections.begin(); it != m_customSections.end(); ++it)
        it->box->setVisible(false);

    QHash<QString, QHash<QString, int>> counts; // namespace -> tag -> count
    int n = 0;
    for (const Post &p : t->localPosts) {
        if ((++n & 0xFF) == 0)
            pumpBusyUi();
        for (auto it = p.customTags.begin(); it != p.customTags.end(); ++it) {
            for (const QString &tag : it.value()) {
                if (!tag.trimmed().isEmpty())
                    counts[it.key()][tag]++;
            }
        }
        const auto addBlob = [&counts](const QString &blob,
                                       const QString &ns) {
            for (const QString &tag :
                 blob.split(QChar::Space, Qt::SkipEmptyParts))
                counts[ns][tag]++;
        };
        addBlob(p.tagsArtist, QStringLiteral("artist"));
        addBlob(p.tagsCharacter, QStringLiteral("character"));
        addBlob(p.tagsCopyright, QStringLiteral("copyright"));
        addBlob(p.tagsMeta, QStringLiteral("meta"));
        addBlob(p.tagsGeneral, QString());
    }

    const QStringList preferred = {
        QStringLiteral("model"),     QStringLiteral("lora"),
        QStringLiteral("character"), QStringLiteral("copyright"),
        QString(),                   QStringLiteral("meta"),
    };
    QStringList order;
    for (const QString &ns : preferred) {
        if (counts.contains(ns))
            order << ns;
    }
    QStringList rest = counts.keys();
    std::sort(rest.begin(), rest.end(), [](const QString &a, const QString &b) {
        return a.compare(b, Qt::CaseInsensitive) < 0;
    });
    for (const QString &ns : rest) {
        if (!order.contains(ns))
            order << ns;
    }

    auto top = [](const QHash<QString, int> &m) {
        QVector<QPair<QString, int>> v;
        v.reserve(m.size());
        for (auto it = m.begin(); it != m.end(); ++it)
            v.append({it.key(), it.value()});
        std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) {
            if (a.second != b.second)
                return a.second > b.second;
            return a.first < b.first;
        });
        if (v.size() > 30)
            v.resize(30);
        return v;
    };

    for (const QString &ns : order) {
        const QVector<QPair<QString, int>> entries = top(counts.value(ns));
        auto sec = m_customSections.find(ns);
        if (sec == m_customSections.end()) {
            auto *box = new QWidget(this);
            auto *lay = new QVBoxLayout(box);
            lay->setContentsMargins(0, 0, 0, 0);
            lay->setSpacing(2);
            auto *title = new QLabel(this);
            title->setStyleSheet(QStringLiteral(
                "color:#4a5068;font-size:10px;font-weight:bold;"));
            lay->addWidget(title);
            auto *list = new QListWidget(this);
            list->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
            list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            lay->addWidget(list, 1);
            box->setMinimumHeight(52);
            m_sideSplit->addWidget(box);
            m_sideSplit->setStretchFactor(m_sideSplit->count() - 1, 1);
            connect(list, &QListWidget::itemClicked, this,
                    &MainWindow::onTagClicked);
            list->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(list, &QListWidget::customContextMenuRequested, this,
                    &MainWindow::onTagContextMenu);
            sec = m_customSections.insert(ns, {box, title, list});
        }
        sec->title->setText(genaiTitle(ns));
        sec->list->clear();
        const QColor color = UiIcons::tagBucketColor(genaiBucket(ns));
        for (const auto &[tag, n] : entries) {
            const QString token = ns.isEmpty() ? tag : ns + u':' + tag;
            QString shown = tag;
            shown.replace(u'_', u' ');
            auto *item = new QListWidgetItem(
                QStringLiteral("%1  (%2)").arg(shown).arg(n));
            item->setData(Qt::UserRole, token);
            item->setForeground(color);
            if (m_activeTags.contains(token)) {
                QFont f = item->font();
                f.setBold(true);
                item->setFont(f);
            }
            sec->list->addItem(item);
        }
        sec->box->setVisible(!entries.isEmpty());
        const int n = static_cast<int>(qMin<qsizetype>(entries.size(), 30));
        sec->box->setMaximumHeight(
            n <= 3 && n > 0 ? 18 + n * 22 + 6 : QWIDGETSIZE_MAX);
    }
    for (auto it = m_customSections.begin(); it != m_customSections.end(); ++it) {
        if (!order.contains(it.key()))
            it->box->setVisible(false);
    }
    applySidebarScrollMode();
}

void MainWindow::setGenAiNoMetaOnly(bool on) {
    BrowserTab *t = currentTab();
    if (!t || !t->isGenAi)
        return;
    t->genaiOnlyNoMeta = on;
    if (m_genaiNoMetaBtn) {
        m_genaiNoMetaBtn->blockSignals(true);
        m_genaiNoMetaBtn->setChecked(on);
        m_genaiNoMetaBtn->blockSignals(false);
    }
    applyGenAiFilter();
}

void MainWindow::showGenAiImportMenu() {
    if (!m_genaiImportBtn)
        return;
    QMenu menu(this);
    QAction *files = menu.addAction(
        UiIcons::icon(QStringLiteral("plus")), tr("Add files…"));
    connect(files, &QAction::triggered, this, &MainWindow::importGenAiFiles);
    QAction *folder = menu.addAction(
        UiIcons::icon(QStringLiteral("folder-open")), tr("Add folder…"));
    connect(folder, &QAction::triggered, this, &MainWindow::importGenAiFolder);
    menu.addSeparator();
    QAction *rescan = menu.addAction(
        UiIcons::icon(QStringLiteral("refresh-cw")),
        tr("Scan media folder for new files"));
    connect(rescan, &QAction::triggered, this,
            [this] { maybeScanGenAiOrphans(true); });
    menu.exec(m_genaiImportBtn->mapToGlobal(
        QPoint(0, m_genaiImportBtn->height())));
}

void MainWindow::importGenAiFiles() {
    QStringList filters;
    for (const QString &e : genAiMediaExtensions())
        filters << QStringLiteral("*.") + e;
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, tr("Add files to GenAI"), QDir::homePath(),
        tr("Images (%1);;All files (*)").arg(filters.join(u' ')));
    if (!paths.isEmpty())
        importGenAiPaths(paths, QString());
}

void MainWindow::importGenAiFolder() {
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("Add a folder to GenAI"), QDir::homePath());
    if (!dir.isEmpty())
        importGenAiPaths({dir}, QString());
}

void MainWindow::importGenAiPaths(const QStringList &paths,
                                  const QString &source) {
    if (!ensureGenAiDb())
        return;
    if (m_genaiStageWatcher || m_genaiCommitWatcher ||
        (m_genaiFetcher && m_genaiFetcher->isActive())) {
        statusBar()->showMessage(
            tr("A GenAI import is already running."), 4000);
        return;
    }
    const QStringList files = collectGenAiFiles(paths);
    if (files.isEmpty()) {
        QMessageBox::information(
            this, tr("GenAI"),
            tr("No PNG, JPEG or WebP files found in the selection."));
        return;
    }
    QSet<QString> known;
    for (const GenAiStore::Record &r : m_genaiDb.list())
        known.insert(r.sha256);
    const GenAiTags::Vocabulary vocab = genAiVocabulary();
    const GenAiTags::Options options = genAiTagOptions();
    m_genaiImportSource = source;
    m_genaiImportDir = effectiveGenAiDir(m_settings);
    m_genaiImportNew = 0;
    m_genaiImportDup = 0;
    m_genaiImportSkip = 0;
    m_genaiImportFail = 0;
    m_genaiImportNoMeta = 0;
    m_genaiStaged.clear();
    m_genaiApproved.clear();
    m_genaiReviewIndex = 0;
    m_genaiAutoApprove = false;

    m_genaiProgress = new QProgressDialog(
        tr("Reading AI metadata…"), QString(), 0, 0, this);
    m_genaiProgress->setWindowModality(Qt::WindowModal);
    m_genaiProgress->setCancelButton(nullptr);
    m_genaiProgress->setMinimumDuration(0);
    m_genaiProgress->show();

    auto *watcher =
        new QFutureWatcher<QVector<GenAiStore::StagedFile>>(this);
    m_genaiStageWatcher = watcher;
    connect(watcher,
            &QFutureWatcher<QVector<GenAiStore::StagedFile>>::finished, this,
            [this, watcher] {
                m_genaiStaged = watcher->result();
                watcher->deleteLater();
                if (m_genaiStageWatcher == watcher)
                    m_genaiStageWatcher = nullptr;
                if (m_genaiProgress) {
                    m_genaiProgress->close();
                    m_genaiProgress->deleteLater();
                    m_genaiProgress = nullptr;
                }
                for (const GenAiStore::StagedFile &s : m_genaiStaged) {
                    if (s.duplicate)
                        ++m_genaiImportDup;
                    else if (!s.error.isEmpty())
                        ++m_genaiImportFail;
                    else if (s.parsed.status != GenAi::Status::Success &&
                             s.tags.isEmpty())
                        ++m_genaiImportNoMeta;
                }
                m_genaiReviewIndex = 0;
                m_genaiAutoApprove = !m_settings.genaiReviewImport;
                if (m_genaiStaged.isEmpty()) {
                    finishGenAiImport();
                    return;
                }
                classifyGenAiStaged();
            });
    watcher->setFuture(QtConcurrent::run(&stageGenAiFiles, files, vocab,
                                        options, known));
}

void MainWindow::startGenAiReview() {
    if (m_genaiReviewIndex < 0)
        m_genaiReviewIndex = 0;
    while (m_genaiReviewIndex < m_genaiStaged.size()) {
        GenAiStore::StagedFile s = m_genaiStaged.at(m_genaiReviewIndex);
        if (s.duplicate || !s.error.isEmpty()) {
            ++m_genaiReviewIndex;
            continue;
        }
        if (!m_settings.genaiReviewImport || m_genaiAutoApprove) {
            s.reviewedTags.clear();
            s.manualOverride = false;
            m_genaiApproved.append(s);
            ++m_genaiReviewIndex;
            continue;
        }
        GenAiTagDialog dlg(
            tr("Review AI tags"), shortFile(s),
            genAiSummary(s.parsed.metadata), s.parsed.metadata.prompt,
            s.tags.flatTags(), s.tags.flatTags(), true, s.source, false,
            this);
        const int rc = dlg.exec();
        if (rc != QDialog::Accepted ||
            dlg.action() == GenAiTagDialog::Action::Cancel) {
            break;
        }
        if (dlg.action() == GenAiTagDialog::Action::Skip) {
            ++m_genaiImportSkip;
            ++m_genaiReviewIndex;
            continue;
        }
        s.reviewedTags = dlg.tags();
        s.manualOverride = dlg.changed();
        if (dlg.saveAllRemaining())
            m_genaiAutoApprove = true;
        m_genaiApproved.append(s);
        ++m_genaiReviewIndex;
    }
    if (m_genaiApproved.isEmpty()) {
        finishGenAiImport();
        return;
    }
    commitGenAiApproved();
}

void MainWindow::commitGenAiApproved() {
    if (m_genaiApproved.isEmpty()) {
        finishGenAiImport();
        return;
    }
    m_genaiProgress = new QProgressDialog(
        tr("Copying into the GenAI library…"), QString(), 0, 0, this);
    m_genaiProgress->setWindowModality(Qt::WindowModal);
    m_genaiProgress->setCancelButton(nullptr);
    m_genaiProgress->setMinimumDuration(0);
    m_genaiProgress->show();

    auto *watcher =
        new QFutureWatcher<QVector<GenAiStore::CommittedFile>>(this);
    m_genaiCommitWatcher = watcher;
    const QVector<GenAiStore::StagedFile> approved = m_genaiApproved;
    const QString dest = effectiveGenAiDir(m_settings);
    connect(watcher,
            &QFutureWatcher<QVector<GenAiStore::CommittedFile>>::finished,
            this, [this, watcher, approved, dest] {
                const QVector<GenAiStore::CommittedFile> committed =
                    watcher->result();
                watcher->deleteLater();
                if (m_genaiCommitWatcher == watcher)
                    m_genaiCommitWatcher = nullptr;
                if (m_genaiProgress) {
                    m_genaiProgress->close();
                    m_genaiProgress->deleteLater();
                    m_genaiProgress = nullptr;
                }
                for (const GenAiStore::CommittedFile &c : committed) {
                    if (!c.ok) {
                        ++m_genaiImportFail;
                        continue;
                    }
                    if (c.sha256.isEmpty()) {
                        ++m_genaiImportFail;
                        continue;
                    }
                    const GenAiStore::StagedFile *staged = nullptr;
                    for (const GenAiStore::StagedFile &s : approved) {
                        if (s.sha256 == c.sha256) {
                            staged = &s;
                            break;
                        }
                    }
                    if (!staged)
                        continue;
                    GenAiStore::Record rec = GenAiStore::fromParsed(
                        staged->sha256, QFileInfo(c.target).fileName(),
                        staged->ext, staged->bytes, staged->source,
                        staged->parsed, staged->tags, staged->addedMs);
                    if (!staged->reviewedTags.isEmpty())
                        rec.tags = staged->reviewedTags;
                    rec.manualOverride = staged->manualOverride;
                    if (m_genaiDb.insert(rec))
                        ++m_genaiImportNew;
                    else
                        ++m_genaiImportDup;
                }
                finishGenAiImport();
            });
    watcher->setFuture(QtConcurrent::run(&commitGenAiFiles, approved, dest));
}

void MainWindow::finishGenAiImport() {
    if (m_genaiProgress) {
        m_genaiProgress->close();
        m_genaiProgress->deleteLater();
        m_genaiProgress = nullptr;
    }
    if (m_genaiStageWatcher) {
        m_genaiStageWatcher->deleteLater();
        m_genaiStageWatcher = nullptr;
    }
    if (m_genaiCommitWatcher) {
        m_genaiCommitWatcher->deleteLater();
        m_genaiCommitWatcher = nullptr;
    }
    m_genaiStaged.clear();
    m_genaiApproved.clear();
    m_genaiClassifyKnown.clear();
    m_genaiReviewIndex = 0;
    m_genaiAutoApprove = false;
    if (BrowserTab *t = currentTab(); t && t->isGenAi)
        loadGenAiTab(t);
    QString msg = tr("Imported %1 file(s)").arg(m_genaiImportNew);
    if (m_genaiImportDup)
        msg += tr(", %1 already present").arg(m_genaiImportDup);
    if (m_genaiImportSkip)
        msg += tr(", %1 skipped").arg(m_genaiImportSkip);
    if (m_genaiImportFail)
        msg += tr(", %1 failed").arg(m_genaiImportFail);
    if (m_genaiImportNoMeta)
        msg += tr(", %1 without metadata").arg(m_genaiImportNoMeta);
    statusBar()->showMessage(msg, 12000);
    maybeScanGenAiOrphans(true);
}

void MainWindow::maybeScanGenAiOrphans(bool force) {
    if (m_genaiOrphanWatcher)
        return;
    if (m_genaiOrphanScanDone && !force)
        return;
    if (!ensureGenAiDb())
        return;
    const QString dir = effectiveGenAiDir(m_settings);
    if (!QDir(dir).exists())
        return;
    QSet<QString> known;
    for (const GenAiStore::Record &r : m_genaiDb.list())
        known.insert(r.sha256);
    const GenAiTags::Vocabulary vocab = genAiVocabulary();
    const GenAiTags::Options options = genAiTagOptions();
    auto *watcher = new QFutureWatcher<QVector<GenAiStore::Record>>(this);
    m_genaiOrphanWatcher = watcher;
    connect(watcher, &QFutureWatcher<QVector<GenAiStore::Record>>::finished,
            this, [this, watcher] {
                const QVector<GenAiStore::Record> found = watcher->result();
                watcher->deleteLater();
                if (m_genaiOrphanWatcher == watcher)
                    m_genaiOrphanWatcher = nullptr;
                m_genaiOrphanScanDone = true;
                int added = 0;
                for (const GenAiStore::Record &r : found) {
                    if (m_genaiDb.insert(r))
                        ++added;
                }
                if (added > 0) {
                    statusBar()->showMessage(
                        tr("Indexed %1 existing GenAI file(s)").arg(added),
                        5000);
                    if (BrowserTab *t = currentTab(); t && t->isGenAi)
                        loadGenAiTab(t);
                }
            });
    watcher->setFuture(
        QtConcurrent::run(&scanGenAiOrphans, dir, known, vocab, options));
}

GenAiStore::Record MainWindow::genAiRecordFor(const Post &p) const {
    if (p.sha256.isEmpty() || !m_genaiDb.isOpen())
        return {};
    return m_genaiDb.record(p.sha256);
}

void MainWindow::showGenAiSuggestions(const QString &prefix) {
    BrowserTab *t = currentTab();
    if (!t || !t->isGenAi)
        return;
    const QString p = prefix.trimmed().toLower();
    QHash<QString, int> counts;
    QHash<QString, QString> buckets;
    const auto add = [&](const QString &token, const QString &bucket) {
        if (token.isEmpty() ||
            (!p.isEmpty() && !token.toLower().startsWith(p)))
            return;
        counts[token]++;
        if (!buckets.contains(token))
            buckets.insert(token, bucket);
    };
    for (const Post &post : t->localPosts) {
        for (auto it = post.customTags.begin(); it != post.customTags.end();
             ++it) {
            const QString bucket = genaiBucket(it.key());
            for (const QString &tag : it.value()) {
                add(it.key() + u':' + tag, bucket);
                add(tag, bucket);
            }
        }
        const auto addBlob = [&add](const QString &blob,
                                    const QString &ns,
                                    const QString &bucket) {
            for (const QString &tag :
                 blob.split(QChar::Space, Qt::SkipEmptyParts)) {
                if (!ns.isEmpty())
                    add(ns + u':' + tag, bucket);
                add(tag, bucket);
            }
        };
        addBlob(post.tagsArtist, QStringLiteral("artist"),
                QStringLiteral("artist"));
        addBlob(post.tagsCharacter, QStringLiteral("character"),
                QStringLiteral("character"));
        addBlob(post.tagsCopyright, QStringLiteral("copyright"),
                QStringLiteral("copyright"));
        addBlob(post.tagsMeta, QStringLiteral("meta"), QStringLiteral("meta"));
        addBlob(post.tagsGeneral, QString(), QStringLiteral("general"));
    }
    struct Entry {
        QString tag;
        QString bucket;
        int count = 0;
    };
    QVector<Entry> entries;
    entries.reserve(counts.size());
    for (auto it = counts.begin(); it != counts.end(); ++it)
        entries.append({it.key(), buckets.value(it.key()), it.value()});
    std::sort(entries.begin(), entries.end(),
              [](const Entry &a, const Entry &b) {
                  if (a.count != b.count)
                      return a.count > b.count;
                  if (a.tag.size() != b.tag.size())
                      return a.tag.size() < b.tag.size();
                  return a.tag.compare(b.tag, Qt::CaseInsensitive) < 0;
              });
    if (entries.size() > 30)
        entries.resize(30);
    QStringList words, bs;
    QVector<int> nums;
    for (const Entry &e : entries) {
        words << e.tag;
        bs << e.bucket;
        nums << e.count;
    }
    fillSuggestModel(words, bs, nums);
    if (!words.isEmpty() && m_completer && m_searchEdit &&
        m_searchEdit->isVisible()) {
        m_completer->setCompletionPrefix(prefix);
        m_completer->complete();
    }
}

void MainWindow::showGenAiMetadata(const Post &post) {
    GenAiStore::Record rec = genAiRecordFor(post);
    if (rec.sha256.isEmpty()) {
        statusBar()->showMessage(tr("No GenAI record for this post"), 4000);
        return;
    }
    const QString dir = effectiveGenAiDir(m_settings);
    const QString sidecar =
        GenAiStore::sidecarPathFor(dir, rec.fileName);
    QJsonObject box = GenAiStore::readSidecar(sidecar);
    if (box.isEmpty()) {
        const GenAi::Result parsed =
            GenAi::parseFile(QDir(dir).filePath(rec.fileName));
        box.insert(QStringLiteral("metadata"),
                   GenAi::metadataToJson(parsed.metadata));
        box.insert(QStringLiteral("raw"), parsed.raw);
    }
    GenAiMetadataDialog dlg(rec, box, this);
    dlg.exec();
}

void MainWindow::editGenAiTags(const QVector<Post> &posts) {
    if (posts.isEmpty() || !ensureGenAiDb())
        return;
    BulkTagEditMode mode = BulkTagEditMode::OneByOne;
    if (posts.size() > 1) {
        mode = askBulkTagEditMode(this, tr("Edit AI tags (sidecar)"),
                                  posts.size());
        if (mode == BulkTagEditMode::Cancel)
            return;
    }
    const QString dir = effectiveGenAiDir(m_settings);
    const GenAiTags::Vocabulary vocab = genAiVocabulary();
    int changed = 0;
    if (mode == BulkTagEditMode::AllAtOnce) {
        QVector<GenAiStore::Record> records;
        QVector<QStringList> tagLists;
        for (const Post &p : posts) {
            GenAiStore::Record rec = genAiRecordFor(p);
            if (rec.sha256.isEmpty())
                continue;
            records.append(rec);
            QStringList normalized;
            for (const QString &tag : rec.tags) {
                const QString t = GenAiTags::normalizeTag(tag);
                if (!t.isEmpty())
                    normalized << t;
            }
            tagLists.append(normalized);
        }
        if (records.isEmpty())
            return;
        const QStringList shared = commonTags(tagLists);
        GenAiTagDialog dlg(
            tr("Edit AI tags (sidecar)"), tr("%1 posts").arg(records.size()),
            tr("Saving replaces the tags on every selected post. Only Box's "
               "sidecar and genai.db change; the images are never modified."),
            QString(), shared, shared, false, QString(), true, this);
        if (dlg.exec() == QDialog::Accepted) {
            const QStringList tags = dlg.tags();
            for (const GenAiStore::Record &rec : records) {
                if (m_genaiDb.updateManualTags(rec.sha256, tags)) {
                    GenAiStore::updateSidecarTags(dir, rec.fileName, tags,
                                                  true);
                    ++changed;
                }
            }
        }
    } else {
        for (const Post &p : posts) {
            GenAiStore::Record rec = genAiRecordFor(p);
            if (rec.sha256.isEmpty())
                continue;
            const QString abs = QDir(dir).filePath(rec.fileName);
            const GenAi::Result parsed = GenAi::parseFile(abs);
            const GenAiTags::TagSet autoTags =
                genAiExtractTags(parsed.metadata, vocab);
            const QStringList autoFlat = autoTags.flatTags();
            GenAiTagDialog dlg(
                tr("Edit AI tags (sidecar)"), rec.fileName,
                genAiSummary(parsed.metadata), parsed.metadata.prompt,
                autoFlat, rec.tags, false, abs, false, this);
            if (dlg.exec() != QDialog::Accepted)
                continue;
            if (m_genaiDb.updateManualTags(rec.sha256, dlg.tags())) {
                GenAiStore::updateSidecarTags(dir, rec.fileName, dlg.tags(),
                                              true);
                ++changed;
            }
        }
    }
    if (changed > 0) {
        statusBar()->showMessage(
            tr("Saved GenAI tags for %1 post(s)").arg(changed), 5000);
        if (BrowserTab *t = currentTab(); t && t->isGenAi)
            loadGenAiTab(t);
    }
}

void MainWindow::refreshGenAiMetadata(const QVector<Post> &posts) {
    if (posts.isEmpty() || !ensureGenAiDb())
        return;
    const QString dir = effectiveGenAiDir(m_settings);
    const GenAiTags::Vocabulary vocab = genAiVocabulary();
    int refreshed = 0;
    int failed = 0;
    for (const Post &p : posts) {
        GenAiStore::Record rec = genAiRecordFor(p);
        if (rec.sha256.isEmpty())
            continue;
        const QString abs = QDir(dir).filePath(rec.fileName);
        if (!QFileInfo::exists(abs)) {
            ++failed;
            continue;
        }
        const GenAi::Result parsed = GenAi::parseFile(abs);
        const GenAiTags::TagSet tags =
            genAiExtractTags(parsed.metadata, vocab);
        GenAiStore::Record updated = GenAiStore::fromParsed(
            rec.sha256, rec.fileName, rec.ext, rec.bytes, rec.source, parsed,
            tags, rec.addedMs);
        const bool replaceTags = !rec.manualOverride;
        m_genaiDb.updateParsed(rec.sha256, updated, replaceTags);
        if (!replaceTags) {
            updated.tags = rec.tags;
            updated.manualOverride = true;
        }
        GenAiStore::writeSidecar(dir, updated, parsed);
        ++refreshed;
    }
    if (BrowserTab *t = currentTab(); t && t->isGenAi)
        loadGenAiTab(t);
    QString msg = tr("Refreshed AI metadata for %1 post(s)").arg(refreshed);
    if (failed)
        msg += tr(", %1 missing file(s)").arg(failed);
    statusBar()->showMessage(msg, 8000);
}

void MainWindow::deleteGenAiPosts(const QVector<Post> &posts) {
    if (posts.isEmpty() || !ensureGenAiDb())
        return;
    QVector<Post> withFiles;
    for (const Post &p : posts) {
        if (!p.sha256.isEmpty() || (!p.absFile.isEmpty() &&
                                     QFileInfo::exists(p.absFile)))
            withFiles.append(p);
    }
    if (withFiles.isEmpty())
        return;
    if (QMessageBox::question(
            this, tr("Delete GenAI media"),
            tr("Delete %1 file(s) from the GenAI tab?\n\n"
               "This removes Box's copy from the GenAI media folder, its "
               "sidecar and its genai.db row. The original source files are "
               "not modified.")
                .arg(withFiles.size()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
        QMessageBox::Yes)
        return;

    const QString mediaDir =
        QDir(effectiveGenAiDir(m_settings)).canonicalPath();
    int deleted = 0;
    int failed = 0;
    for (const Post &p : withFiles) {
        const GenAiStore::Record rec = genAiRecordFor(p);
        if (rec.sha256.isEmpty()) {
            ++failed;
            continue;
        }
        const QString path =
            QFileInfo(QDir(effectiveGenAiDir(m_settings)).filePath(rec.fileName))
                .canonicalFilePath();
        if (!path.isEmpty() && QFileInfo::exists(path)) {
            if (mediaDir.isEmpty() ||
                (path != mediaDir && !path.startsWith(mediaDir + u'/'))) {
                ++failed;
                continue;
            }
            if (!QFile::remove(path)) {
                ++failed;
                continue;
            }
        }
        QFile::remove(GenAiStore::sidecarPathFor(
            effectiveGenAiDir(m_settings), rec.fileName));
        if (!m_genaiDb.remove(rec.sha256)) {
            ++failed;
            continue;
        }
        ++deleted;
    }
    if (BrowserTab *t = currentTab(); t && t->isGenAi)
        loadGenAiTab(t);
    if (failed > 0)
        statusBar()->showMessage(
            tr("Deleted %1 GenAI file(s); %2 failed").arg(deleted).arg(failed),
            8000);
    else
        statusBar()->showMessage(
            tr("Deleted %1 GenAI file(s)").arg(deleted), 5000);
}

void MainWindow::recategorizeGenAiTag(const QString &tag,
                                      const QString &bucket) {
    if (!ensureGenAiDb())
        return;
    QString value = tag;
    QString oldNs;
    const qsizetype colon = value.indexOf(u':');
    if (colon > 0) {
        oldNs = GenAiTags::normalizeValue(value.left(colon));
        value = value.mid(colon + 1);
    }
    value = GenAiTags::normalizeValue(value);
    if (value.isEmpty())
        return;
    const QString normalizedBucket =
        TagCategories::classicBucket(bucket).isEmpty()
            ? QStringLiteral("general")
            : TagCategories::classicBucket(bucket);
    const QString newToken =
        normalizedBucket == QStringLiteral("general")
            ? value
            : normalizedBucket + u':' + value;
    const QString dir = effectiveGenAiDir(m_settings);
    int changed = 0;
    for (const GenAiStore::Record &rec : m_genaiDb.list()) {
        QStringList tags;
        bool touched = false;
        for (const QString &raw : rec.tags) {
            const QString t = GenAiTags::normalizeTag(raw);
            const qsizetype c = t.indexOf(u':');
            const QString ns = c > 0 ? t.left(c) : QString();
            const QString v = c > 0 ? t.mid(c + 1) : t;
            if (v == value && (oldNs.isEmpty() || ns == oldNs)) {
                if (!tags.contains(newToken)) {
                    tags << newToken;
                    touched = true;
                }
            } else {
                tags << t;
            }
        }
        if (!touched)
            continue;
        m_genaiDb.updateTagsOnly(rec.sha256, tags);
        GenAiStore::updateSidecarTags(dir, rec.fileName, tags,
                                      rec.manualOverride);
        ++changed;
    }
    if (changed > 0) {
        m_settings.manualTagTypes.insert(value, normalizedBucket);
        saveSettings(m_settings);
        if (BrowserTab *t = currentTab(); t && t->isGenAi)
            loadGenAiTab(t);
        statusBar()->showMessage(
            tr("Recategorised %1 → %2 for %3 post(s)")
                .arg(value, normalizedBucket)
                .arg(changed),
            5000);
    }
}

void MainWindow::showGenAiGridMenu(const QPoint &pos) {
    const QModelIndex clicked = m_grid->indexAt(pos);
    if (!clicked.isValid() || clicked.row() < 0 ||
        clicked.row() >= m_current.size())
        return;
    const QModelIndexList sel = m_grid->selectionModel()->selectedRows();
    bool clickSelected = false;
    for (const QModelIndex &i : sel) {
        if (i.row() == clicked.row()) {
            clickSelected = true;
            break;
        }
    }
    const QModelIndexList rows = clickSelected ? sel : QModelIndexList{clicked};
    QVector<Post> targets;
    for (const QModelIndex &i : rows) {
        if (i.row() >= 0 && i.row() < m_current.size())
            targets.append(m_current.at(i.row()));
    }
    if (targets.isEmpty())
        return;

    QMenu menu(this);
    if (targets.size() == 1) {
        QAction *meta = menu.addAction(
            UiIcons::icon(QStringLiteral("gpu")), tr("View AI metadata…"));
        connect(meta, &QAction::triggered, this,
                [this, one = targets.first()] { showGenAiMetadata(one); });
    }
    QAction *edit = menu.addAction(
        UiIcons::icon(QStringLiteral("tag")), tr("Edit AI tags (sidecar)…"));
    edit->setToolTip(
        tr("Edits Box's sidecar and genai.db tags. The embedded metadata "
           "inside the image is never rewritten."));
    connect(edit, &QAction::triggered, this,
            [this, targets] { editGenAiTags(targets); });
    menu.addSeparator();
    QAction *refresh = menu.addAction(
        UiIcons::icon(QStringLiteral("refresh-cw")),
        tr("Refresh AI metadata"));
    refresh->setToolTip(
        tr("Re-read the embedded metadata and regenerate automatic tags in "
           "Box's sidecar; the image is not modified and manual tag edits "
           "are kept"));
    connect(refresh, &QAction::triggered, this,
            [this, targets] { refreshGenAiMetadata(targets); });
    menu.addSeparator();
    QAction *del = menu.addAction(UiIcons::icon(QStringLiteral("trash-2")),
                                  tr("Delete from disk…"));
    del->setToolTip(
        tr("Removes Box's GenAI media copy, its sidecar and its genai.db "
           "row; the original source file is unchanged"));
    connect(del, &QAction::triggered, this,
            [this, targets] { deleteGenAiPosts(targets); });
    menu.addSeparator();
    if (targets.size() == 1) {
        const Post &p = targets.first();
        if (!p.absFile.isEmpty() && QFileInfo::exists(p.absFile)) {
            QAction *show = menu.addAction(
                UiIcons::icon(QStringLiteral("folder-open")),
                tr("Show in folder"));
            connect(show, &QAction::triggered, this, [path = p.absFile] {
                DesktopFiles::showInFolder(path);
            });
            QAction *copyPath = menu.addAction(
                UiIcons::icon(QStringLiteral("copy")), tr("Copy file path"));
            connect(copyPath, &QAction::triggered, this, [path = p.absFile] {
                QApplication::clipboard()->setText(path);
            });
            QAction *open = menu.addAction(
                UiIcons::icon(QStringLiteral("external-link")),
                tr("Open file"));
            connect(open, &QAction::triggered, this, [path = p.absFile] {
                QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            });
        }
    }
    QAction *copy = menu.addAction(
        UiIcons::icon(QStringLiteral("copy")), tr("Copy file (clipboard)"));
    connect(copy, &QAction::triggered, this, [this, targets] {
        copyPostFilesToClipboard(targets);
    });
    menu.exec(m_grid->viewport()->mapToGlobal(pos));
}

void MainWindow::showGenAiViewerMenu(const Post &post,
                                     const QPoint &globalPos) {
    QMenu menu(this);
    QAction *full = menu.addAction(
        UiIcons::icon(QStringLiteral("eye")),
        m_viewerFullscreen ? tr("Exit fullscreen") : tr("Fullscreen"));
    full->setShortcut(QKeySequence(Qt::Key_F11));
    connect(full, &QAction::triggered, this,
            &MainWindow::toggleViewerFullscreen);
    menu.addSeparator();
    QAction *meta = menu.addAction(
        UiIcons::icon(QStringLiteral("gpu")), tr("View AI metadata…"));
    connect(meta, &QAction::triggered, this,
            [this, post] { showGenAiMetadata(post); });
    QAction *edit = menu.addAction(
        UiIcons::icon(QStringLiteral("tag")), tr("Edit AI tags (sidecar)…"));
    edit->setToolTip(
        tr("Edits Box's sidecar and genai.db tags. The embedded metadata "
           "inside the image is never rewritten."));
    connect(edit, &QAction::triggered, this,
            [this, post] { editGenAiTags({post}); });
    QAction *refresh = menu.addAction(
        UiIcons::icon(QStringLiteral("refresh-cw")),
        tr("Refresh AI metadata"));
    refresh->setToolTip(
        tr("Re-read the embedded metadata and regenerate automatic tags in "
           "Box's sidecar; the image is not modified and manual tag edits "
           "are kept"));
    connect(refresh, &QAction::triggered, this,
            [this, post] { refreshGenAiMetadata({post}); });
    menu.addSeparator();
    QAction *del = menu.addAction(UiIcons::icon(QStringLiteral("trash-2")),
                                  tr("Delete from disk…"));
    del->setToolTip(
        tr("Removes Box's GenAI media copy, its sidecar and its genai.db "
           "row; the original source file is unchanged"));
    connect(del, &QAction::triggered, this, [this, post] {
        deleteGenAiPosts({post});
        backToGrid();
    });
    menu.addSeparator();
    if (!post.absFile.isEmpty() && QFileInfo::exists(post.absFile)) {
        QAction *show = menu.addAction(
            UiIcons::icon(QStringLiteral("folder-open")),
            tr("Show in folder"));
        connect(show, &QAction::triggered, this, [path = post.absFile] {
            DesktopFiles::showInFolder(path);
        });
        QAction *copyPath = menu.addAction(
            UiIcons::icon(QStringLiteral("copy")), tr("Copy file path"));
        connect(copyPath, &QAction::triggered, this, [path = post.absFile] {
            QApplication::clipboard()->setText(path);
        });
        QAction *copy = menu.addAction(
            UiIcons::icon(QStringLiteral("copy")), tr("Copy file (clipboard)"));
        connect(copy, &QAction::triggered, this, [this, post] {
            copyPostFilesToClipboard({post});
        });
        QAction *open = menu.addAction(
            UiIcons::icon(QStringLiteral("external-link")), tr("Open file"));
        connect(open, &QAction::triggered, this, [path = post.absFile] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });
    }
    menu.exec(globalPos);
}
