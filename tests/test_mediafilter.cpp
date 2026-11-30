// Downloads media-type filter: extension-only mapping.
#include "post.h"
#include "importcheck.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class TestMediaFilter : public QObject {
    Q_OBJECT
private slots:
    void allNeverFilters() {
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("all"), QStringLiteral("mp4")));
        QVERIFY(mediaFilterMatchesExt(QString(), QStringLiteral("mp4")));
    }

    void imagesAreStills() {
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("images"),
                                      QStringLiteral("jpg")));
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("images"),
                                      QStringLiteral("PNG")));
        QVERIFY(!mediaFilterMatchesExt(QStringLiteral("images"),
                                       QStringLiteral("gif")));
        QVERIFY(!mediaFilterMatchesExt(QStringLiteral("images"),
                                       QStringLiteral("webp")));
        QVERIFY(!mediaFilterMatchesExt(QStringLiteral("images"),
                                       QStringLiteral("mp4")));
    }

    void gifsAreAnimatedStills() {
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("gifs"),
                                      QStringLiteral("gif")));
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("gifs"),
                                      QStringLiteral("webp")));
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("gifs"),
                                      QStringLiteral("jxl")));
        QVERIFY(!mediaFilterMatchesExt(QStringLiteral("gifs"),
                                       QStringLiteral("mp4")));
    }

    void animatedAddsVideo() {
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("animated"),
                                      QStringLiteral("gif")));
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("animated"),
                                      QStringLiteral("webp")));
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("animated"),
                                      QStringLiteral("mp4")));
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("animated"),
                                      QStringLiteral("webm")));
        QVERIFY(!mediaFilterMatchesExt(QStringLiteral("animated"),
                                       QStringLiteral("jpg")));
    }

    void videosOnlyVideo() {
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("videos"),
                                      QStringLiteral("mp4")));
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("videos"),
                                      QStringLiteral("webm")));
        QVERIFY(!mediaFilterMatchesExt(QStringLiteral("videos"),
                                       QStringLiteral("gif")));
        QVERIFY(!mediaFilterMatchesExt(QStringLiteral("videos"),
                                       QStringLiteral("jpg")));
    }

    void unknownExtNeverMatchesConcreteFilters() {
        QVERIFY(!mediaFilterMatchesExt(QStringLiteral("images"),
                                       QStringLiteral("zip")));
        QVERIFY(!mediaFilterMatchesExt(QStringLiteral("gifs"),
                                       QStringLiteral("")));
        // Unknown preset stays permissive rather than blanking the grid.
        QVERIFY(mediaFilterMatchesExt(QStringLiteral("nonsense"),
                                      QStringLiteral("zip")));
    }

    void droppedFilesClassifyForImport() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto write = [&dir](const char *name, const QByteArray &bytes) {
            QFile f(dir.filePath(QString::fromLatin1(name)));
            if (!f.open(QIODevice::WriteOnly))
                return QString();
            f.write(bytes);
            return f.fileName();
        };
        const QString picture = write("pic.png", QByteArray(64, '\0'));
        QVERIFY(!picture.isEmpty());
        QCOMPARE(classifyDroppedFile(picture), DropImportKind::GalleryMedia);

        const QString pdf = write("doc.pdf",
                                  "%PDF-1.4\n1 0 obj\n<<>>\nendobj\n");
        QVERIFY(!pdf.isEmpty());
        QCOMPARE(classifyDroppedFile(pdf), DropImportKind::Document);
        QVERIFY(!dropImportNeedsWarning(classifyDroppedFile(pdf)));

        const QString wave =
            write("sound.wav", "RIFF\x24\x00\x00\x00WAVEfmt " +
                                   QByteArray(32, '\0'));
        QVERIFY(!wave.isEmpty());
        QCOMPARE(classifyDroppedFile(wave), DropImportKind::Audio);
        QVERIFY(dropImportNeedsWarning(classifyDroppedFile(wave)));

        const QString blob = write("blob.bin", QByteArray(256, '\0'));
        QVERIFY(!blob.isEmpty());
        QCOMPARE(classifyDroppedFile(blob), DropImportKind::Binary);
        QVERIFY(dropImportNeedsWarning(classifyDroppedFile(blob)));

        QVERIFY(isGalleryDisplayableExt(QStringLiteral("webm")));
        QVERIFY(isGalleryDisplayableExt(QStringLiteral("jpg")));
        QVERIFY(!isGalleryDisplayableExt(QStringLiteral("pdf")));
        QVERIFY(!isGalleryDisplayableExt(QStringLiteral("mp3")));
    }
};

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    TestMediaFilter tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_mediafilter.moc"
