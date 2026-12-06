// Welcome-page mascot idle easter egg: after the idle wait the mascot
// leaves its bottom-right corner and bounces inside the page; real
// activity (click/key/resize) snaps it back. Shift+left click starts it
// on demand. Headless (offscreen) widget test.
#include "welcomepage.h"

#include <QApplication>
#include <QGraphicsOpacityEffect>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QMovie>
#include <QPushButton>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

namespace {
// The mascot is the only label wearing an opacity effect.
QLabel *mascotOf(WelcomePage *page) {
    for (QLabel *label : page->findChildren<QLabel *>()) {
        if (qobject_cast<QGraphicsOpacityEffect *>(label->graphicsEffect()))
            return label;
    }
    return nullptr;
}

QTimer *idleTimerOf(WelcomePage *page) {
    for (QTimer *timer : page->findChildren<QTimer *>()) {
        if (timer->isSingleShot())
            return timer;
    }
    return nullptr;
}

// 100x60 solid PNG on disk; setMascot() takes a path.
QString writeMascot(QTemporaryDir &dir) {
    QImage img(100, 60, QImage::Format_RGB32);
    img.fill(QColor(90, 140, 220));
    const QString path = dir.filePath(QStringLiteral("mascot.png"));
    return img.save(path) ? path : QString();
}
} // namespace

class TestWelcomePage : public QObject {
    Q_OBJECT
private slots:
    void mascotFileEligibility();
    void animatedMascotLoads();
    void idleStartsBounceAndActivityResets();
    void shiftClickStartsBounce();
    void resizeCountsAsActivity();
    void homeButtonsFollowSettings();
};

void TestWelcomePage::mascotFileEligibility() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString png = writeMascot(dir);
    QVERIFY(!png.isEmpty());
    QVERIFY(WelcomePage::isMascotFile(png));

    // A video container (or junk with a video suffix) is never a mascot.
    const QString mp4 = dir.filePath(QStringLiteral("clip.mp4"));
    QFile v(mp4);
    QVERIFY(v.open(QIODevice::WriteOnly));
    v.write("not really a video");
    v.close();
    QVERIFY(!WelcomePage::isMascotFile(mp4));
    const QString webm = dir.filePath(QStringLiteral("clip.webm"));
    QFile w(webm);
    QVERIFY(w.open(QIODevice::WriteOnly));
    w.write("\0");
    w.close();
    QVERIFY(!WelcomePage::isMascotFile(webm));

    // Animated pictures qualify (GIF plugin).
    const QString gif = QStringLiteral(TESTFILES_DIR "/test_anim.gif");
    QVERIFY(WelcomePage::isMascotFile(gif));
    // Real video files are rejected by extension even if a plugin could
    // decode a frame.
    QVERIFY(!WelcomePage::isMascotFile(
        QStringLiteral(TESTFILES_DIR "/test_video.mp4")));

    QVERIFY(!WelcomePage::isMascotFile(QString()));
    QVERIFY(!WelcomePage::isMascotFile(dir.filePath(QStringLiteral("nope.png"))));
}

void TestWelcomePage::animatedMascotLoads() {
    const QString gif = QStringLiteral(TESTFILES_DIR "/test_anim.gif");
    QVERIFY(QFileInfo::exists(gif));

    WelcomePage page;
    page.resize(640, 480);
    page.setMascot(gif);
    page.show();
    QTest::qWait(20);
    QLabel *mascot = mascotOf(&page);
    QVERIFY(mascot);
    QVERIFY(mascot->movie() != nullptr);
    QVERIFY(mascot->isVisible());
    QVERIFY(mascot->size().isValid());
}

void TestWelcomePage::idleStartsBounceAndActivityResets() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeMascot(dir);
    QVERIFY(!path.isEmpty());

    WelcomePage page;
    page.resize(640, 480);
    page.setMascot(path);
    page.show();
    QTest::qWait(20);

    QLabel *mascot = mascotOf(&page);
    QVERIFY(mascot);
    QTimer *idle = idleTimerOf(&page);
    QVERIFY(idle);
    QCOMPARE(idle->interval(), 180 * 1000); // long idle by default

    const QPoint corner = mascot->pos();
    const QSize chosen = mascot->size();
    idle->start(30);
    QTRY_VERIFY_WITH_TIMEOUT(mascot->pos() != corner, 2000);
    // DVD mode uses the small preset, not the user's chosen size.
    QVERIFY(mascot->height() < chosen.height());

    // A key press anywhere on the home page is activity: snap back to
    // the corner at the chosen size.
    QTest::keyClick(&page, Qt::Key_A);
    QCOMPARE(mascot->pos(), corner);
    QCOMPARE(mascot->size(), chosen);
    // The idle wait starts over after the activity.
    QVERIFY(idle->isActive());
}

void TestWelcomePage::shiftClickStartsBounce() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeMascot(dir);
    QVERIFY(!path.isEmpty());

    WelcomePage page;
    page.resize(640, 480);
    page.setMascot(path);
    page.show();
    QTest::qWait(20);

    QLabel *mascot = mascotOf(&page);
    QVERIFY(mascot);
    const QPoint corner = mascot->pos();
    const QSize chosen = mascot->size();

    QTest::mousePress(mascot, Qt::LeftButton, Qt::ShiftModifier, QPoint(8, 8));
    QTRY_VERIFY_WITH_TIMEOUT(mascot->pos() != corner, 2000);
    QVERIFY(mascot->height() < chosen.height());

    // Plain activity stops the easter egg again and restores the size.
    QTest::mousePress(&page, Qt::LeftButton, Qt::NoModifier, QPoint(4, 4));
    QCOMPARE(mascot->pos(), corner);
    QCOMPARE(mascot->size(), chosen);
}

void TestWelcomePage::resizeCountsAsActivity() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeMascot(dir);
    QVERIFY(!path.isEmpty());

    WelcomePage page;
    page.resize(640, 480);
    page.setMascot(path);
    page.show();
    QTest::qWait(20);

    QLabel *mascot = mascotOf(&page);
    QVERIFY(mascot);
    const QPoint corner = mascot->pos();
    QTest::mousePress(mascot, Qt::LeftButton, Qt::ShiftModifier, QPoint(8, 8));
    QTRY_VERIFY_WITH_TIMEOUT(mascot->pos() != corner, 2000);

    page.resize(520, 400);
    // After the resize the mascot must be pinned to the new corner, not
    // floating where the bounce left it.
    QVERIFY(mascot->pos() != corner);
    QCOMPARE(mascot->geometry().right() + 1, page.width());
    QCOMPARE(mascot->geometry().bottom() + 1, page.height());
}

void TestWelcomePage::homeButtonsFollowSettings() {
    WelcomePage page;
    QPushButton *browse = page.findChild<QPushButton *>(
        QStringLiteral("home-browse"));
    QPushButton *fav = page.findChild<QPushButton *>(
        QStringLiteral("home-favourites"));
    QPushButton *dl = page.findChild<QPushButton *>(
        QStringLiteral("home-downloads"));
    QPushButton *hydrus = page.findChild<QPushButton *>(
        QStringLiteral("home-hydrus"));
    QPushButton *genai = page.findChild<QPushButton *>(
        QStringLiteral("home-genai"));
    QPushButton *archive = page.findChild<QPushButton *>(
        QStringLiteral("home-archive"));
    QPushButton *settings = page.findChild<QPushButton *>(
        QStringLiteral("home-settings"));
    QPushButton *stats = page.findChild<QPushButton *>(
        QStringLiteral("home-statistics"));
    QPushButton *about = page.findChild<QPushButton *>(
        QStringLiteral("home-about"));
    QPushButton *resume = page.findChild<QPushButton *>(
        QStringLiteral("home-resume"));
    QVERIFY(browse && fav && dl && hydrus && genai && archive && settings &&
            stats && about && resume);

    // Defaults: everything but the session-gated resume button shows, and
    // Hydrus follows its own Preferences switch.
    page.setHomeButtons({}, false);
    QVERIFY(browse->isVisibleTo(&page));
    QVERIFY(fav->isVisibleTo(&page));
    QVERIFY(dl->isVisibleTo(&page));
    QVERIFY(!hydrus->isVisibleTo(&page));
    QVERIFY(!genai->isVisibleTo(&page));
    QVERIFY(archive->isVisibleTo(&page));
    QVERIFY(settings->isVisibleTo(&page));
    QVERIFY(stats->isVisibleTo(&page));
    QVERIFY(about->isVisibleTo(&page));
    QVERIFY(!resume->isVisibleTo(&page));

    page.setLastPlace(QStringLiteral("Browse: sky"));
    QVERIFY(resume->isVisibleTo(&page));
    page.setHomeButtons({}, true, true);
    QVERIFY(hydrus->isVisibleTo(&page));
    QVERIFY(genai->isVisibleTo(&page));

    // Hidden ids disappear without touching the rest.
    page.setHomeButtons({QStringLiteral("downloads"),
                         QStringLiteral("statistics"),
                         QStringLiteral("resume")},
                        true, true);
    QVERIFY(!dl->isVisibleTo(&page));
    QVERIFY(!stats->isVisibleTo(&page));
    QVERIFY(!resume->isVisibleTo(&page));
    QVERIFY(browse->isVisibleTo(&page));
    QVERIFY(hydrus->isVisibleTo(&page));

    // Disabling the Hydrus/GenAI tabs hides their home buttons even when
    // enabled in the home list.
    page.setHomeButtons({}, false, false);
    QVERIFY(!hydrus->isVisibleTo(&page));
    QVERIFY(!genai->isVisibleTo(&page));
}

QTEST_MAIN(TestWelcomePage)
#include "test_welcomepage.moc"
