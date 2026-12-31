// Grid pixmap windowing: a big archive must not park a decoded pixmap
// in every card. Headless (offscreen platform, temp XDG dirs): opens a
// 700-file fixture archive in a real MainWindow, scrolls through it, and
// asserts far rows share the single placeholder pixmap (one cache key)
// while near rows carry real thumbs - i.e. memory stays flat.
#include "mainwindow.h"
#include "bulktagedit.h"
#include "cookiegrab.h"
#include "dedupdialog.h"
#include "dialogtitle.h"
#include "downloadmanager.h"
#include "filehash.h"
#include "genaitagdialog.h"
#include "hydrusdialog.h"
#include "genaistore.h"
#include "hydrusstore.h"
#include "hydrustagdialog.h"
#include "mediapreview.h"
#include "metadatadialog.h"
#include "netpolicy.h"
#include "prefsdlg.h"
#include "settings.h"
#include "sharedialog.h"
#include "statsdialog.h"
#include "straydialog.h"
#include "tabbar.h"
#include "tagtypes.h"
#include "tagcategorymenu.h"

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QGraphicsRectItem>
#include <QHostAddress>
#include <QImage>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include "miniz.h"
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QProgressDialog>
#include <QPushButton>
#include <QWheelEvent>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSlider>
#include <QSplitter>
#include <QStandardItemModel>
#include <QStackedWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTreeWidget>
#include <QTimer>
#include <QUrl>
#include <QtTest>

#include <utility>

namespace {
void appendBe32(QByteArray &out, quint32 v) {
    out.append(static_cast<char>((v >> 24) & 0xff));
    out.append(static_cast<char>((v >> 16) & 0xff));
    out.append(static_cast<char>((v >> 8) & 0xff));
    out.append(static_cast<char>(v & 0xff));
}
QByteArray pngChunkBytes(const QByteArray &type, const QByteArray &data) {
    QByteArray out;
    appendBe32(out, static_cast<quint32>(data.size()));
    out.append(type);
    out.append(data);
    quint32 crc = static_cast<quint32>(
        mz_crc32(0, reinterpret_cast<const unsigned char *>(type.constData()),
                 static_cast<size_t>(type.size())));
    crc = static_cast<quint32>(mz_crc32(
        crc, reinterpret_cast<const unsigned char *>(data.constData()),
        static_cast<size_t>(data.size())));
    appendBe32(out, crc);
    return out;
}
QByteArray aiPng(const QByteArray &parameters, int w = 24, int h = 32) {
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(QColor(40, 90, 160));
    QByteArray png;
    {
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "PNG");
    }
    // Insert the metadata tEXt chunk immediately before IEND.
    int pos = 8;
    int iend = -1;
    while (pos + 12 <= png.size()) {
        const quint32 len =
            (static_cast<quint32>(static_cast<quint8>(png[pos])) << 24) |
            (static_cast<quint32>(static_cast<quint8>(png[pos + 1])) << 16) |
            (static_cast<quint32>(static_cast<quint8>(png[pos + 2])) << 8) |
            static_cast<quint32>(static_cast<quint8>(png[pos + 3]));
        const QByteArray type = png.mid(pos + 4, 4);
        if (type == "IEND") {
            iend = pos;
            break;
        }
        pos += 12 + static_cast<int>(len);
    }
    if (iend >= 0) {
        const QByteArray text = QByteArray("parameters") + '\0' + parameters;
        png.insert(iend, pngChunkBytes("tEXt", text));
    }
    return png;
}
QString makeArchiveFiles(QTemporaryDir &dir, int n, bool &ok) {
    ok = dir.isValid();
    if (!ok)
        return {};
    for (int i = 0; i < n && ok; ++i) {
        QImage img(48, 48, QImage::Format_RGB32);
        img.fill(QColor::fromHsv((i * 37) % 360, 200, 220));
        QPainter p(&img);
        p.setPen(Qt::black);
        p.drawText(img.rect(), Qt::AlignCenter, QString::number(i));
        p.end();
        ok = img.save(dir.filePath(QStringLiteral("pic%1.jpg").arg(i)));
    }
    return ok ? dir.path() : QString();
}

QString makeArchive(int n, bool &ok) {
    static QTemporaryDir dir;
    return makeArchiveFiles(dir, n, ok);
}

int rowCount(GridView *grid) {
    return grid && grid->model() ? grid->model()->rowCount() : 0;
}

// Two-image archive with sidecar tags: a two-tag ARTISTS section, a
// single-tag CHARACTERS section, and none for META/COPYRIGHT.
QString makeTaggedArchive(bool &ok) {
    static QTemporaryDir dir;
    ok = dir.isValid();
    if (!ok)
        return {};
    QDir().mkpath(dir.filePath(QStringLiteral("Site")));
    struct Row {
        const char *name;
        const char *artist;
        const char *character;
    };
    const Row rows[] = {
        {"a", "one two", "solo"}, // two artists, one character
        {"b", "", ""},            // no tags at all
    };
    for (const Row &row : rows) {
        const QString base = QStringLiteral("Site_") + row.name;
        QImage img(32, 32, QImage::Format_RGB32);
        img.fill(QColor(200, 120, 60));
        if (!img.save(dir.filePath(QStringLiteral("Site/%1.jpg").arg(base))))
            ok = false;
        QJsonObject o;
        o[QStringLiteral("id")] = QString::fromLatin1(row.name);
        o[QStringLiteral("tag_string")] = QString::fromLatin1(row.artist) +
                                          u' ' +
                                          QString::fromLatin1(row.character);
        o[QStringLiteral("tag_string_artist")] =
            QString::fromLatin1(row.artist);
        o[QStringLiteral("tag_string_character")] =
            QString::fromLatin1(row.character);
        o[QStringLiteral("rating")] = QStringLiteral("g");
        o[QStringLiteral("file_url")] =
            QStringLiteral("https://example.com/x.jpg");
        o[QStringLiteral("file_ext")] = QStringLiteral("jpg");
        QFile f(dir.filePath(QStringLiteral("Site/%1.json").arg(base)));
        if (!f.open(QIODevice::WriteOnly))
            ok = false;
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        f.close();
    }
    return ok ? dir.path() : QString();
}

QVariant sectionVisibility(MainWindow &w, const QString &header) {
    for (QLabel *label : w.findChildren<QLabel *>()) {
        if (label->text().compare(header, Qt::CaseInsensitive) == 0 &&
            label->parentWidget())
            return label->parentWidget()->isVisible();
    }
    return {};
}

// Distinct decoration-pixmap identities + the most common one.
void decorationStats(GridView *grid, int &distinctOut, int &topCountOut,
                     qint64 &lastKeyOut) {
    QHash<qint64, int> counts;
    const int n = rowCount(grid);
    for (int r = 0; r < n; ++r) {
        const QVariant v = grid->model()->index(r, 0).data(Qt::DecorationRole);
        const QPixmap pm = qvariant_cast<QPixmap>(v);
        if (!pm.isNull())
            counts[pm.cacheKey()]++;
    }
    distinctOut = static_cast<int>(counts.size());
    topCountOut = 0;
    for (auto it = counts.begin(); it != counts.end(); ++it)
        topCountOut = qMax(topCountOut, it.value());
    lastKeyOut = 0;
    if (n > 0) {
        const QVariant v =
            grid->model()->index(n - 1, 0).data(Qt::DecorationRole);
        lastKeyOut = qvariant_cast<QPixmap>(v).cacheKey();
    }
}
} // namespace

#include "favdb.h"
#include "settings.h"
#include "tabbar.h"
#include "viewerpage.h"
#include <QElapsedTimer>
#include <QItemSelectionModel>
#include <QSettings>
#include <QShortcut>

class TestGridWindow : public QObject {
    Q_OBJECT
private slots:
    // The Tags page exposes the classifier backend and keeps the custom
    // URL fields disabled until "Custom URL" is selected.
    void virtualSourcesStayOutOfBrowse() {
        // Favourites/Downloads have dedicated tabs; a browse/multibooru
        // site list must never carry them.
        QCOMPARE(realBooruSites({kSrcDownloads, QStringLiteral("safebooru"),
                                 kSrcFavourites, QStringLiteral("safebooru")}),
                 QStringList({QStringLiteral("safebooru")}));
        QVERIFY(realBooruSites({kSrcDownloads}).isEmpty());
        QVERIFY(realBooruSites({kSrcFavourites, kSrcDownloads}).isEmpty());
        QCOMPARE(realBooruSites({QStringLiteral("danbooru"),
                                 QStringLiteral("gelbooru")}),
                 QStringList({QStringLiteral("danbooru"),
                              QStringLiteral("gelbooru")}));
    }

    void tagsPreferencesBuild() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        PrefsDialog dlg(loadSettings(), nullptr);
        auto *backend = dlg.findChild<QComboBox *>(
            QStringLiteral("classifyBackend"));
        QVERIFY(backend);
        QCOMPARE(backend->currentData().toString(), QStringLiteral("off"));
        auto *autoBox =
            dlg.findChild<QCheckBox *>(QStringLiteral("classifyAuto"));
        QVERIFY(autoBox);
        QVERIFY(!autoBox->isEnabled());
        auto *url =
            dlg.findChild<QLineEdit *>(QStringLiteral("classifyCustomUrl"));
        QVERIFY(url);
        QVERIFY(!url->isEnabled());
        backend->setCurrentIndex(
            backend->findData(QStringLiteral("hydrus")));
        QVERIFY(autoBox->isEnabled());
        autoBox->setChecked(true);
        QVERIFY(autoBox->isChecked());
        auto *buttons = dlg.findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        buttons->button(QDialogButtonBox::Ok)->click();
        const AppSettings out = dlg.settings();
        QCOMPARE(out.classifyBackend, QStringLiteral("hydrus"));
        QVERIFY(out.classifyAuto);
    }

    // Subpath boorus keep their root separate in the editor; visuabusters
    // must show /booru in the Path field, not buried inside Base URL.
    void booruPathFieldSplitsBaseUrl() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        AppSettings s = loadSettings();
        BooruSite b;
        b.key = QStringLiteral("visuabusters");
        b.label = QStringLiteral("Visuabusters");
        b.baseUrl = QStringLiteral("https://visuabusters.com/booru");
        b.engine = BooruEngine::Szurubooru;
        s.boorus = {b};
        PrefsDialog dlg(s, nullptr);
        auto *base =
            dlg.findChild<QLineEdit *>(QStringLiteral("booruBase"));
        auto *path =
            dlg.findChild<QLineEdit *>(QStringLiteral("booruPath"));
        QVERIFY(base);
        QVERIFY(path);
        QCOMPARE(base->text(), QStringLiteral("https://visuabusters.com"));
        QCOMPARE(path->text(), QStringLiteral("/booru"));
        path->setText(QStringLiteral("/gallery"));
        auto *buttons = dlg.findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        buttons->button(QDialogButtonBox::Ok)->click();
        const AppSettings out = dlg.settings();
        QCOMPARE(out.boorus.first().baseUrl,
                 QStringLiteral("https://visuabusters.com/gallery"));
    }

    // Browse default source: online checklist, local archive folder and
    // the Hydrus tab option (only when the tab is enabled).
    void defaultSourcePreferences() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        AppSettings s = loadSettings();
        s.hydrusTab = true;
        s.defaultSource = QStringLiteral("local");
        s.defaultLocalRoot = QStringLiteral("/tmp/box-default-archive");
        PrefsDialog dlg(s, nullptr);
        auto *source =
            dlg.findChild<QComboBox *>(QStringLiteral("defaultSource"));
        QVERIFY(source);
        QCOMPARE(source->currentData().toString(), QStringLiteral("local"));
        QVERIFY(source->findData(QStringLiteral("hydrus")) >= 0);
        auto *stack =
            dlg.findChild<QStackedWidget *>(QStringLiteral("defaultSourceStack"));
        QVERIFY(stack);
        QCOMPARE(stack->currentIndex(), 1);
        auto *root =
            dlg.findChild<QLineEdit *>(QStringLiteral("defaultLocalRoot"));
        QVERIFY(root);
        QCOMPARE(root->text(), QStringLiteral("/tmp/box-default-archive"));
        source->setCurrentIndex(source->findData(QStringLiteral("browse")));
        QCOMPARE(stack->currentIndex(), 0);
    }

    // Privacy: a fresh profile must not touch the network, prefetch
    // favicons or initialize Chromium before the user browses.
    void firstLaunchStaysOffline() {
        NetworkPolicy::reset();
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        MainWindow w(QString(), false);
        QTest::qWait(300);
        QVERIFY(!NetworkPolicy::allowed());
        const AppSettings s = loadSettings();
        QVERIFY(!QFileInfo::exists(effectiveDataDir(s) +
                                   QStringLiteral("/webprofile")));
        const QString faviconDir =
            xdg.filePath(QStringLiteral("cache/box/favicons"));
        QVERIFY(QDir(faviconDir).entryList({QStringLiteral("*.png")},
                                           QDir::Files)
                    .isEmpty());
        NetworkPolicy::reset();
    }

    // A favourites tab with thousands of rows must switch like a browser
// tab: no full DB decode per visit, no per-row regex construction, no
// per-card favicon scaling. The old path took ~1.5s per switch here.
    void favouriteTabSwitchStaysFast() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        QDir().mkpath(xdg.filePath("config/box"));
        const QString dl = xdg.filePath("downloads");
        QDir().mkpath(dl + QStringLiteral("/danbooru"));
        {
            QSettings ini(xdg.filePath("config/box/settings.ini"),
                          QSettings::IniFormat);
            ini.setValue(QStringLiteral("classify/enabled"), false);
            ini.setValue(QStringLiteral("downloads/dir"), dl);
            ini.sync();
        }
        const QString archive = xdg.filePath("archive");
        QDir().mkpath(archive);
        const int N = 2000;
        FavDb db;
        QVERIFY(db.open());
        QVector<Post> posts;
        posts.reserve(N);
        for (int i = 0; i < N; ++i) {
            const QString name = QStringLiteral("%1_%2")
                                     .arg(i, 4, 10, QLatin1Char('0'))
                                     .arg(i * 7 % 9999, 4, 10, QLatin1Char('0'));
            const QString path =
                dl + QStringLiteral("/danbooru/") + name + QStringLiteral(".jpg");
            QImage img(48, 48, QImage::Format_RGB32);
            img.fill(QColor::fromHsv((i * 13) % 360, 180, 200));
            if (!img.save(path))
                qWarning("save failed %s", qPrintable(path));
            Post p;
            p.isRemote = true;
            p.siteName = QStringLiteral("danbooru");
            p.siteKey = QStringLiteral("danbooru");
            p.id = 100000 + i;
            p.ext = QStringLiteral("jpg");
            p.rating = QStringLiteral("general");
            p.fileUrl = QStringLiteral("https://example.com/%1.jpg").arg(i);
            p.previewUrl = p.fileUrl;
            p.postUrl = QStringLiteral("https://danbooru.donmai.us/posts/%1")
                            .arg(100000 + i);
            // Realistic tag load: 25 tags across buckets.
            QStringList g, a, c;
            for (int t = 0; t < 20; ++t)
                g << QStringLiteral("general_tag_%1").arg((i + t) % 500);
            for (int t = 0; t < 3; ++t)
                a << QStringLiteral("artist_%1").arg((i + t) % 100);
            for (int t = 0; t < 2; ++t)
                c << QStringLiteral("copy_%1").arg(t);
            p.tags = (g + a + c).join(u' ');
            p.tagsGeneral = g.join(u' ');
            p.tagsArtist = a.join(u' ');
            p.tagsCopyright = c.join(u' ');
            posts << p;
        }
        QVERIFY(db.addMany(posts) == N);
        // Simulate downloaded favourites linked to disk.
        QHash<QPair<QString, qint64>, QString> links;
        for (int i = 0; i < N; ++i) {
            links.insert({QStringLiteral("danbooru"), 100000 + i},
                         dl + QStringLiteral("/danbooru/%1_%2.jpg")
                                  .arg(i, 4, 10, QLatin1Char('0'))
                                  .arg(i * 7 % 9999, 4, 10, QLatin1Char('0')));
        }
        QVERIFY(db.setLocalPaths(links) == N);
        db.close();

        MainWindow w(archive, true);
        w.show();
        QTest::qWait(300);
        GridView *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        // Favourites/Downloads are paged: only the first local page is
        // mounted (120 rows), not all 2000 cards.
        const int kPage = 120;
        auto waitRows = [&](int n) {
            for (int i = 0; i < 400; ++i) {
                if (grid->model() && grid->model()->rowCount() >= n)
                    return true;
                QTest::qWait(5);
            }
            return false;
        };
        QElapsedTimer timer;
        timer.start();
        QVERIFY(QMetaObject::invokeMethod(&w, "openFavTab"));
        QVERIFY(waitRows(qMin(N, kPage)));
        const qint64 first = timer.elapsed();
        QVERIFY(grid->model()->rowCount() <= kPage);
        // Bar index 1 = the archive tab, 2 = the favourites tab.
        QVERIFY(QMetaObject::invokeMethod(&w, "onTabChanged",
                                          Q_ARG(int, 0)));
        QTest::qWait(50);
        timer.restart();
        QVERIFY(QMetaObject::invokeMethod(&w, "onTabChanged",
                                          Q_ARG(int, 2)));
        QVERIFY(waitRows(qMin(N, kPage)));
        const qint64 second = timer.elapsed();
        QVERIFY(QMetaObject::invokeMethod(&w, "onTabChanged",
                                          Q_ARG(int, 0)));
        QTest::qWait(50);
        timer.restart();
        QVERIFY(QMetaObject::invokeMethod(&w, "onTabChanged",
                                          Q_ARG(int, 2)));
        QVERIFY(waitRows(qMin(N, kPage)));
        const qint64 third = timer.elapsed();
        qInfo("favtab N=%d first=%lldms second=%lldms third=%lldms", N,
              (long long)first, (long long)second, (long long)third);
        QVERIFY2(first < 1200,
                 qPrintable(QStringLiteral("first open %1ms").arg(first)));
        QVERIFY2(second < 700,
                 qPrintable(QStringLiteral("revisit %1ms").arg(second)));
        QVERIFY2(third < 700,
                 qPrintable(QStringLiteral("third visit %1ms").arg(third)));

        // Ctrl+A on a pure local paged list selects the logical 2000
        // posts, not just the mounted page: the toolbar count proves it
        // without loading every card into the model.
        QTest::keyClick(grid, Qt::Key_A, Qt::ControlModifier);
        QTest::qWait(50);
        bool sawAll = false;
        for (QPushButton *b : w.findChildren<QPushButton *>()) {
            if (b->text() == QStringLiteral("Download (%1)").arg(N)) {
                sawAll = true;
                break;
            }
        }
        QVERIFY2(sawAll, "Ctrl+A did not select the full paged list");

        // Scrolling at the bottom appends pages; once the window cap is
        // reached the top pages are unloaded again (model stays bounded).
        auto wheelDown = [&] {
            grid->verticalScrollBar()->setValue(
                grid->verticalScrollBar()->maximum());
            QWheelEvent we(QPointF(10, 10),
                           grid->viewport()->mapToGlobal(QPoint(10, 10)),
                           QPoint(0, 0), QPoint(0, -120), Qt::NoButton,
                           Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(grid, &we);
            QTest::qWait(300); // one page per gesture (250 ms cooldown)
        };
        for (int i = 0; i < 8; ++i)
            wheelDown();
        QVERIFY(grid->model()->rowCount() <= 480);

        // End jumps to the last mounted card while inside QListView's key
        // handling; the scroll handler used to rebuild the model inline
        // and crash the view on a dangling index. It must defer instead.
        QTest::keyClick(grid, Qt::Key_End);
        QTest::qWait(500);
        QVERIFY(grid->model()->rowCount() > 0);
        QVERIFY(grid->model()->rowCount() <= 480);
    }

    // A crash must not forget the session: local archive tabs are part of
    // tabs/saved*, and the marker is written before the process can die.
    void localArchiveTabsPersistForCrashRecovery() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        QDir().mkpath(xdg.filePath("config/box"));
        QTemporaryDir archive;
        QVERIFY(archive.isValid());
        QImage img(32, 32, QImage::Format_RGB32);
        img.fill(QColor(90, 140, 90));
        QVERIFY(img.save(archive.filePath(QStringLiteral("pic.png"))));
        {
            MainWindow w(archive.path(), true);
            w.show();
            QTest::qWait(250);
            QVERIFY(QMetaObject::invokeMethod(&w, "saveTabsNow"));
        }
        const AppSettings s = loadSettings();
        QVERIFY(s.hasLastPlace);
        QCOMPARE(s.lastPlace.kind, QStringLiteral("local"));
        QCOMPARE(QDir(s.lastPlace.root).canonicalPath(),
                 QDir(archive.path()).canonicalPath());
        bool found = false;
        for (const AppSettings::SavedTab &t : s.savedTabs) {
            if (t.kind == QStringLiteral("local") &&
                QDir(t.root).canonicalPath() ==
                    QDir(archive.path()).canonicalPath()) {
                found = true;
                break;
            }
        }
        QVERIFY2(found, "local archive tab missing from tabs/saved*");
    }

    // The next launch after a crash restores the local archive tab even
    // though there is no CLI root (the old code only kept one lastRoot).
    void crashSessionRestoresLocalArchiveTab() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        QDir().mkpath(xdg.filePath("config/box"));
        QTemporaryDir archive;
        QVERIFY(archive.isValid());
        QImage img(32, 32, QImage::Format_RGB32);
        img.fill(QColor(140, 90, 90));
        QVERIFY(img.save(archive.filePath(QStringLiteral("pic.png"))));
        {
            QSettings c(xdg.filePath("config/box/settings.ini"),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("startup/defaultTab"),
                       QStringLiteral("last"));
            c.setValue(QStringLiteral("tabs/saved/0/kind"),
                       QStringLiteral("local"));
            c.setValue(QStringLiteral("tabs/saved/0/root"), archive.path());
            c.setValue(QStringLiteral("tabs/savedCurrent"), 0);
            c.setValue(QStringLiteral("last/kind"),
                       QStringLiteral("local"));
            c.setValue(QStringLiteral("last/root"), archive.path());
            c.sync();
        }
        MainWindow w(QString(), false);
        w.show();
        QTest::qWait(300);
        auto *bar = w.findChild<MarqueeTabBar *>();
        QVERIFY(bar);
        QVERIFY2(bar->count() >= 2,
                 qPrintable(QStringLiteral("tab count %1").arg(bar->count())));
        GridView *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        for (int i = 0; i < 200 && grid->model()->rowCount() < 1; ++i)
            QTest::qWait(10);
        QCOMPARE(grid->model()->rowCount(), 1);
    }

    // Favourites must open from the configured data folder even on the
    // async tab path (the DB lives beside downloads, never in the default
    // location when storage/dataDir is set).
    void favouritesLoadFromCustomDataDir() {
        QTemporaryDir xdg;
        QTemporaryDir custom;
        QVERIFY(xdg.isValid());
        QVERIFY(custom.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        QDir().mkpath(xdg.filePath("config/box"));
        {
            QSettings ini(xdg.filePath("config/box/settings.ini"),
                          QSettings::IniFormat);
            ini.setValue(QStringLiteral("storage/dataDir"), custom.path());
            ini.setValue(QStringLiteral("classify/enabled"), false);
            ini.sync();
        }
        {
            FavDb db;
            QVERIFY(db.open(custom.path()));
            Post p;
            p.isRemote = true;
            p.siteName = QStringLiteral("gelbooru");
            p.siteKey = QStringLiteral("gelbooru");
            p.id = 7103104;
            p.ext = QStringLiteral("jpg");
            p.rating = QStringLiteral("general");
            p.tags = QStringLiteral("solo");
            p.tagsGeneral = p.tags;
            p.fileUrl = QStringLiteral("https://img.example/abc.jpg");
            p.previewUrl = p.fileUrl;
            p.postUrl =
                QStringLiteral("https://gelbooru.com/index.php?page=post&s=view&id=7103104");
            QVERIFY(db.add(p));
        }
        const QString archive = xdg.filePath("archive");
        QDir().mkpath(archive);
        MainWindow w(archive, true);
        w.show();
        QVERIFY(QMetaObject::invokeMethod(&w, "openFavTab"));
        GridView *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        for (int i = 0; i < 300 && rowCount(grid) < 1; ++i)
            QTest::qWait(10);
        QCOMPARE(rowCount(grid), 1);
    }

    // Unfavouriting from the grid must drop just that card (no model
    // reset / flash), not refill the tab.
    void unfavouriteRemovesRowInPlace() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        QDir().mkpath(xdg.filePath("config/box"));
        {
            QSettings ini(xdg.filePath("config/box/settings.ini"),
                          QSettings::IniFormat);
            ini.setValue(QStringLiteral("classify/enabled"), false);
            ini.sync();
        }
        FavDb db;
        QVERIFY(db.open());
        QTemporaryDir favFiles;
        QVERIFY(favFiles.isValid());
        QVector<Post> posts;
        for (int i = 1; i <= 3; ++i) {
            const QString path =
                favFiles.filePath(QStringLiteral("fav%1.png").arg(i));
            QImage img(24, 24, QImage::Format_RGB32);
            img.fill(QColor(40 + i * 40, 90, 120));
            QVERIFY(img.save(path));
            Post p;
            p.isRemote = false;
            p.absFile = path;
            p.file = QFileInfo(path).fileName();
            p.ext = QStringLiteral("png");
            p.rating = QStringLiteral("general");
            p.tags = QStringLiteral("solo");
            posts << p;
        }
        QCOMPARE(db.addMany(posts), 3);

        QTemporaryDir archive;
        QVERIFY(archive.isValid());
        MainWindow w(archive.path(), true);
        w.show();
        QTest::qWait(200);
        QVERIFY(QMetaObject::invokeMethod(&w, "openFavTab"));
        GridView *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        for (int i = 0; i < 200 && grid->model()->rowCount() < 3; ++i)
            QTest::qWait(10);
        QCOMPARE(grid->model()->rowCount(), 3);

        QSignalSpy resetSpy(grid->model(),
                            &QAbstractItemModel::modelReset);
        // The offscreen Qt platform cannot drive QMenu popups (no active
        // popup / keyboard grab), so call the same in-place helper the
        // grid/viewer unfavourite actions use after removing the DB row.
        const auto [site, pid] = favIdentity(posts.first());
        QVERIFY(db.remove(site, pid));
        const QSet<QString> removed{favVetoKey(site, pid)};
        QVERIFY(QMetaObject::invokeMethod(
            &w, "removeFavRows", Q_ARG(QSet<QString>, removed)));
        QCOMPARE(grid->model()->rowCount(), 2);
        QCOMPARE(resetSpy.count(), 0);
        QCOMPARE(db.count(), 2);
        int left = 0;
        for (const Post &p : posts) {
            const auto [s, id] = favIdentity(p);
            if (db.isFavourite(s, id))
                ++left;
        }
        QCOMPARE(left, 2);
        db.close();
    }

    // New tabs start on "Recently added" (favourites/Downloads by add or
    // file mtime, remote by the API's native newest-first order). The
    // local mtime ordering itself is covered by test_index.
    void browserTabDefaultsToRecentlyAdded() {
        BrowserTab t;
        QCOMPARE(t.sort, QStringLiteral("added"));
    }

    // The click must be honoured before any DB/scan work runs: activateTab
    // shows and paints the grid loading veil synchronously, then queues
    // the content rebuild; the veil only drops when the rows land.
    void tabClickShowsLoadingStateImmediately() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        QDir().mkpath(xdg.filePath("config/box"));
        const QString dl = xdg.filePath("downloads");
        QDir().mkpath(dl + QStringLiteral("/danbooru"));
        {
            QSettings ini(xdg.filePath("config/box/settings.ini"),
                          QSettings::IniFormat);
            ini.setValue(QStringLiteral("classify/enabled"), false);
            ini.setValue(QStringLiteral("downloads/dir"), dl);
            ini.sync();
        }
        const QString archive = xdg.filePath("archive");
        QDir().mkpath(archive);
        const int N = 60;
        FavDb db;
        QVERIFY(db.open());
        QVector<Post> posts;
        for (int i = 0; i < N; ++i) {
            const QString name = QStringLiteral("%1.jpg").arg(i);
            const QString path = dl + QStringLiteral("/danbooru/") + name;
            QImage img(32, 32, QImage::Format_RGB32);
            img.fill(QColor::fromHsv((i * 13) % 360, 180, 200));
            QVERIFY(img.save(path));
            Post p;
            p.isRemote = true;
            p.siteName = QStringLiteral("danbooru");
            p.siteKey = QStringLiteral("danbooru");
            p.id = 200000 + i;
            p.ext = QStringLiteral("jpg");
            p.rating = QStringLiteral("general");
            p.fileUrl = QStringLiteral("https://example.com/%1.jpg").arg(i);
            p.previewUrl = p.fileUrl;
            p.postUrl = QStringLiteral("https://danbooru.donmai.us/posts/%1")
                            .arg(200000 + i);
            p.tags = QStringLiteral("solo general_tag");
            p.tagsGeneral = p.tags;
            posts << p;
        }
        QVERIFY(db.addMany(posts) == N);
        QHash<QPair<QString, qint64>, QString> links;
        for (int i = 0; i < N; ++i)
            links.insert({QStringLiteral("danbooru"), 200000 + i},
                         dl + QStringLiteral("/danbooru/%1.jpg").arg(i));
        QVERIFY(db.setLocalPaths(links) == N);
        db.close();

        MainWindow w(archive, true);
        w.show();
        QTest::qWait(200);
        GridView *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        auto *veil = w.findChild<QWidget *>(QStringLiteral("gridLoadingOverlay"));
        QVERIFY(veil);
        auto waitRows = [&]() {
            for (int i = 0; i < 400; ++i) {
                if (grid->model() && grid->model()->rowCount() >= N)
                    return true;
                QTest::qWait(5);
            }
            return false;
        };
        // New favourites tab: veil visible the instant activateTab returns,
        // before the queued finishActivateTab has run.
        QVERIFY(QMetaObject::invokeMethod(&w, "openFavTab"));
        QVERIFY2(veil->isVisible(), "no loading veil right after opening a tab");
        QVERIFY(waitRows());
        QTest::qWait(20);
        QVERIFY2(!veil->isVisible(), "loading veil stayed after rows landed");

        // Switch away and back through the tab bar: same immediate feedback,
        // even though this tab's rows are already cached.
        QVERIFY(QMetaObject::invokeMethod(&w, "onTabChanged", Q_ARG(int, 1)));
        QTest::qWait(100);
        QVERIFY(!veil->isVisible());
        QVERIFY(QMetaObject::invokeMethod(&w, "onTabChanged", Q_ARG(int, 2)));
        QVERIFY2(veil->isVisible(), "no loading veil right after a tab click");
        QVERIFY(waitRows());
        QTest::qWait(20);
        QVERIFY2(!veil->isVisible(), "loading veil outlived the tab switch");
    }

    // Info menu: the old Help dropdown was renamed, and its first action
    // opens the Statistics popup with the rendered report.
    void infoMenuOpensStatistics() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());

        bool ok = false;
        const QString archive = makeTaggedArchive(ok);
        QVERIFY(ok);
        MainWindow w(archive, true);
        w.show();
        QTest::qWait(150);

        QAction *info = nullptr;
        for (QAction *a : w.menuBar()->actions()) {
            QString text = a->text();
            if (text.remove(u'&') == QStringLiteral("Info"))
                info = a;
        }
        QVERIFY2(info, "Info menu missing");
        QVERIFY(info->menu());
        QAction *stats = nullptr;
        for (QAction *a : info->menu()->actions()) {
            if (a->text().contains(QStringLiteral("Statistics")))
                stats = a;
        }
        QVERIFY2(stats, "Statistics action missing");
        stats->trigger();

        StatsDialog *dlg = nullptr;
        for (int i = 0; i < 300 && !dlg; ++i) {
            QTest::qWait(10);
            for (QWidget *top : QApplication::topLevelWidgets()) {
                if (auto *d = qobject_cast<StatsDialog *>(top)) {
                    dlg = d;
                    break;
                }
            }
        }
        QVERIFY2(dlg, "Statistics dialog did not open");
        auto *view = dlg->findChild<QTextBrowser *>();
        QVERIFY(view);
        const QString text = view->toPlainText();
        QVERIFY2(text.contains(QStringLiteral("Library statistics")),
                 qPrintable(text));
        QVERIFY(text.contains(QStringLiteral("Favourited posts")));
        dlg->close();
        QTest::qWait(50);
    }

    void noFloatingAspectCombo() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        bool ok = false;
        const QString root = makeArchive(3, ok);
        QVERIFY(ok);
        MainWindow w(root, true);
        w.show();
        QTest::qWait(200);
        // Thumbnail ratio is a Preferences setting only. A second combo used
        // to be parented to the window without joining a layout, so it
        // floated over the tab bar at (0,0) showing the current "3:4".
        for (QComboBox *cb : w.findChildren<QComboBox *>()) {
            for (int i = 0; i < cb->count(); ++i) {
                const QString text = cb->itemText(i);
                QVERIFY2(!text.contains(QStringLiteral("3:4")),
                         qPrintable(QStringLiteral("stray aspect combo at %1,%2: %3")
                                        .arg(cb->x())
                                        .arg(cb->y())
                                        .arg(text)));
                QVERIFY2(!text.startsWith(QStringLiteral("Custom")),
                         qPrintable(QStringLiteral("stray aspect combo at %1,%2: %3")
                                        .arg(cb->x())
                                        .arg(cb->y())
                                        .arg(text)));
            }
        }
    }

    void singleTagCategoriesHide() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        bool ok = false;
        const QString root = makeTaggedArchive(ok);
        QVERIFY(ok);
        MainWindow w(root, true);
        w.show();
        GridView *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        bool filled = false;
        for (int i = 0; i < 100 && !filled; ++i) {
            QTest::qWait(50);
            filled = rowCount(grid) >= 2;
        }
        QVERIFY(filled);
        QTest::qWait(300); // let the sidebar rebuild land
        // Two artists -> section stays. One character -> a header alone is
        // not worth the space, so the section hides (same rule recategorise
        // relies on when a move leaves a category with a single tag).
        QCOMPARE(sectionVisibility(w, QStringLiteral("ARTISTS")).toBool(), true);
        QCOMPARE(sectionVisibility(w, QStringLiteral("CHARACTERS")).toBool(),
                 false);
        QCOMPARE(sectionVisibility(w, QStringLiteral("META")).toBool(), false);
    }

    // Ctrl+W / Ctrl+Shift+T: the closed tab lands on a LIFO stack and a
    // reopen restores its kind/filters (heavy rows are re-fetched).
    void tabShortcutsCloseReopenTabs() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        bool ok = false;
        const QString root = makeArchive(2, ok);
        QVERIFY(ok);
        MainWindow w(root, true);
        w.show();
        QTest::qWait(150);
        auto *bar = w.findChild<MarqueeTabBar *>();
        QVERIFY(bar);
        QCOMPARE(bar->count(), 2); // welcome + archive
        QVERIFY(QMetaObject::invokeMethod(&w, "openFavTab"));
        QTest::qWait(100);
        QCOMPARE(bar->count(), 3);
        QVERIFY(bar->tabText(2).contains(QStringLiteral("Favourites")));
        // Rating + sort are back on favourites (client-side filtering and
        // sorting over the DB list). Every sort order is enabled because
        // nothing is appended page-by-page.
        QComboBox *rating = nullptr;
        QComboBox *sort = nullptr;
        for (QComboBox *cb : w.findChildren<QComboBox *>()) {
            for (int i = 0; i < cb->count(); ++i) {
                if (cb->itemText(i) == QStringLiteral("Explicit"))
                    rating = cb;
            }
            if (cb->findData(QStringLiteral("id-desc")) >= 0)
                sort = cb;
        }
        QVERIFY(rating && rating->isVisible());
        QVERIFY(sort && sort->isVisible());
        auto *sortModel = qobject_cast<QStandardItemModel *>(sort->model());
        QVERIFY(sortModel);
        for (int i = 0; i < sort->count(); ++i)
            QVERIFY2(sortModel->item(i)->isEnabled(),
                     qPrintable(sort->itemText(i)));
        QVERIFY(QMetaObject::invokeMethod(&w, "closeCurrentTab"));
        QTest::qWait(100);
        QCOMPARE(bar->count(), 2);
        QCOMPARE(bar->currentIndex(), 1);
        QVERIFY(QMetaObject::invokeMethod(&w, "reopenClosedTab"));
        QTest::qWait(100);
        QCOMPARE(bar->count(), 3);
        QVERIFY(bar->tabText(2).contains(QStringLiteral("Favourites")));
    }

    // Space toggles the current card; Enter opens only a single selection
    // (a multi-selection is still being assembled for a batch action).
    void spaceTogglesGridSelection() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        bool ok = false;
        const QString root = makeArchive(3, ok);
        QVERIFY(ok);
        MainWindow w(root, true);
        w.show();
        GridView *grid = w.findChild<GridView *>();
        auto *viewer = w.findChild<ViewerPage *>();
        QVERIFY(grid);
        QVERIFY(viewer);
        bool filled = false;
        for (int i = 0; i < 200 && !filled; ++i) {
            QTest::qWait(20);
            filled = rowCount(grid) >= 3;
        }
        QVERIFY(filled);
        QItemSelectionModel *sel = grid->selectionModel();
        QVERIFY(sel);
        grid->setCurrentIndex(grid->model()->index(0, 0));
        sel->clearSelection();
        QTest::keyClick(grid, Qt::Key_Space);
        QCOMPARE(sel->selectedRows().size(), 1);
        QTest::keyClick(grid, Qt::Key_Space);
        QCOMPARE(sel->selectedRows().size(), 0);
        // Two selected: Enter must stay on the grid.
        sel->select(grid->model()->index(0, 0), QItemSelectionModel::Select);
        sel->select(grid->model()->index(1, 0), QItemSelectionModel::Select);
        QVERIFY(QMetaObject::invokeMethod(
            &w, "onGridActivated",
            Q_ARG(QModelIndex, grid->model()->index(0, 0))));
        QTest::qWait(30);
        QVERIFY(!viewer->isVisible());
        // One selected: Enter opens it.
        sel->clearSelection();
        sel->select(grid->model()->index(2, 0), QItemSelectionModel::Select);
        QVERIFY(QMetaObject::invokeMethod(
            &w, "onGridActivated",
            Q_ARG(QModelIndex, grid->model()->index(2, 0))));
        QTest::qWait(30);
        QVERIFY(viewer->isVisible());
    }

    void pixmapsStayWindowed() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        bool ok = false;
        const QString root = makeArchive(700, ok);
        QVERIFY(ok);
        MainWindow w(root, true);
        w.show();
        GridView *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        // Wait for the async scan to card all rows.
        bool filled = false;
        for (int i = 0; i < 600 && !filled; ++i) {
            QTest::qWait(100);
            filled = rowCount(grid) >= 700;
        }
        QVERIFY(filled);
        // Let the thumb pool work through the first screenful.
        QTest::qWait(4000);
        // Scroll through the archive in steps so every range gets a
        // chance to load (old code would park ~700 distinct pixmaps).
        QScrollBar *bar = grid->verticalScrollBar();
        QVERIFY(bar);
        for (int f = 1; f <= 4; ++f) {
            bar->setValue(bar->maximum() * f / 4);
            QTest::qWait(3000);
        }
        bar->setValue(bar->maximum());
        QTest::qWait(3000);
        int distinct = 0, top = 0;
        qint64 lastKey = 0;
        decorationStats(grid, distinct, top, lastKey);
        // Far rows must share the one placeholder pixmap: a small
        // distinct count proves old rows unloaded while scrolling.
        QVERIFY2(distinct <= 220,
                 qPrintable(QStringLiteral("distinct=%1").arg(distinct)));
        QVERIFY2(top >= 400,
                 qPrintable(QStringLiteral("placeholder rows=%1").arg(top)));
        // The bottom row is on screen: it must carry a real thumb.
        QVERIFY2(lastKey != 0, "last row has no pixmap");
    }

    // Fullscreen must not leak grid chrome onto the post: leaving it
    // while still on the viewer keeps the omnibar hidden (backToGrid
    // is what brings it back).
    void metadataOverviewFallsBackToSidecar() {
        // A favourite snapshot can have empty tag fields while the sidecar
        // has the hand-written tags; Overview must not contradict JSON.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sidecar = dir.filePath(QStringLiteral("stray.json"));
        QFile f(sidecar);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"stray":true,"tags":"hand_tag other","file_ext":"png"})");
        f.close();
        Post p;
        p.isRemote = false;
        p.absFile = dir.filePath(QStringLiteral("stray.png"));
        p.ext = QStringLiteral("png");
        MetadataDialog dlg(p, sidecar, QJsonObject(), nullptr);
        auto *browser = dlg.findChild<QTextBrowser *>();
        QVERIFY(browser);
        const QString text = browser->toPlainText();
        QVERIFY2(text.contains(QStringLiteral("hand_tag")), qPrintable(text));
        QVERIFY(text.contains(QStringLiteral("other")));
    }

    void viewerFullscreenKeepsOmnibarHidden() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        bool ok = false;
        const QString root = makeArchive(3, ok);
        QVERIFY(ok);
        MainWindow w(root, true);
        w.show();
        GridView *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        bool filled = false;
        for (int i = 0; i < 200 && !filled; ++i) {
            QTest::qWait(20);
            filled = rowCount(grid) >= 3;
        }
        QVERIFY(filled);
        QLineEdit *search = nullptr;
        for (QLineEdit *e : w.findChildren<QLineEdit *>()) {
            if (e->placeholderText().contains(QStringLiteral("Search tags"))) {
                search = e;
                break;
            }
        }
        QVERIFY(search);
        QWidget *omni = search->parentWidget();
        QVERIFY(omni);
        QVERIFY(omni->isVisible());
        QItemSelectionModel *sel = grid->selectionModel();
        QVERIFY(sel);
        sel->clearSelection();
        sel->select(grid->model()->index(2, 0), QItemSelectionModel::Select);
        QVERIFY(QMetaObject::invokeMethod(
            &w, "onGridActivated",
            Q_ARG(QModelIndex, grid->model()->index(2, 0))));
        QTest::qWait(50);
        QVERIFY(!omni->isVisible());
        QVERIFY(QMetaObject::invokeMethod(&w, "setViewerFullscreen",
                                          Q_ARG(bool, true)));
        QTest::qWait(50);
        QVERIFY(!omni->isVisible());
        QVERIFY(QMetaObject::invokeMethod(&w, "setViewerFullscreen",
                                          Q_ARG(bool, false)));
        QTest::qWait(50);
        QVERIFY2(!omni->isVisible(), "omnibar leaked onto the viewer page");
        QVERIFY(QMetaObject::invokeMethod(&w, "backToGrid"));
        QTest::qWait(50);
        QVERIFY(omni->isVisible());
    }

    void viewerHasMetadataButton() {        // The side panel is 290px of tags; the record behind the post
        // (sidecar/API JSON) gets a first-class Metadata button.
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        bool ok = false;
        const QString root = makeArchive(1, ok);
        QVERIFY(ok);
        MainWindow w(root, true);
        w.show();
        auto *viewer = w.findChild<ViewerPage *>();
        QVERIFY(viewer);
        QPushButton *openBtn = nullptr;
        QPushButton *meta = nullptr;
        for (QPushButton *b : viewer->findChildren<QPushButton *>()) {
            if (b->text() == QStringLiteral("Open..."))
                openBtn = b;
            else if (b->text() == QStringLiteral("Metadata"))
                meta = b;
            QVERIFY2(b->text() != QStringLiteral("Open post"),
                     "Open post belongs in the Open... dropdown");
        }
        QVERIFY(openBtn);
        QVERIFY(meta);
        QVERIFY(openBtn->menu());
        QStringList items;
        for (QAction *a : openBtn->menu()->actions())
            if (!a->isSeparator())
                items << a->text();
        QVERIFY(items.contains(QStringLiteral("Open post")));
        QVERIFY(items.contains(QStringLiteral("Open file")));
        QVERIFY(items.contains(QStringLiteral("Copy file URL")));
        QAction *postAct =
            viewer->findChild<QAction *>(QStringLiteral("viewerOpenPostAction"));
        QVERIFY(postAct);
        QVERIFY(postAct->isVisible());
        viewer->setGenAiMode(true);
        QVERIFY(!postAct->isVisible());
        viewer->setGenAiMode(false);
        QVERIFY(postAct->isVisible());
    }

    // Right-click category pins are a checkable list: the pinned bucket is
    // checked, clicking another bucket moves the tag, clicking the checked
    // one clears the pin, and the open viewer refreshes every time.
    void tagCategoryPinMenuTogglesAndRefreshesViewer() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        const QString dataDir = xdg.filePath(QStringLiteral("data/box"));
        QVERIFY(QDir().mkpath(dataDir));
        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        const QString root = xdg.filePath(QStringLiteral("archive"));
        QVERIFY(QDir().mkpath(root));
        QImage img(32, 32, QImage::Format_RGB32);
        img.fill(QColor(80, 140, 100));
        const QString media = root + QStringLiteral("/pic.jpg");
        QVERIFY(img.save(media));
        {
            QFile f(root + QStringLiteral("/pic.json"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{\"id\":1,\"tag_string\":\"one\","
                    "\"tag_string_general\":\"one\",\"rating\":\"g\","
                    "\"file_url\":\"https://example.com/pic.jpg\","
                    "\"file_ext\":\"jpg\"}");
        }
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("storage/dataDir"), dataDir);
            c.setValue(QStringLiteral("classify/auto"), false);
            c.setValue(QStringLiteral("classify/backend"),
                       QStringLiteral("off"));
            c.sync();
        }
        // Pretend the cache already knows the tag is General so clearing
        // the pin restores General instead of a stale manual bucket.
        {
            TagTypeCache cache;
            QVERIFY(cache.open(dataDir + QStringLiteral("/tag_types.db")));
            cache.put(QStringLiteral("one"), 0);
            cache.close();
        }
        MainWindow w(root, true);
        w.show();
        auto *grid = w.findChild<GridView *>();
        auto *viewer = w.findChild<ViewerPage *>();
        QVERIFY(grid);
        QVERIFY(viewer);
        bool filled = false;
        for (int i = 0; i < 300 && !filled; ++i) {
            QTest::qWait(10);
            filled = rowCount(grid) >= 1;
        }
        QVERIFY(filled);
        QVERIFY(QMetaObject::invokeMethod(
            &w, "onGridActivated", Qt::DirectConnection,
            Q_ARG(QModelIndex, grid->model()->index(0, 0))));
        QTRY_VERIFY(viewer->isVisible());
        QVERIFY(viewer->currentPost().tagsGeneral.contains(QStringLiteral("one")));
        QVERIFY(!viewer->currentPost().tagsArtist.contains(QStringLiteral("one")));

        auto buildMenu = [&]() {
            auto *menu = new QMenu(&w);
            const QString tag = QStringLiteral("one");
            TagCategoryMenu::add(
                menu, tag,
                TagCategoryMenu::pinnedBucket(loadSettings(), false, tag), &w,
                [&w](const QString &t, const QString &b) {
                    QMetaObject::invokeMethod(
                        &w, "categorizeTagManually", Qt::DirectConnection,
                        Q_ARG(QString, t), Q_ARG(QString, b));
                });
            return menu;
        };
        auto subMenu = [](QMenu *menu) -> QMenu * {
            if (!menu)
                return nullptr;
            for (QAction *a : menu->actions())
                if (a->menu())
                    return a->menu();
            return nullptr;
        };
        auto actionNamed = [](QMenu *menu, const QString &name) -> QAction * {
            if (!menu)
                return nullptr;
            for (QAction *a : menu->actions())
                if (a->text() == name)
                    return a;
            return nullptr;
        };

        {
            QMenu *menu = buildMenu();
            QMenu *sub = subMenu(menu);
            QVERIFY(sub);
            QCOMPARE(sub->actions().size(), 5);
            for (QAction *a : sub->actions())
                QVERIFY(a->isCheckable());
            QVERIFY(!actionNamed(sub, QStringLiteral("Artist"))->isChecked());
            QVERIFY(!actionNamed(sub, QStringLiteral("General"))->isChecked());
            actionNamed(sub, QStringLiteral("Artist"))->trigger();
            delete menu;
        }
        QCOMPARE(loadSettings().manualTagTypes.value(QStringLiteral("one")),
                 QStringLiteral("artist"));
        QVERIFY(viewer->currentPost().tagsArtist.contains(QStringLiteral("one")));
        QVERIFY(!viewer->currentPost().tagsGeneral.contains(QStringLiteral("one")));

        {
            QMenu *menu = buildMenu();
            QMenu *sub = subMenu(menu);
            QVERIFY(sub);
            QVERIFY(actionNamed(sub, QStringLiteral("Artist"))->isChecked());
            actionNamed(sub, QStringLiteral("Meta"))->trigger();
            delete menu;
        }
        QCOMPARE(loadSettings().manualTagTypes.value(QStringLiteral("one")),
                 QStringLiteral("meta"));
        QVERIFY(viewer->currentPost().tagsMeta.contains(QStringLiteral("one")));
        QVERIFY(!viewer->currentPost().tagsArtist.contains(QStringLiteral("one")));

        {
            QMenu *menu = buildMenu();
            QMenu *sub = subMenu(menu);
            QVERIFY(sub);
            QVERIFY(actionNamed(sub, QStringLiteral("Meta"))->isChecked());
            actionNamed(sub, QStringLiteral("Meta"))->trigger();
            delete menu;
        }
        QVERIFY(!loadSettings().manualTagTypes.contains(QStringLiteral("one")));
        QVERIFY(viewer->currentPost().tagsGeneral.contains(QStringLiteral("one")));
        QVERIFY(!viewer->currentPost().tagsMeta.contains(QStringLiteral("one")));
    }

    // Annotation rects are in ORIGINAL image pixels and must land on the
    // same pixels of whatever pixmap is displayed (web UIs draw them over
    // the text). Pure geometry: a 400x200 image with a note at
    // (100,50,50,20) must paint the box exactly there.
    void noteOverlayGeometry() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        ImageView view;
        view.resize(400, 200);
        QImage img(400, 200, QImage::Format_RGB32);
        img.fill(Qt::black);
        PostNote note;
        note.x = 100;
        note.y = 50;
        note.w = 50;
        note.h = 20;
        note.body = QStringLiteral("translation");
        view.setImage(img, false);
        view.setNotes({note}, QSize(400, 200));
        // The note box is the only rect item in the scene.
        QGraphicsRectItem *box = nullptr;
        for (QGraphicsItem *it : view.scene()->items()) {
            if (auto *r = dynamic_cast<QGraphicsRectItem *>(it)) {
                box = r;
                break;
            }
        }
        QVERIFY2(box, "note overlay box was not created");
        const QRectF got = box->rect();
        QCOMPARE(got.x(), 100.0);
        QCOMPARE(got.y(), 50.0);
        QCOMPARE(got.width(), 50.0);
        QCOMPARE(got.height(), 20.0);
        QCOMPARE(box->data(0).toString(), QStringLiteral("translation"));
        // Hidden toggle must hide the boxes (they are kept for a cheap
        // re-show, not deleted).
        view.setNotesVisible(false);
        int visibleRects = 0;
        for (QGraphicsItem *it : view.scene()->items())
            if (auto *r = dynamic_cast<QGraphicsRectItem *>(it);
                r && r->isVisible())
                ++visibleRects;
        QCOMPARE(visibleRects, 0);
        view.setNotesVisible(true);
        visibleRects = 0;
        for (QGraphicsItem *it : view.scene()->items())
            if (auto *r = dynamic_cast<QGraphicsRectItem *>(it);
                r && r->isVisible())
                ++visibleRects;
        QCOMPARE(visibleRects, 1);
    }

    // Hydrus tab: a seeded hydrus.db (+ media) opens from the private slot,
    // shows native namespace groups, counts one post and keeps the booru
    // favourites DB untouched. Also covers the "Not on Hydrus" filter.
    void hydrusTabStaysIsolated() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());

        const QString dataDir = xdg.filePath(QStringLiteral("data/box"));
        const QString mediaDir = dataDir + QStringLiteral("/hydrus");
        const QString dbPath = dataDir + QStringLiteral("/hydrus.db");
        QVERIFY(QDir().mkpath(mediaDir));

        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(QColor(200, 80, 80));
        const QString src = xdg.filePath(QStringLiteral("source.png"));
        QVERIFY(img.save(src));
        const QString sha = fileContentSha256(src);
        QVERIFY(!sha.isEmpty());
        const QString fileName = sha + QStringLiteral(".png");
        QVERIFY(QFile::copy(src, mediaDir + QStringLiteral("/") + fileName));

        HydrusStore::Db seed;
        QVERIFY(seed.open(dbPath));
        HydrusStore::Record row;
        row.sha256 = sha;
        row.fileName = fileName;
        row.ext = QStringLiteral("png");
        row.addedMs = QDateTime::currentMSecsSinceEpoch();
        row.found = true;
        row.tags = {QStringLiteral("creator:alice"),
                    QStringLiteral("character:bob"),
                    QStringLiteral("rating:safe"),
                    QStringLiteral("plain_tag")};
        QVERIFY(seed.insert(row));
        seed.close();

        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("hydrus/tab"), true);
            c.setValue(QStringLiteral("hydrus/mediaDir"), mediaDir);
            c.setValue(QStringLiteral("hydrus/dbPath"), dbPath);
            c.setValue(QStringLiteral("hydrus/minTagPosts"), 0);
            c.setValue(QStringLiteral("storage/dataDir"), dataDir);
            c.setValue(QStringLiteral("startup/defaultTab"),
                       QStringLiteral("welcome"));
            c.sync();
        }

        MainWindow w(xdg.filePath(QStringLiteral("empty")), true);
        w.resize(900, 620);
        QVERIFY(QMetaObject::invokeMethod(&w, "openHydrusTab",
                                          Qt::DirectConnection));
        auto *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        QTRY_COMPARE(rowCount(grid), 1);

        bool sawCreator = false;
        bool sawCharacter = false;
        bool sawGeneral = false;
        for (QListWidget *list : w.findChildren<QListWidget *>()) {
            for (int i = 0; i < list->count(); ++i) {
                const QString token =
                    list->item(i)->data(Qt::UserRole).toString();
                if (token == QStringLiteral("creator:alice"))
                    sawCreator = true;
                else if (token == QStringLiteral("character:bob"))
                    sawCharacter = true;
                else if (token == QStringLiteral("plain_tag"))
                    sawGeneral = true;
            }
        }
        QVERIFY(sawCreator);
        QVERIFY(sawCharacter);
        QVERIFY(sawGeneral);

        // Built-in tab icon (the Hydrus favicon asset), not a Lucide
        // fallback: index 0 is Home, the new tab follows it.
        auto *tabs = w.findChild<MarqueeTabBar *>();
        QVERIFY(tabs);
        QVERIFY(!tabs->tabIcon(1).isNull());

        // Found row: "Not on Hydrus" hides it, turning the filter off
        // restores it.
        QVERIFY(QMetaObject::invokeMethod(&w, "setHydrusMissingOnly",
                                          Qt::DirectConnection,
                                          Q_ARG(bool, true)));
        QTRY_COMPARE(rowCount(grid), 0);
        QVERIFY(QMetaObject::invokeMethod(&w, "setHydrusMissingOnly",
                                          Qt::DirectConnection,
                                          Q_ARG(bool, false)));
        QTRY_COMPARE(rowCount(grid), 1);

        // The Hydrus tab never added a favourite.
        FavDb favs;
        QVERIFY(favs.open(dataDir));
        QCOMPARE(favs.count(), 0);
    }

    // GenAI tab: a seeded genai.db (+ media) opens from the private slot,
    // shows MODEL/CHARACTER/GENERAL groups, counts one post, keeps the
    // favourites DB untouched and honours the No metadata filter.
    void genaiTabStaysIsolated() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());

        const QString dataDir = xdg.filePath(QStringLiteral("data/box"));
        const QString mediaDir = dataDir + QStringLiteral("/genai");
        const QString dbPath = dataDir + QStringLiteral("/genai.db");
        QVERIFY(QDir().mkpath(mediaDir));

        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(QColor(80, 120, 200));
        const QString src = xdg.filePath(QStringLiteral("source.png"));
        QVERIFY(img.save(src));
        const QString sha = fileContentSha256(src);
        QVERIFY(!sha.isEmpty());
        const QString fileName = sha + QStringLiteral(".png");
        QVERIFY(QFile::copy(src, mediaDir + QStringLiteral("/") + fileName));

        GenAiStore::Db seed;
        QVERIFY(seed.open(dbPath));
        GenAiStore::Record row;
        row.sha256 = sha;
        row.fileName = fileName;
        row.ext = QStringLiteral("png");
        row.bytes = QFileInfo(src).size();
        row.width = 16;
        row.height = 16;
        row.addedMs = QDateTime::currentMSecsSinceEpoch();
        row.software = QStringLiteral("sd-webui");
        row.model = QStringLiteral("ponyDiffusionV6XL");
        row.sampler = QStringLiteral("Euler a");
        row.steps = 28;
        row.cfg = 7;
        row.seed = QStringLiteral("123");
        row.parseStatus = QStringLiteral("success");
        row.tags = {QStringLiteral("model:ponydiffusionv6xl"),
                    QStringLiteral("artist:wlop"),
                    QStringLiteral("character:izumi_konata"),
                    QStringLiteral("1girl")};
        row.searchTokens = {QStringLiteral("konata")};
        QVERIFY(seed.insert(row));
        seed.close();

        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("genai/tab"), true);
            c.setValue(QStringLiteral("genai/mediaDir"), mediaDir);
            c.setValue(QStringLiteral("genai/dbPath"), dbPath);
            c.setValue(QStringLiteral("genai/reviewImport"), false);
            c.setValue(QStringLiteral("storage/dataDir"), dataDir);
            c.setValue(QStringLiteral("startup/defaultTab"),
                       QStringLiteral("welcome"));
            c.sync();
        }

        MainWindow w(xdg.filePath(QStringLiteral("empty")), true);
        w.resize(900, 620);
        auto *genaiHome = w.findChild<QPushButton *>(
            QStringLiteral("home-genai"));
        QVERIFY(genaiHome);
        QVERIFY(!genaiHome->isHidden()); // boot applied GenAI + home settings
        QVERIFY(QMetaObject::invokeMethod(&w, "openGenAiTab",
                                          Qt::DirectConnection));
        auto *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        QTRY_COMPARE(rowCount(grid), 1);

        bool sawModel = false;
        bool sawCharacter = false;
        bool sawGeneral = false;
        for (QListWidget *list : w.findChildren<QListWidget *>()) {
            for (int i = 0; i < list->count(); ++i) {
                const QString token =
                    list->item(i)->data(Qt::UserRole).toString();
                if (token == QStringLiteral("model:ponydiffusionv6xl"))
                    sawModel = true;
                else if (token == QStringLiteral("character:izumi_konata"))
                    sawCharacter = true;
                else if (token == QStringLiteral("1girl"))
                    sawGeneral = true;
            }
        }
        QVERIFY(sawModel);
        QVERIFY(sawCharacter);
        QVERIFY(sawGeneral);

        auto *tabs = w.findChild<MarqueeTabBar *>();
        QVERIFY(tabs);
        QVERIFY(!tabs->tabIcon(1).isNull());

        // The row parsed successfully: "No metadata" hides it.
        QVERIFY(QMetaObject::invokeMethod(&w, "setGenAiNoMetaOnly",
                                          Qt::DirectConnection,
                                          Q_ARG(bool, true)));
        QTRY_COMPARE(rowCount(grid), 0);
        QVERIFY(QMetaObject::invokeMethod(&w, "setGenAiNoMetaOnly",
                                          Qt::DirectConnection,
                                          Q_ARG(bool, false)));
        QTRY_COMPARE(rowCount(grid), 1);

        // GenAI tag pins use the same checkable helper and can be undone:
        // the stored namespace is rewritten and the pin map is cleared.
        QVERIFY(QMetaObject::invokeMethod(
            &w, "categorizeTagManually", Qt::DirectConnection,
            Q_ARG(QString, QStringLiteral("character:izumi_konata")),
            Q_ARG(QString, QStringLiteral("meta"))));
        QCOMPARE(loadSettings().manualTagTypes.value(
                     QStringLiteral("izumi_konata")),
                 QStringLiteral("meta"));
        QCOMPARE(TagCategoryMenu::pinnedBucket(
                     loadSettings(), true,
                     QStringLiteral("character:izumi_konata")),
                 QStringLiteral("meta"));
        {
            GenAiStore::Db check;
            QVERIFY(check.open(dbPath));
            const GenAiStore::Record after = check.record(sha);
            QVERIFY(after.tags.contains(QStringLiteral("meta:izumi_konata")));
            QVERIFY(!after.tags.contains(
                QStringLiteral("character:izumi_konata")));
        }
        QVERIFY(QMetaObject::invokeMethod(
            &w, "categorizeTagManually", Qt::DirectConnection,
            Q_ARG(QString, QStringLiteral("izumi_konata")),
            Q_ARG(QString, QString())));
        QVERIFY(!loadSettings().manualTagTypes.contains(
            QStringLiteral("izumi_konata")));
        QVERIFY(TagCategoryMenu::pinnedBucket(
                    loadSettings(), true,
                    QStringLiteral("character:izumi_konata"))
                    .isEmpty());
        {
            GenAiStore::Db check;
            QVERIFY(check.open(dbPath));
            const GenAiStore::Record after = check.record(sha);
            QVERIFY(after.tags.contains(QStringLiteral("izumi_konata")));
            QVERIFY(!after.tags.contains(QStringLiteral("meta:izumi_konata")));
        }

        // The GenAI tab never added a favourite.
        FavDb favs;
        QVERIFY(favs.open(dataDir));
        QCOMPARE(favs.count(), 0);
    }

    // The welcome quick actions must honour home/buttons and the Hydrus/
    // GenAI tab switches on the very first launch, not only after Apply.
    void homeButtonsAppliedAtBoot() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());
        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("genai/tab"), true);
            c.setValue(QStringLiteral("home/hiddenButtons"),
                       QStringList{QStringLiteral("genai")});
            c.setValue(QStringLiteral("startup/defaultTab"),
                       QStringLiteral("welcome"));
            c.sync();
        }
        MainWindow w(xdg.filePath(QStringLiteral("empty")), false);
        auto *genaiHome = w.findChild<QPushButton *>(
            QStringLiteral("home-genai"));
        QVERIFY(genaiHome);
        QVERIFY(genaiHome->isHidden());
    }

    // The grid spoiler actually changes the painted card, and revealing
    // the card's key restores the original paint.
    void gallerySpoilerPaint() {
        QStandardItemModel model;
        auto *item = new QStandardItem(QStringLiteral("post.png"));
        QImage thumb(64, 64, QImage::Format_RGB32);
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x)
                thumb.setPixelColor(x, y, (x / 8 + y / 8) % 2
                                               ? QColor(230, 80, 80)
                                               : QColor(80, 120, 230));
        }
        item->setData(QPixmap::fromImage(thumb), Qt::DecorationRole);
        item->setData(QStringLiteral("explicit"), Qt::UserRole + 1);
        item->setData(QStringLiteral("key1"), Qt::UserRole + 4);
        item->setData(QStringLiteral("+1"), Qt::UserRole + 3);
        item->setData(QStringLiteral("#1"), Qt::UserRole + 6);
        model.appendRow(item);
        const QModelIndex idx = model.index(0, 0);

        GalleryDelegate delegate;
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, 210, 210);
        opt.state = QStyle::State_Enabled;
        auto render = [&] {
            QImage out(220, 220, QImage::Format_ARGB32_Premultiplied);
            out.fill(Qt::transparent);
            QPainter p(&out);
            delegate.paint(&p, opt, idx);
            p.end();
            return out;
        };

        QSet<QString> revealed;
        delegate.setSpoiler(false, false, false, false, true, 60, 40, true, &revealed);
        const QImage normal = render();
        delegate.setSpoiler(true, false, false, false, true, 60, 40, true, &revealed);
        const QImage blurred = render();
        QVERIFY(blurred != normal);

        revealed.insert(QStringLiteral("key1"));
        delegate.setSpoiler(true, false, false, false, true, 60, 40, true, &revealed);
        QCOMPARE(render(), normal);
    }

    // All four rating levels can independently enable the blur; Gelbooru
    // sensitive and Szuru sketchy/questionable normalize into these.
    void gallerySpoilerRatingLevels() {
        QStandardItemModel model;
        auto *item = new QStandardItem(QStringLiteral("post.png"));
        QImage thumb(64, 64, QImage::Format_RGB32);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                thumb.setPixelColor(x, y, (x / 8 + y / 8) % 2
                                               ? QColor(230, 80, 80)
                                               : QColor(80, 120, 230));
        item->setData(QPixmap::fromImage(thumb), Qt::DecorationRole);
        item->setData(QStringLiteral("questionable"), Qt::UserRole + 1);
        item->setData(QStringLiteral("k"), Qt::UserRole + 4);
        item->setData(QStringLiteral("+1"), Qt::UserRole + 3);
        item->setData(QStringLiteral("#1"), Qt::UserRole + 6);
        model.appendRow(item);
        const QModelIndex idx = model.index(0, 0);
        GalleryDelegate delegate;
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, 210, 210);
        opt.state = QStyle::State_Enabled;
        auto render = [&] {
            QImage out(220, 220, QImage::Format_ARGB32_Premultiplied);
            out.fill(Qt::transparent);
            QPainter p(&out);
            delegate.paint(&p, opt, idx);
            p.end();
            return out;
        };
        QSet<QString> revealed;
        delegate.setSpoiler(true, false, false, false, true, 14, 0, false,
                            &revealed);
        const QImage normal = render();
        delegate.setSpoiler(true, false, false, true, true, 14, 0, false,
                            &revealed);
        QVERIFY(render() != normal);
        model.setData(idx, QStringLiteral("general"), Qt::UserRole + 1);
        delegate.setSpoiler(true, false, false, false, true, 14, 0, false,
                            &revealed);
        const QImage normalGeneral = render();
        delegate.setSpoiler(true, true, false, false, true, 14, 0, false,
                            &revealed);
        QVERIFY(render() != normalGeneral);
    }

    // A card painted before its thumbnail arrives blurs the placeholder.
    // That result must not stay cached under the post key: once the real
    // pixmap lands the card would otherwise keep looking unloaded.
    void gallerySpoilerRefreshesWhenThumbArrives() {
        QStandardItemModel model;
        auto *item = new QStandardItem(QStringLiteral("post.png"));
        QPixmap placeholder(64, 64);
        placeholder.fill(QColor(0x1e, 0x21, 0x30));
        item->setData(placeholder, Qt::DecorationRole);
        item->setData(QStringLiteral("explicit"), Qt::UserRole + 1);
        item->setData(QStringLiteral("late"), Qt::UserRole + 4);
        item->setData(QStringLiteral("+1"), Qt::UserRole + 3);
        item->setData(QStringLiteral("#1"), Qt::UserRole + 6);
        model.appendRow(item);
        const QModelIndex idx = model.index(0, 0);

        GalleryDelegate delegate;
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, 210, 210);
        opt.state = QStyle::State_Enabled;
        auto render = [&] {
            QImage out(220, 220, QImage::Format_ARGB32_Premultiplied);
            out.fill(Qt::transparent);
            QPainter p(&out);
            delegate.paint(&p, opt, idx);
            p.end();
            return out;
        };

        QSet<QString> revealed;
        delegate.setSpoiler(true, false, false, false, true, 14, 0, false, &revealed);
        const QImage before = render();
        QImage thumb(64, 64, QImage::Format_RGB32);
        thumb.fill(QColor(235, 60, 60));
        model.setData(idx, QPixmap::fromImage(thumb), Qt::DecorationRole);
        const QImage after = render();
        QVERIFY(after != before);
        const QColor px = after.pixelColor(105, 101);
        QVERIFY2(px.red() > 100, qPrintable(px.name()));
    }

    void mediaPreviewLoadsStill() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage img(80, 50, QImage::Format_RGB32);
        img.fill(QColor(200, 70, 90));
        const QString path = dir.filePath(QStringLiteral("preview.png"));
        QVERIFY(img.save(path));
        MediaPreview preview;
        preview.resize(300, 180);
        preview.setFile(path);
        QTest::qWait(20);
        auto *label = preview.findChild<QLabel *>();
        QVERIFY(label);
        QVERIFY(!label->pixmap().isNull());
        QCOMPARE(preview.file(), path);
        preview.clear();
        QVERIFY(label->pixmap().isNull());
    }

    // Portrait previews sit left of the tag boxes, landscape/square keep
    // the old top placement; clicking opens a larger popup and double-
    // clicking the popup enters fullscreen.
    void mediaPreviewPortraitLayoutAndPopup() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage landscape(160, 90, QImage::Format_RGB32);
        landscape.fill(QColor(180, 90, 60));
        const QString lp = dir.filePath(QStringLiteral("landscape.png"));
        QVERIFY(landscape.save(lp));
        QImage square(100, 100, QImage::Format_RGB32);
        square.fill(QColor(90, 180, 60));
        const QString sp = dir.filePath(QStringLiteral("square.png"));
        QVERIFY(square.save(sp));
        QImage portrait(90, 160, QImage::Format_RGB32);
        portrait.fill(QColor(60, 90, 180));
        const QString pp = dir.filePath(QStringLiteral("portrait.png"));
        QVERIFY(portrait.save(pp));

        MediaPreview preview;
        QVERIFY(!preview.isPortrait());
        preview.setFile(sp);
        QVERIFY(!preview.isPortrait());
        preview.setFile(lp);
        QVERIFY(!preview.isPortrait());
        bool portraitSignaled = false;
        connect(&preview, &MediaPreview::orientationChanged, &preview,
                [&](bool portrait) {
                    if (portrait)
                        portraitSignaled = true;
                });
        preview.setFile(pp);
        QVERIFY(preview.isPortrait());
        QVERIFY(portraitSignaled);

        preview.resize(220, 300);
        preview.show();
        QVERIFY(QTest::qWaitForWindowExposed(&preview));
        bool sawPopup = false;
        bool fullscreen = false;
        QTimer probe;
        probe.setSingleShot(true);
        probe.setInterval(50);
        connect(&probe, &QTimer::timeout, [&] {
            auto *popup =
                qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!popup)
                return;
            sawPopup = true;
            QTest::mouseDClick(popup, Qt::LeftButton);
            QCoreApplication::processEvents();
            fullscreen = popup->isFullScreen();
            popup->close();
        });
        probe.start();
        QTest::mouseClick(&preview, Qt::LeftButton, Qt::NoModifier,
                          preview.rect().center());
        probe.stop();
        QVERIFY(sawPopup);
        QVERIFY(fullscreen);
        preview.close();

        const auto previewRect = [](MediaPreview *p, QWidget *dlg) {
            return QRect(p->mapTo(dlg, QPoint(0, 0)), p->size());
        };
        {
            HydrusTagDialog dlg(QStringLiteral("portrait.png"), QString(),
                                {}, pp, false);
            dlg.show();
            QTest::qWait(20);
            auto *p = dlg.findChild<MediaPreview *>();
            auto *box = dlg.findChild<QPlainTextEdit *>();
            QVERIFY(p && box);
            const QRect pr = previewRect(p, &dlg);
            const QRect br(box->mapTo(&dlg, QPoint(0, 0)), box->size());
            QVERIFY2(pr.right() <= br.left(),
                     qPrintable(QStringLiteral("%1 > %2")
                                    .arg(pr.right())
                                    .arg(br.left())));
            dlg.close();
        }
        {
            HydrusTagDialog dlg(QStringLiteral("landscape.png"), QString(),
                                {}, lp, false);
            dlg.show();
            QTest::qWait(20);
            auto *p = dlg.findChild<MediaPreview *>();
            auto *box = dlg.findChild<QPlainTextEdit *>();
            QVERIFY(p && box);
            const QRect pr = previewRect(p, &dlg);
            const QRect br(box->mapTo(&dlg, QPoint(0, 0)), box->size());
            QVERIFY(pr.bottom() <= br.top());
            dlg.close();
        }
        {
            StrayTagEdit edit;
            edit.absFile = pp;
            StrayTagDialog dlg(QStringLiteral("portrait.png"), QString(),
                               Hydrus::Config(), edit);
            dlg.show();
            QTest::qWait(20);
            auto *p = dlg.findChild<MediaPreview *>();
            auto *box = dlg.findChild<QPlainTextEdit *>();
            QVERIFY(p && box);
            QVERIFY(previewRect(p, &dlg).right() <=
                    QRect(box->mapTo(&dlg, QPoint(0, 0)), box->size()).left());
            dlg.close();
        }
        {
            GenAiTagDialog dlg(QStringLiteral("Edit"), QStringLiteral("p.png"),
                               QString(), QString(), {},
                               {QStringLiteral("tag")}, false, pp, false,
                               nullptr);
            dlg.show();
            QTest::qWait(20);
            auto *p = dlg.findChild<MediaPreview *>();
            auto *box = dlg.findChild<QPlainTextEdit *>();
            QVERIFY(p && box);
            QVERIFY(previewRect(p, &dlg).right() <=
                    QRect(box->mapTo(&dlg, QPoint(0, 0)), box->size()).left());
            dlg.close();
        }
    }

    // Downloads are scanned local rows, not Favourites DB rows. Their
    // cached classifier verdicts must reach the viewer's right-hand tags.
    void downloadsClassifyLocalPosts() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        const QString dataDir = xdg.filePath(QStringLiteral("data/box"));
        const QString dlDir = dataDir + QStringLiteral("/downloads");
        QVERIFY(QDir().mkpath(dlDir));
        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(QColor(60, 130, 90));
        const QString media = dlDir + QStringLiteral("/Gelbooru_test.png");
        QVERIFY(img.save(media));
        {
            QFile f(media + QStringLiteral(".json"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(R"({"id":7,"score":5,"rating":"general","tags":"hatsune_miku best_quality"})");
        }
        {
            TagTypeCache cache;
            QVERIFY(cache.open(dataDir + QStringLiteral("/tag_types.db")));
            cache.put(QStringLiteral("hatsune_miku"), 4); // character
            cache.put(QStringLiteral("best_quality"), 5);  // meta
            cache.close();
        }
        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("storage/dataDir"), dataDir);
            c.setValue(QStringLiteral("classify/backend"),
                       QStringLiteral("danbooru"));
            c.setValue(QStringLiteral("classify/auto"), true);
            c.setValue(QStringLiteral("startup/defaultTab"),
                       QStringLiteral("welcome"));
            c.sync();
        }
        MainWindow w(xdg.filePath(QStringLiteral("empty")), true);
        w.show();
        QAction *downloads = nullptr;
        for (QAction *a : w.findChildren<QAction *>()) {
            QString text = a->text();
            text.remove(u'&');
            if (text.contains(QStringLiteral("Browse Downloads"))) {
                downloads = a;
                break;
            }
        }
        QVERIFY(downloads);
        downloads->trigger();
        auto *grid = w.findChild<GridView *>();
        auto *viewer = w.findChild<ViewerPage *>();
        QVERIFY(grid);
        QVERIFY(viewer);
        bool filled = false;
        for (int i = 0; i < 300 && !filled; ++i) {
            QTest::qWait(20);
            filled = rowCount(grid) >= 1;
        }
        QVERIFY(filled);
        QVERIFY(QMetaObject::invokeMethod(
            &w, "onGridActivated", Qt::DirectConnection,
            Q_ARG(QModelIndex, grid->model()->index(0, 0))));
        QTRY_VERIFY(viewer->isVisible());
        const Post p = viewer->currentPost();
        QVERIFY(p.tagsCharacter.contains(QStringLiteral("hatsune_miku")));
        QVERIFY(p.tagsMeta.contains(QStringLiteral("best_quality")));
        QVERIFY(!p.tagsGeneral.contains(QStringLiteral("hatsune_miku")));
    }

    void ratingOverrideSyncsFavouriteAndDownloads() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        const QString dataDir = xdg.filePath(QStringLiteral("data/box"));
        const QString dlDir = dataDir + QStringLiteral("/downloads");
        QVERIFY(QDir().mkpath(dlDir + QStringLiteral("/Gelbooru")));
        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(QColor(60, 130, 90));
        const QString md5 = QStringLiteral("0123456789abcdef0123456789abcdef");
        const QString media =
            dlDir + QStringLiteral("/Gelbooru/Gelbooru_") + md5 +
            QStringLiteral(".png");
        QVERIFY(img.save(media));
        const QString sidecar = dlDir + QStringLiteral("/Gelbooru/Gelbooru_") +
                                md5 + QStringLiteral(".json");
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::WriteOnly));
            const QByteArray json =
                "{\"id\":7,"
                "\"md5\":\"0123456789abcdef0123456789abcdef\","
                "\"rating\":\"general\",\"tags\":\"solo\","
                "\"post_url\":\"https://gelbooru.com/index.php?page=post&s=view&id=7\","
                "\"file_url\":\"https://gelbooru.com/images/x.png\","
                "\"file_ext\":\"png\",\"score\":3}";
            f.write(json);
        }
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("storage/dataDir"), dataDir);
            c.setValue(QStringLiteral("downloads/dir"), dlDir);
            c.setValue(QStringLiteral("classify/enabled"), false);
            c.sync();
        }
        FavDb db;
        QVERIFY(db.open(dataDir));
        Post p;
        p.isRemote = true;
        p.siteName = QStringLiteral("Gelbooru");
        p.siteKey = QStringLiteral("gelbooru");
        p.id = 7;
        p.ext = QStringLiteral("png");
        p.rating = QStringLiteral("general");
        p.tags = QStringLiteral("solo");
        p.fileUrl = QStringLiteral("https://gelbooru.com/images/x.png");
        p.postUrl = QStringLiteral("https://gelbooru.com/index.php?page=post&s=view&id=7");
        QVERIFY(db.add(p));
        QVERIFY(db.setLocalPath(QStringLiteral("Gelbooru"), 7, media));
        db.close();
        MainWindow w(xdg.filePath(QStringLiteral("empty")), true);
        w.show();
        QAction *downloads = nullptr;
        for (QAction *a : w.findChildren<QAction *>()) {
            QString text = a->text();
            text.remove(u'&');
            if (text.contains(QStringLiteral("Browse Downloads"))) {
                downloads = a;
                break;
            }
        }
        QVERIFY(downloads);
        downloads->trigger();
        auto *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        auto waitRows = [&](int n) {
            for (int i = 0; i < 400; ++i) {
                if (grid->model() && grid->model()->rowCount() >= n)
                    return true;
                QTest::qWait(5);
            }
            return false;
        };
        QVERIFY(waitRows(1));
        QCOMPARE(grid->model()->data(grid->model()->index(0, 0),
                                     Qt::UserRole + 1).toString(),
                 QStringLiteral("general"));
        QVERIFY(QMetaObject::invokeMethod(&w, "openFavTab"));
        QVERIFY(waitRows(1));
        Post target;
        target.isRemote = false;
        target.siteName = QStringLiteral("Gelbooru");
        target.id = 7;
        target.ext = QStringLiteral("png");
        target.rating = QStringLiteral("general");
        target.tags = QStringLiteral("solo");
        target.absFile = media;
        target.file = media;
        qRegisterMetaType<QVector<Post>>("QVector<Post>");
        QVector<Post> targets{target};
        QVERIFY(QMetaObject::invokeMethod(
            &w, "setPostRatingOverride", Qt::DirectConnection,
            Q_ARG(QVector<Post>, targets), Q_ARG(QString, QStringLiteral("explicit"))));
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            QCOMPARE(o.value(QStringLiteral("box_rating_override")).toString(),
                     QStringLiteral("explicit"));
        }
        // Switch back to the downloads tab (bar 2: archive + downloads).
        QVERIFY(QMetaObject::invokeMethod(&w, "onTabChanged", Q_ARG(int, 2)));
        QVERIFY(waitRows(1));
        QCOMPARE(grid->model()->data(grid->model()->index(0, 0),
                                     Qt::UserRole + 1).toString(),
                 QStringLiteral("explicit"));
    }

    void ratingOverrideSyncsUnlinkedFavouriteAndDownloads() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        const QString dataDir = xdg.filePath(QStringLiteral("data/box"));
        const QString dlDir = dataDir + QStringLiteral("/downloads");
        QVERIFY(QDir().mkpath(dlDir + QStringLiteral("/Gelbooru")));
        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(QColor(60, 130, 90));
        const QString md5 = QStringLiteral("0123456789abcdef0123456789abcdef");
        const QString media =
            dlDir + QStringLiteral("/Gelbooru/Gelbooru_") + md5 +
            QStringLiteral(".png");
        QVERIFY(img.save(media));
        const QString sidecar = dlDir + QStringLiteral("/Gelbooru/Gelbooru_") +
                                md5 + QStringLiteral(".json");
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{\"id\":7,"
                    "\"md5\":\"0123456789abcdef0123456789abcdef\","
                    "\"rating\":\"general\",\"tags\":\"solo\","
                    "\"post_url\":\"https://gelbooru.com/index.php?page=post&s=view&id=7\","
                    "\"file_url\":\"https://gelbooru.com/images/x.png\","
                    "\"file_ext\":\"png\",\"score\":3}");
        }
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("storage/dataDir"), dataDir);
            c.setValue(QStringLiteral("downloads/dir"), dlDir);
            c.setValue(QStringLiteral("classify/enabled"), false);
            c.sync();
        }
        FavDb db;
        QVERIFY(db.open(dataDir));
        Post p;
        p.isRemote = true;
        p.siteName = QStringLiteral("Gelbooru");
        p.siteKey = QStringLiteral("gelbooru");
        p.id = 7;
        p.ext = QStringLiteral("png");
        p.rating = QStringLiteral("general");
        p.tags = QStringLiteral("solo");
        p.fileUrl = QStringLiteral("https://gelbooru.com/images/x.png");
        p.postUrl =
            QStringLiteral("https://gelbooru.com/index.php?page=post&s=view&id=7");
        QVERIFY(db.add(p));
        // Deliberately leave local_path unset: the cross-view sync must still
        // find the download and heal the link.
        db.close();
        MainWindow w(xdg.filePath(QStringLiteral("empty")), true);
        w.show();
        QAction *downloads = nullptr;
        for (QAction *a : w.findChildren<QAction *>()) {
            QString text = a->text();
            text.remove(u'&');
            if (text.contains(QStringLiteral("Browse Downloads"))) {
                downloads = a;
                break;
            }
        }
        QVERIFY(downloads);
        downloads->trigger();
        auto *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        auto waitRows = [&](int n) {
            for (int i = 0; i < 400; ++i) {
                if (grid->model() && grid->model()->rowCount() >= n)
                    return true;
                QTest::qWait(5);
            }
            return false;
        };
        QVERIFY(waitRows(1));
        QVERIFY(QMetaObject::invokeMethod(&w, "openFavTab"));
        QVERIFY(waitRows(1));
        qRegisterMetaType<QVector<Post>>("QVector<Post>");
        Post favTarget = p; // remote-only favourite snapshot
        QVERIFY(QMetaObject::invokeMethod(
            &w, "setPostRatingOverride", Qt::DirectConnection,
            Q_ARG(QVector<Post>, QVector<Post>{favTarget}),
            Q_ARG(QString, QStringLiteral("explicit"))));
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            QCOMPARE(o.value(QStringLiteral("box_rating_override")).toString(),
                     QStringLiteral("explicit"));
        }
        FavDb check;
        QVERIFY(check.open(dataDir));
        {
            const QVector<Post> favs = check.list(-1);
            QCOMPARE(favs.size(), 1);
            QCOMPARE(favs.first().rating, QStringLiteral("explicit"));
            QVERIFY(favs.first().ratingOverridden);
            QCOMPARE(check.localPaths().value(favIdentity(p)), media);
        }
        check.close();
        // Switching to Downloads shows the override immediately.
        QVERIFY(QMetaObject::invokeMethod(&w, "onTabChanged", Q_ARG(int, 2)));
        QVERIFY(waitRows(1));
        QCOMPARE(grid->model()
                     ->data(grid->model()->index(0, 0), Qt::UserRole + 1)
                     .toString(),
                 QStringLiteral("explicit"));
        // Clearing the override from the Downloads row updates Favourites.
        Post dlTarget;
        dlTarget.isRemote = false;
        dlTarget.siteName = QStringLiteral("Gelbooru");
        dlTarget.category = QStringLiteral("Gelbooru");
        dlTarget.id = 7;
        dlTarget.ext = QStringLiteral("png");
        dlTarget.rating = QStringLiteral("explicit");
        dlTarget.ratingOverridden = true;
        dlTarget.tags = QStringLiteral("solo");
        dlTarget.absFile = media;
        dlTarget.file = media;
        dlTarget.fileUrl = QStringLiteral("https://gelbooru.com/images/x.png");
        dlTarget.postUrl =
            QStringLiteral("https://gelbooru.com/index.php?page=post&s=view&id=7");
        QVERIFY(QMetaObject::invokeMethod(
            &w, "setPostRatingOverride", Qt::DirectConnection,
            Q_ARG(QVector<Post>, QVector<Post>{dlTarget}),
            Q_ARG(QString, QString())));
        {
            QFile f(sidecar);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            QVERIFY(!o.contains(QStringLiteral("box_rating_override")));
        }
        QVERIFY(check.open(dataDir));
        {
            const QVector<Post> favs = check.list(-1);
            QCOMPARE(favs.size(), 1);
            QCOMPARE(favs.first().rating, QStringLiteral("general"));
            QVERIFY(!favs.first().ratingOverridden);
        }
        check.close();
        QCOMPARE(grid->model()
                     ->data(grid->model()->index(0, 0), Qt::UserRole + 1)
                     .toString(),
                 QStringLiteral("general"));
    }

    void deleteAutoRefreshesDownloadsView() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        const QString dataDir = xdg.filePath(QStringLiteral("data/box"));
        const QString dlDir = dataDir + QStringLiteral("/downloads");
        QVERIFY(QDir().mkpath(dlDir + QStringLiteral("/Gelbooru")));
        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(QColor(60, 130, 90));
        const QString md5 = QStringLiteral("0123456789abcdef0123456789abcdef");
        const QString media =
            dlDir + QStringLiteral("/Gelbooru/Gelbooru_") + md5 +
            QStringLiteral(".png");
        QVERIFY(img.save(media));
        {
            QFile f(media + QStringLiteral(".json"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{\"id\":7,\"rating\":\"general\",\"tags\":\"solo\"}");
        }
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("storage/dataDir"), dataDir);
            c.setValue(QStringLiteral("downloads/dir"), dlDir);
            c.setValue(QStringLiteral("classify/enabled"), false);
            c.sync();
        }
        MainWindow w(xdg.filePath(QStringLiteral("empty")), true);
        w.show();
        QAction *downloads = nullptr;
        for (QAction *a : w.findChildren<QAction *>()) {
            QString text = a->text();
            text.remove(u'&');
            if (text.contains(QStringLiteral("Browse Downloads"))) {
                downloads = a;
                break;
            }
        }
        QVERIFY(downloads);
        downloads->trigger();
        auto *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        auto waitRows = [&](int n) {
            for (int i = 0; i < 400; ++i) {
                if (grid->model() && grid->model()->rowCount() >= n)
                    return true;
                QTest::qWait(5);
            }
            return false;
        };
        QVERIFY(waitRows(1));
        QVERIFY(QFile::remove(media));
        QVERIFY(QFile::remove(media + QStringLiteral(".json")));
        QVERIFY(QMetaObject::invokeMethod(
            &w, "refreshAfterDelete", Qt::DirectConnection,
            Q_ARG(QStringList, QStringList{media})));
        QCOMPARE(rowCount(grid), 0);
    }

    void modifiedClickPrefersSelectionOverReveal() {
        QStandardItemModel model;
        auto *item = new QStandardItem(QStringLiteral("card"));
        item->setData(QStringLiteral("explicit"), Qt::UserRole + 1);
        model.appendRow(item);
        GridView view;
        view.setModel(&model);
        view.resize(400, 300);
        view.show();
        QTest::qWait(30);
        QSignalSpy spy(&view, &GridView::spoilerClicked);
        const QModelIndex idx = model.index(0, 0);
        const QPoint pos = view.visualRect(idx).center();
        QTest::mouseClick(view.viewport(), Qt::LeftButton,
                          Qt::ControlModifier, pos);
        QCOMPARE(spy.count(), 0);
        QVERIFY(view.selectionModel()->isSelected(idx));
        spy.clear();
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::ShiftModifier,
                          pos);
        QCOMPARE(spy.count(), 0);
        spy.clear();
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier,
                          pos);
        QCOMPARE(spy.count(), 1);
    }

    // The default Appearance switch hides the global tag sidebar on the
    // viewer page and restores it on Back to grid.
    void viewerHidesGlobalSidebar() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        bool ok = false;
        const QString root = makeArchive(1, ok);
        QVERIFY(ok);
        MainWindow w(root, true);
        w.show();
        GridView *grid = w.findChild<GridView *>();
        auto *viewer = w.findChild<ViewerPage *>();
        auto *sidebar = w.findChild<QWidget *>(QStringLiteral("tag-sidebar"));
        auto *bodySplit =
            w.findChild<QSplitter *>(QStringLiteral("viewer-body-split"));
        QVERIFY(grid);
        QVERIFY(viewer);
        QVERIFY(sidebar);
        QVERIFY(bodySplit);
        QCOMPARE(bodySplit->count(), 2);
        bool filled = false;
        for (int i = 0; i < 200 && !filled; ++i) {
            QTest::qWait(20);
            filled = rowCount(grid) >= 1;
        }
        QVERIFY(filled);
        QVERIFY(sidebar->isVisible());
        QVERIFY(QMetaObject::invokeMethod(
            &w, "onGridActivated", Qt::DirectConnection,
            Q_ARG(QModelIndex, grid->model()->index(0, 0))));
        QTRY_VERIFY(viewer->isVisible());
        QVERIFY(!sidebar->isVisible());
        // The media/metadata splitter is user-resizable, not fixed.
        bodySplit->setSizes({320, 420});
        QTRY_VERIFY(bodySplit->widget(1)->width() > 300);
        QVERIFY(QMetaObject::invokeMethod(&w, "backToGrid",
                                          Qt::DirectConnection));
        QTRY_VERIFY(sidebar->isVisible());
    }

    void viewerSpoilerBlur() {
        ImageView view;
        view.resize(220, 220);
        QImage img(80, 80, QImage::Format_RGB32);
        for (int y = 0; y < 80; ++y) {
            for (int x = 0; x < 80; ++x)
                img.setPixelColor(x, y, (x / 10 + y / 10) % 2
                                            ? QColor(230, 80, 80)
                                            : QColor(80, 120, 230));
        }
        view.setImage(img);
        auto render = [&] { return view.grab().toImage(); };
        const QImage normal = render();
        view.setSpoiler(true, 60, 40);
        QTest::qWait(20);
        const QImage blurred = render();
        QVERIFY(blurred != normal);
        view.setSpoiler(false, 0, 0);
        QTest::qWait(20);
        QCOMPARE(render(), normal);
    }

    // GenAI import pipeline: parse -> auto-approve (review off) -> copy
    // into <data>/genai/<sha>.png + sidecar -> genai.db row -> grid.
    void genaiImportCopiesApprovedFile() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());

        const QString dataDir = xdg.filePath(QStringLiteral("data/box"));
        const QString mediaDir = dataDir + QStringLiteral("/genai");
        const QString dbPath = dataDir + QStringLiteral("/genai.db");
        QVERIFY(QDir().mkpath(mediaDir));

        const QByteArray png = aiPng(
            "masterpiece, character:izumi_konata, lucky star\n"
            "Negative prompt: lowres\n"
            "Steps: 20, Sampler: Euler a, CFG scale: 7, Seed: 42, "
            "Size: 24x32, Model: ponyDiffusionV6XL, Version: v1.10.1");
        const QString src = xdg.filePath(QStringLiteral("generated.png"));
        {
            QFile f(src);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(png), png.size());
        }
        const QString sha = fileContentSha256(src);
        QVERIFY(!sha.isEmpty());

        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("genai/tab"), true);
            c.setValue(QStringLiteral("genai/mediaDir"), mediaDir);
            c.setValue(QStringLiteral("genai/dbPath"), dbPath);
            c.setValue(QStringLiteral("genai/reviewImport"), false);
            c.setValue(QStringLiteral("storage/dataDir"), dataDir);
            c.setValue(QStringLiteral("startup/defaultTab"),
                       QStringLiteral("welcome"));
            c.sync();
        }

        MainWindow w(xdg.filePath(QStringLiteral("empty")), true);
        w.resize(900, 620);
        QVERIFY(QMetaObject::invokeMethod(&w, "openGenAiTab",
                                          Qt::DirectConnection));
        auto *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        QVERIFY(QMetaObject::invokeMethod(
            &w, "importGenAiPaths", Qt::DirectConnection,
            Q_ARG(QStringList, QStringList{src}),
            Q_ARG(QString, QString())));
        QTRY_COMPARE(rowCount(grid), 1);

        GenAiStore::Db db;
        QVERIFY(db.open(dbPath));
        const GenAiStore::Record rec = db.record(sha);
        QVERIFY(!rec.fileName.isEmpty());
        QCOMPARE(rec.parseStatus, QStringLiteral("success"));
        QVERIFY(rec.tags.contains(QStringLiteral("character:izumi_konata")));
        QVERIFY(rec.tags.contains(QStringLiteral("model:ponydiffusionv6xl")));
        QVERIFY(rec.tags.contains(QStringLiteral("lucky_star")));
        QVERIFY(rec.searchTokens.contains(QStringLiteral("konata")));
        QVERIFY(rec.searchTokens.contains(QStringLiteral("software:sd-webui")));
        QVERIFY(rec.searchTokens.contains(QStringLiteral("steps:20")));
        QCOMPARE(rec.steps, 20);
        QCOMPARE(rec.cfg, 7.0);
        db.close();

        QVERIFY(QFile::exists(mediaDir + u'/' + rec.fileName));
        QVERIFY(QFile::exists(
            GenAiStore::sidecarPathFor(mediaDir, rec.fileName)));

        FavDb favs;
        QVERIFY(favs.open(dataDir));
        QCOMPARE(favs.count(), 0);
    }

    // GenAI import consults tag_types.db before the backend: cached
    // Character/Copyright/Meta verdicts apply, cached Artist verdicts are
    // demoted to General.
    void genaiImportUsesCachedTagTypes() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());

        const QString dataDir = xdg.filePath(QStringLiteral("data/box"));
        const QString mediaDir = dataDir + QStringLiteral("/genai");
        const QString dbPath = dataDir + QStringLiteral("/genai.db");
        QVERIFY(QDir().mkpath(mediaDir));

        {
            TagTypeCache cache;
            QVERIFY(cache.open(dataDir + QStringLiteral("/tag_types.db")));
            cache.put(QStringLiteral("lucky_star"), 3); // copyright
            cache.put(QStringLiteral("wlop"), 1);       // artist
            cache.put(QStringLiteral("best_quality"), 5); // meta
            cache.close();
        }

        const QByteArray png = aiPng(
            "masterpiece, best_quality, lucky_star, wlop, 1girl\n"
            "Negative prompt: lowres\n"
            "Steps: 20, Sampler: Euler a, CFG scale: 7, Seed: 42, "
            "Size: 24x32, Model: ponyDiffusionV6XL, Version: v1.10.1");
        const QString src = xdg.filePath(QStringLiteral("generated.png"));
        {
            QFile f(src);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(png), png.size());
        }
        const QString sha = fileContentSha256(src);
        QVERIFY(!sha.isEmpty());

        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("genai/tab"), true);
            c.setValue(QStringLiteral("genai/mediaDir"), mediaDir);
            c.setValue(QStringLiteral("genai/dbPath"), dbPath);
            c.setValue(QStringLiteral("genai/reviewImport"), false);
            c.setValue(QStringLiteral("storage/dataDir"), dataDir);
            c.setValue(QStringLiteral("classify/backend"),
                       QStringLiteral("off"));
            c.setValue(QStringLiteral("startup/defaultTab"),
                       QStringLiteral("welcome"));
            c.sync();
        }

        MainWindow w(xdg.filePath(QStringLiteral("empty")), true);
        w.resize(900, 620);
        QVERIFY(QMetaObject::invokeMethod(&w, "openGenAiTab",
                                          Qt::DirectConnection));
        auto *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        QVERIFY(QMetaObject::invokeMethod(
            &w, "importGenAiPaths", Qt::DirectConnection,
            Q_ARG(QStringList, QStringList{src}),
            Q_ARG(QString, QString())));
        QTRY_COMPARE(rowCount(grid), 1);

        GenAiStore::Db db;
        QVERIFY(db.open(dbPath));
        const GenAiStore::Record rec = db.record(sha);
        QVERIFY(rec.tags.contains(QStringLiteral("copyright:lucky_star")));
        QVERIFY(rec.tags.contains(QStringLiteral("meta:best_quality")));
        QVERIFY(rec.tags.contains(QStringLiteral("wlop")));
        QVERIFY(!rec.tags.contains(QStringLiteral("artist:wlop")));
        db.close();
    }

    // Tools -> Find duplicate media opens the review dialog without
    // crashing (the hash database is created on demand).
    void dedupDialogOpens() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());
        bool ok = false;
        const QString archive = makeArchive(1, ok);
        QVERIFY(ok);
        MainWindow w(archive, true);
        QAction *dedup = nullptr;
        for (QAction *a : w.findChildren<QAction *>()) {
            if (a->text().contains(QStringLiteral("duplicate media"))) {
                dedup = a;
                break;
            }
        }
        QVERIFY(dedup);
        dedup->trigger();
        QApplication::processEvents();
        QWidget *dlg = w.findChild<QWidget *>(QStringLiteral("dedupDialog"));
        QVERIFY(dlg);
        QVERIFY(dlg->isVisible());
        dlg->close();
        QApplication::processEvents();
    }

    // End-to-end duplicate scan: two byte-identical files under the open
    // archive form one group in the dialog.
    void dedupDialogFindsExactDuplicates() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());

        QTemporaryDir archiveDir;
        QVERIFY(archiveDir.isValid());
        QImage img(64, 64, QImage::Format_RGB32);
        img.fill(QColor(30, 120, 210));
        QPainter p(&img);
        p.setPen(Qt::white);
        p.drawRect(8, 8, 48, 48);
        p.end();
        const QString one = archiveDir.filePath(QStringLiteral("one.png"));
        const QString two = archiveDir.filePath(QStringLiteral("two.png"));
        QVERIFY(img.save(one));
        QVERIFY(QFile::copy(one, two));

        MainWindow w(archiveDir.path(), true);
        QTest::qWait(200);
        QAction *dedup = nullptr;
        for (QAction *a : w.findChildren<QAction *>()) {
            if (a->text().contains(QStringLiteral("duplicate media"))) {
                dedup = a;
                break;
            }
        }
        QVERIFY(dedup);
        dedup->trigger();
        QApplication::processEvents();
        QWidget *dlg = w.findChild<QWidget *>(QStringLiteral("dedupDialog"));
        QVERIFY(dlg);
        QPushButton *scan = nullptr;
        for (QPushButton *b : dlg->findChildren<QPushButton *>()) {
            if (b->text().startsWith(QStringLiteral("Scan selected"))) {
                scan = b;
                break;
            }
        }
        QVERIFY(scan);
        scan->click();
        auto *tree = dlg->findChild<QTreeWidget *>();
        QVERIFY(tree);
        QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() > 0, 15000);
        QCOMPARE(tree->topLevelItem(0)->childCount(), 2);
        dlg->close();
        QApplication::processEvents();
    }

    // Archive cleanup: with the opt-in setting on, deleting the checked
    // copy moves the media to the trash and removes its sidecar.
    void dedupDialogDeletesArchiveCopyAndSidecar() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());
        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("dedup/allowArchiveDelete"), true);
            c.setValue(QStringLiteral("startup/defaultTab"),
                       QStringLiteral("welcome"));
            c.sync();
        }

        QTemporaryDir archiveDir;
        QVERIFY(archiveDir.isValid());
        QImage img(64, 64, QImage::Format_RGB32);
        img.fill(QColor(160, 40, 190));
        QPainter p(&img);
        p.setPen(Qt::white);
        p.drawEllipse(8, 8, 48, 48);
        p.end();
        const QString one = archiveDir.filePath(QStringLiteral("one.png"));
        const QString two = archiveDir.filePath(QStringLiteral("two.png"));
        const QString sidecar = two + QStringLiteral(".json");
        QVERIFY(img.save(one));
        QVERIFY(QFile::copy(one, two));
        {
            QFile sc(sidecar);
            QVERIFY(sc.open(QIODevice::WriteOnly));
            sc.write("{\"not\":\"a post\"}");
        }
        const auto setMtime = [](const QString &path, const QDateTime &when) {
            QFile f(path);
            if (!f.open(QIODevice::ReadWrite))
                return false;
            return f.setFileTime(when, QFileDevice::FileModificationTime);
        };
        QVERIFY(setMtime(one, QDateTime::currentDateTime()));
        QVERIFY(setMtime(two, QDateTime(QDate(2000, 1, 1), QTime(0, 0))));

        MainWindow w(archiveDir.path(), true);
        QTest::qWait(200);
        QAction *dedup = nullptr;
        for (QAction *a : w.findChildren<QAction *>()) {
            if (a->text().contains(QStringLiteral("duplicate media"))) {
                dedup = a;
                break;
            }
        }
        QVERIFY(dedup);
        dedup->trigger();
        QApplication::processEvents();
        QWidget *dlg = w.findChild<QWidget *>(QStringLiteral("dedupDialog"));
        QVERIFY(dlg);
        QPushButton *scan = nullptr;
        for (QPushButton *b : dlg->findChildren<QPushButton *>()) {
            if (b->text().startsWith(QStringLiteral("Scan selected"))) {
                scan = b;
                break;
            }
        }
        QVERIFY(scan);
        scan->click();
        auto *tree = dlg->findChild<QTreeWidget *>();
        QVERIFY(tree);
        QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() > 0, 15000);
        QCOMPARE(tree->topLevelItem(0)->childCount(), 2);

        QPushButton *del = nullptr;
        for (QPushButton *b : dlg->findChildren<QPushButton *>()) {
            if (b->text().startsWith(QStringLiteral("Delete selected"))) {
                del = b;
                break;
            }
        }
        QVERIFY(del);
        QVERIFY(del->isEnabled());
        QTimer::singleShot(200, [&] {
            auto *mb = qobject_cast<QMessageBox *>(
                QApplication::activeModalWidget());
            if (!mb)
                return;
            for (QAbstractButton *b : mb->buttons()) {
                if (b->text().contains(QStringLiteral("Move to Trash"))) {
                    b->click();
                    return;
                }
            }
        });
        QTimer::singleShot(900, [&] {
            auto *mb = qobject_cast<QMessageBox *>(
                QApplication::activeModalWidget());
            if (!mb)
                return;
            for (QAbstractButton *b : mb->buttons()) {
                if (b->text().contains(QStringLiteral("permanently"))) {
                    b->click();
                    return;
                }
            }
        });
        del->click();
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(two), 10000);
        QVERIFY(QFile::exists(one));
        QVERIFY(!QFile::exists(sidecar));
        dlg->close();
        QApplication::processEvents();
    }

    // Hydrus cleanup: deleting the checked copy also removes its
    // hydrus.db row (the media folder is app-managed).
    void dedupDialogDeletesHydrusCopyAndRow() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());

        QTemporaryDir hydrusDir;
        QVERIFY(hydrusDir.isValid());
        const QString dbPath = xdg.filePath(QStringLiteral("hydrus.db"));

        QImage img(96, 96, QImage::Format_RGB32);
        img.fill(QColor(220, 180, 70));
        QPainter p(&img);
        p.setPen(QPen(Qt::black, 3));
        p.drawRect(10, 10, 76, 76);
        p.end();
        const QString tmpPng = hydrusDir.filePath(QStringLiteral("tmp.png"));
        const QString tmpBmp = hydrusDir.filePath(QStringLiteral("tmp.bmp"));
        QVERIFY(img.save(tmpPng));
        QVERIFY(img.save(tmpBmp));

        const QString pngSha = fileContentSha256(tmpPng);
        const QString bmpSha = fileContentSha256(tmpBmp);
        QVERIFY(!pngSha.isEmpty());
        QVERIFY(!bmpSha.isEmpty());
        const QString pngPath =
            hydrusDir.filePath(pngSha + QStringLiteral(".png"));
        const QString bmpPath =
            hydrusDir.filePath(bmpSha + QStringLiteral(".bmp"));
        QVERIFY(QFile::rename(tmpPng, pngPath));
        QVERIFY(QFile::rename(tmpBmp, bmpPath));

        {
            HydrusStore::Db db;
            QVERIFY(db.open(dbPath));
            HydrusStore::Record a;
            a.sha256 = pngSha;
            a.fileName = pngSha + QStringLiteral(".png");
            a.ext = QStringLiteral("png");
            a.bytes = QFileInfo(pngPath).size();
            a.width = img.width();
            a.height = img.height();
            a.tags = {QStringLiteral("alpha"), QStringLiteral("beta")};
            QVERIFY(db.insert(a));
            HydrusStore::Record b;
            b.sha256 = bmpSha;
            b.fileName = bmpSha + QStringLiteral(".bmp");
            b.ext = QStringLiteral("bmp");
            b.bytes = QFileInfo(bmpPath).size();
            b.width = img.width();
            b.height = img.height();
            b.tags = {QStringLiteral("alpha")};
            QVERIFY(db.insert(b));
            db.close();
        }

        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("hydrus/tab"), true);
            c.setValue(QStringLiteral("hydrus/mediaDir"), hydrusDir.path());
            c.setValue(QStringLiteral("hydrus/dbPath"), dbPath);
            c.setValue(QStringLiteral("startup/defaultTab"),
                       QStringLiteral("welcome"));
            c.sync();
        }

        MainWindow w(QString(), false);
        QTest::qWait(200);
        QAction *dedup = nullptr;
        for (QAction *a : w.findChildren<QAction *>()) {
            if (a->text().contains(QStringLiteral("duplicate media"))) {
                dedup = a;
                break;
            }
        }
        QVERIFY(dedup);
        dedup->trigger();
        QApplication::processEvents();
        QWidget *dlg = w.findChild<QWidget *>(QStringLiteral("dedupDialog"));
        QVERIFY(dlg);
        QPushButton *scan = nullptr;
        for (QPushButton *b : dlg->findChildren<QPushButton *>()) {
            if (b->text().startsWith(QStringLiteral("Scan selected"))) {
                scan = b;
                break;
            }
        }
        QVERIFY(scan);
        scan->click();
        auto *tree = dlg->findChild<QTreeWidget *>();
        QVERIFY(tree);
        QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() > 0, 15000);
        QCOMPARE(tree->topLevelItem(0)->childCount(), 2);

        QPushButton *del = nullptr;
        for (QPushButton *b : dlg->findChildren<QPushButton *>()) {
            if (b->text().startsWith(QStringLiteral("Delete selected"))) {
                del = b;
                break;
            }
        }
        QVERIFY(del);
        QVERIFY(del->isEnabled());
        QTimer::singleShot(200, [&] {
            auto *mb = qobject_cast<QMessageBox *>(
                QApplication::activeModalWidget());
            if (!mb)
                return;
            for (QAbstractButton *b : mb->buttons()) {
                if (b->text().contains(QStringLiteral("Move to Trash"))) {
                    b->click();
                    return;
                }
            }
        });
        QTimer::singleShot(900, [&] {
            auto *mb = qobject_cast<QMessageBox *>(
                QApplication::activeModalWidget());
            if (!mb)
                return;
            for (QAbstractButton *b : mb->buttons()) {
                if (b->text().contains(QStringLiteral("permanently"))) {
                    b->click();
                    return;
                }
            }
        });
        del->click();
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(bmpPath), 10000);
        QVERIFY(QFile::exists(pngPath));
        HydrusStore::Db db;
        QVERIFY(db.open(dbPath));
        QVERIFY(db.record(bmpSha).sha256.isEmpty());
        QVERIFY(!db.record(pngSha).sha256.isEmpty());
        dlg->close();
        QApplication::processEvents();
    }

    // The bottom-right API indicator exists but stays hidden until a
    // share server is running.
    void shareIndicatorStartsHidden() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());
        bool ok = false;
        const QString archive = makeArchive(1, ok);
        QVERIFY(ok);
        MainWindow w(archive, true);
        auto *btn = w.findChild<QPushButton *>(
            QStringLiteral("shareStatusBtn"));
        QVERIFY(btn);
        QCOMPARE(btn->text(), QStringLiteral("LIVE"));
        QVERIFY(!btn->isVisible());
    }

    // The speed control is a tucked-away popup with a 0.05-step slider
    // and the pitch-correction toggle, not a fixed rate menu.
    void videoSpeedUsesSliderAndPitchToggle() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());
        bool ok = false;
        const QString archive = makeArchive(1, ok);
        QVERIFY(ok);
        MainWindow w(archive, true);
        auto *slider =
            w.findChild<QSlider *>(QStringLiteral("rateSpeedSlider"));
        QVERIFY(slider);
        QCOMPARE(slider->minimum(), 25);
        QCOMPARE(slider->maximum(), 200);
        QCOMPARE(slider->singleStep(), 5); // 0.05× stops
        auto *pitch = w.findChild<QCheckBox *>(
            QStringLiteral("pitchCompensationBox"));
        QVERIFY(pitch);
        auto *rate = w.findChild<QPushButton *>(QStringLiteral("rateBtn"));
        QVERIFY(rate);
        QCOMPARE(rate->text(), QStringLiteral("1.00×"));
        slider->setValue(150);
        QCOMPARE(rate->text(), QStringLiteral("1.50×"));
        QCOMPARE(slider->value(), 150);
    }

    // End-to-end: File -> Share library on LAN…, pick the archive, Start,
    // then fetch /posts.json from the live server.
    void shareServerStartsFromDialog() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath(QStringLiteral("cache")).toUtf8());

        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
        const int port = probe.serverPort();
        probe.close();

        QVERIFY(QDir().mkpath(xdg.filePath(QStringLiteral("config/box"))));
        {
            QSettings c(xdg.filePath(QStringLiteral("config/box/settings.ini")),
                        QSettings::IniFormat);
            c.setValue(QStringLiteral("share/bind"), QStringLiteral("127.0.0.1"));
            c.setValue(QStringLiteral("share/port"), port);
            c.setValue(QStringLiteral("startup/defaultTab"),
                       QStringLiteral("welcome"));
            c.sync();
        }

        bool ok = false;
        // Dedicated dir: the shared makeArchive() fixture accumulates files
        // across tests, which would leak extra posts into the snapshot.
        QTemporaryDir shareDir;
        QVERIFY(shareDir.isValid());
        const QString archive = makeArchiveFiles(shareDir, 2, ok);
        QVERIFY(ok);
        MainWindow w(archive, true);
        w.show();
        QTest::qWait(200);

        QTimer::singleShot(200, &w, [&] {
            auto *dlg =
                qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dlg)
                return;
            auto *local = dlg->findChild<QListWidget *>(
                QStringLiteral("shareFolderList"));
            if (local && local->count() == 0) {
                // Seeding from the open archive tab did not run; add it so
                // the rest of the flow is still exercised.
                auto *item = new QListWidgetItem(archive, local);
                item->setData(Qt::UserRole, archive);
            }
            for (QPushButton *b : dlg->findChildren<QPushButton *>()) {
                if (b->text().startsWith(QStringLiteral("Start sharing"))) {
                    b->click();
                    return;
                }
            }
        });
        // The post-start address picker is modal: close it as soon as it
        // shows so the test can keep inspecting the live server.
        QTimer addressCloser;
        QObject::connect(&addressCloser, &QTimer::timeout, [&] {
            auto *m = QApplication::activeModalWidget();
            if (m && m->objectName() == QStringLiteral("shareAddressDialog"))
                m->close();
        });
        addressCloser.start(50);
        // Failure guard: never leave a modal dialog blocking the test.
        QTimer::singleShot(8000, &w, [&] {
            if (auto *m = QApplication::activeModalWidget())
                m->close();
        });
        QVERIFY(QMetaObject::invokeMethod(&w, "openShareDialog"));

        auto *shareBtn = w.findChild<QPushButton *>(
            QStringLiteral("shareStatusBtn"));
        QVERIFY(shareBtn);
        QTRY_VERIFY_WITH_TIMEOUT(shareBtn->isVisible(), 10000);
        QCOMPARE(shareBtn->text(), QStringLiteral("LIVE"));
        QVERIFY(shareBtn->toolTip().contains(QStringLiteral("Web UI")));
        QVERIFY(shareBtn->toolTip().contains(QStringLiteral("/posts.json")));

        QString base;
        for (const QString &line : shareBtn->toolTip().split(u'\n')) {
            const int at = line.indexOf(QStringLiteral("http://"));
            if (at >= 0) {
                base = line.mid(at).trimmed();
                break;
            }
        }
        QVERIFY(!base.isEmpty());
        const QUrl baseUrl(base);
        QVERIFY(baseUrl.isValid());

        QTcpSocket socket;
        QByteArray all;
        QEventLoop loop;
        QObject::connect(&socket, &QTcpSocket::readyRead, &socket,
                         [&socket, &all] { all += socket.readAll(); });
        QObject::connect(&socket, &QTcpSocket::disconnected, &loop,
                         &QEventLoop::quit);
        QTimer::singleShot(8000, &loop, &QEventLoop::quit);
        socket.connectToHost(QHostAddress::LocalHost,
                             static_cast<quint16>(baseUrl.port()));
        QVERIFY(socket.waitForConnected(2000));
        socket.write("GET /posts.json HTTP/1.1\r\nHost: 127.0.0.1:" +
                     QByteArray::number(baseUrl.port()) +
                     "\r\nConnection: close\r\n\r\n");
        loop.exec();
        all += socket.readAll();
        QVERIFY(all.startsWith("HTTP/1.1 200"));
        const int bodyAt = all.indexOf("\r\n\r\n");
        QVERIFY(bodyAt > 0);
        const QJsonDocument doc = QJsonDocument::fromJson(all.mid(bodyAt + 4));
        QVERIFY(doc.isArray());
        QCOMPARE(doc.array().size(), 2);
    }

    // Typing an exact tag that is also a suggestion (order:score) and
    // pressing Down+Enter must commit that tag, not jump to the next
    // prefix match (order:score_asc).
    void omnibarExactSuggestionKeepsArrowSelection() {
        QTemporaryDir xdg;
        QVERIFY(xdg.isValid());
        qputenv("XDG_CONFIG_HOME", xdg.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", xdg.filePath("data").toUtf8());
        qputenv("XDG_CACHE_HOME", xdg.filePath("cache").toUtf8());
        QDir().mkpath(xdg.filePath("config/box"));
        QTemporaryDir archive;
        QVERIFY(archive.isValid());
        QImage img(32, 32, QImage::Format_RGB32);
        img.fill(QColor(100, 140, 200));
        const QString pic = archive.filePath(QStringLiteral("pic.png"));
        QVERIFY(img.save(pic));
        QJsonObject sidecar;
        sidecar[QStringLiteral("id")] = 1;
        sidecar[QStringLiteral("tag_string")] =
            QStringLiteral("order:score order:score_asc order:score_desc");
        sidecar[QStringLiteral("rating")] = QStringLiteral("g");
        QFile f(archive.filePath(QStringLiteral("pic.json")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(sidecar).toJson(QJsonDocument::Compact));
        f.close();

        MainWindow w(archive.path(), true);
        w.show();
        GridView *grid = w.findChild<GridView *>();
        QVERIFY(grid);
        for (int i = 0; i < 100 && rowCount(grid) < 1; ++i)
            QTest::qWait(20);
        QVERIFY(rowCount(grid) >= 1);

        QLineEdit *search = nullptr;
        for (QLineEdit *edit : w.findChildren<QLineEdit *>()) {
            if (edit->placeholderText().contains(QStringLiteral("Search tags")))
                search = edit;
        }
        QVERIFY(search);
        QCompleter *completer = search->completer();
        QVERIFY(completer);
        search->setFocus();
        QTest::keyClicks(search, QStringLiteral("order:score"));
        QTRY_VERIFY_WITH_TIMEOUT(completer->popup()->isVisible(), 3000);
        QAbstractItemModel *m = completer->popup()->model();
        QVERIFY(m && m->rowCount() > 1);
        bool exact = false;
        for (int r = 0; r < m->rowCount(); ++r) {
            if (m->index(r, 0).data(Qt::DisplayRole).toString() ==
                QStringLiteral("order:score"))
                exact = true;
        }
        QVERIFY(exact);
        QTest::keyClick(completer->popup(), Qt::Key_Down);
        QTest::keyClick(completer->popup(), Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(search->text().isEmpty(), 2000);
        QVERIFY(w.windowTitle().contains(QStringLiteral("order:score")));
        QVERIFY(!w.windowTitle().contains(QStringLiteral("order:score_asc")));
    }

    // The post-start picker lists LAN, Tailscale/VPN and loopback with a
    // readable label, so the user can hand out the right address.
    void shareAddressDialogListsEveryAdapter() {
        ShareAddress lan;
        lan.url = QStringLiteral("http://192.168.1.20:7071");
        lan.address = QStringLiteral("192.168.1.20");
        lan.interfaceName = QStringLiteral("wlan0");
        lan.kind = ShareAddress::Kind::Lan;
        ShareAddress tail;
        tail.url = QStringLiteral("http://100.101.102.103:7071");
        tail.address = QStringLiteral("100.101.102.103");
        tail.interfaceName = QStringLiteral("tailscale0");
        tail.kind = ShareAddress::Kind::Tailscale;
        ShareAddress loop;
        loop.url = QStringLiteral("http://127.0.0.1:7071");
        loop.address = QStringLiteral("127.0.0.1");
        loop.kind = ShareAddress::Kind::Loopback;

        ShareAddressDialog dlg({lan, tail, loop}, 42, true);
        auto *tree = dlg.findChild<QTreeWidget *>(
            QStringLiteral("shareAddressList"));
        QVERIFY(tree);
        QCOMPARE(tree->topLevelItemCount(), 3);
        QCOMPARE(tree->topLevelItem(0)->text(0), lan.url);
        QCOMPARE(tree->topLevelItem(0)->text(1),
                 QStringLiteral("Local network - wlan0"));
        QCOMPARE(tree->topLevelItem(1)->text(1),
                 QStringLiteral("Tailscale - tailscale0"));
        QCOMPARE(tree->topLevelItem(2)->text(1),
                 QStringLiteral("This computer only"));
        QCOMPARE(dlg.selectedUrl(), lan.url);
    }

    // Batch Hydrus import: the missing-file tag prompt gets a Skip all
    // button only when another prompt follows, and it reports the request.
    void hydrusTagDialogSkipAll() {
        HydrusTagDialog plain(QStringLiteral("a.png"), QStringLiteral("Import"),
                              {QStringLiteral("tag")});
        QVERIFY(!plain.skipAllRequested());
        for (QPushButton *b : plain.findChildren<QPushButton *>())
            QVERIFY(b->text() != QStringLiteral("Skip all"));

        HydrusTagDialog batch(QStringLiteral("a.png"), QStringLiteral("Import"),
                              {QStringLiteral("tag")}, QString(), true);
        QPushButton *skip = nullptr;
        for (QPushButton *b : batch.findChildren<QPushButton *>())
            if (b->text() == QStringLiteral("Skip all"))
                skip = b;
        QVERIFY(skip);
        QVERIFY(!batch.skipAllRequested());
        skip->click();
        QVERIFY(batch.skipAllRequested());
        QCOMPARE(batch.result(), int(QDialog::Rejected));
    }

    // Multi-post tag editing asks one-by-one (the historical default) vs
    // one editor with the same tag set for every selected post.
    void bulkTagEditChoice() {
        QTimer guard;
        guard.setSingleShot(true);
        connect(&guard, &QTimer::timeout, [] {
            if (auto *m = QApplication::activeModalWidget())
                m->close();
        });

        auto clickChoice = [&](const QString &label, bool *defaulted) {
            QTimer::singleShot(50, [label, defaulted] {
                for (QWidget *w : QApplication::topLevelWidgets()) {
                    auto *box = qobject_cast<QMessageBox *>(w);
                    if (!box || !box->isVisible())
                        continue;
                    for (QAbstractButton *b : box->buttons()) {
                        if (b->text() != label)
                            continue;
                        if (defaulted) {
                            auto *pb = qobject_cast<QPushButton *>(b);
                            *defaulted = pb && pb->isDefault();
                        }
                        b->click();
                        return;
                    }
                }
            });
        };

        bool sawOne = false;
        clickChoice(QStringLiteral("One by one"), &sawOne);
        guard.start(2000);
        QCOMPARE(askBulkTagEditMode(nullptr, QStringLiteral("Edit tags"), 3),
                 BulkTagEditMode::OneByOne);
        guard.stop();
        QVERIFY(sawOne);

        clickChoice(QStringLiteral("Edit every post"), nullptr);
        guard.start(2000);
        QCOMPARE(askBulkTagEditMode(nullptr, QStringLiteral("Edit tags"), 3),
                 BulkTagEditMode::AllAtOnce);
        guard.stop();

        clickChoice(QStringLiteral("Cancel"), nullptr);
        guard.start(2000);
        QCOMPARE(askBulkTagEditMode(nullptr, QStringLiteral("Edit tags"), 3),
                 BulkTagEditMode::Cancel);
        guard.stop();
    }

    void commonTagsKeepsSharedSubset() {
        QCOMPARE(commonTags({}), QStringList());
        QCOMPARE(commonTags({{QStringLiteral("a"), QStringLiteral("b")}}),
                 (QStringList{QStringLiteral("a"), QStringLiteral("b")}));
        QCOMPARE(commonTags({{QStringLiteral("a"), QStringLiteral("b"),
                              QStringLiteral("c")},
                             {QStringLiteral("b"), QStringLiteral("c"),
                              QStringLiteral("d")}}),
                 (QStringList{QStringLiteral("b"), QStringLiteral("c")}));
        QCOMPARE(commonTags({{QStringLiteral("a")},
                             {QStringLiteral("b")}}),
                 QStringList());
    }

    // Every dialog (custom, message/progress/input) must be wide enough
    // for its title; otherwise the WM elides it ("my very b... title").
    void dialogTitlesHaveRoom() {
        DialogTitleFilter filter;
        qApp->installEventFilter(&filter);
        QVector<QDialog *> dialogs;
        StrayTagEdit edit;
        edit.fileName = QStringLiteral(
            "a-rather-long-imported-document-name-for-title-testing.pdf");
        Post stray;
        stray.absFile = QStringLiteral("/tmp/") + edit.fileName;
        stray.file = edit.fileName;
        ShareOptions share;
        share.webUi = false;
        StatsReport report;
        DedupDialogSources dedupSources;
        DownloadManager downloads;
        dialogs << new StrayDialog(false)
                << new GalleryDlDialog(QDir::tempPath())
                << new StrayTagDialog(edit.fileName, QString(),
                                      Hydrus::Config(), edit)
                << new StrayMassTagDialog({stray}, Hydrus::Config())
                << new HydrusTagDialog(edit.fileName, QStringLiteral("Import"),
                                       QStringList())
                << new HydrusRefreshPreviewDialog(edit.fileName, false,
                                                  QStringList(),
                                                  QStringList())
                << new MetadataDialog(Post(), QString(), QJsonObject())
                << new ShareDialog(share, false, 0, false, false, 0,
                                   QStringList())
                << new ShareAddressDialog(
                       {ShareAddress{QStringLiteral(
                                         "http://192.168.100.200:7071"),
                                     QStringLiteral("192.168.100.200"),
                                     QStringLiteral("enp0s31f6"),
                                     ShareAddress::Kind::Lan}},
                       123, true)
                << new StatsDialog(report)
                << new DedupDialog(dedupSources, nullptr)
                << new PrefsDialog(AppSettings(), nullptr)
                << new CookieEditorDialog(QStringList())
                << new DownloadsDialog(&downloads, QDir::tempPath());
        for (QDialog *dlg : std::as_const(dialogs)) {
            dlg->show();
            QTest::qWait(5);
            const int need = DialogTitleFilter::requiredWidthForTitle(
                dlg, dlg->windowTitle());
            QVERIFY2(dlg->width() >= need, qPrintable(dlg->windowTitle()));
            // Controls must fit too: a narrow dialog silently clipped
            // right-hand buttons (the Prefs Browse/Booru manager page).
            const int content =
                DialogTitleFilter::requiredWidthForContent(dlg);
            QVERIFY2(dlg->width() >= content,
                     qPrintable(QStringLiteral("%1: %2 < %3")
                                    .arg(dlg->windowTitle())
                                    .arg(dlg->width())
                                    .arg(content)));
            dlg->close();
            delete dlg;
        }

        // Qt's own dialogs go through the same filter.
        QMessageBox box(QMessageBox::Information, QString(),
                        QStringLiteral("Test body"), QMessageBox::Ok);
        box.setWindowTitle(QStringLiteral(
            "A very long message box title that must not be elided"));
        QProgressDialog progress(QStringLiteral("Working"), QString(),
                                 0, 0);
        progress.setWindowTitle(QStringLiteral(
            "A very long progress dialog title that must not be elided"));
        QInputDialog input;
        input.setWindowTitle(QStringLiteral(
            "A very long input dialog title that must not be elided"));
        for (QDialog *dlg : {static_cast<QDialog *>(&box),
                             static_cast<QDialog *>(&progress),
                             static_cast<QDialog *>(&input)}) {
            dlg->show();
            QTest::qWait(5);
            const int need = DialogTitleFilter::requiredWidthForTitle(
                dlg, dlg->windowTitle());
            QVERIFY2(dlg->width() >= need, qPrintable(dlg->windowTitle()));
            dlg->close();
        }
        qApp->removeEventFilter(&filter);
    }
};

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    TestGridWindow tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_gridwindow.moc"
