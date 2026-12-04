// VideoPane: QMediaPlayer setup and playback for mp4/webm.
// Headless-safe with QT_QPA_PLATFORM=offscreen (playback may be a no-op
// without a multimedia backend, but construction and setSource must not crash).
#include "viewerpage.h"
#include "videoconvert.h"

#include <QApplication>
#include <QAbstractVideoBuffer>
#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QTest>

#include <cstring>
#include <memory>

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

// Minimal YUV420P buffer for conversion tests.
class Yuv420Buffer : public QAbstractVideoBuffer {
public:
    Yuv420Buffer(int w, int h, int y, int u, int v)
        : m_format(QSize(w, h), QVideoFrameFormat::Format_YUV420P),
          m_y(w * h, char(y)), m_u((w / 2) * (h / 2), char(u)),
          m_v((w / 2) * (h / 2), char(v)) {}
    MapData map(QVideoFrame::MapMode) override {
        MapData d;
        d.planeCount = 3;
        d.data[0] = reinterpret_cast<uchar *>(m_y.data());
        d.data[1] = reinterpret_cast<uchar *>(m_u.data());
        d.data[2] = reinterpret_cast<uchar *>(m_v.data());
        d.bytesPerLine[0] = m_format.frameWidth();
        d.bytesPerLine[1] = m_format.frameWidth() / 2;
        d.bytesPerLine[2] = m_format.frameWidth() / 2;
        d.dataSize[0] = int(m_y.size());
        d.dataSize[1] = int(m_u.size());
        d.dataSize[2] = int(m_v.size());
        return d;
    }
    void unmap() override {}
    QVideoFrameFormat format() const override { return m_format; }

private:
    QVideoFrameFormat m_format;
    QByteArray m_y;
    QByteArray m_u;
    QByteArray m_v;
};

// 10-bit planar YUV420P10 (FFmpeg yuv420p10le layout: low bits).
class Yuv420P10Buffer : public QAbstractVideoBuffer {
public:
    Yuv420P10Buffer(int w, int h, int y, int u, int v)
        : m_format(QSize(w, h), QVideoFrameFormat::Format_YUV420P10),
          m_y(w * h * 2, '\0'), m_u((w / 2) * (h / 2) * 2, '\0'),
          m_v((w / 2) * (h / 2) * 2, '\0') {
        fill(m_y, y);
        fill(m_u, u);
        fill(m_v, v);
    }
    MapData map(QVideoFrame::MapMode) override {
        MapData d;
        d.planeCount = 3;
        d.data[0] = reinterpret_cast<uchar *>(m_y.data());
        d.data[1] = reinterpret_cast<uchar *>(m_u.data());
        d.data[2] = reinterpret_cast<uchar *>(m_v.data());
        d.bytesPerLine[0] = m_format.frameWidth() * 2;
        d.bytesPerLine[1] = (m_format.frameWidth() / 2) * 2;
        d.bytesPerLine[2] = (m_format.frameWidth() / 2) * 2;
        d.dataSize[0] = int(m_y.size());
        d.dataSize[1] = int(m_u.size());
        d.dataSize[2] = int(m_v.size());
        return d;
    }
    void unmap() override {}
    QVideoFrameFormat format() const override { return m_format; }

private:
    static void fill(QByteArray &plane, int value) {
        auto *words = reinterpret_cast<quint16 *>(plane.data());
        for (qsizetype i = 0; i < plane.size() / 2; ++i)
            words[i] = quint16(value);
    }
    QVideoFrameFormat m_format;
    QByteArray m_y;
    QByteArray m_u;
    QByteArray m_v;
};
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

    void fastYuvConversion() {
#ifndef BOX_HAVE_LIBYUV
        QSKIP("libyuv not available");
#endif
        // Limited-range black (Y=16) and white (Y=235) chroma-neutral
        // frames: the converter must produce an opaque ARGB image.
        auto blackBuf = std::make_unique<Yuv420Buffer>(8, 4, 16, 128, 128);
        QVideoFrame black(std::move(blackBuf));
        QImage out;
        QVERIFY(VideoConvert::toArgbImage(black, &out));
        QCOMPARE(out.size(), QSize(8, 4));
        const QColor blackPx = out.pixelColor(0, 0);
        QVERIFY(blackPx.red() <= 2 && blackPx.green() <= 2 &&
                blackPx.blue() <= 2 && blackPx.alpha() == 255);
        out = QImage();

        auto whiteBuf = std::make_unique<Yuv420Buffer>(8, 4, 235, 128, 128);
        QVideoFrame white(std::move(whiteBuf));
        QVERIFY(VideoConvert::toArgbImage(white, &out));
        const QColor whitePx = out.pixelColor(0, 0);
        QVERIFY(whitePx.red() >= 250 && whitePx.green() >= 250 &&
                whitePx.blue() >= 250);
    }

    void fastYuv10Conversion() {
#ifndef BOX_HAVE_LIBYUV
        QSKIP("libyuv not available");
#endif
        // 10-bit limited range: black Y=64, white Y=940, chroma 512.
        auto blackBuf = std::make_unique<Yuv420P10Buffer>(8, 4, 64, 512, 512);
        QVideoFrame black(std::move(blackBuf));
        QImage out;
        QVERIFY(VideoConvert::toArgbImage(black, &out));
        const QColor blackPx = out.pixelColor(0, 0);
        QVERIFY(blackPx.red() <= 2 && blackPx.green() <= 2 &&
                blackPx.blue() <= 2);

        auto whiteBuf = std::make_unique<Yuv420P10Buffer>(8, 4, 940, 512, 512);
        QVideoFrame white(std::move(whiteBuf));
        QVERIFY(VideoConvert::toArgbImage(white, &out));
        const QColor whitePx = out.pixelColor(0, 0);
        QVERIFY(whitePx.red() >= 250 && whitePx.green() >= 250 &&
                whitePx.blue() >= 250);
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

    void zoomFactorAndSignals() {
        ImageView image;
        QSignalSpy imageSpy(&image, &ImageView::zoomChanged);
        QImage canvas(100, 50, QImage::Format_RGB32);
        canvas.fill(Qt::red);
        image.setImage(canvas, false);
        QVERIFY(imageSpy.count() >= 1);
        QVERIFY(image.zoomFactor() > 0.0);
        image.zoom100();
        QCOMPARE(image.zoomFactor(), 1.0);
        QVERIFY(imageSpy.count() >= 2);

        VideoPane video;
        QSignalSpy videoSpy(&video, &VideoPane::zoomChanged);
        video.zoom100View();
        QCOMPARE(video.zoomFactor(), 1.0);
        QCOMPARE(videoSpy.count(), 1);
        QVERIFY(video.bufferBar() != nullptr);
        QVERIFY(video.bufferLabel() != nullptr);
    }

    void viewerPageMountsVideoBufferInToolbar() {
        ViewerPage page;
        auto *pane = page.findChild<VideoPane *>();
        QVERIFY(pane);
        QVERIFY(pane->bufferBar());
        QVERIFY(pane->bufferLabel());
        // ViewerPage takes both widgets out of the VideoPane control row
        // and mounts them next to Fit/100%.
        QVERIFY(pane->bufferBar()->parentWidget() != pane);
        QVERIFY(pane->bufferLabel()->parentWidget() != pane);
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
