#include "engine/DocumentSerializer.h"
#include "engine/PageTemplates.h"
#include "engine/PdfEngine.h"
#include "engine/UserTemplates.h"

#include <QImage>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfWriter>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace finily;

class TestUserTemplates : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

    QString source(const QString& name, const QColor& color) {
        QImage image(400, 560, QImage::Format_RGB32);
        image.fill(color);
        const QString path = m_dir.filePath(name);
        image.save(path);
        return path;
    }

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/templates").removeRecursively();
    }

    void addListAndRemove() {
        const auto tpl = addUserTemplate(source("Mi academia.png", Qt::red));
        QVERIFY(tpl && isUserTemplate(*tpl) && isPageTemplate(*tpl));
        QCOMPARE(userTemplates().size(), 1);
        QCOMPARE(userTemplateName(*tpl), QStringLiteral("Mi academia"));
        QVERIFY(addUserTemplate(source("Mi academia.png", Qt::red)) == tpl);
        QCOMPARE(userTemplates().size(), 1);
        QVERIFY(removeUserTemplate(*tpl));
        QVERIFY(userTemplates().isEmpty());
        QVERIFY(!userTemplateImage(*tpl).isNull()); // lo abierto se sigue viendo
    }

    void pdfFirstPage() {
        const QString path = m_dir.filePath("hoja.pdf");
        {
            QPdfWriter writer(path);
            QPainter p(&writer);
            p.fillRect(p.viewport(), Qt::black);
        }
        const auto tpl = addUserTemplate(path);
        QVERIFY(tpl);
        QCOMPARE(userTemplateImage(*tpl).pixelColor(userTemplateImage(*tpl).rect().center()), QColor(Qt::black));
    }

    void rejectsUnreadable() {
        QVERIFY(!addUserTemplate(m_dir.filePath("no-existe.png")));
    }

    void travelsInsideTheNotebook() {
        const auto main = addUserTemplate(source("principal.png", Qt::green));
        const auto extra = addUserTemplate(source("apuntes.png", Qt::blue));
        QVERIFY(main && extra);
        PageData first, second;
        second.background = *extra;
        const QString path = m_dir.filePath("cuaderno.finily");
        QJsonObject root{{"theme", int(ThemeId::PaperLight)}, {"template", int(*main)},
                         {"pageFormat", int(PageFormat::A4)}, {"docKind", int(DocumentKind::Notebook)}};
        QVERIFY(serializeDocumentToFile(path, {first, second}, 0, root, true));

        const QJsonObject loaded = loadDocumentFromFile(path);
        QCOMPARE(loaded.value("pagesSheets").toObject().size(), 2);
        const NotebookFileMeta meta = readNotebookMetadata(path);
        QCOMPARE(meta.tpl, *main);
        QCOMPARE(meta.pageFormat, PageFormat::A4);
    }

    void paintsOnTheSheet() {
        const auto tpl = addUserTemplate(source("roja.png", Qt::red));
        QImage out(200, 280, QImage::Format_RGB32);
        out.fill(Qt::white);
        {
            QPainter p(&out);
            paintPageTemplate(p, *tpl, QRectF(0, 0, 200, 280), false);
        }
        QCOMPARE(out.pixelColor(100, 140), QColor(Qt::red));
    }

    void goesIntoThePdf() {
        const auto tpl = addUserTemplate(source("roja.png", Qt::red));
        const QString path = m_dir.filePath("salida.pdf");
        QVERIFY(exportPagesToPdf(path, {PageData{}}, effectiveThemeConfig(ThemeId::PaperLight, {}), *tpl,
                                 PageFormat::A4));
        QPdfDocument pdf;
        QCOMPARE(pdf.load(path), QPdfDocument::Error::None);
        const QImage page = pdf.render(0, QSize(200, 280));
        QVERIFY(page.pixelColor(100, 140).red() > 240 && page.pixelColor(100, 140).green() < 15);
    }
};

QTEST_MAIN(TestUserTemplates)
#include "test_user_templates.moc"
