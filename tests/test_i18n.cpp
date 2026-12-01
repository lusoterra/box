// Shipped locale catalogues: every box_<locale>.qm the build produces must
// exist, load into a QTranslator and actually translate the sampled strings.
// Guards the failure mode where a locale file is present but empty or stale -
// at runtime that silently falls back to English and looks fine.
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QStringList>
#include <QTranslator>
#include <QtTest>

#ifndef BOX_QM_DIR
#define BOX_QM_DIR "."
#endif

namespace {
const QStringList kLocales = {QStringLiteral("en_US"), QStringLiteral("en_GB"),
                              QStringLiteral("fr"), QStringLiteral("pt_BR"),
                              QStringLiteral("pt_PT")};
const QStringList kTranslated = {QStringLiteral("fr"), QStringLiteral("pt_BR"),
                                QStringLiteral("pt_PT")};

QString catalogue(const QString &locale) {
    return QDir(QLatin1String(BOX_QM_DIR))
        .filePath(QStringLiteral("box_%1.qm").arg(locale));
}

bool loadCatalogue(QTranslator &tr, const QString &locale) {
    return tr.load(catalogue(locale));
}

QStringList tokens(const QString &text) {
    QStringList found;
    QRegularExpression re(QStringLiteral("%[1-9]"));
    auto it = re.globalMatch(text);
    while (it.hasNext())
        found << it.next().captured();
    found.sort();
    return found;
}

struct Sample {
    const char *locale;
    const char *context;
    const char *source;
    const char *expected;
};

// Exact expectations for labels no locale may reshape.
const Sample kSamples[] = {
    {"en_US", "MainWindow", "Favourites", "Favorites"},
    {"en_GB", "MainWindow", "Favourites", "Favourites"},
    {"fr", "MainWindow", "&File", "&Fichier"},
    {"fr", "MainWindow", "Favourites", "Favoris"},
    {"fr", "MainWindow", "Deleted %1 file(s)", "%1 fichier(s) supprimés"},
    {"pt_BR", "MainWindow", "Favourites", "Favoritos"},
    {"pt_BR", "MainWindow", "&File", "&Arquivo"},
    {"pt_PT", "MainWindow", "Favourites", "Favoritos"},
};
} // namespace

class TestI18n : public QObject {
    Q_OBJECT
private slots:
    void everyCatalogueLoads() {
        for (const QString &locale : kLocales) {
            QVERIFY2(QFile::exists(catalogue(locale)),
                     qPrintable(catalogue(locale)));
            QTranslator tr;
            QVERIFY2(loadCatalogue(tr, locale),
                     qPrintable(locale + QStringLiteral(": empty catalogue")));
            // A loaded-but-empty catalogue translates nothing at all.
            QVERIFY2(!tr.translate("MainWindow", "Favourites").isEmpty(),
                     qPrintable(locale));
        }
    }

    void nonEnglishLocalesActuallyTranslate() {
        for (const QString &locale : kTranslated) {
            QTranslator tr;
            QVERIFY(loadCatalogue(tr, locale));
            QVERIFY2(tr.translate("MainWindow", "Favourites") !=
                         QStringLiteral("Favourites"),
                     qPrintable(locale + QStringLiteral(" fell back to English")));
            QVERIFY(!tr.translate("WelcomePage", "Favourites").isEmpty());
        }
    }

    void samplesMatch_data() {
        QTest::addColumn<QString>("locale");
        QTest::addColumn<QString>("context");
        QTest::addColumn<QString>("source");
        QTest::addColumn<QString>("expected");
        for (const Sample &s : kSamples) {
            const QString id = QStringLiteral("%1/%2")
                                   .arg(QString::fromLatin1(s.locale),
                                        QString::fromUtf8(s.source));
            QTest::newRow(id.toUtf8().constData())
                << QString::fromLatin1(s.locale) << QString::fromLatin1(s.context)
                << QString::fromUtf8(s.source) << QString::fromUtf8(s.expected);
        }
    }

    void samplesMatch() {
        QFETCH(QString, locale);
        QFETCH(QString, context);
        QFETCH(QString, source);
        QFETCH(QString, expected);
        QTranslator tr;
        QVERIFY(loadCatalogue(tr, locale));
        QCOMPARE(tr.translate(context.toLatin1().constData(),
                              source.toUtf8().constData()),
                 expected);
    }

    void placeholdersAndMnemonicsSurvive() {
        const QList<QPair<QString, QString>> pairs = {
            {QStringLiteral("MainWindow"), QStringLiteral("Deleted %1 file(s)")},
            {QStringLiteral("MainWindow"), QStringLiteral("&File")},
            {QStringLiteral("MainWindow"), QStringLiteral("Page %1")},
        };
        for (const QString &locale : kLocales) {
            QTranslator tr;
            QVERIFY(loadCatalogue(tr, locale));
            for (const auto &pair : pairs) {
                const QString out = tr.translate(pair.first.toLatin1().constData(),
                                                 pair.second.toUtf8().constData());
                QVERIFY2(!out.isEmpty(), qPrintable(pair.second));
                QCOMPARE(tokens(out), tokens(pair.second));
                const int mnemonics =
                    out.count(QRegularExpression(QStringLiteral("&(?=\\w)")));
                QVERIFY2(mnemonics <= 1,
                         qPrintable(QStringLiteral("%1: %2 has %3 accelerators")
                                        .arg(locale, out)
                                        .arg(mnemonics)));
            }
        }
    }

    void ptVariantsDiffer() {
        // European Portuguese says "ficheiro" where Brazil says "arquivo"
        // (which in pt_PT means an archive), so the two must not be copies.
        QTranslator br, pt;
        QVERIFY(loadCatalogue(br, QStringLiteral("pt_BR")));
        QVERIFY(loadCatalogue(pt, QStringLiteral("pt_PT")));
        QVERIFY(br.translate("MainWindow", "&File") !=
                pt.translate("MainWindow", "&File"));
        QVERIFY(pt.translate("MainWindow", "&File")
                    .contains(QStringLiteral("Ficheiro"), Qt::CaseInsensitive));
    }
};

QTEST_GUILESS_MAIN(TestI18n)
#include "test_i18n.moc"
