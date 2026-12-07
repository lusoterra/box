#include "mainwindow.h"
#include "cache.h"
#include "downloadmanager.h"
#include "explicittags.h"
#include "losnimport.h"
#include "metaparser.h"
#include "remotesource.h"
#include "scanner.h"
#include "sidecarintegrity.h"
#include "stray.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonObject>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QUrl>
#include <QtConcurrent>

namespace {
QString cleanPath(const QString &path) {
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

QString shortName(const QString &path) {
    return QFileInfo(path).fileName();
}
} // namespace

void MainWindow::checkDownloadFolderSidecars() {
    if (m_sidecarCheckWatcher)
        return;
    const QString root =
        QDir(QDir::cleanPath(effectiveDownloadDir(m_settings))).absolutePath();
    if (!QFileInfo(root).isDir())
        return;
    m_sidecarCheckCancel = std::make_shared<std::atomic<bool>>(false);
    auto *watcher = new QFutureWatcher<SidecarIntegrity::Report>(this);
    m_sidecarCheckWatcher = watcher;
    connect(watcher, &QFutureWatcher<SidecarIntegrity::Report>::finished, this,
            [this, watcher] {
                if (m_sidecarCheckWatcher != watcher)
                    return;
                m_sidecarCheckWatcher = nullptr;
                watcher->deleteLater();
                if (m_sidecarCheckCancel->load())
                    return;
                const SidecarIntegrity::Report report = watcher->result();
                if (!report.orphans.isEmpty())
                    offerOrphanSidecars(report.orphans);
                if (!report.missing.isEmpty())
                    rebuildMissingSidecars(report.missing);
            });
    watcher->setFuture(QtConcurrent::run(
        [root] { return SidecarIntegrity::scan(root); }));
}

void MainWindow::offerOrphanSidecars(
    const QList<SidecarIntegrity::OrphanSidecar> &orphans) {
    QVector<Post> redl;
    QStringList redlSidecars;
    int noSource = 0;
    for (const SidecarIntegrity::OrphanSidecar &orphan : orphans) {
        Post p;
        if (!SidecarIntegrity::postFromSidecar(orphan.jsonPath, p)) {
            noSource++;
            continue;
        }
        const QUrl page(p.postUrl);
        const QUrl media(p.fileUrl);
        const QUrl hostUrl = page.isValid() && !page.host().isEmpty() ? page
                                                                      : media;
        const QString folder = QFileInfo(orphan.jsonPath).dir().dirName();
        if (folder == Stray::dirName()) {
            p.siteName = Stray::dirName();
        } else if (const BooruSite *e =
                       RemotePosts::entryForHost(hostUrl.host().toLower())) {
            p.siteKey = e->key;
            p.siteName = e->label.isEmpty() ? e->key : e->label;
        } else if (p.siteName.isEmpty() && !folder.isEmpty()) {
            p.siteName = folder;
        }
        redl.append(p);
        redlSidecars << orphan.jsonPath;
    }

    QMessageBox mb(this);
    mb.setIcon(QMessageBox::Warning);
    mb.setWindowTitle(tr("Orphan sidecars"));
    mb.setText(tr("%1 sidecar(s) in the download folder have no media file.")
                   .arg(orphans.size()));
    QString info =
        tr("The recorded posts can be downloaded again, or the orphan JSON "
           "files can be deleted. Keeping them leaves the folder untouched.");
    if (noSource > 0) {
        info += QStringLiteral("\n\n") +
                tr("%1 sidecar(s) have no downloadable media URL and are kept "
                   "either way.")
                    .arg(noSource);
    }
    QStringList sample;
    for (const SidecarIntegrity::OrphanSidecar &orphan : orphans) {
        if (sample.size() >= 5)
            break;
        sample << shortName(orphan.jsonPath);
    }
    if (!sample.isEmpty()) {
        info += QStringLiteral("\n\n") + tr("Examples: %1")
                                             .arg(sample.join(QStringLiteral(", ")));
    }
    mb.setInformativeText(info);
    QAbstractButton *redlBtn = nullptr;
    if (!redl.isEmpty())
        redlBtn = mb.addButton(tr("Redownload posts"), QMessageBox::AcceptRole);
    QAbstractButton *delBtn =
        mb.addButton(tr("Delete sidecars"), QMessageBox::DestructiveRole);
    QAbstractButton *keepBtn = mb.addButton(tr("Keep"), QMessageBox::RejectRole);
    mb.setDefaultButton(qobject_cast<QPushButton *>(keepBtn));
    mb.exec();
    if (redlBtn && mb.clickedButton() == redlBtn) {
        downloadPosts(redl, false);
        for (const QString &path : redlSidecars)
            QFile::remove(path);
        statusBar()->showMessage(
            tr("Re-downloading %1 orphaned post(s)…").arg(redl.size()), 8000);
        invalidateDownloadIndex();
    } else if (mb.clickedButton() == delBtn) {
        int gone = 0;
        for (const SidecarIntegrity::OrphanSidecar &orphan : orphans) {
            if (QFile::remove(orphan.jsonPath))
                gone++;
        }
        statusBar()->showMessage(
            tr("Deleted %1 orphan sidecar(s)").arg(gone), 6000);
    }
}

void MainWindow::rebuildMissingSidecars(
    const QList<SidecarIntegrity::MissingSidecar> &missing) {
    if (m_sidecarRebuildWatcher)
        return;
    SidecarIntegrity::Sources sources;
    if (m_favDb.isOpen()) {
        const auto paths = m_favDb.localPaths();
        for (Post p : m_favDb.list(-1)) {
            QString path = paths.value(favIdentity(p));
            if (path.isEmpty())
                path = p.absFile;
            if (!path.isEmpty())
                sources.byPath.insert(cleanPath(path), p);
            QString md5 = p.md5.trimmed().toLower();
            if (md5.size() != 32)
                md5 = LosnImport::md5FromFileUrl(p.fileUrl);
            if (md5.size() != 32)
                md5.clear();
            if (!md5.isEmpty() && !sources.byMd5.contains(md5))
                sources.byMd5.insert(md5, p);
        }
    }
    const QString root =
        QDir(QDir::cleanPath(effectiveDownloadDir(m_settings))).absolutePath();
    auto cancel = m_sidecarCheckCancel;
    auto *watcher =
        new QFutureWatcher<SidecarIntegrity::RebuildResult>(this);
    m_sidecarRebuildWatcher = watcher;
    connect(watcher, &QFutureWatcher<SidecarIntegrity::RebuildResult>::finished,
            this, [this, watcher, root] {
                if (m_sidecarRebuildWatcher != watcher)
                    return;
                m_sidecarRebuildWatcher = nullptr;
                watcher->deleteLater();
                const SidecarIntegrity::RebuildResult r = watcher->result();
                if (r.written > 0) {
                    invalidateDownloadIndex();
                    // A Downloads/archive tab may have scanned while the
                    // sidecars were still missing: rescan the visible one
                    // now, and flag the others for their next activation.
                    const QString flat = QDir(root).canonicalPath().isEmpty()
                                             ? QDir(root).absolutePath()
                                             : QDir(root).canonicalPath();
                    m_dirtyRoots.insert(flat);
                    if (BrowserTab *t = currentTab();
                        t && !t->isRemote && !t->isFavourites && !t->isHydrus &&
                        !t->isGenAi) {
                        const QString tabRoot =
                            QDir(t->root).canonicalPath().isEmpty()
                                ? QDir(t->root).absolutePath()
                                : QDir(t->root).canonicalPath();
                        if (tabRoot == flat || tabRoot.startsWith(flat + u'/')) {
                            m_dirtyRoots.remove(flat);
                            startScan(t->root);
                        }
                    }
                    statusBar()->showMessage(
                        tr("Rebuilt %1 missing sidecar(s)").arg(r.written),
                        8000);
                }
                if (r.failed > 0) {
                    statusBar()->showMessage(
                        tr("Could not rebuild %1 sidecar(s)").arg(r.failed),
                        8000);
                }
            });
    watcher->setFuture(QtConcurrent::run(
        [missing, sources, root, cancel] {
            ScanCache cache;
            const bool open =
                QFileInfo::exists(ScanCache::dbPathFor(root)) &&
                cache.open(root, explicitTagsHash());
            const SidecarIntegrity::RebuildResult r =
                SidecarIntegrity::rebuild(missing, sources, root,
                                          open ? &cache : nullptr, cancel.get());
            if (open)
                cache.close();
            return r;
        }));
}
