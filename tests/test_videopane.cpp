// VideoPane: QMediaPlayer setup and playback for mp4/webm.
// Headless-safe with QT_QPA_PLATFORM=offscreen (playback may be a no-op
// without a multimedia backend, but construction and setSource must not crash).
#include "viewerpage.h"

#include <QApplication>
#include <QByteArray>
#include <QFile>
#include <QTemporaryDir>
#include <QUrl>
#include <QTest>

#include <cstring>

namespace {
void putSize(QByteArray &a, int at, quint32 size) {
    a[at] = char((size >> 24) & 0xff);
    a[at + 1] = char((size >> 16) & 0xff);
    a[at + 2] = char((size >> 8) & 0xff);
    a[at + 3] = char(size & 0xff);
}
QByteArray atom(const char *type, int payload = 8) {
    QByteArray a(8 + payload, '\0');
    putSize(a, 0, quint32(a.size()));
    memcpy(a.data() + 4, type, 4);
    return a;
}
bool writeFile(const QString &path, const QByteArray &bytes) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    return f.write(bytes) == bytes.size();
}
} // namespace

class TestVideoPane : public QObject {
    Q_OBJECT
private slots:
    void constructionDoesNotCrash() {
        VideoPane pane;
        QVERIFY(&pane != nullptr);
    }

    void setFileDoesNotCrash() {
        VideoPane pane;
        pane.setFile(QString::fromLatin1(TESTFILES_DIR) + u"/test_video.mp4");
        // Should not crash even if playback is unavailable headless.
    }

    void setLocalUrlDoesNotCrash() {
        VideoPane pane;
        pane.setUrl(QUrl::fromLocalFile(
            QString::fromLatin1(TESTFILES_DIR) + u"/test_video.mp4"));
    }

    void invalidUrlDoesNotCrash() {
        VideoPane pane;
        pane.setUrl(QUrl(QStringLiteral("not-a-valid-url")));
        // Error should be surfaced via errorOccurred, not a crash.
    }

    void invalidFrameDoesNotCrash() {
        // The broken-hardware-surface path: an invalid frame must clear
        // the item (never attempt a ReadOnly map on it).
        VideoFrameItem item;
        item.setFrame(QVideoFrame());
        QVERIFY(item.boundingRect().isEmpty());
    }

    void emptyUrlDoesNotCrash() {
        VideoPane pane;
        pane.setUrl(QUrl());
    }

    void setRateDoesNotCrash() {
        VideoPane pane;
        pane.setRate(1.5);
        pane.setRate(0.1); // clamps to 0.25
        pane.setRate(9.0); // clamps to 2.0
        pane.setFile(QString::fromLatin1(TESTFILES_DIR) + u"/test_video.mp4");
    }

    // Partial playback: WebM/Matroska always reads forward; MP4 only when
    // its moov index is complete and precedes the media payload.
    void partialStreamingContainerCheck() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString webm = dir.filePath(QStringLiteral("a.webm"));
        QByteArray ebml("\x1A\x45\xDF\xA3", 4);
        ebml += QByteArray(512 * 1024, '\0');
        QVERIFY(writeFile(webm, ebml));
        QVERIFY(VideoProgress::canStreamPartial(webm, ebml.size()));

        const QString fast = dir.filePath(QStringLiteral("fast.mp4"));
        QByteArray fastMp4 = atom("ftyp", 16) + atom("moov", 8) +
                             atom("mdat", 16);
        QVERIFY(writeFile(fast, fastMp4));
        QVERIFY(VideoProgress::canStreamPartial(fast, 512 * 1024));

        const QString slow = dir.filePath(QStringLiteral("slow.mp4"));
        QByteArray slowMp4 = atom("ftyp", 16) + atom("mdat", 16) +
                             atom("moov", 8);
        QVERIFY(writeFile(slow, slowMp4));
        QVERIFY(!VideoProgress::canStreamPartial(slow, 512 * 1024));

        // Not enough downloaded yet: wait even for a streamable container.
        QVERIFY(!VideoProgress::canStreamPartial(webm, 64 * 1024));
    }
};

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    TestVideoPane tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_videopane.moc"
