#include "mainwindow.h"
#include "applog.h"
#include "dialogtitle.h"
#include "migrations/runner.h"
#include "settings.h"
#include "theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QMessageBox>
#include <QPushButton>
#include <QFileDialog>
#include <QSettings>
#include <QLocale>
#include <QTranslator>
#include <QWindow>

namespace {
void applyStartupTheme(QApplication &app, const AppSettings &s,
                       const QString &cliStylesheet, bool cliNative) {
    Theme::applyTheme(app, cliNative ? QStringLiteral("native")
                                     : s.themeMode,
                      QColor(s.accent));
    if (!cliStylesheet.isEmpty())
        Theme::applyStylesheetFile(app, cliStylesheet);
    else if (!cliNative && s.themeMode != QStringLiteral("native") &&
             !s.stylesheet.isEmpty())
        Theme::applyStylesheetFile(app, s.stylesheet);
}
// CLI startup errors: stderr always; a popup too, unless headless
// (an offscreen message box would hang forever with nobody to dismiss it).
int cliError(const QString &msg) {
    fputs(qPrintable(msg + u'\n'), stderr);
    if (QGuiApplication::platformName() != QStringLiteral("offscreen"))
        QMessageBox::warning(nullptr, QStringLiteral("Box"), msg);
    return 1;
}

// Per-user handoff socket for the already-running instance. Clicking a
// pinned panel launcher (or opening a folder) starts a second process;
// it should raise/reuse the live window instead of exiting silently.
QString instanceServerName() {
    const QByteArray hash =
        QCryptographicHash::hash(appDataDir().toUtf8(),
                                 QCryptographicHash::Sha1)
            .toHex()
            .left(20);
    return QStringLiteral("box-") + QString::fromLatin1(hash);
}
} // namespace

int main(int argc, char *argv[]) {
    // Software WebGL/WebGPU fallback for the cookie-capture browser:
    // Cloudflare's challenges compute in WebGL/WebGPU, and since ~M128
    // Chromium offers NO software fallback unless this flag is present.
    // Machines whose GPU process fails (VMs, Xvfb, flaky Wayland/NVIDIA
    // drivers - note the VDPAU/WebGPU errors in terminal output) would
    // otherwise retry the challenge forever while a normal browser, on
    // hardware GL, passes. Hardware path untouched; user's own flags kept.
    {
        QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
        const auto addFlag = [&flags](const char *flag) {
            if (flags.contains(flag))
                return;
            if (!flags.trimmed().isEmpty())
                flags += ' ';
            flags += flag;
        };
        addFlag("--enable-unsafe-swiftshader");
        // Privacy: Box only talks to a host when the user asked for that
        // browse/download. Chromium's own background channels (component
        // updates, safe-browsing pings, domain reliability, sync, DNS
        // prefetch) are switched off, so a fresh profile cannot phone home
        // before the network gate opens.
        addFlag("--disable-background-networking");
        addFlag("--disable-component-update");
        addFlag("--disable-domain-reliability");
        addFlag("--disable-client-side-phishing-detection");
        addFlag("--disable-sync");
        addFlag("--disable-breakpad");
        addFlag("--disable-default-apps");
        addFlag("--disable-spell-checking");
        addFlag("--no-pings");
        addFlag("--no-first-run");
        addFlag("--dns-prefetch-disable");
        // A user-supplied --disable-features list always wins.
        if (!flags.contains("--disable-features="))
            addFlag("--disable-features=OptimizationHints,MediaRouter,"
                    "InterestFeedContentSuggestions,"
                    "AutofillServerCommunication,Translate,"
                    "NetworkTimeServiceQuerying,PasswordLeakDetection,"
                    "SafeBrowsingEnhancedProtection,"
                    "OptimizationGuideModelDownloading");
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags.trimmed());
    }
    // Software video decoding (Qt FFmpeg backend): the VAAPI/hardware
    // path segfaults on some drivers when a slow/unloading video fails
    // its surface sync (`AVHWFramesContext ... Failed to sync surface`,
    // `Cannot map a video frame in ReadOnly mode!` -> SIGSEGV). An empty
    // device list disables all decoding hardware backends (see Qt docs
    // "Advanced FFmpeg Configuration"); the thumbnail grabber shares the
    // process so it is covered too. An explicit user setting wins.
    if (!qEnvironmentVariableIsSet("QT_FFMPEG_DECODING_HW_DEVICE_TYPES"))
        qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", ",");
    QApplication app(argc, argv);
    // Every dialog (message boxes, progress dialogs and the custom ones)
    // must have room for its window title, or the WM elides it.
    static DialogTitleFilter dialogTitleFilter;
    app.installEventFilter(&dialogTitleFilter);
    app.setApplicationName(QStringLiteral("box")); // filesystem paths stay lowercase
    app.setApplicationDisplayName(QStringLiteral("Box"));
    // PulseAudio/PipeWire stream identity: KDE maps the stream to
    // box.desktop (Icon=booru-explorer) instead of a generic grey "box"
    // square when the desktop file name is announced.
    app.setDesktopFileName(QStringLiteral("box"));
    // No organization name: with org == app the platform cache dir nests
    // twice (~/.cache/box/box). Nothing depends on
    // the org name (all paths are explicit).
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/app.svg")));

    // i18n: translators add translations/box_<locale>.ts and
    // the matching .qm embeds + loads automatically from :/i18n.
    // Preferences → General can pin a locale; otherwise the system wins.
    static QTranslator appTranslator;
    // Optional custom config folder: bootstrap from the default config file
    // (or BOX_CONFIG_DIR) before loading settings.
    {
        QString custom = qgetenv("BOX_CONFIG_DIR");
        if (custom.isEmpty()) {
            QSettings boot(
                QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) +
                    QStringLiteral("/box/settings.ini"),
                QSettings::IniFormat);
            custom = boot.value(QStringLiteral("app/configDir")).toString();
        }
        if (!custom.isEmpty())
            setConfigDirOverride(custom);
    }
    // Capture the config dir's missingness BEFORE loadSettings(): opening
    // the QSettings file creates parent directories, so the safeguard
    // below would otherwise never see a missing (unmounted) config dir.
    // (The stub pointer itself is untouched; only a custom location is
    // checked, the default location is never missing.)
    const QString configDirAtBoot = effectiveConfigDir();
    const QString defaultConfigAtBoot =
        QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) +
        QStringLiteral("/box");
    const bool configMissingAtBoot =
        configDirAtBoot != defaultConfigAtBoot &&
        !QDir(configDirAtBoot).exists();
    AppSettings settings = loadSettings();
    const QString forcedLang = settings.language;
    QStringList locales;
    if (!forcedLang.isEmpty())
        locales << forcedLang << forcedLang.split(u'_').first();
    locales << QLocale::system().name()
            << QLocale::system().bcp47Name().split(u'-').first();
    for (const QString &loc : locales) {
        if (!loc.isEmpty() && loc != QStringLiteral("en") &&
            appTranslator.load(QStringLiteral("box_") + loc,
                               QStringLiteral(":/i18n"))) {
            app.installTranslator(&appTranslator);
            break;
        }
    }
    static QTranslator qtTranslator;
    for (const QString &loc : locales) {
        if (!loc.isEmpty() &&
            qtTranslator.load(QStringLiteral("qt_") + loc,
                              QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
            app.installTranslator(&qtTranslator);
            break;
        }
    }

    // CLI flags win over the config file for this launch.
    QCommandLineParser cli;
    cli.setApplicationDescription(
        QCoreApplication::translate("CommandLine",
                                    "Booru client for local archives and online boorus"));
    cli.addHelpOption();
    cli.addPositionalArgument(QStringLiteral("root"),
                              QCoreApplication::translate("CommandLine", "Folder to scan."));
    QCommandLineOption styleOpt(QStringLiteral("stylesheet"),
                                QCoreApplication::translate(
                                    "CommandLine", "Apply a custom .qss Qt stylesheet on top "
                                                   "of the built-in dark theme."),
                                QStringLiteral("file.qss"));
    cli.addOption(styleOpt);
    QCommandLineOption nativeOpt(QStringLiteral("native-theme"),
                                 QCoreApplication::translate(
                                     "CommandLine", "Use the desktop environment's Qt theme "
                                                    "instead of the built-in dark theme."));
    cli.addOption(nativeOpt);
    cli.process(app);

    // Single instance: a second copy stops here instead of risking
    // the database.
    QDir().mkpath(appDataDir());
    static QLockFile appLock(appDataDir() + QStringLiteral("/session.lock"));
    if (!appLock.tryLock()) {
        // A second launch (pinned launcher, "open with", folder link) is
        // a request to bring the live window forward. Folders handed over
        // through %F open as a tab there.
        QLocalSocket socket;
        socket.connectToServer(instanceServerName());
        if (socket.waitForConnected(1000)) {
            QJsonObject request;
            const QStringList pos = cli.positionalArguments();
            if (!pos.isEmpty()) {
                const QFileInfo fi(pos.first());
                if (!fi.absoluteFilePath().isEmpty())
                    request[QStringLiteral("root")] = fi.absoluteFilePath();
            }
            socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact));
            socket.write("\n");
            socket.waitForBytesWritten(1000);
            socket.disconnectFromServer();
            return 0;
        }
        return cliError(QCoreApplication::translate(
            "CommandLine", "Box is already running."));
    }
    // Theme before the window exists so first paint is already correct.
    // Custom data dir (databases + downloads): make sure it exists too.
    // The global lock above stays at the default location so two
    // instances can never share settings.ini either.
    // Structured log from here on: condensed levels on stderr plus a
    // rotating box.log in the data dir (128 MB default cap).
    // Safeguard: a configured storage folder that does not exist usually
    // means its disk is not mounted. Do not create anything there (which
    // would shadow the mount point); let the user pick.
    for (;;) {
        const QString defaultConfigDir =
            QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) +
            QStringLiteral("/box");
        // Config check: the boot flag covers a dir that was missing at
        // startup (opening the QSettings file creates it before the loop
        // runs, so exists() alone can no longer tell). Once the user
        // pointed it at a new folder, only the live dir matters.
        const bool configMissing =
            (configMissingAtBoot &&
             effectiveConfigDir() == configDirAtBoot) ||
            (effectiveConfigDir() != defaultConfigDir &&
             !QDir(effectiveConfigDir()).exists());
        QStringList bad;
        if (configMissing)
            bad << QStringLiteral("Config: ") + effectiveConfigDir();
        if (!settings.dataDir.isEmpty() && !QDir(settings.dataDir).exists())
            bad << QStringLiteral("Data: ") + settings.dataDir;
        if (!settings.cacheDir.isEmpty() && !QDir(settings.cacheDir).exists())
            bad << QStringLiteral("Cache: ") + settings.cacheDir;
        if (!settings.downloadDir.isEmpty() && !QDir(settings.downloadDir).exists())
            bad << QStringLiteral("Downloads: ") + settings.downloadDir;
        if (!settings.hydrusDir.isEmpty() &&
            !QDir(settings.hydrusDir).exists())
            bad << QStringLiteral("Hydrus media: ") + settings.hydrusDir;
        if (!settings.hydrusDb.isEmpty() &&
            !QDir(QFileInfo(settings.hydrusDb).absolutePath()).exists())
            bad << QStringLiteral("Hydrus database: ") + settings.hydrusDb;
        if (bad.isEmpty())
            break;
        QMessageBox mb;
        mb.setWindowTitle(QStringLiteral("Box"));
        mb.setIcon(QMessageBox::Warning);
        mb.setText(QCoreApplication::translate(
            "CommandLine",
            "One or more configured storage folders are not available. "
            "The disk may not be mounted; nothing has been created there."));
        mb.setDetailedText(bad.join(u'\n'));
        QAbstractButton *defBtn = mb.addButton(
            QCoreApplication::translate("CommandLine", "Use defaults"),
            QMessageBox::AcceptRole);
        QAbstractButton *chgBtn = mb.addButton(
            QCoreApplication::translate("CommandLine", "Change folders…"),
            QMessageBox::ActionRole);
        QAbstractButton *quitBtn = mb.addButton(
            QCoreApplication::translate("CommandLine", "Quit"),
            QMessageBox::RejectRole);
        mb.exec();
        if (mb.clickedButton() == quitBtn)
            return 0;
        if (mb.clickedButton() == defBtn) {
            // Defaults for the config live at the default location: drop
            // the custom-dir override (the pointer in the stub goes away
            // when the fresh defaults are saved over it).
            if (configMissing)
                setConfigDirOverride(QString());
            if (!settings.dataDir.isEmpty() && !QDir(settings.dataDir).exists())
                settings.dataDir.clear();
            if (!settings.cacheDir.isEmpty() && !QDir(settings.cacheDir).exists())
                settings.cacheDir.clear();
            if (!settings.downloadDir.isEmpty() && !QDir(settings.downloadDir).exists())
                settings.downloadDir.clear();
            if (!settings.hydrusDir.isEmpty() &&
                !QDir(settings.hydrusDir).exists())
                settings.hydrusDir.clear();
            if (!settings.hydrusDb.isEmpty() &&
                !QDir(QFileInfo(settings.hydrusDb).absolutePath()).exists())
                settings.hydrusDb.clear();
            saveSettings(settings);
        } else if (mb.clickedButton() != chgBtn) {
            break; // dismissed (X Esc): proceed with startup as-is
        } else if (configMissing) {
            // Config (env/stub pointer) is the thing missing: let the user
            // point it at an existing folder, persist the pointer stub,
            // and re-read settings from the new location.
            const QString p = QFileDialog::getExistingDirectory(
                nullptr, QCoreApplication::translate("CommandLine", "Select config folder"),
                effectiveConfigDir());
            if (!p.isEmpty()) {
                setConfigDirOverride(p);
                writeConfigStub(defaultConfigDir, p);
                settings = loadSettings();
            }
        } else {
            if (!settings.dataDir.isEmpty() && !QDir(settings.dataDir).exists()) {
                const QString p = QFileDialog::getExistingDirectory(
                    nullptr, QCoreApplication::translate("CommandLine", "Select data folder"),
                    settings.dataDir);
                if (!p.isEmpty())
                    settings.dataDir = p;
            }
            if (!settings.cacheDir.isEmpty() && !QDir(settings.cacheDir).exists()) {
                const QString p = QFileDialog::getExistingDirectory(
                    nullptr, QCoreApplication::translate("CommandLine", "Select cache folder"),
                    settings.cacheDir);
                if (!p.isEmpty())
                    settings.cacheDir = p;
            }
            if (!settings.downloadDir.isEmpty() && !QDir(settings.downloadDir).exists()) {
                const QString p = QFileDialog::getExistingDirectory(
                    nullptr, QCoreApplication::translate("CommandLine", "Select downloads folder"),
                    settings.downloadDir);
                if (!p.isEmpty())
                    settings.downloadDir = p;
            }
            saveSettings(settings);
        }
    }
    QDir().mkpath(effectiveDataDir(settings));
    // One-time upgrades (schemas, registry, on-disk layout): each runs at
    // most once - see src/migrations/ + docs/MIGRATIONS.md. A small
    // "Running migrations…" dialog shows only when work is pending.
    MigrationRunner::runPending(nullptr, settings);
    AppLog::install(effectiveDataDir(settings) + QStringLiteral("/box.log"));
    applyStartupTheme(app, settings, cli.value(styleOpt), cli.isSet(nativeOpt));

    const QStringList pos = cli.positionalArguments();
    const bool rootExplicit = !pos.isEmpty();
    const QString root = rootExplicit ? pos.value(0) : QDir::currentPath();

    MainWindow w(root, rootExplicit);
    w.show();
    // Accept handoffs from later launches. Created after the window so a
    // request can never arrive before there is something to raise.
    QLocalServer instanceServer;
    const QString serverName = instanceServerName();
    QLocalServer::removeServer(serverName); // stale socket from a crash
    if (instanceServer.listen(serverName)) {
        QObject::connect(&instanceServer, &QLocalServer::newConnection,
                         &instanceServer, [&instanceServer, &w] {
            while (QLocalSocket *s = instanceServer.nextPendingConnection()) {
                const auto handle = [s, &w] {
                    if (s->property("handled").toBool())
                        return;
                    QByteArray buf = s->property("buf").toByteArray();
                    buf += s->readAll();
                    s->setProperty("buf", buf);
                    const bool closed =
                        s->state() == QLocalSocket::UnconnectedState;
                    if (!buf.endsWith('\n') && !closed)
                        return; // wait for the rest of the tiny frame
                    s->setProperty("handled", true);
                    const QJsonObject request =
                        QJsonDocument::fromJson(buf.trimmed()).object();
                    if (w.isMinimized())
                        w.setWindowState(w.windowState() &
                                         ~Qt::WindowMinimized);
                    w.show();
                    QWidget *front = QApplication::activeModalWidget();
                    if (!front)
                        front = &w;
                    front->raise();
                    front->activateWindow();
                    if (front->windowHandle())
                        front->windowHandle()->requestActivate();
                    const QString handedRoot =
                        request.value(QStringLiteral("root")).toString();
                    if (!handedRoot.isEmpty())
                        QMetaObject::invokeMethod(
                            &w, "openPath", Q_ARG(QString, handedRoot));
                    s->disconnectFromServer();
                    s->deleteLater();
                };
                QObject::connect(s, &QLocalSocket::readyRead, s, handle);
                QObject::connect(s, &QLocalSocket::disconnected, s, handle);
            }
        });
    }
    return app.exec();
}
