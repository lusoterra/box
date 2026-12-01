#pragma once

// Per-start source picker for the read-only LAN sharing server, plus the
// post-start address picker.
#include "shareserver.h"

#include <QDialog>
#include <QString>
#include <QStringList>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTreeWidget;

struct ShareOptions {
    bool hydrus = false;
    bool downloads = false;
    bool favourites = false;
    bool localFolder = false;
    // Read-only archive folders, scanned and merged when localFolder is on.
    QStringList localFolderPaths;
    QString bindAddress = QStringLiteral("0.0.0.0");
    int port = 7071;
    // Serve the embedded browser gallery at "/" in addition to the API.
    // Off = API only (the root shows the plain fallback page).
    bool webUi = true;
};

// Shown once a share server has started: pick the address to hand out.
// LAN first, then Tailscale/VPN/virtual adapters, "This computer" last.
class ShareAddressDialog : public QDialog {
    Q_OBJECT
public:
    ShareAddressDialog(const QVector<ShareAddress> &addresses, int postCount,
                       bool webUi, QWidget *parent = nullptr);

    QString selectedUrl() const;

private:
    QTreeWidget *m_addresses = nullptr;
    QPushButton *m_copy = nullptr;
    QPushButton *m_open = nullptr;
};

class ShareDialog : public QDialog {
    Q_OBJECT
public:
    enum class Action { None, Start, Stop, Refresh };

    ShareDialog(const ShareOptions &current, bool hydrusAvailable,
                int hydrusCount, bool running, bool webUi, int postCount,
                const QStringList &urls, QWidget *parent = nullptr);
    // True when this build embeds the Box Share browser page.
    static bool webUiAvailable();

    ShareOptions options() const;
    Action action() const { return m_action; }

private:
    void updateStartState();
    QStringList folderPaths() const;
    ShareOptions m_current;
    Action m_action = Action::None;

    QCheckBox *m_hydrus = nullptr;
    QCheckBox *m_downloads = nullptr;
    QCheckBox *m_favourites = nullptr;
    QCheckBox *m_local = nullptr;
    QCheckBox *m_webUi = nullptr;
    QListWidget *m_folders = nullptr;
    QPushButton *m_addFolder = nullptr;
    QPushButton *m_removeFolder = nullptr;
    QLabel *m_folderDetail = nullptr;
    QLabel *m_folderWarning = nullptr;
    QLineEdit *m_bind = nullptr;
    QSpinBox *m_port = nullptr;
    QLabel *m_status = nullptr;
    QLineEdit *m_url = nullptr;
    QPushButton *m_copyUrl = nullptr;
    QPushButton *m_openUrl = nullptr;
    QPushButton *m_start = nullptr;
    QPushButton *m_refresh = nullptr;
    QPushButton *m_stop = nullptr;
};
