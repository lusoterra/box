#pragma once

// Bulk sidecar refresh for downloaded files: a download folder's *.json
// sidecars are all native API objects, so each resolves to (site, id) and
// re-fetches wholesale. Runs a few PostRefresher flights in parallel with
// progress; failures stay silent per-file and count up.
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QString>

#include "remotesource.h" // RefreshTarget (registry-backed)

namespace SidecarRefresh {
// One refreshable sidecar. Pure collection (unit-tested): labelToKey maps
// the download subfolder name (<Site>) to a site key; host-named folders
// (<host>, see RemotePosts::fsTagForPost) resolve via the registry too.
struct Job {
    QString jsonPath;
    QString siteKey;
    qint64 id = 0;
};
QList<Job> collect(const QString &downloadDir,
                    const QMap<QString, QString> &labelToKey,
                    const QSet<QString> &siteLabels = {});
// A fresh API object has no box-written provenance (`post_url`), cached
// notes or normalized content hash. Keep the existing sidecar's values when
// a refresh rewrites it, or the next rescan falls back to the physical
// folder for the origin (and loses md5-based relinking).
QJsonObject mergePreserved(const QJsonObject &fresh,
                           const QJsonObject &existing);
} // namespace SidecarRefresh

class SidecarBatch : public QObject {
    Q_OBJECT
public:
    explicit SidecarBatch(QObject *parent = nullptr);

    void start(const QString &downloadDir);
    // Scoped refresh: only sidecars under these site subfolders
    // (empty = everything, like start()).
    void start(const QString &downloadDir, const QSet<QString> &siteLabels);
    // Same, with pre-collected jobs (avoids walking the tree twice).
    void startJobs(QList<SidecarRefresh::Job> jobs);
    void cancel();
    bool isActive() const { return m_active; }

signals:
    void progress(int done, int total, const QString &current);
    void finished(int updated, int failed, int skipped);

private:
    void pump();
    // Completions can arrive synchronously (walled hosts answer through
    // the browser fetcher), so the next flight must never recurse into
    // pump() from a completion. `requestPump` defers while a pump is on
    // the stack; the deferred run unwinds first.
    void requestPump();
    void schedulePump();
    void onRefreshed(qint64 reqId, const QJsonObject &raw);
    void onFailed(qint64 reqId, const QString &error);

    static constexpr int kFlights = 3;
    QList<SidecarRefresh::Job> m_pending;
    QHash<qint64, class PostRefresher *> m_flight; // reqId -> busy flight
    QHash<qint64, QString> m_reqPath; // reqId -> sidecar path
    QVector<class PostRefresher *> m_flights;
    qint64 m_nextId = 1;
    int m_done = 0;
    int m_total = 0;
    int m_updated = 0;
    int m_failed = 0;
    int m_skipped = 0;
    bool m_active = false;
    bool m_pumping = false;
    bool m_pumpRequested = false;
    bool m_pumpQueued = false;
};
