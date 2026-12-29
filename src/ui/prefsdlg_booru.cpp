#include "prefsdlg.h"

#include "faviconcache.h"
#include "remotesource.h"
#include "settings.h"
#include "cachepolicy.h"
#include "netpolicy.h"
#include "enginedetect.h"
#include "tagcategories.h"
#include "tagtypes.h"
#include "explicittags.h"
#include "uicons.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QEvent>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QMouseEvent>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QtConcurrent>
#include <QUrl>

namespace {
QString booruOrigin(const QString &base) {
    const QString text = base.trimmed();
    if (text.isEmpty())
        return {};
    QUrl u(text);
    if (!u.isValid() || u.scheme().isEmpty())
        return text;
    u.setPath(QString());
    u.setQuery(QString());
    u.setFragment(QString());
    return u.toString(QUrl::StripTrailingSlash);
}

QString booruPathPart(const QString &base) {
    QUrl u(base.trimmed());
    if (!u.isValid())
        return {};
    QString path = u.path();
    while (path.endsWith(u'/') && path.size() > 1)
        path.chop(1);
    return path == QStringLiteral("/") ? QString() : path;
}

QString booruWithPath(QString origin, QString path) {
    origin = origin.trimmed();
    while (origin.endsWith(u'/'))
        origin.chop(1);
    path = path.trimmed();
    while (path.endsWith(u'/') && path.size() > 1)
        path.chop(1);
    if (path.isEmpty() || path == QStringLiteral("/"))
        return origin;
    if (!path.startsWith(u'/'))
        path.prepend(u'/');
    return origin + path;
}
} // namespace

void PrefsDialog::commitBooruEditor(const QString &key) {
    if (key.isEmpty() || m_loadingBooru)
        return;
    for (BooruSite &b : m_booruEdits) {
        if (b.key != key)
            continue;
        b.label = m_booruName->text().trimmed();
        if (b.label.isEmpty())
            b.label = b.key;
        b.enabled = m_booruEnabled->isChecked();
        b.shortName = m_booruShort->text().trimmed();
        if (b.shortName.isEmpty())
            b.shortName = RemotePosts::shortFor(b.label);
        m_booruShort->setPlaceholderText(RemotePosts::shortFor(b.label));
        b.badgeColor = m_booruColor.name();
        QString base = booruOrigin(m_booruBase->text());
        QString path = m_booruPath ? m_booruPath->text().trimmed() : QString();
        const QString embeddedPath = booruPathPart(m_booruBase->text());
        if (!embeddedPath.isEmpty()) {
            // The user pasted a full subpath URL: keep the base field as
            // origin only and mirror the subpath into Path.
            path = embeddedPath;
            m_booruBase->setText(base);
            if (m_booruPath)
                m_booruPath->setText(path);
        } else if (path.isEmpty()) {
            path = embeddedPath;
        }
        if (base.isEmpty() && m_booruEngine->currentData().toString() ==
                            QStringLiteral("nuuru")) {
            base = QStringLiteral("https://soybooru.com");
            if (b.label.isEmpty() || b.label == b.key)
                b.label = QStringLiteral("Soybooru");
            b.badgeColor = QStringLiteral("#ffffff");
            b.shortName = QStringLiteral("SOY");
            b.skipAutoClassify = true;
        }
        base = booruWithPath(base, path);
        const QString oldHost = QUrl(b.baseUrl).host().toLower();
        const QString newHost = QUrl(base).host().toLower();
        b.baseUrl = base;
        b.engine = RemotePosts::engineForKey(m_booruEngine->currentData().toString());
        b.user = m_booruUser->text().trimmed();
        b.secret = m_booruSecret->text();
        b.skipAutoClassify = m_booruNoClassify->isChecked();
        b.localBlacklist = m_booruLocalBlacklist->isChecked();
        if (m_booruCacheInherit->isChecked())
            b.cacheMode = CacheMode::Inherit;
        else if (m_booruCacheNone->isChecked())
            b.cacheMode = CacheMode::None;
        else if (m_booruCacheSfw->isChecked())
            b.cacheMode = CacheMode::SfwOnly;
        else
            b.cacheMode = CacheMode::All;
        b.defaultTags = m_booruTags->text().trimmed();
        if (m_booruDragMode) {
            const int dm = m_booruDragMode->currentData().toInt();
            b.dragLinkMode =
                dm == int(DragLinkMode::DirectMedia)
                    ? DragLinkMode::DirectMedia
                    : (dm == int(DragLinkMode::PostPage)
                           ? DragLinkMode::PostPage
                           : DragLinkMode::Inherit);
        }
        b.proxy = m_booruProxy->text().trimmed();
        // Fresh entries still wearing the generic blue inherit the new
        // host's house color (explicit picks and existing entries are
        // untouched: this only fires while the color is still default).
        if (b.badgeColor.compare(QStringLiteral("#3a7ec2"),
                                 Qt::CaseInsensitive) == 0 &&
            QRegularExpression(QStringLiteral("^newbooru\\d*$"))
                .match(b.key)
                .hasMatch())
            b.badgeColor = RemotePosts::defaultBadgeColor(b.baseUrl, b.engine);
        // Seed per-host default cookies once (quirks table: gelbooru.com
        // wants fringeBenefits=yup for restricted content). They land in
        // the stored list, so they stay visible - and removable - in the
        // cookie manager. Keyed on the host transition so a deliberate
        // removal is never re-added behind your back.
        if (oldHost != newHost) {
            b.cookies << RemotePosts::seedQuirkCookies(b.cookies, newHost);
            // The root-id verdict is host-derived (persisted only so it
            // survives restarts): retargeting the entry must recompute it,
            // or heal/refresh links keep the old host's URL shape.
            b.rootIdPosts = RemotePosts::isSzuruRootIdHost(newHost);
        }
        // Fresh "newbooru" entries get a descriptive key the first time
        // they are named or pointed at a host ("Rule34" -> rule34,
        // https://rule34.xxx -> rule34). After that the key is frozen:
        // saved tabs and defaults reference it.
        if (QRegularExpression(QStringLiteral("^newbooru\\d*$"))
                .match(b.key)
                .hasMatch()) {
            QSet<QString> taken;
            for (const BooruSite &o : m_booruEdits) {
                if (o.key != b.key)
                    taken.insert(o.key);
            }
            QString candidate;
            if (b.label.compare(QStringLiteral("New booru"),
                               Qt::CaseInsensitive) != 0)
                candidate = RemotePosts::uniqueBooruKey(b.label, taken);
            else if (!newHost.isEmpty() && newHost != QStringLiteral("www"))
                candidate = RemotePosts::uniqueBooruKey(
                    newHost.split(u'.').first(), taken);
            else if (!newHost.isEmpty())
                candidate = RemotePosts::uniqueBooruKey(newHost, taken);
            if (!candidate.isEmpty() && candidate != b.key) {
                const QString oldKey = b.key;
                b.key = candidate;
                // A staged favicon follows the rename.
                if (m_pendingFavicons.contains(oldKey))
                    m_pendingFavicons.insert(
                        candidate, m_pendingFavicons.take(oldKey));
                // Keep the list + defaults picker pointing at the entry.
                for (int i = 0; i < m_booruList->count(); ++i) {
                    QListWidgetItem *item = m_booruList->item(i);
                    if (item->data(Qt::UserRole).toString() == oldKey) {
                        item->setData(Qt::UserRole, candidate);
                        item->setText(b.label);
                    }
                }
                if (m_defBoorus) {
                    for (int i = 0; i < m_defBoorus->count(); ++i) {
                        QListWidgetItem *item = m_defBoorus->item(i);
                        if (item->data(Qt::UserRole).toString() == oldKey)
                            item->setData(Qt::UserRole, candidate);
                    }
                }
            }
        }
        // Live list title: the left pane follows every keystroke, not
        // just the one-time key rename above (which is why the name
        // used to freeze after its first letter).
        for (int i = 0; i < m_booruList->count(); ++i) {
            QListWidgetItem *item = m_booruList->item(i);
            if (item->data(Qt::UserRole).toString() == b.key) {
                item->setText(b.label);
                break;
            }
        }
        return;
    }
}

void PrefsDialog::saveBooruEditor() {
    BooruSite *e = currentBooruEntry();
    if (e)
        commitBooruEditor(e->key);
}

BooruSite *PrefsDialog::currentBooruEntry() {
    const int row = m_booruList ? m_booruList->currentRow() : -1;
    if (row < 0 || !m_booruList)
        return nullptr;
    const QListWidgetItem *item = m_booruList->item(row);
    const QString key = item ? item->data(Qt::UserRole).toString() : QString();
    if (key.isEmpty())
        return nullptr;
    for (BooruSite &b : m_booruEdits) {
        if (b.key == key)
            return &b;
    }
    return nullptr;
}

void PrefsDialog::showAccountStatus(AccountStatus state, const QString &text) {
    if (!m_accStatus)
        return;
    const QString color =
        state == StatusError   ? QStringLiteral("#e05561")
        : state == StatusOk    ? QStringLiteral("#43d17c")
                               : QStringLiteral("#4a5068");
    m_accStatus->setStyleSheet(QStringLiteral("color:%1;font-size:11px;")
                                   .arg(color));
    m_accStatus->setText(text);
}

void PrefsDialog::updateCookieLabel() {
    if (!m_booruCookieLabel)
        return;
    const BooruSite *e = currentBooruEntry();
    const qsizetype n = e ? e->cookies.size() : 0;
    m_booruCookieLabel->setText(
        n == 0 ? tr("none") : tr("%1 set").arg(n));
}

QString PrefsDialog::customFaviconDir() const {
    QString dataDir = m_dataDir ? m_dataDir->text().trimmed() : QString();
    if (dataDir.isEmpty())
        dataDir = defaultDataDir();
    return dataDir + QStringLiteral("/favicons");
}

void PrefsDialog::updateFaviconPreview() {
    if (!m_booruFavicon)
        return;
    const BooruSite *e = currentBooruEntry();
    QPixmap pm;
    QString tip;
    if (e) {
        // Staged choice wins, then the saved custom file, then the
        // auto-fetched icon (if the cache already holds one).
        QString src = m_pendingFavicons.value(e->key);
        if (src.isEmpty() && !m_pendingFavicons.contains(e->key))
            src = customFaviconDir() + u'/' + e->key +
                  QStringLiteral(".png");
        if (!src.isEmpty()) {
            pm = QIcon(src).pixmap(16, 16);
            tip = src;
        }
        if (pm.isNull() && m_favicons) {
            const QIcon autoIcon = m_favicons->iconFor(e->key, e->baseUrl);
            if (!autoIcon.isNull()) {
                pm = autoIcon.pixmap(16, 16);
                tip = tr("Auto-fetched");
            }
        }
    }
    if (pm.isNull()) {
        m_booruFavicon->setText(tr("-"));
        m_booruFavicon->setToolTip(tr("No icon yet"));
    } else {
        m_booruFavicon->setText(QString());
        m_booruFavicon->setPixmap(pm);
        m_booruFavicon->setToolTip(tip);
    }
}

void PrefsDialog::loadBooruEditor(int row) {
    const BooruSite *found = nullptr;
    if (row >= 0) {
        const QListWidgetItem *item = m_booruList->item(row);
        const QString key = item ? item->data(Qt::UserRole).toString() : QString();
        for (const BooruSite &b : m_booruEdits) {
            if (b.key == key) {
                found = &b;
                break;
            }
        }
    }
    const bool on = found != nullptr;
    // Disabled controls hide entirely instead of sitting greyed-out.
    m_booruFormBox->setVisible(on);
    m_booruEmpty->setVisible(!on);
    // Guarded: these programmatic fills emit textChanged, which must not
    // commit half-loaded widgets back into the entry (see m_loadingBooru).
    m_loadingBooru = true;
    if (!found) {
        m_booruName->clear();
        m_booruBase->clear();
        if (m_booruPath)
            m_booruPath->clear();
        m_booruUser->clear();
        m_booruSecret->clear();
        m_booruShort->clear();
        m_booruNoClassify->setChecked(false);
        m_booruLocalBlacklist->setChecked(false);
        m_booruEnabled->setChecked(true);
        m_booruCacheInherit->setChecked(true);
        m_booruTags->clear();
        if (m_booruDragMode)
            m_booruDragMode->setCurrentIndex(0);
        m_booruProxy->clear();
        m_booruColor = QColor(QStringLiteral("#3a7ec2"));
        setBooruSwatch();
        updateCookieLabel();
        updateFaviconPreview();
        m_loadingBooru = false;
        return;
    }
    m_booruName->setText(found->label);
    m_booruEnabled->setChecked(found->enabled);
    m_booruShort->setText(found->shortName);
    if (m_booruShort->text().trimmed().isEmpty())
        m_booruShort->setPlaceholderText(RemotePosts::shortFor(found->label));
    m_booruColor = QColor(found->badgeColor);
    if (!m_booruColor.isValid())
        m_booruColor = QColor(QStringLiteral("#3a7ec2"));
    setBooruSwatch();
    m_booruBase->setText(booruOrigin(found->baseUrl));
    if (m_booruPath)
        m_booruPath->setText(booruPathPart(found->baseUrl));
    m_booruEngine->setCurrentIndex(
        m_booruEngine->findData(
            RemotePosts::engineKey(found->engine)));
    m_booruUser->setText(found->user);
    m_booruSecret->setText(found->secret);
    m_booruNoClassify->setChecked(found->skipAutoClassify);
    m_booruLocalBlacklist->setChecked(found->localBlacklist);
    switch (found->cacheMode) {
    case CacheMode::All:
        m_booruCacheAll->setChecked(true);
        break;
    case CacheMode::SfwOnly:
        m_booruCacheSfw->setChecked(true);
        break;
    case CacheMode::None:
        m_booruCacheNone->setChecked(true);
        break;
    case CacheMode::Inherit:
    default:
        m_booruCacheInherit->setChecked(true);
        break;
    }
    m_booruTags->setText(found->defaultTags);
    if (m_booruDragMode)
        m_booruDragMode->setCurrentIndex(qMax(
            0, m_booruDragMode->findData(int(found->dragLinkMode))));
    m_booruProxy->setText(found->proxy);
    updateCookieLabel();
    updateFaviconPreview();
    m_loadingBooru = false;
}

void PrefsDialog::refreshBooruList() {
    m_booruList->blockSignals(true);
    m_booruList->clear();
    for (const BooruSite &b : m_booruEdits) {
        auto *item = new QListWidgetItem(
            b.enabled ? b.label : tr("%1 (disabled)").arg(b.label),
            m_booruList);
        item->setData(Qt::UserRole, b.key);
        if (!b.enabled)
            item->setForeground(palette().color(QPalette::Disabled,
                                                QPalette::Text));
    }
    m_booruList->blockSignals(false);
    if (m_booruList->count() > 0 && m_booruList->currentRow() < 0)
        m_booruList->setCurrentRow(0);
    else
        loadBooruEditor(m_booruList->currentRow());
}

void PrefsDialog::refreshBooruListLabels() {
    for (int i = 0; i < m_booruList->count(); ++i) {
        QListWidgetItem *item = m_booruList->item(i);
        const QString key = item->data(Qt::UserRole).toString();
        for (const BooruSite &b : m_booruEdits) {
            if (b.key == key) {
                item->setText(b.enabled
                                  ? b.label
                                  : tr("%1 (disabled)").arg(b.label));
                item->setForeground(
                    b.enabled
                        ? palette().color(QPalette::Text)
                        : palette().color(QPalette::Disabled,
                                          QPalette::Text));
                break;
            }
        }
    }
}

void PrefsDialog::harvest() {
    harvestInto(m_result);
    commitPendingFavicons();
}

// Custom favicons: convert staged choices to
// <dataDir>/favicons/<key>.png, drop files for removed entries (and
// staged removals). Runs only on real Apply/OK - harvestInto doubles
// as the Apply-state comparison and must never touch files.
void PrefsDialog::commitPendingFavicons() {
    if (m_pendingFavicons.isEmpty())
        return;
    const QString favDir = effectiveDataDir(m_result) + QStringLiteral("/favicons");
    QSet<QString> live;
    for (const BooruSite &b : m_result.boorus)
        live.insert(b.key);
    QDir().mkpath(favDir);
    for (auto it = m_pendingFavicons.begin();
         it != m_pendingFavicons.end(); ++it) {
        const QString dest = favDir + u'/' + it.key() +
                             QStringLiteral(".png");
        if (it.value().isEmpty()) {
            QFile::remove(dest);
            continue;
        }
        QImage img(it.value());
        if (img.isNull()) {
            showAccountStatus(StatusError,
                              tr("Favicon image unreadable: %1")
                                  .arg(it.value()));
            continue;
        }
        if (!img.scaled(32, 32, Qt::KeepAspectRatio,
                        Qt::SmoothTransformation)
                 .save(dest, "PNG")) {
            showAccountStatus(StatusError,
                              tr("Cannot write favicon: %1").arg(dest));
        }
    }
    m_pendingFavicons.clear();
    QDir dir(favDir);
    for (const QString &f :
         dir.entryList({QStringLiteral("*.png")}, QDir::Files)) {
        if (!live.contains(f.left(f.size() - 4)))
            QFile::remove(favDir + u'/' + f);
    }
    updateFaviconPreview();
}

void PrefsDialog::updateApplyState() {
    if (!m_applyBtn)
        return;
    AppSettings cur = m_result;
    harvestInto(cur);
    // Staged favicons live outside AppSettings: any pending choice or
    // removal is itself an unapplied change.
    m_applyBtn->setEnabled(cur != m_initial || !m_pendingFavicons.isEmpty());
}


namespace {
// Blocking engine probe (worker thread): fetch shape-revealing endpoints,
// first match wins. -1 when nothing matches (walled/gone/unknown).
// Szuru instances sometimes live under a subpath (visuabusters at
// /booru): the same probes run under <base> and <base>/booru, and the
// winning base is returned in usedBase (via the QPair second).
QPair<int, QString> detectEngineFor(const QString &base) {
    QNetworkAccessManager nam;
    auto get = [&](const QString &url) -> QByteArray {
        QNetworkRequest req{QUrl(url)};
        req.setTransferTimeout(5000);
        req.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("box/0.14 (engine detect)"));
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
        QNetworkReply *reply = nam.get(req);
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(reply, &QNetworkReply::finished, &loop,
                         &QEventLoop::quit);
        timer.start(6000);
        loop.exec();
        timer.stop();
        // Keep a 200 body, plus 449 (Nuuru's pow_required signature).
        // Other error pages are HTML walls, not engine signatures.
        const int http = reply->attribute(
                             QNetworkRequest::HttpStatusCodeAttribute)
                             .toInt();
        const QByteArray body =
            (reply->error() == QNetworkReply::NoError || http == 449)
                ? reply->readAll()
                : QByteArray();
        if (body.isEmpty())
            reply->readAll(); // drain; reply is deleted next
        reply->deleteLater();
        return body;
    };
    const EngineDetect::Result found = EngineDetect::detect(base, get);
    return {found.found ? int(found.engine) : -1, found.baseUrl};
}
} // namespace

void PrefsDialog::detectBooruEngine(QPushButton *detectBtn) {
    NetworkPolicy::allow(); // explicit probe button
    saveBooruEditor();
    BooruSite *e = currentBooruEntry();
    if (!e || e->baseUrl.isEmpty()) {
        showAccountStatus(StatusError, tr("Set an instance URL first"));
        return;
    }
    detectBtn->setEnabled(false);
    showAccountStatus(StatusInfo, tr("Detecting engine…"));
    const QString base = e->baseUrl;
    QFutureWatcher<QPair<int, QString>> *watcher =
        new QFutureWatcher<QPair<int, QString>>(this);
    connect(watcher, &QFutureWatcher<QPair<int, QString>>::finished, this,
            [this, watcher, detectBtn] {
                const auto [found, usedBase] = watcher->result();
                detectBtn->setEnabled(true);
                watcher->deleteLater();
                if (found < 0) {
                    showAccountStatus(
                        StatusError,
                        tr("Engine not recognized - pick it manually"));
                    return;
                }
                const QString current = booruWithPath(
                    m_booruBase->text(),
                    m_booruPath ? m_booruPath->text() : QString());
                if (!usedBase.isEmpty() && usedBase != current) {
                    // Subpath install (e.g. /booru): split the discovered
                    // base into origin + Path so the editor shows it.
                    m_booruBase->setText(booruOrigin(usedBase));
                    if (m_booruPath)
                        m_booruPath->setText(booruPathPart(usedBase));
                }
                const BooruEngine engine = static_cast<BooruEngine>(found);
                m_booruEngine->setCurrentIndex(qMax(
                    0, m_booruEngine->findData(
                           RemotePosts::engineKey(engine))));
                saveBooruEditor();
                updateApplyState();
                showAccountStatus(
                    StatusOk, tr("Detected: %1")
                                  .arg(RemotePosts::engineLabel(engine)));
            });
    watcher->setFuture(QtConcurrent::run([base] {
        return detectEngineFor(base);
    }));
}

void PrefsDialog::testSite(const BooruSite &probed) {
    NetworkPolicy::allow(); // explicit Test button
    if (probed.baseUrl.isEmpty()) {
        showAccountStatus(
            StatusError,
            tr("%1 needs an instance URL first").arg(probed.label));
        return;
    }
    showAccountStatus(StatusInfo, tr("Testing %1…").arg(probed.label));
    m_accStatus->setCursor(Qt::ArrowCursor);
    m_accStatus->setToolTip(QString());
    m_lastProbeValid = false;
    const SiteCreds creds{probed.user, probed.secret};
    // Probing blocks with its own loop; run it off the UI thread so the
    // dialog stays alive, then report back.
    const BooruSite site = probed;
    qRegisterMetaType<RemoteSource::CredentialProbe>();
    QFutureWatcher<RemoteSource::CredentialProbe> *watcher =
        new QFutureWatcher<RemoteSource::CredentialProbe>(this);
    connect(watcher, &QFutureWatcher<RemoteSource::CredentialProbe>::finished,
            this, [this, watcher] {
                m_lastProbe = watcher->result();
                m_lastProbeValid = true;
                m_accStatus->setCursor(Qt::PointingHandCursor);
                m_accStatus->setToolTip(
                    tr("Click to see the full server response"));
                const QString label = m_lastProbe.siteLabel;
                const bool ok = m_lastProbe.ok;
                QString msg = m_lastProbe.message;
                // Server error bodies can be huge unbroken blobs: cap the
                // line so even unwrapped it cannot stretch the dialog.
                static constexpr int kMaxMsg = 240;
                if (msg.size() > kMaxMsg)
                    msg = msg.left(kMaxMsg) + QStringLiteral("…");
                showAccountStatus(ok ? StatusOk : StatusError,
                                  tr("%1: %2").arg(label, msg));
                watcher->deleteLater();
            });
    watcher->setFuture(QtConcurrent::run([site, creds] {
        return RemoteSource::probeCredentials(site, creds);
    }));
}

bool PrefsDialog::eventFilter(QObject *o, QEvent *e) {
    if (o == m_accStatus && e->type() == QEvent::MouseButtonPress &&
        m_lastProbeValid) {
        showProbeDetails();
        return true;
    }
    return QDialog::eventFilter(o, e);
}

void PrefsDialog::showProbeDetails() {
    if (!m_lastProbeValid)
        return;
    QString cookies =
        m_lastProbe.sentCookieNames.isEmpty()
            ? tr("(none)")
            : m_lastProbe.sentCookieNames.join(QStringLiteral(", "));
    RemotePosts::showProbeDialog(
        this, tr("Server response - %1").arg(m_lastProbe.siteLabel),
        RemotePosts::probeReportText(
            RemotePosts::redactSecrets(
                m_lastProbe.url.toString(QUrl::FullyEncoded)),
            m_lastProbe.http, m_lastProbe.body) +
            tr("\nCookies sent: %1").arg(cookies));
}



void PrefsDialog::setSwatch(const QColor &c) {
    m_accentBtn->setStyleSheet(
        QStringLiteral("background:%1;border:1px solid #3a3f55;border-radius:4px;"
                       "padding:4px 18px;color:%2;font-weight:bold;")
            .arg(c.name(),
                 c.lightness() > 128 ? QStringLiteral("black")
                                     : QStringLiteral("white")));
    m_accentBtn->setText(c.name());
}

void PrefsDialog::setBooruSwatch() {
    m_booruColorBtn->setStyleSheet(
        QStringLiteral("background:%1;border:1px solid #3a3f55;border-radius:4px;"
                       "padding:4px 18px;color:%2;font-weight:bold;")
            .arg(m_booruColor.name(),
                 m_booruColor.lightness() > 128 ? QStringLiteral("black")
                                                : QStringLiteral("white")));
    m_booruColorBtn->setText(m_booruColor.name());
}

void PrefsDialog::harvestInto(AppSettings &out) {
    out = m_result; // carry history/session/geometry: not edited here
    out.tabsDefault = m_defaultTab->currentData().toString();
    out.language = m_language ? m_language->currentData().toString() : out.language;
    out.autoFavicons = m_autoFavicons && m_autoFavicons->isChecked();
    if (m_classifyBackend)
        out.classifyBackend = classifyBackendKey(
            m_classifyBackend->currentData().toString());
    if (m_classifyAuto)
        out.classifyAuto = m_classifyAuto->isChecked() &&
                           out.classifyBackend != QStringLiteral("off");
    if (m_classifyCustomUrl)
        out.classifyCustomUrl = m_classifyCustomUrl->text().trimmed();
    if (m_classifyCustomFormat)
        out.classifyCustomFormat =
            m_classifyCustomFormat->currentData().toString();
    out.favAutoDownload = m_favAutoDownload->isChecked();
    out.favAutoFav = m_favFav->isChecked();
    out.unfavDeletesFile = m_unfavDeletes->isChecked();
    out.deleteUnfavs = m_deleteUnfavs->isChecked();
    out.blacklist =
        normalizeExplicitTags(m_blacklist->toPlainText().split(u'\n'));
    out.favTags.clear();
    if (m_favTagList) {
        for (int i = 0; i < m_favTagList->count(); ++i) {
            const QString t =
                m_favTagList->item(i)->text().trimmed();
            if (!t.isEmpty() && !out.favTags.contains(t))
                out.favTags.append(t);
        }
    }
    out.browseLimit = m_browseLimit->currentData().toInt();
    out.ugoiraFormat = m_ugoiraFormat->currentData().toString();
    if (out.ugoiraFormat != QStringLiteral("webp") &&
        out.ugoiraFormat != QStringLiteral("jxl") &&
        out.ugoiraFormat != QStringLiteral("zip"))
        out.ugoiraFormat = QStringLiteral("webp");
    out.ugoiraFrameDelayMs = m_ugoiraDelay->value();
    if (m_defaultSource)
        out.defaultSource = m_defaultSource->currentData().toString();
    if (out.defaultSource != QStringLiteral("browse") &&
        out.defaultSource != QStringLiteral("local") &&
        out.defaultSource != QStringLiteral("hydrus") &&
        out.defaultSource != QStringLiteral("genai"))
        out.defaultSource = QStringLiteral("browse");
    if (out.defaultSource == QStringLiteral("hydrus") && m_hydrusTab &&
        !m_hydrusTab->isChecked())
        out.defaultSource = QStringLiteral("browse");
    if (out.defaultSource == QStringLiteral("genai") && m_genaiTab &&
        !m_genaiTab->isChecked())
        out.defaultSource = QStringLiteral("browse");
    if (m_defaultLocalRoot) {
        out.defaultLocalRoot = m_defaultLocalRoot->text().trimmed();
        while (out.defaultLocalRoot.endsWith(u'/') &&
               out.defaultLocalRoot.size() > 1)
            out.defaultLocalRoot.chop(1);
    }
    out.browseSites.clear();
    if (m_defBoorus) {
        for (int i = 0; i < m_defBoorus->count(); ++i) {
            const QListWidgetItem *item = m_defBoorus->item(i);
            if (item->checkState() == Qt::Checked)
                out.browseSites << item->data(Qt::UserRole).toString();
        }
    }
    if (out.browseSites.isEmpty()) {
        // Refuse an empty default set: fall back to all configured boorus.
        for (const BooruSite &b : out.boorus)
            out.browseSites << b.key;
    }
    out.dataDir = m_dataDir->text().trimmed();
    while (out.dataDir.endsWith(u'/') && out.dataDir.size() > 1)
        out.dataDir.chop(1);
    if (out.dataDir == defaultDataDir())
        out.dataDir.clear(); // default stays implicit
    out.archives.clear();
    if (m_archiveList) {
        for (int i = 0; i < m_archiveList->count(); ++i) {
            const QListWidgetItem *item = m_archiveList->item(i);
            AppSettings::SavedArchive a;
            a.name = item->data(Qt::UserRole).toString().trimmed();
            a.root = item->data(Qt::UserRole + 1).toString().trimmed();
            if (!a.root.isEmpty())
                out.archives.append(a);
        }
    }
    // The download default follows the data dir: resolve it after dataDir.
    out.downloadDir = m_downloadDir->text().trimmed();
    while (out.downloadDir.endsWith(u'/') && out.downloadDir.size() > 1)
        out.downloadDir.chop(1);
    if (out.downloadDir == effectiveDownloadDir(out))
        out.downloadDir.clear(); // default stays implicit
    out.globalProxy = m_globalProxy ? m_globalProxy->text().trimmed()
                                    : QString();
    if (m_hydrusTagLookups)
        out.hydrusTagLookups = m_hydrusTagLookups->isChecked();
    if (m_hydrusTab)
        out.hydrusTab = m_hydrusTab->isChecked();
    if (m_hydrusUrl)
        out.hydrusUrl = m_hydrusUrl->text().trimmed();
    if (out.hydrusUrl.isEmpty())
        out.hydrusUrl = QStringLiteral("http://127.0.0.1:45869");
    if (m_hydrusKey)
        out.hydrusAccessKey = m_hydrusKey->text().trimmed();
    if (m_hydrusProxy)
        out.hydrusProxy = m_hydrusProxy->text().trimmed();
    if (m_hydrusDir)
        out.hydrusDir = m_hydrusDir->text().trimmed();
    if (m_hydrusDb)
        out.hydrusDb = m_hydrusDb->text().trimmed();
    if (m_hydrusMinPosts)
        out.hydrusMinTagPosts = m_hydrusMinPosts->value();
    if (m_hydrusDropUnknown)
        out.hydrusDropUnknownTags = m_hydrusDropUnknown->isChecked();
    if (m_genaiTab)
        out.genaiTab = m_genaiTab->isChecked();
    if (m_genaiExtractTags)
        out.genaiExtractTags = m_genaiExtractTags->isChecked();
    if (m_genaiUseVocabulary)
        out.genaiUseVocabulary = m_genaiUseVocabulary->isChecked();
    if (m_genaiReviewImport)
        out.genaiReviewImport = m_genaiReviewImport->isChecked();
    if (m_genaiDir)
        out.genaiDir = m_genaiDir->text().trimmed();
    if (m_genaiDb)
        out.genaiDb = m_genaiDb->text().trimmed();
    if (m_blurMature)
        out.blurMature = m_blurMature->isChecked();
    if (m_blurGeneral)
        out.blurGeneral = m_blurGeneral->isChecked();
    if (m_blurExplicit)
        out.blurExplicit = m_blurExplicit->isChecked();
    if (m_blurSensitive)
        out.blurSensitive = m_blurSensitive->isChecked();
    if (m_blurQuestionable)
        out.blurQuestionable = m_blurQuestionable->isChecked();
    if (m_hideSidebarInViewer)
        out.hideSidebarInViewer = m_hideSidebarInViewer->isChecked();
    if (m_blurRadius)
        out.blurRadius = qBound(0.0, m_blurRadius->value(), 64.0);
    if (m_blurDim)
        out.blurDim = qBound(0, m_blurDim->value(), 255);
    if (m_blurRevealDelay)
        out.blurRevealDelay = qBound(
            0, qRound(m_blurRevealDelay->value() * 1000.0), 60000);
    if (m_blurAnimate)
        out.blurAnimate = m_blurAnimate->isChecked();
    if (m_blurSingleReveal)
        out.blurSingleReveal = m_blurSingleReveal->isChecked();
    if (m_blurTrail)
        out.blurTrail = m_blurTrail->isChecked();
    if (m_blurHover && m_blurHover->isChecked())
        out.blurGridMode = QStringLiteral("hover");
    else if (m_blurClick && m_blurClick->isChecked())
        out.blurGridMode = QStringLiteral("click");
    if (m_shareBind)
        out.shareBind = m_shareBind->text().trimmed().isEmpty()
                            ? QStringLiteral("0.0.0.0")
                            : m_shareBind->text().trimmed();
    if (m_sharePort)
        out.sharePort = m_sharePort->value();
    if (m_defaultImageViewer)
        out.defaultImageViewer = m_defaultImageViewer->text().trimmed();
    if (m_defaultGifViewer)
        out.defaultGifViewer = m_defaultGifViewer->text().trimmed();
    if (m_defaultVideoPlayer)
        out.defaultVideoPlayer = m_defaultVideoPlayer->text().trimmed();
    if (m_defaultTextEditor)
        out.defaultTextEditor = m_defaultTextEditor->text().trimmed();
    if (m_dedupAllowArchiveDelete)
        out.dedupAllowArchiveDelete =
            m_dedupAllowArchiveDelete->isChecked();
    if (m_loopGif)
        out.loopGif = m_loopGif->isChecked();
    if (m_loopVideo)
        out.loopVideo = m_loopVideo->isChecked();
    if (m_dragMode) {
        const int dm = m_dragMode->currentData().toInt();
        out.dragLinkMode = dm == int(DragLinkMode::DirectMedia)
                               ? DragLinkMode::DirectMedia
                               : DragLinkMode::PostPage;
    }
    out.wallAutoPopup =
        m_wallAutoPopup ? m_wallAutoPopup->isChecked() : out.wallAutoPopup;
    saveBooruEditor();
    out.boorus = m_booruEdits;
    out.fullCache = m_fullCache->isChecked();
    if (m_cacheFavs)
        out.cacheFavs = m_cacheFavs->isChecked();
    if (m_gridSnap)
        out.gridSnap = m_gridSnap->isChecked();
    if (m_gridStaggered)
        out.gridStaggered = m_gridStaggered->isChecked();
    if (m_cardRadius)
        out.cardRadius = qBound(0, m_cardRadius->value(), 32);
    out.cacheLimitMB = m_cacheLimit->value();
    if (m_cacheDir)
        out.cacheDir = m_cacheDir->text().trimmed();
    out.indexCache = m_indexCache->isChecked();
    if (m_cacheNone->isChecked())
        out.cacheMode = CacheMode::None;
    else if (m_cacheSfw->isChecked())
        out.cacheMode = CacheMode::SfwOnly;
    else
        out.cacheMode = CacheMode::All;
    out.thumbLongSide = m_thumbSize->currentData().toInt();
    out.themeMode = m_themeMode->currentData().toString();
    out.accent = m_accent.name();
    out.stylesheet = m_stylesheet->text().trimmed();
    out.sidebarSingleScroll = m_sidebarSingleScroll->isChecked();
    out.showLocalFolderInPlusMenu =
        m_plusLocalFolder && m_plusLocalFolder->isChecked();
    out.homeHiddenButtons.clear();
    for (auto it = m_homeButtons.begin(); it != m_homeButtons.end(); ++it) {
        if (!it.value()->isChecked())
            out.homeHiddenButtons << it.key();
    }
    out.mascotPath = m_mascot ? m_mascot->text().trimmed() : QString();
    out.mascotHidden = m_mascotHidden;
    out.mascotOpacity = m_mascotOpacity ? m_mascotOpacity->value() / 100.0
                                        : out.mascotOpacity;
    out.mascotMargin = m_mascotMargin ? m_mascotMargin->value() : out.mascotMargin;
    const QVariantList r = m_aspect->currentData().toList();
    if (r.size() == 2) {
        out.aspectNum = qMax(1, r.value(0).toInt());
        out.aspectDen = qMax(1, r.value(1).toInt());
    }
    out.gridScrollRows = m_scrollRows ? m_scrollRows->value() : out.gridScrollRows;
    out.videoMuted = m_muted->isChecked();
    out.videoLoop = m_loop->isChecked();
    out.volume = m_volume->value();
    out.viewerMaxSide = m_maxSide->currentData().toInt();
    out.explicitTags =
        normalizeExplicitTags(m_explicit->toPlainText().split(u'\n'));
    out.manualTagTypes.clear();
    if (m_tagOverrides) {
        for (int i = 0; i < m_tagOverrides->count(); ++i) {
            const QListWidgetItem *item = m_tagOverrides->item(i);
            const QString tag = item->data(Qt::UserRole).toString();
            const QString bucket = item->data(Qt::UserRole + 1).toString();
            if (!tag.isEmpty() && TagTypes::isValidBucket(bucket))
                out.manualTagTypes.insert(tag, bucket);
        }
    }
    out.customBucketMap.clear();
    if (m_customBuckets) {
        for (int i = 0; i < m_customBuckets->count(); ++i) {
            const QListWidgetItem *item = m_customBuckets->item(i);
            const QString cat = item->data(Qt::UserRole).toString();
            const QString bucket = item->data(Qt::UserRole + 1).toString();
            if (!cat.isEmpty() && TagTypes::isValidBucket(bucket))
                out.customBucketMap.insert(cat, bucket);
        }
    }
    out.customTagCategories.clear();
    if (m_customCategories) {
        for (int i = 0; i < m_customCategories->count(); ++i) {
            const QString cat = m_customCategories->item(i)->text().trimmed();
            if (!cat.isEmpty() && !out.customTagCategories.contains(cat))
                out.customTagCategories << cat;
        }
    }
    out.tagCustomCategories.clear();
    if (m_tagCustomAssignments) {
        for (int i = 0; i < m_tagCustomAssignments->count(); ++i) {
            const QListWidgetItem *item = m_tagCustomAssignments->item(i);
            const QString tag = item->data(Qt::UserRole).toString();
            const QString cat = item->data(Qt::UserRole + 1).toString();
            if (!tag.isEmpty() && !cat.isEmpty())
                out.tagCustomCategories.insert(tag, cat);
        }
    }
    out.tagCategoryMerges.clear();
    if (m_categoryMerges) {
        for (int i = 0; i < m_categoryMerges->count(); ++i) {
            const QListWidgetItem *it = m_categoryMerges->item(i);
            TagCategoryMerge m;
            m.siteKey = it->data(Qt::UserRole).toString();
            for (const QString &src :
                 it->data(Qt::UserRole + 1)
                     .toString()
                     .split(QRegularExpression(QStringLiteral("[,\\s]+")),
                            Qt::SkipEmptyParts)) {
                if (!src.trimmed().isEmpty())
                    m.sources << src.trimmed();
            }
            m.target = it->data(Qt::UserRole + 2).toString().trimmed();
            if (!m.sources.isEmpty() && !m.target.isEmpty())
                out.tagCategoryMerges.append(m);
        }
    }
}
