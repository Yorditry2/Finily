#include "TestHelpers.h"

#include "engine/SpellChecker.h"

#include <QString>
#include <QStringList>
#include <QVector>
#include <QtTest/QtTest>

using namespace finily;
using finily::test::ScopedTestPaths;

class TestSpellChecker : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        m_paths = std::make_unique<ScopedTestPaths>();
        QVERIFY(m_paths->isValid());
    }

    void cleanupTestCase() {
        m_paths.reset();
    }

    void dictionaryLoadsCleanSpanishWords() {
        const SpellChecker& sp = SpellChecker::instance();
        QVERIFY(sp.isLoaded());
        QVERIFY(sp.dictionarySize() > 30000);

        QVERIFY(sp.isKnownWord(QStringLiteral("hola")));
        QVERIFY(sp.isKnownWord(QStringLiteral("matemáticas")));
        QVERIFY(sp.isKnownWord(QStringLiteral("educación")));
        QVERIFY(sp.isKnownWord(QStringLiteral("España")));

        QVERIFY(!sp.isKnownWord(QStringLiteral("qeu")));
        QVERIFY(!sp.isKnownWord(QStringLiteral("matematicas")));
        QVERIFY(!sp.isKnownWord(QStringLiteral("educacion")));
    }

    void restoresSpanishAccentsAndTildes() {
        const SpellChecker& sp = SpellChecker::instance();
        QCOMPARE(sp.autocorrectText(QStringLiteral("matematicas y educacion fisica")),
                 QStringLiteral("matemáticas y educación física"));

        const QString corrected =
            sp.autocorrectText(QStringLiteral("tambien el nino escribio la ecuacion"));
        QVERIFY(corrected.contains(QStringLiteral("también")));
        QVERIFY(corrected.contains(QStringLiteral("niño")));
        QVERIFY(corrected.contains(QStringLiteral("ecuación")));
    }

    void fixesHandwritingConfusableLetters() {
        const SpellChecker& sp = SpellChecker::instance();
        // a↔o confundidas a mano: "hala" existe pero "hola" es muchísimo más frecuente.
        QCOMPARE(sp.autocorrectOcrText(QStringLiteral("hala, como")), QStringLiteral("hola, como"));
        QCOMPARE(sp.autocorrectOcrText(QStringLiteral("Hala")), QStringLiteral("Hola"));
        // La letra final no se toca (género/conjugación) ni las palabras comunes.
        QCOMPARE(sp.autocorrectOcrText(QStringLiteral("la coma y la casa")),
                 QStringLiteral("la coma y la casa"));
        QCOMPARE(sp.autocorrectOcrText(QStringLiteral("supongo que importa")),
                 QStringLiteral("supongo que importa"));
    }

    void fixesLongWordsWithTwoOcrErrors() {
        const SpellChecker& sp = SpellChecker::instance();
        QCOMPARE(sp.autocorrectOcrText(QStringLiteral("El triangle, es una figura formada")),
                 QStringLiteral("El triángulo, es una figura formada"));
        QCOMPARE(sp.autocorrectOcrText(QStringLiteral("por tres puntos no colineales")),
                 QStringLiteral("por tres puntos no colineales"));
        // Letra suelta separada por el espaciado: "g cometrica" → "geométrica".
        QCOMPARE(sp.autocorrectOcrText(QStringLiteral("es una figura g cometrica.")),
                 QStringLiteral("es una figura geométrica."));
        QCOMPARE(sp.autocorrectOcrText(QStringLiteral("y comida")), QStringLiteral("y comida"));
        QVERIFY(!sp.autocorrectOcrText(QStringLiteral("cometrica")).contains(QStringLiteral("comería")));
    }

    void fixesTranspositionsAndOcrTypos() {
        const SpellChecker& sp = SpellChecker::instance();

        const QStringList qeuSuggestions = sp.suggest(QStringLiteral("qeu"));
        QVERIFY(!qeuSuggestions.isEmpty());
        QCOMPARE(qeuSuggestions.first(), QStringLiteral("que"));

        const QStringList holoSuggestions = sp.suggest(QStringLiteral("holo"));
        QVERIFY(!holoSuggestions.isEmpty());
        QCOMPARE(holoSuggestions.first(), QStringLiteral("hola"));

        QCOMPARE(sp.autocorrectText(QStringLiteral("Holo, qeu tal?")),
                 QStringLiteral("Hola, que tal?"));
    }

    void repairsAccidentallySplitWords() {
        const SpellChecker& sp = SpellChecker::instance();

        const QVector<SpellIssue> issues = sp.analyzeText(QStringLiteral("mate máticas"));
        QVERIFY(!issues.isEmpty());

        bool foundSplitIssue = false;
        for (const SpellIssue& issue : issues) {
            if (issue.isSplitWord && issue.suggestions.contains(QStringLiteral("matemáticas"))) {
                foundSplitIssue = true;
                break;
            }
        }
        QVERIFY(foundSplitIssue);

        QCOMPARE(sp.autocorrectText(QStringLiteral("mate máticas")),
                 QStringLiteral("matemáticas"));
    }

    void ignoreWordPersistsAndSilencesProperNouns() {
        {
            auto settings = appSettings();
            settings->remove(QStringLiteral("spellcheck/ignoredWords"));
            settings->sync();
        }
        const SpellChecker& sp = SpellChecker::instance();
        const QString customWord = QStringLiteral("FinilyApp");

        QVERIFY(!SpellChecker::isIgnoredWord(customWord));
        QVERIFY(!sp.isKnownWord(customWord));

        SpellChecker::ignoreWord(customWord);
        QVERIFY(SpellChecker::isIgnoredWord(customWord));
        QVERIFY(sp.isKnownWord(customWord));

        const QVector<SpellIssue> issues = sp.analyzeText(QStringLiteral("Uso FinilyApp hoy"));
        for (const SpellIssue& issue : issues) {
            QVERIFY(issue.original.compare(customWord, Qt::CaseInsensitive) != 0);
        }
        QVERIFY(issues.isEmpty());
        {
            auto settings = appSettings();
            settings->remove(QStringLiteral("spellcheck/ignoredWords"));
            settings->sync();
        }
    }

    void preservesNumbersAcronymsAndPunctuation() {
        const SpellChecker& sp = SpellChecker::instance();

        QCOMPARE(sp.autocorrectText(QStringLiteral("2026")), QStringLiteral("2026"));
        QCOMPARE(sp.autocorrectText(QStringLiteral("3.14")), QStringLiteral("3.14"));
        QCOMPARE(sp.autocorrectText(QStringLiteral("2x")), QStringLiteral("2x"));
        QCOMPARE(sp.autocorrectText(QStringLiteral("PDF")), QStringLiteral("PDF"));
        QCOMPARE(sp.autocorrectText(QStringLiteral("CPU")), QStringLiteral("CPU"));

        const QString multiline = QStringLiteral("En 2026 el PDF usa CPU.\nValor: 3.14 y 2x!");
        QCOMPARE(sp.autocorrectText(multiline), multiline);
    }

private:
    std::unique_ptr<ScopedTestPaths> m_paths;
};

QTEST_MAIN(TestSpellChecker)
#include "test_spell_checker.moc"
