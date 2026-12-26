#pragma once

#include "core/Types.h"
#include "core/Utils.h"

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <utility>

// Reglas de páginas sin interfaz: copias que no rompen los apuntes enlazados, avisos y temas del índice.
namespace finily {

// Las hojas de apuntes seguidas forman un solo tema.
inline const QString kNotesTopic = QStringLiteral("Apuntes");

// Una copia necesita su propia identidad: si comparte `id` con la original, los enlaces ① y ↩ saltan
// a la que esté antes. Si se copian juntas la página y sus apuntes, las copias se enlazan entre sí.
inline QVector<PageData> independentPageCopies(QVector<PageData> pages) {
    QHash<QString, QString> pageIds;
    QHash<QString, QString> anchorIds;
    for (const PageData& page : std::as_const(pages)) {
        if (!page.id.isEmpty())
            pageIds.insert(page.id, freshId());
        for (const NoteAnchor& anchor : page.noteAnchors)
            anchorIds.insert(anchor.id, freshId());
    }
    for (PageData& page : pages) {
        page.title.clear();
        page.id = pageIds.value(page.id);
        page.notesSourcePageId = pageIds.value(page.notesSourcePageId);
        for (NoteAnchor& anchor : page.noteAnchors) {
            anchor.id = anchorIds.value(anchor.id);
            if (pageIds.contains(anchor.targetPageId)) {
                anchor.targetPageId = pageIds.value(anchor.targetPageId);
                anchor.targetAnchorId = anchorIds.value(anchor.targetAnchorId, anchor.targetAnchorId);
            }
        }
    }
    return pages;
}

// ¿Alguna página que se queda tiene un enlace de apuntes hacia una de las que se van?
inline bool leavesBrokenNoteLinks(const QVector<PageData>& pages, const QVector<int>& removed) {
    QSet<QString> gone;
    for (int i : removed)
        if (i >= 0 && i < pages.size() && !pages.at(i).id.isEmpty())
            gone.insert(pages.at(i).id);
    for (int i = 0; i < pages.size(); ++i) {
        if (removed.contains(i))
            continue;
        for (const NoteAnchor& anchor : pages.at(i).noteAnchors)
            if (gone.contains(anchor.targetPageId))
                return true;
    }
    return false;
}

struct PageBookmark {
    int page = -1;
    int level = 0;
    QString title;
};

struct PageTopics {
    QHash<int, QString> topic; // página donde empieza un tema -> nombre
    QHash<int, QString> sub;   // apartados del PDF dentro de un tema
};

// Temas del índice: los del PDF más los nombres del usuario, que mandan si coinciden en la página.
inline PageTopics pageTopics(const QStringList& titles, const QVector<PageBookmark>& pdf) {
    PageTopics out;
    // Muchos PDF traen un único marcador raíz con el nombre del libro: los temas son el nivel siguiente.
    QHash<int, QSet<int>> pagesByLevel;
    for (const PageBookmark& b : pdf)
        pagesByLevel[b.level].insert(b.page);
    QList<int> levels = pagesByLevel.keys();
    std::sort(levels.begin(), levels.end());
    int split = levels.value(0);
    for (int level : std::as_const(levels)) {
        if (pagesByLevel.value(level).size() >= 2) {
            split = level;
            break;
        }
    }
    const auto add = [](QHash<int, QString>& map, int page, const QString& title) {
        QString& text = map[page];
        if (!text.split(QStringLiteral(" · ")).contains(title))
            text += (text.isEmpty() ? QString() : QStringLiteral(" · ")) + title;
    };
    for (const PageBookmark& b : pdf)
        add(b.level <= split ? out.topic : out.sub, b.page, b.title);
    for (int i = 0; i < titles.size(); ++i)
        if (!titles.at(i).isEmpty())
            out.topic.insert(i, titles.at(i));
    QList<int> starts = out.topic.keys();
    std::sort(starts.begin(), starts.end());
    bool notes = false;
    for (int page : std::as_const(starts)) {
        const QString title = out.topic.value(page);
        const bool more = std::exchange(notes, title.startsWith(kNotesTopic));
        if (!notes)
            continue;
        out.sub.insert(page, QString(title).replace(QStringLiteral("Apuntes · Pág."), QStringLiteral("De la página")));
        if (more)
            out.topic.remove(page);
        else
            out.topic.insert(page, kNotesTopic);
    }
    return out;
}

} // namespace finily
