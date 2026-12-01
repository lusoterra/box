#include "sharedialog.h"

#include "shareserver.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {

QString nativePath(const QString &path) {
    return QDir::toNativeSeparators(path);
}

} // namespace

ShareAddressDialog::ShareAddressDialog(const QVector<ShareAddress> &addresses,
                                       int postCount, bool webUi,
                                       QWidget *parent)
    : QDialog(parent) {
    setObjectName(QStringLiteral("shareAddressDialog"));
    setWindowTitle(tr("Box Share is live"));
    setModal(true);
    resize(640, 340);

    auto *lay = new QVBoxLayout(this);
    auto *intro = new QLabel(
        tr("%1 post(s) are being shared read-only. Pick the address to "
           "use on another device:")
            .arg(postCount),
        this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    m_addresses = new QTreeWidget(this);
    m_addresses->setObjectName(QStringLiteral("shareAddressList"));
    m_addresses->setRootIsDecorated(false);
    m_addresses->setUniformRowHeights(true);
    m_addresses->setAllColumnsShowFocus(true);
    m_addresses->setHeaderLabels({tr("Address"), tr("Reachable via")});
    m_addresses->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_addresses->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    for (const ShareAddress &a : addresses) {
        QString where;
        switch (a.kind) {
        case ShareAddress::Kind::Bind:
            where = tr("Chosen bind address");
            break;
        case ShareAddress::Kind::Lan:
            where = a.interfaceName.isEmpty()
                        ? tr("Local network")
                        : tr("Local network - %1").arg(a.interfaceName);
            break;
        case ShareAddress::Kind::Tailscale:
            where = a.interfaceName.isEmpty()
                        ? tr("Tailscale")
                        : tr("Tailscale - %1").arg(a.interfaceName);
            break;
        case ShareAddress::Kind::Vpn:
            where = a.interfaceName.isEmpty()
                        ? tr("VPN")
                        : tr("VPN - %1").arg(a.interfaceName);
            break;
        case ShareAddress::Kind::Virtual:
            where = a.interfaceName.isEmpty()
                        ? tr("Virtual adapter")
                        : tr("Virtual adapter - %1").arg(a.interfaceName);
            break;
        case ShareAddress::Kind::Loopback:
            where = tr("This computer only");
            break;
        }
        auto *item = new QTreeWidgetItem(m_addresses, {a.url, where});
        item->setData(0, Qt::UserRole, a.url);
        item->setToolTip(0, a.url);
        item->setToolTip(1, a.interfaceName.isEmpty()
                                ? where
                                : tr("%1 (%2)").arg(where, a.interfaceName));
    }
    if (m_addresses->topLevelItemCount() > 0)
        m_addresses->setCurrentItem(m_addresses->topLevelItem(0));
    lay->addWidget(m_addresses, 1);

    auto *apiNote = new QLabel(
        webUi
            ? tr("The browser gallery and the Danbooru API share this "
                 "address (API: <base>/posts.json).")
            : tr("API only: use <base>/posts.json as the Danbooru base URL, "
                 "or open <base>/ for the plain index."),
        this);
    apiNote->setWordWrap(true);
    lay->addWidget(apiNote);

    auto *buttons = new QHBoxLayout();
    m_copy = new QPushButton(tr("Copy URL"), this);
    m_open = new QPushButton(tr("Open in browser"), this);
    auto *close = new QPushButton(tr("Close"), this);
    close->setDefault(true);
    buttons->addWidget(m_copy);
    buttons->addWidget(m_open);
    buttons->addStretch(1);
    buttons->addWidget(close);
    lay->addLayout(buttons);

    const bool empty = addresses.isEmpty();
    m_copy->setEnabled(!empty);
    m_open->setEnabled(!empty);
    if (empty)
        intro->setText(tr("The share server is running but no address could "
                          "be listed. Check the bind address in the share "
                          "dialog."));

    connect(m_addresses, &QTreeWidget::currentItemChanged, this,
            [this, empty] {
                const bool has = !empty && !selectedUrl().isEmpty();
                m_copy->setEnabled(has);
                m_open->setEnabled(has);
            });
    connect(m_addresses, &QTreeWidget::itemDoubleClicked, this,
            [this] {
                const QString url = selectedUrl();
                if (!url.isEmpty())
                    QDesktopServices::openUrl(QUrl(url));
            });
    connect(m_copy, &QPushButton::clicked, this, [this] {
        const QString url = selectedUrl();
        if (!url.isEmpty())
            QApplication::clipboard()->setText(url);
    });
    connect(m_open, &QPushButton::clicked, this, [this] {
        const QString url = selectedUrl();
        if (!url.isEmpty())
            QDesktopServices::openUrl(QUrl(url));
    });
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
}

QString ShareAddressDialog::selectedUrl() const {
    const QTreeWidgetItem *item =
        m_addresses ? m_addresses->currentItem() : nullptr;
    return item ? item->data(0, Qt::UserRole).toString() : QString();
}

ShareDialog::ShareDialog(const ShareOptions &current, bool hydrusAvailable,
                         int hydrusCount, bool running, bool webUi,
                         int postCount, const QStringList &urls,
                         QWidget *parent)
    : QDialog(parent), m_current(current) {
    setWindowTitle(tr("Share library on LAN"));
    setModal(true);
    resize(660, 620);

    auto *lay = new QVBoxLayout(this);
    auto *intro = new QLabel(
        tr("Expose the selected posts as a read-only Box Share gallery and "
           "Danbooru API. Open the URL in any browser on your LAN, or add "
           "it to LoliSnatcher / another Box as a normal Danbooru entry."),
        this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    const bool webAvailable = webUiAvailable();
    m_webUi = new QCheckBox(
        tr("Serve the browser gallery page (web + API)"), this);
    m_webUi->setChecked(current.webUi && webAvailable);
    m_webUi->setEnabled(webAvailable);
    m_webUi->setToolTip(
        webAvailable
            ? tr("On: opening the URL shows the Box Share gallery. Off: the "
                 "URL speaks only the Danbooru API (API-only mode).")
            : tr("This build has no embedded Box Share page: the server is "
                 "API only."));
    lay->addWidget(m_webUi);

    auto *sources = new QGroupBox(tr("What to share"), this);
    auto *sourceLay = new QVBoxLayout(sources);
    m_hydrus = new QCheckBox(
        hydrusAvailable
            ? tr("Hydrus tab (%1 posts)").arg(hydrusCount)
            : tr("Hydrus tab (not enabled / empty)"),
        this);
    m_hydrus->setChecked(hydrusAvailable && current.hydrus);
    m_hydrus->setEnabled(hydrusAvailable);
    m_hydrus->setToolTip(
        hydrusAvailable
            ? tr("Share the isolated Hydrus library and its native tags.")
            : tr("Enable the Hydrus tab in Preferences → Hydrus and "
                 "import something first."));
    sourceLay->addWidget(m_hydrus);

    m_downloads = new QCheckBox(tr("Online mode: downloads"), this);
    m_downloads->setChecked(current.downloads);
    m_downloads->setToolTip(
        tr("Every media file under the download folder, with its sidecar "
           "tags."));
    sourceLay->addWidget(m_downloads);

    m_favourites = new QCheckBox(tr("Online mode: favourites"), this);
    m_favourites->setChecked(current.favourites);
    m_favourites->setToolTip(
        tr("Favourite rows. Local files are served directly; remote-only "
           "rows use the media cache or are proxied by Box."));
    sourceLay->addWidget(m_favourites);

    m_local = new QCheckBox(tr("Local archive folders:"), this);
    m_local->setChecked(current.localFolder &&
                        !current.localFolderPaths.isEmpty());
    m_local->setToolTip(
        tr("One or more read-only folders (gallery-dl/LOSN dumps). Every "
           "media file is scanned; nothing is ever written to them."));
    sourceLay->addWidget(m_local);

    auto *localBody = new QVBoxLayout();
    localBody->setContentsMargins(20, 0, 0, 0);
    localBody->setSpacing(4);
    m_folders = new QListWidget(this);
    m_folders->setObjectName(QStringLiteral("shareFolderList"));
    m_folders->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_folders->setTextElideMode(Qt::ElideMiddle);
    m_folders->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    const int rowHeight = m_folders->fontMetrics().lineSpacing();
    m_folders->setMinimumHeight(3 * rowHeight + 16);
    m_folders->setMaximumHeight(6 * rowHeight + 16);
    localBody->addWidget(m_folders);

    auto *folderRow = new QHBoxLayout();
    m_addFolder = new QPushButton(tr("Add folder…"), this);
    m_removeFolder = new QPushButton(tr("Remove"), this);
    folderRow->addWidget(m_addFolder);
    folderRow->addWidget(m_removeFolder);
    folderRow->addStretch(1);
    localBody->addLayout(folderRow);

    // Selected folder in full below the list, so long archive paths stay
    // readable even when the list row is middle-elided.
    m_folderDetail = new QLabel(this);
    m_folderDetail->setWordWrap(true);
    m_folderDetail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_folderDetail->setStyleSheet(QStringLiteral("color:#4a5068;"));
    m_folderDetail->hide();
    localBody->addWidget(m_folderDetail);

    m_folderWarning = new QLabel(this);
    m_folderWarning->setWordWrap(true);
    m_folderWarning->setStyleSheet(QStringLiteral("color:#c0392b;"));
    m_folderWarning->hide();
    localBody->addWidget(m_folderWarning);
    sourceLay->addLayout(localBody);

    auto appendFolder = [this](const QString &path) {
        const QString clean = QDir::cleanPath(path.trimmed());
        if (clean.isEmpty())
            return;
        for (int i = 0; i < m_folders->count(); ++i) {
            const QString existing =
                m_folders->item(i)->data(Qt::UserRole).toString();
            if (QDir::cleanPath(existing) == clean) {
                m_folders->setCurrentRow(i);
                return;
            }
        }
        auto *item = new QListWidgetItem(nativePath(clean), m_folders);
        item->setData(Qt::UserRole, clean);
        item->setToolTip(tr("%1\nScanned read-only; nothing is written.")
                             .arg(nativePath(clean)));
    };
    for (const QString &path : current.localFolderPaths)
        appendFolder(path);
    m_folders->clearSelection();

    auto *mergeNote = new QLabel(
        tr("Selected sources are merged into one API. Duplicate rows are "
           "collapsed by site+id, content hash, media URL or path."),
        this);
    mergeNote->setWordWrap(true);
    sourceLay->addWidget(mergeNote);
    lay->addWidget(sources);

    auto *net = new QGroupBox(tr("Network"), this);
    auto *netForm = new QFormLayout(net);
    m_bind = new QLineEdit(
        current.bindAddress.isEmpty() ? QStringLiteral("0.0.0.0")
                                      : current.bindAddress,
        this);
    m_bind->setToolTip(
        tr("0.0.0.0 listens on every interface (LAN). 127.0.0.1 or "
           "localhost keeps it local only."));
    netForm->addRow(tr("Bind address:"), m_bind);
    m_port = new QSpinBox(this);
    m_port->setRange(1, 65535);
    m_port->setValue(current.port > 0 ? current.port : 7071);
    netForm->addRow(tr("Port:"), m_port);
    lay->addWidget(net);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    if (running) {
        m_status->setStyleSheet(QStringLiteral("color:#c62828;font-weight:700;"));
        m_status->setText(
            webUi
                ? tr("LIVE: %1 post(s). Web UI and API are being served.")
                      .arg(postCount)
                : (webAvailable
                       ? tr("LIVE: %1 post(s). API only; the browser gallery "
                            "is disabled.")
                             .arg(postCount)
                       : tr("LIVE: %1 post(s). API only; this build has no "
                            "embedded web UI.")
                             .arg(postCount)));
    } else {
        m_status->setStyleSheet(QStringLiteral("color:#4a5068;"));
        m_status->setText(tr("Not sharing."));
    }
    lay->addWidget(m_status);
    auto *urlRow = new QHBoxLayout();
    m_url = new QLineEdit(this);
    m_url->setReadOnly(true);
    m_url->setPlaceholderText(tr("Web / API URL appears here"));
    if (!urls.isEmpty()) {
        m_url->setText(urls.first());
        m_url->setToolTip(urls.join(u'\n'));
    }
    m_copyUrl = new QPushButton(tr("Copy URL"), this);
    m_copyUrl->setEnabled(!urls.isEmpty());
    connect(m_copyUrl, &QPushButton::clicked, this, [this] {
        if (m_url->text().isEmpty())
            return;
        QApplication::clipboard()->setText(m_url->text());
    });
    m_openUrl = new QPushButton(tr("Open in browser"), this);
    m_openUrl->setEnabled(!urls.isEmpty());
    connect(m_openUrl, &QPushButton::clicked, this, [this] {
        if (!m_url->text().isEmpty())
            QDesktopServices::openUrl(QUrl(m_url->text()));
    });
    urlRow->addWidget(m_url, 1);
    urlRow->addWidget(m_copyUrl);
    urlRow->addWidget(m_openUrl);
    lay->addLayout(urlRow);
    auto *webNote = new QLabel(
        tr("The browser page and the API share one address: open it for the "
           "Box Share gallery, or use it as the Danbooru base URL."),
        this);
    webNote->setWordWrap(true);
    lay->addWidget(webNote);

    auto *warn = new QLabel(
        tr("Read-only. Anyone who can reach this address can browse the "
           "selected posts; there is no authentication."),
        this);
    warn->setWordWrap(true);
    warn->setStyleSheet(QStringLiteral("color:#c0392b;"));
    lay->addWidget(warn);

    auto *buttons = new QHBoxLayout();
    m_stop = new QPushButton(tr("Stop sharing"), this);
    m_stop->setVisible(running);
    m_refresh = new QPushButton(tr("Refresh snapshot"), this);
    m_refresh->setVisible(running);
    m_start = new QPushButton(
        running ? tr("Restart with these sources") : tr("Start sharing"),
        this);
    m_start->setDefault(true);
    auto *close = new QPushButton(tr("Close"), this);
    buttons->addWidget(m_stop);
    buttons->addWidget(m_refresh);
    buttons->addStretch(1);
    buttons->addWidget(m_start);
    buttons->addWidget(close);
    lay->addLayout(buttons);

    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_start, &QPushButton::clicked, this, [this] {
        const ShareOptions o = options();
        if (o.localFolder && o.localFolderPaths.isEmpty()) {
            QMessageBox::information(
                this, tr("Share library"),
                tr("Add at least one local archive folder to share."));
            return;
        }
        if (!o.hydrus && !o.downloads && !o.favourites && !o.localFolder) {
            QMessageBox::information(this, tr("Share library"),
                                     tr("Select at least one source."));
            return;
        }
        m_action = Action::Start;
        accept();
    });
    connect(m_refresh, &QPushButton::clicked, this, [this] {
        m_action = Action::Refresh;
        accept();
    });
    connect(m_stop, &QPushButton::clicked, this, [this] {
        m_action = Action::Stop;
        accept();
    });
    connect(m_addFolder, &QPushButton::clicked, this, [this, appendFolder] {
        QString start = QDir::homePath();
        if (m_folders->count() > 0)
            start = m_folders->item(m_folders->count() - 1)
                        ->data(Qt::UserRole)
                        .toString();
        const QString dir = QFileDialog::getExistingDirectory(
            this, tr("Add local archive folder"), start);
        if (dir.isEmpty())
            return;
        const QString canon = QDir(dir).canonicalPath();
        appendFolder(canon.isEmpty() ? dir : canon);
        m_local->setChecked(true);
        updateStartState();
    });
    connect(m_removeFolder, &QPushButton::clicked, this, [this] {
        const QList<QListWidgetItem *> items = m_folders->selectedItems();
        for (QListWidgetItem *item : items)
            delete item;
        updateStartState();
    });
    connect(m_folders, &QListWidget::itemSelectionChanged, this,
            [this] { updateStartState(); });
    connect(m_local, &QCheckBox::toggled, this, [this](bool on) {
        m_folders->setEnabled(on);
        m_addFolder->setEnabled(on);
        m_removeFolder->setEnabled(on && !m_folders->selectedItems().isEmpty());
        updateStartState();
    });
    connect(m_hydrus, &QCheckBox::toggled, this,
            [this] { updateStartState(); });
    connect(m_downloads, &QCheckBox::toggled, this,
            [this] { updateStartState(); });
    connect(m_favourites, &QCheckBox::toggled, this,
            [this] { updateStartState(); });
    const bool localOn = m_local->isChecked();
    m_folders->setEnabled(localOn);
    m_addFolder->setEnabled(localOn);
    m_removeFolder->setEnabled(false);
    updateStartState();
}

void ShareDialog::updateStartState() {
    const bool hydrusOn = m_hydrus && m_hydrus->isChecked();
    const bool downloadsOn = m_downloads && m_downloads->isChecked();
    const bool favouritesOn = m_favourites && m_favourites->isChecked();
    const bool localOn = m_local && m_local->isChecked();
    const QStringList folders = folderPaths();
    int existing = 0;
    int missing = 0;
    for (const QString &folder : folders)
        (QDir(folder).exists() ? existing : missing)++;

    const bool somethingSelected =
        hydrusOn || downloadsOn || favouritesOn || (localOn && existing > 0);
    const bool folderListOk = !localOn || !folders.isEmpty();
    if (m_start)
        m_start->setEnabled(somethingSelected && folderListOk);
    if (m_refresh)
        m_refresh->setEnabled(somethingSelected && folderListOk);
    const QList<QListWidgetItem *> selected =
        m_folders ? m_folders->selectedItems() : QList<QListWidgetItem *>();
    if (m_removeFolder)
        m_removeFolder->setEnabled(localOn && !selected.isEmpty());
    if (m_folderDetail) {
        m_folderDetail->setText(
            selected.isEmpty()
                ? QString()
                : nativePath(selected.first()->data(Qt::UserRole).toString()));
        m_folderDetail->setVisible(!selected.isEmpty());
    }

    if (m_folderWarning) {
        QString warning;
        if (localOn && folders.isEmpty()) {
            warning = tr("Add at least one folder to share.");
        } else if (localOn && existing == 0) {
            warning = missing == 1
                          ? tr("The folder was not found; nothing to share "
                               "from it.")
                          : tr("%1 folders were not found; nothing to share "
                               "from them.")
                                .arg(missing);
        } else if (localOn && missing > 0) {
            warning = missing == 1
                          ? tr("1 folder was not found and will be skipped.")
                          : tr("%1 folders were not found and will be skipped.")
                                .arg(missing);
        }
        m_folderWarning->setText(warning);
        m_folderWarning->setVisible(!warning.isEmpty());
    }
}

QStringList ShareDialog::folderPaths() const {
    QStringList out;
    if (!m_folders)
        return out;
    for (int i = 0; i < m_folders->count(); ++i) {
        const QString path =
            m_folders->item(i)->data(Qt::UserRole).toString().trimmed();
        if (!path.isEmpty() && !out.contains(path))
            out << path;
    }
    return out;
}

ShareOptions ShareDialog::options() const {
    ShareOptions o;
    o.hydrus = m_hydrus && m_hydrus->isChecked();
    o.downloads = m_downloads && m_downloads->isChecked();
    o.favourites = m_favourites && m_favourites->isChecked();
    o.localFolder = m_local && m_local->isChecked();
    o.localFolderPaths = folderPaths();
    o.bindAddress = m_bind ? m_bind->text().trimmed() : QStringLiteral("0.0.0.0");
    if (o.bindAddress.isEmpty())
        o.bindAddress = QStringLiteral("0.0.0.0");
    o.port = m_port ? m_port->value() : 7071;
    o.webUi = m_webUi && m_webUi->isChecked();
    return o;
}

bool ShareDialog::webUiAvailable() {
    return ShareServer::webUiAvailable();
}
