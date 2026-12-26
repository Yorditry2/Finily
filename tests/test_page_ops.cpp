#include "engine/NotebookDocument.h"
#include "ui/editor/EditorPageOps.h"

#include <QtTest>

using namespace finily;

namespace {

PageData pdfPage(int index, const QString& id = {}) {
    PageData page;
    page.id = id;
    ImageItem image;
    image.id = QStringLiteral("img%1").arg(index);
    image.isPdfPage = true;
    image.pdfPageIndex = index;
    image.pdfSourcePath = QStringLiteral("/tmp/libro.pdf");
    image.rect = QRectF(0, 0, 100, 60);
    page.images.append(image);
    return page;
}

// Página 1 con el enlace ① hacia su hoja de apuntes (la última), que vuelve con ↩.
QVector<PageData> linkedPages() {
    QVector<PageData> pages = {pdfPage(0), pdfPage(1, QStringLiteral("fuente")), pdfPage(2)};
    NoteAnchor go;
    go.id = QStringLiteral("ida");
    go.targetPageId = QStringLiteral("notas");
    go.targetAnchorId = QStringLiteral("vuelta");
    pages[1].noteAnchors.append(go);
    PageData notes;
    notes.id = QStringLiteral("notas");
    notes.notesSourcePageId = QStringLiteral("fuente");
    NoteAnchor back;
    back.id = QStringLiteral("vuelta");
    back.isReturn = true;
    back.targetPageId = QStringLiteral("fuente");
    back.targetAnchorId = QStringLiteral("ida");
    notes.noteAnchors.append(back);
    pages.append(notes);
    return pages;
}

} // namespace

class TestPageOps : public QObject {
    Q_OBJECT

private slots:
    void linksSurviveMovingAndDeletingOtherPages() {
        NotebookDocument doc;
        QVERIFY(doc.insertPages(0, linkedPages()));
        QVERIFY(doc.deletePages({4})); // la hoja en blanco inicial
        QVERIFY(doc.movePages({3}, 0));
        QVERIFY(doc.movePages({2}, 4));
        QVERIFY(doc.deletePages({1}));
        const int notes = doc.pageIndexById(QStringLiteral("notas"));
        const int source = doc.pageIndexById(QStringLiteral("fuente"));
        QVERIFY(notes >= 0 && source >= 0);
        QCOMPARE(doc.pageIndexById(doc.page(source).noteAnchors.first().targetPageId), notes);
        QCOMPARE(doc.pageIndexById(doc.page(notes).noteAnchors.first().targetPageId), source);
        QCOMPARE(doc.page(source).images.first().pdfPageIndex, 1);
    }

    // La copia no puede quitarle los enlaces a la original aunque quede delante de ella.
    void copiesDoNotStealLinks() {
        NotebookDocument doc;
        QVERIFY(doc.insertPages(0, linkedPages()));
        QVERIFY(doc.insertPages(0, independentPageCopies({doc.page(1)})));
        const int back = doc.pageIndexById(QStringLiteral("notas"));
        const int target = doc.pageIndexById(doc.page(back).noteAnchors.first().targetPageId);
        QCOMPARE(target, 2);
        QVERIFY(doc.page(0).id != doc.page(2).id);
        QCOMPARE(doc.pageIndexById(doc.page(0).noteAnchors.first().targetPageId), back);
    }

    void pagesCopiedTogetherLinkToEachOther() {
        const auto pages = linkedPages();
        const auto copies = independentPageCopies({pages[1], pages[3]});
        QCOMPARE(copies[0].noteAnchors.first().targetPageId, copies[1].id);
        QCOMPARE(copies[0].noteAnchors.first().targetAnchorId, copies[1].noteAnchors.first().id);
        QCOMPARE(copies[1].noteAnchors.first().targetPageId, copies[0].id);
        QCOMPARE(copies[1].notesSourcePageId, copies[0].id);
        QVERIFY(copies[0].id != pages[1].id && copies[1].id != pages[3].id);
    }

    void warnsWhenLinkedPagesAreDeleted() {
        const auto pages = linkedPages();
        QVERIFY(leavesBrokenNoteLinks(pages, {3}));
        QVERIFY(leavesBrokenNoteLinks(pages, {1}));
        QVERIFY(!leavesBrokenNoteLinks(pages, {0, 2}));
        QVERIFY(!leavesBrokenNoteLinks(pages, {1, 3}));
    }

    void topicsMixPdfIndexAndOwnNames() {
        const QVector<PageBookmark> pdf = {{0, 0, QStringLiteral("Libro")}, {1, 1, QStringLiteral("Células")},
                                           {2, 2, QStringLiteral("Membrana")}, {3, 1, QStringLiteral("Tejidos")},
                                           {3, 1, QStringLiteral("Piel")}};
        const QStringList titles = {{}, {}, {}, QStringLiteral("Mi tema"), {}, QStringLiteral("Repaso")};
        const PageTopics t = pageTopics(titles, pdf);
        QCOMPARE(t.topic.value(0), QStringLiteral("Libro")); // la raíz única no se come los temas
        QCOMPARE(t.topic.value(1), QStringLiteral("Células"));
        QVERIFY(!t.topic.contains(2));
        QCOMPARE(t.sub.value(2), QStringLiteral("Membrana"));
        QCOMPARE(t.topic.value(3), QStringLiteral("Mi tema")); // manda el nombre del usuario
        QVERIFY(!t.topic.contains(4));
        QCOMPARE(t.topic.value(5), QStringLiteral("Repaso"));
        QCOMPARE(pageTopics({{}, {}}, {{1, 0, QStringLiteral("A")}, {1, 0, QStringLiteral("B")}}).topic.value(1),
                 QStringLiteral("A · B"));
        // Los apuntes seguidos forman un solo tema.
        const PageTopics notes = pageTopics({QStringLiteral("Uno"), QStringLiteral("Apuntes · Pág. 3"),
                                             QStringLiteral("Apuntes · Pág. 4"), QStringLiteral("Dos")}, {});
        QCOMPARE(notes.topic.value(1), kNotesTopic);
        QVERIFY(!notes.topic.contains(2));
        QCOMPARE(notes.sub.value(2), QStringLiteral("De la página 4"));
        QCOMPARE(notes.topic.value(3), QStringLiteral("Dos"));
    }
};

QTEST_GUILESS_MAIN(TestPageOps)
#include "test_page_ops.moc"
