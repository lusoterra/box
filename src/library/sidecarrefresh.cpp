#include "sidecarrefresh.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

namespace SidecarRefresh {
QList<Job> collect(const QString &downloadDir,
                   const QMap<QString, QString> &labelToKey,
                   const QSet<QString> &siteLabels) {
    // Host layout (see RemotePosts::fsTagForPost): folders moved from
    // <Label> to <host>, so resolve either spelling.
    const QMap<QString, QString> hostToKey = RemotePosts::hostKeys();
    QList<Job> out;
    QDirIterator it(downloadDir, {QStringLiteral("*.json")},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QString folder = QFileInfo(it.filePath()).dir().dirName();
        // Scoped refresh: only the chosen site subfolders.
        if (!siteLabels.isEmpty() && !siteLabels.contains(folder))
            continue;
        QString siteKey = labelToKey.value(folder);
        if (siteKey.isEmpty())
            siteKey = hostToKey.value(folder.toLower());
        if (siteKey.isEmpty())
            continue; // not one of ours (or renamed): skip
        QFile f(it.filePath());
        if (!f.open(QIODevice::ReadOnly))
            continue;
        QJsonParseError err;
        const QJsonDocument doc =
            QJsonDocument::fromJson(f.readAll(), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject())
            continue;
        bool numOk = false;
        const qint64 id =
            doc.object().value(QStringLiteral("id")).toVariant().toLongLong(&numOk);
        if (!numOk || id <= 0)
            continue;
        // Stray sidecars (hand-tagged strays) are never refreshed: they
        // have no source to refresh from, by design.
        if (doc.object().value(QStringLiteral("stray")).toBool())
            continue;
        out.append({it.filePath(), siteKey, id});
    }
    return out;
}

QJsonObject mergePreserved(const QJsonObject &fresh,
                           const QJsonObject &existing) {
    QJsonObject out = fresh;
    for (const char *key : {"post_url", "box_notes", "md5",
                            "box_tags_override", "box_rating_override"}) {
        const QString k = QString::fromLatin1(key);
        if (!out.contains(k) && existing.contains(k))
            out.insert(k, existing.value(k));
    }
    return out;
}
} // namespace SidecarRefresh

SidecarBatch::SidecarBatch(QObject *parent) : QObject(parent) {
    for (int i = 0; i < kFlights; ++i) {
        auto *flight = new PostRefresher(this);
        connect(flight, &PostRefresher::refreshed, this,
                &SidecarBatch::onRefreshed);
        connect(flight, &PostRefresher::failed, this,
                &SidecarBatch::onFailed);
        m_flights.append(flight);
    }
}

void SidecarBatch::start(const QString &downloadDir) {
    start(downloadDir, {});
}

void SidecarBatch::start(const QString &downloadDir,
                         const QSet<QString> &siteLabels) {
    cancel();
    startJobs(SidecarRefresh::collect(downloadDir, RemoteSource::labelKeys(),
                                       siteLabels));
}

void SidecarBatch::startJobs(QList<SidecarRefresh::Job> jobs) {
    cancel();
    m_pending = std::move(jobs);
    m_flight.clear();
    m_done = 0;
    m_updated = 0;
    m_failed = 0;
    m_skipped = 0;
    m_total = static_cast<int>(m_pending.size());
    if (m_total == 0) {
        emit finished(0, 0, 0);
        return;
    }
    m_active = true;
    emit progress(0, m_total, QString());
    pump();
}

void SidecarBatch::cancel() {
    for (PostRefresher *f : m_flights)
        f->cancel();
    m_pending.clear();
    m_flight.clear();
    m_reqPath.clear();
    m_active = false;
    m_pumpRequested = false;
}

void SidecarBatch::requestPump() {
    if (!m_active)
        return;
    if (m_pumping) {
        // Called from inside flight->refresh(): let the outer loop finish
        // instead of nesting another pump per completed sidecar.
        m_pumpRequested = true;
        return;
    }
    pump();
}

void SidecarBatch::schedulePump() {
    if (m_pumpQueued)
        return;
    m_pumpQueued = true;
    QTimer::singleShot(0, this, [this] {
        m_pumpQueued = false;
        pump();
    });
}

void SidecarBatch::pump() {
    if (!m_active)
        return;
    if (m_pumping) {
        m_pumpRequested = true;
        return;
    }
    m_pumping = true;
    for (PostRefresher *flight : m_flights) {
        if (m_pending.isEmpty() || !m_active)
            break;
        bool busy = false;
        for (auto it = m_flight.begin(); it != m_flight.end(); ++it) {
            if (it.value() == flight) {
                busy = true;
                break;
            }
        }
        if (busy)
            continue;
        const SidecarRefresh::Job job = m_pending.takeFirst();
        const BooruSite *site = RemoteSource::siteFor(job.siteKey);
        if (!site || site->baseUrl.isEmpty()) {
            m_skipped++;
            m_done++;
            emit progress(m_done, m_total, job.jsonPath);
            continue;
        }
        RefreshTarget target;
        target.siteKey = site->key;
        target.baseUrl = site->baseUrl;
        target.id = job.id;
        target.creds.user = site->user;
        target.creds.secret = site->secret;
        const qint64 id = m_nextId++;
        m_flight.insert(id, flight);
        m_reqPath.insert(id, job.jsonPath);
        flight->refresh(target, id);
    }
    m_pumping = false;
    if (m_done >= m_total && m_flight.isEmpty() && m_active) {
        m_active = false;
        emit finished(m_updated, m_failed, m_skipped);
        return;
    }
    if (m_pumpRequested) {
        m_pumpRequested = false;
        schedulePump(); // unwind the stack before the next round
    }
}

void SidecarBatch::onRefreshed(qint64 reqId, const QJsonObject &raw) {
    PostRefresher *flight = m_flight.take(reqId);
    const QString path = m_reqPath.take(reqId);
    if (!m_active || !flight)
        return;
    // Read the sidecar before truncating it: the API object never carries
    // the downloader's post_url/notes/md5, but the rescan needs them.
    QJsonObject merged = raw;
    if (!merged.isEmpty() && !path.isEmpty()) {
        QFile old(path);
        if (old.open(QIODevice::ReadOnly)) {
            QJsonParseError err;
            const QJsonDocument doc =
                QJsonDocument::fromJson(old.readAll(), &err);
            if (err.error == QJsonParseError::NoError && doc.isObject())
                merged = SidecarRefresh::mergePreserved(raw, doc.object());
        }
    }
    QFile f(path);
    if (!path.isEmpty() && !merged.isEmpty() &&
        f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(merged).toJson(QJsonDocument::Indented));
        m_updated++;
    } else {
        m_failed++;
    }
    m_done++;
    emit progress(m_done, m_total, QFileInfo(path).fileName());
    requestPump();
}

void SidecarBatch::onFailed(qint64 reqId, const QString &) {
    PostRefresher *flight = m_flight.take(reqId);
    m_reqPath.remove(reqId);
    if (!m_active || !flight)
        return;
    m_failed++;
    m_done++;
    emit progress(m_done, m_total, QString());
    requestPump();
}
