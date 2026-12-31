#include "engine/NotebookDocument.h"

#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/PdfEngine.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonValue>
#include <QSet>

#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace finily {

namespace {

constexpr qsizetype kMaxUndoEntries = 50;
constexpr int kMaxFullPageHistoryEntries = 12;
#ifdef Q_OS_ANDROID
// En vista dividida puede haber dos historiales. Incluso tras borrar una foto
// mayor que el presupuesto, se conserva al menos el último cambio.
constexpr qsizetype kMinUndoEntriesForBudget = 1;
constexpr qint64 kMaxUndoBytes = 64LL * 1024 * 1024;
#else
constexpr qsizetype kMinUndoEntriesForBudget = 5;
constexpr qint64 kMaxUndoBytes = 128LL * 1024 * 1024;
#endif

// Lo que un estado del cuaderno mantiene en memoria. Las copias de Qt comparten los datos mientras
// nadie los cambie, así que una foto que sigue en la hoja no ocupa nada más en el historial.
class SharedData {
public:
    // Primero lo que se va a medir: las listas que sigan iguales no hace falta recorrerlas por dentro.
    template <typename Page>
    void compareWith(const Page& page) {
        visit(page, [this](quintptr key, qint64) { m_measured.insert(key); return false; });
    }

    template <typename Page>
    void add(const Page& page) {
        visit(page, [this](quintptr key, qint64) { m_seen.insert(key); return !m_measured.contains(key); });
    }

    // Bytes de `page` que nadie más conserva.
    template <typename Page>
    qint64 bytesOnlyIn(const Page& page) {
        qint64 total = 0;
        visit(page, [&](quintptr key, qint64 bytes) {
            if (m_seen.contains(key))
                return false;
            m_seen.insert(key);
            total += bytes;
            return true;
        });
        return total;
    }

private:
    // `fn` recibe cada bloque de memoria y dice si hay que mirar lo que contiene.
    template <typename Page, typename Fn>
    static void visit(const Page& page, Fn&& fn) {
        auto block = [&fn](const auto& list) {
            return !list.isEmpty()
                && fn(quintptr(list.constData()), qint64(list.size()) * qint64(sizeof(*list.constData())));
        };
        if (block(page.strokes)) {
            for (const auto& stroke : page.strokes)
                block(stroke.points);
        }
        if (block(page.shapes)) {
            for (const auto& shape : page.shapes)
                block(shape.vertices);
        }
        if (block(page.images)) {
            for (const auto& item : page.images) {
                if (!item.image.isNull())
                    fn(quintptr(item.image.constBits()), item.image.sizeInBytes());
                block(item.animatedBytes);
                block(item.pngBytes);
            }
        }
        block(page.texts);
        block(page.noteAnchors);
    }

    QSet<quintptr> m_measured;
    QSet<quintptr> m_seen;
};

bool pageHasVisibleContent(const PageData& page) {
    return !page.strokes.isEmpty() || !page.shapes.isEmpty()
        || !page.images.isEmpty() || !page.texts.isEmpty();
}

} // namespace

NotebookDocument::NotebookDocument() {
    m_pages.append(PageData{});
}

void NotebookDocument::ensureValidState() {
    if (m_pages.isEmpty())
        m_pages.append(PageData{});
    m_currentPageIndex = std::clamp(m_currentPageIndex, 0, int(m_pages.size()) - 1);
}

DocumentSnapshot NotebookDocument::currentSnapshot() const {
    const auto& page = currentPage();
    return {page.strokes, page.shapes, page.images, page.texts, page.noteAnchors,
            page.layers, page.activeLayerId, page.scenes};
}

void NotebookDocument::restoreSnapshot(const DocumentSnapshot& snapshot) {
    auto& page = currentPage();
    page.strokes = snapshot.strokes;
    page.shapes = snapshot.shapes;
    page.images = snapshot.images;
    page.texts = snapshot.texts;
    page.noteAnchors = snapshot.noteAnchors;
    page.layers = snapshot.layers;
    page.activeLayerId = snapshot.activeLayerId;
    page.scenes = snapshot.scenes;
    if (m_currentPageIndex == 0)
        m_coverThumbDirty = true;
}

void NotebookDocument::setThemeId(ThemeId themeId) {
    if (m_themeId == themeId && !m_customBackground.isValid())
        return;
    m_themeId = themeId;
    m_customBackground = QColor();
    ++m_revision;
    m_coverThumbDirty = true;
}

void NotebookDocument::setCustomBackground(const QColor& color) {
    const QColor normalized = color.isValid() ? color : QColor();
    if (m_customBackground == normalized)
        return;
    m_customBackground = normalized;
    ++m_revision;
    m_coverThumbDirty = true;
}

BackgroundTemplate NotebookDocument::pageTemplate(int index) const {
    if (index < 0 || index >= m_pages.size())
        return m_defaultTemplate;
    return m_pages.at(index).background.value_or(m_defaultTemplate);
}

BackgroundTemplate NotebookDocument::currentTemplate() const {
    return currentPage().background.value_or(m_defaultTemplate);
}

bool NotebookDocument::setBackgroundTemplate(BackgroundTemplate tpl) {
    if (tpl == currentTemplate())
        return false;
    if (currentPage().background.has_value()) {
        pushPageHistory();
        currentPage().background = tpl;
    } else {
        m_defaultTemplate = tpl;
        ++m_revision;
    }
    m_coverThumbDirty = true;
    return true;
}

bool NotebookDocument::setCurrentPageStyle(const QColor& color, BackgroundTemplate tpl) {
    PageData& page = currentPage();
    const std::optional<PageBackdrop> nextBackdrop = color.isValid()
        ? std::optional<PageBackdrop>(PageBackdrop{color, {}, 135.0})
        : std::nullopt;
    if (page.backdrop == nextBackdrop && page.background == tpl)
        return false;
    pushPageHistory();
    currentPage().backdrop = nextBackdrop;
    currentPage().background = tpl;
    m_coverThumbDirty = true;
    return true;
}

void NotebookDocument::clearPageStyleOverrides() {
    bool any = false;
    for (const PageData& page : std::as_const(m_pages)) {
        const bool isPdf = std::any_of(page.images.cbegin(), page.images.cend(),
                                       [](const ImageItem& item) { return item.isPdfPage; });
        if (!isPdf && (page.backdrop.has_value() || page.background.has_value())) {
            any = true;
            break;
        }
    }
    if (!any)
        return;
    pushPageHistory();
    for (PageData& page : m_pages) {
        const bool isPdf = std::any_of(page.images.cbegin(), page.images.cend(),
                                       [](const ImageItem& item) { return item.isPdfPage; });
        if (!isPdf) {
            page.backdrop.reset();
            page.background.reset();
        }
    }
    m_coverThumbDirty = true;
}

void NotebookDocument::setPageFormat(PageFormat format) {
    if (!isValidPageFormat(int(format)))
        return;
    if (m_pageFormat == format)
        return;
    m_pageFormat = format;
    ++m_revision;
    m_coverThumbDirty = true;
}

void NotebookDocument::setTemplateScale(double scale) {
    const double clamped = clampTemplateScale(scale);
    if (std::abs(m_templateScale - clamped) < 1e-4)
        return;
    m_templateScale = clamped;
    ++m_revision;
    m_coverThumbDirty = true;
}

void NotebookDocument::setCoverStyle(CoverStyle cover) {
    if (m_cover.colorIndex == cover.colorIndex && m_cover.iconIndex == cover.iconIndex
        && m_cover.designId == cover.designId)
        return;
    m_cover = cover;
    ++m_revision;
    m_coverThumbDirty = true;
}

void NotebookDocument::markSaved(uint64_t rev) {
    if (rev == m_revision)
        m_savedRevision = rev;
}

void NotebookDocument::markCoverThumbSaved(uint64_t rev) {
    if (rev == m_revision)
        m_coverThumbDirty = false;
}

bool NotebookDocument::currentPageHasContent() const {
    return pageHasVisibleContent(currentPage());
}

bool NotebookDocument::hasAnyContent() const {
    return std::any_of(m_pages.cbegin(), m_pages.cend(), pageHasVisibleContent);
}

bool NotebookDocument::hasUnsavedChanges() const {
    if (!isDirty())
        return false;
    if (currentPageHasContent() || m_pages.size() > 1 || m_pageFormat != PageFormat::Infinite)
        return true;
    return !m_filePath.isEmpty();
}

int NotebookDocument::pdfPageCount() const {
    const auto& imgs = images();
    return int(std::count_if(imgs.cbegin(), imgs.cend(),
                             [](const ImageItem& image) { return image.isPdfPage; }));
}

int NotebookDocument::documentPdfPageCount() const {
    int total = 0;
    for (const auto& page : m_pages) {
        total += int(std::count_if(page.images.cbegin(), page.images.cend(),
                                   [](const ImageItem& item) { return item.isPdfPage; }));
    }
    return total;
}

bool NotebookDocument::goToPage(int index) {
    if (index < 0 || index >= pageCount() || index == m_currentPageIndex)
        return false;
    m_currentPageIndex = index;
    return true;
}

bool NotebookDocument::insertPages(int index, const QVector<PageData>& pages) {
    if (pages.isEmpty() || index < 0 || index > pageCount())
        return false;
    pushPageHistory();
    int position = index;
    for (const auto& page : pages)
        m_pages.insert(position++, page);
    m_currentPageIndex = index;
    ensureValidState();
    return true;
}

QString NotebookDocument::pageTitle(int index) const {
    if (index < 0 || index >= m_pages.size())
        return {};
    return m_pages.at(index).title;
}

bool NotebookDocument::setPageTitle(int index, const QString& title) {
    if (index < 0 || index >= m_pages.size())
        return false;
    const QString cleaned = title.trimmed().left(120);
    if (m_pages.at(index).title == cleaned)
        return false;
    m_pages[index].title = cleaned;
    ++m_revision;
    return true;
}

bool NotebookDocument::pageMarked(int index) const {
    return index >= 0 && index < m_pages.size() && m_pages.at(index).marked;
}

bool NotebookDocument::setPageMarked(int index, bool marked) {
    if (index < 0 || index >= m_pages.size() || m_pages.at(index).marked == marked)
        return false;
    m_pages[index].marked = marked;
    ++m_revision;
    return true;
}

bool NotebookDocument::movePages(QVector<int> indices, int destination) {
    indices = validPageIndices(std::move(indices), pageCount());
    if (indices.isEmpty() || destination < 0 || destination > pageCount())
        return false;
    const int before = int(std::lower_bound(indices.cbegin(), indices.cend(), destination)
                           - indices.cbegin());
    const int target = destination - before;
    if (indices.last() - indices.first() + 1 == indices.size() && target == indices.first())
        return false;
    pushPageHistory();
    QVector<PageData> moved;
    moved.reserve(indices.size());
    for (int index : std::as_const(indices))
        moved.append(m_pages.at(index));
    for (auto it = indices.crbegin(); it != indices.crend(); ++it)
        m_pages.removeAt(*it);
    for (qsizetype i = 0; i < moved.size(); ++i)
        m_pages.insert(target + i, moved.at(i));
    m_currentPageIndex = target;
    ensureValidState();
    return true;
}

bool NotebookDocument::duplicatePages(QVector<int> indices) {
    indices = validPageIndices(std::move(indices), pageCount());
    if (indices.isEmpty())
        return false;
    QVector<PageData> copies;
    copies.reserve(indices.size());
    for (int index : std::as_const(indices))
        copies.append(m_pages.at(index));
    return insertPages(indices.last() + 1, copies);
}

QVector<PageData> NotebookDocument::copyPages(QVector<int> indices) const {
    indices = validPageIndices(std::move(indices), pageCount());
    QVector<PageData> copies;
    copies.reserve(indices.size());
    for (int index : std::as_const(indices)) {
        copies.append(m_pages.at(index));
        if (!copies.last().background.has_value())
            copies.last().background = m_defaultTemplate;
    }
    return copies;
}

bool NotebookDocument::deletePages(QVector<int> indices, const Viewport& blankFallbackViewport) {
    indices = validPageIndices(std::move(indices), pageCount());
    if (indices.isEmpty())
        return false;
    pushPageHistory();
    const int current = m_currentPageIndex;
    const auto firstAtOrAfter = std::lower_bound(indices.cbegin(), indices.cend(), current);
    const int removedBefore = int(firstAtOrAfter - indices.cbegin());
    for (auto it = indices.crbegin(); it != indices.crend(); ++it)
        m_pages.removeAt(*it);
    if (m_pages.isEmpty()) {
        PageData blank;
        blank.viewport = blankFallbackViewport;
        m_pages.append(blank);
    }
    QSet<QString> aliveIds;
    for (const auto& pg : std::as_const(m_pages)) {
        if (!pg.id.isEmpty())
            aliveIds.insert(pg.id);
    }
    for (auto& pg : m_pages) {
        if (!pg.notesSourcePageId.isEmpty() && !aliveIds.contains(pg.notesSourcePageId))
            pg.notesSourcePageId.clear();
        pg.noteAnchors.removeIf([&](const NoteAnchor& na) {
            return !na.targetPageId.isEmpty() && !aliveIds.contains(na.targetPageId);
        });
    }
    m_currentPageIndex = std::clamp(current - removedBefore, 0, int(m_pages.size()) - 1);
    return true;
}

int NotebookDocument::insertPdfPages(const QVector<ImageItem>& imported, bool replaceBlankIfEligible) {
    if (imported.isEmpty())
        return m_currentPageIndex;
    const bool replaceBlank = replaceBlankIfEligible && pageCount() == 1
        && !currentPageHasContent() && !m_pages.at(0).background.has_value();
    const int first = m_currentPageIndex + (replaceBlank ? 0 : 1);
    pushPageHistory();
    if (replaceBlank)
        m_pages.removeAt(first);
    int index = first;
    for (const auto& image : imported) {
        PageData page;
        page.images.append(image);
        m_pages.insert(index++, page);
    }
    m_currentPageIndex = first;
    ensureValidState();
    return m_currentPageIndex;
}

bool NotebookDocument::clearCurrentPage() {
    auto& page = currentPage();
    const bool hasNonPdfImage = std::any_of(page.images.cbegin(), page.images.cend(),
                                            [](const ImageItem& img) { return !img.isPdfPage; });
    if (page.strokes.isEmpty() && page.shapes.isEmpty() && page.texts.isEmpty() && !hasNonPdfImage)
        return false;
    pushUndoSnapshot(currentSnapshot());
    page.strokes.clear();
    page.shapes.clear();
    page.images.removeIf([](const ImageItem& image) { return !image.isPdfPage; });
    page.texts.clear();
    return true;
}

void NotebookDocument::resetNew(const Viewport& initialViewport) {
    m_pages.clear();
    PageData blank;
    blank.viewport = initialViewport;
    m_pages.append(std::move(blank));
    m_currentPageIndex = 0;
    m_filePath.clear();
    m_undoStack.clear();
    m_redoStack.clear();
    m_undoTotalBytes = 0;
    m_revision = 0;
    m_savedRevision = 0;
    m_coverThumbDirty = true;
    ++m_sessionEpoch;
}

void NotebookDocument::configureBlank(ThemeId theme, BackgroundTemplate tpl, PageFormat format,
                                      double templateScale, CoverStyle cover,
                                      const Viewport& initialViewport,
                                      const QColor& customBackground) {
    m_themeId = theme;
    m_defaultTemplate = tpl;
    m_pageFormat = isValidPageFormat(int(format)) ? format : PageFormat::Infinite;
    m_templateScale = clampTemplateScale(templateScale);
    m_cover = cover;
    m_customBackground = customBackground.isValid() ? customBackground : QColor();
    resetNew(initialViewport);
}

// Lo que ocupa una entrada del historial, descontando lo que comparte con el estado que la siguió:
// `current` si es de la hoja abierta (puede ir por delante de m_pages), o m_pages si no.
qint64 NotebookDocument::entryBytes(const HistoryEntry& entry, const DocumentSnapshot* current) const {
    if (entry.isStrokeAppend)
        return qint64(sizeof(HistoryEntry)); // el trazo está en la hoja, no aquí
    SharedData kept;
    auto keep = [&](int index) {
        if (current && index == m_currentPageIndex)
            kept.add(*current);
        else if (index >= 0 && index < m_pages.size())
            kept.add(m_pages.at(index));
    };
    qint64 total = qint64(sizeof(HistoryEntry));
    if (entry.pages.isEmpty()) {
        kept.compareWith(entry.content);
        keep(entry.pageIndex);
        return total + kept.bytesOnlyIn(entry.content);
    }
    for (const auto& page : entry.pages)
        kept.compareWith(page);
    for (int i = 0; i < m_pages.size(); ++i)
        keep(i);
    for (const auto& page : entry.pages)
        total += kept.bytesOnlyIn(page);
    return total;
}

// La última entrada comparte casi todo con la hoja hasta que llega la siguiente: entonces se sabe
// qué guarda ella sola.
void NotebookDocument::settleNewestUndo(const DocumentSnapshot* current) {
    if (m_undoStack.isEmpty())
        return;
    HistoryEntry& newest = m_undoStack.last();
    const qint64 bytes = entryBytes(newest, current);
    m_undoTotalBytes += bytes - newest.estimatedBytes;
    newest.estimatedBytes = bytes;
}

void NotebookDocument::enforceUndoBudget() {
    while (m_undoStack.size() > kMaxUndoEntries) {
        m_undoTotalBytes -= m_undoStack.front().estimatedBytes;
        m_undoStack.removeFirst();
    }
    while (m_undoTotalBytes > kMaxUndoBytes && m_undoStack.size() > kMinUndoEntriesForBudget) {
        m_undoTotalBytes -= m_undoStack.front().estimatedBytes;
        m_undoStack.removeFirst();
    }
    if (m_undoTotalBytes < 0 || m_undoStack.isEmpty())
        m_undoTotalBytes = 0;
}

void NotebookDocument::pushUndoSnapshot(const DocumentSnapshot& before) {
    settleNewestUndo(&before);
    HistoryEntry entry;
    entry.pageIndex = m_currentPageIndex;
    entry.content = before;
    m_undoStack.append(std::move(entry));
    enforceUndoBudget();
    m_redoStack.clear();
    m_redoStack.squeeze();
    ++m_revision;
    if (m_currentPageIndex == 0)
        m_coverThumbDirty = true;
}

void NotebookDocument::appendStrokeWithUndo(Stroke stroke) {
    ensureValidState();
    settleNewestUndo();
    HistoryEntry entry;
    entry.pageIndex = m_currentPageIndex;
    entry.isStrokeAppend = true;
    entry.appendedStrokeId = stroke.id;
    currentPage().strokes.append(std::move(stroke));
    m_undoStack.append(std::move(entry));
    enforceUndoBudget();
    m_redoStack.clear();
    m_redoStack.squeeze();
    ++m_revision;
    if (m_currentPageIndex == 0)
        m_coverThumbDirty = true;
}

void NotebookDocument::pushPageHistory() {
    // Truncate everything at or below the oldest evicted structural snapshot so
    // no stale single-page entry can outlive a structural page-count change.
    int fullPageEntries = 0;
    qsizetype truncateAt = -1;
    for (qsizetype i = m_undoStack.size() - 1; i >= 0; --i) {
        if (!m_undoStack.at(i).pages.isEmpty()) {
            ++fullPageEntries;
            if (fullPageEntries >= kMaxFullPageHistoryEntries) {
                truncateAt = i;
                break;
            }
        }
    }
    if (truncateAt >= 0) {
        for (qsizetype i = 0; i <= truncateAt; ++i)
            m_undoTotalBytes -= m_undoStack.at(i).estimatedBytes;
        m_undoStack.remove(0, truncateAt + 1);
    }

    settleNewestUndo();
    HistoryEntry entry;
    entry.pageIndex = m_currentPageIndex;
    entry.pages = m_pages;
    m_undoStack.append(std::move(entry));
    enforceUndoBudget();
    m_redoStack.clear();
    m_redoStack.squeeze();
    ++m_revision;
    m_coverThumbDirty = true;
}

NotebookDocument::HistoryRestoreResult NotebookDocument::restoreHistoryEntry(
    QVector<HistoryEntry>& source,
    QVector<HistoryEntry>& destination) {
    if (source.isEmpty())
        return {};
    const bool fromUndo = (&source == &m_undoStack);
    HistoryEntry entry = source.takeLast();
    if (fromUndo)
        m_undoTotalBytes = std::max<qint64>(0, m_undoTotalBytes - entry.estimatedBytes);

    const bool structureChanged = !entry.pages.isEmpty();
    HistoryEntry reverse;
    if (structureChanged) {
        reverse.pageIndex = m_currentPageIndex;
        reverse.pages = std::move(m_pages);
        m_pages = std::move(entry.pages);
        if (m_pages.isEmpty())
            m_pages.append(PageData{});
        m_coverThumbDirty = true;
    } else if (entry.isStrokeAppend) {
        const int targetIndex = std::clamp(entry.pageIndex, 0, int(m_pages.size()) - 1);
        auto& page = m_pages[targetIndex];
        reverse.pageIndex = targetIndex;
        reverse.isStrokeAppend = true;
        reverse.appendedStrokeId = entry.appendedStrokeId;
        if (entry.deltaStroke.has_value()) {
            page.strokes.append(std::move(*entry.deltaStroke));
        } else {
            std::optional<Stroke> removed;
            if (!page.strokes.isEmpty() && page.strokes.back().id == entry.appendedStrokeId) {
                removed = std::move(page.strokes.back());
                page.strokes.removeLast();
            } else {
                for (qsizetype i = page.strokes.size() - 1; i >= 0; --i) {
                    if (page.strokes.at(i).id == entry.appendedStrokeId) {
                        removed = std::move(page.strokes[i]);
                        page.strokes.removeAt(i);
                        break;
                    }
                }
            }
            reverse.deltaStroke = std::move(removed);
        }
        if (targetIndex == 0)
            m_coverThumbDirty = true;
    } else {
        const int targetIndex = std::clamp(entry.pageIndex, 0, int(m_pages.size()) - 1);
        auto& page = m_pages[targetIndex];
        reverse.pageIndex = targetIndex;
        reverse.content = {std::move(page.strokes), std::move(page.shapes),
                           std::move(page.images), std::move(page.texts),
                           std::move(page.noteAnchors), std::move(page.layers),
                           std::move(page.activeLayerId), std::move(page.scenes)};
        page.strokes = std::move(entry.content.strokes);
        page.shapes = std::move(entry.content.shapes);
        page.images = std::move(entry.content.images);
        page.texts = std::move(entry.content.texts);
        page.noteAnchors = std::move(entry.content.noteAnchors);
        page.layers = std::move(entry.content.layers);
        page.activeLayerId = std::move(entry.content.activeLayerId);
        page.scenes = std::move(entry.content.scenes);
        if (targetIndex == 0)
            m_coverThumbDirty = true;
    }

    destination.append(std::move(reverse));
    if (!fromUndo) {
        settleNewestUndo();
        enforceUndoBudget();
    }
    m_currentPageIndex = std::clamp(entry.pageIndex, 0, int(m_pages.size()) - 1);
    ++m_revision;
    return {true, structureChanged, m_currentPageIndex};
}

NotebookDocument::HistoryRestoreResult NotebookDocument::undo() {
    return restoreHistoryEntry(m_undoStack, m_redoStack);
}

NotebookDocument::HistoryRestoreResult NotebookDocument::redo() {
    return restoreHistoryEntry(m_redoStack, m_undoStack);
}

bool NotebookDocument::createNotebook(const QString& path, ThemeId theme, BackgroundTemplate tpl,
                                      PageFormat format, const Viewport& initialViewport,
                                      const DocumentToolSettings& toolSettings,
                                      double templateScale, CoverStyle cover,
                                      const QColor& customBackground,
                                      DocumentKind kind) {
    if (path.isEmpty())
        return false;
    PageData page;
    page.viewport = initialViewport;
    const auto settings = documentSettings(
        toolSettings.shapeKind, toolSettings.holdToShapeEnabled, toolSettings.smartGuidesEnabled,
        toolSettings.swapPenButtons, toolSettings.pressureProfile, theme, tpl, page.viewport,
        format, clampTemplateScale(templateScale), cover.colorIndex, cover.iconIndex,
        customBackground, kind, toolSettings.pressureCurve, cover.designId);
    m_documentKind = kind;
    if (!serializeDocumentToFile(path, {page}, 0, settings, true))
        return false;
    return loadFromFile(path, nullptr, false);
}

bool NotebookDocument::saveToFile(const QString& path, const DocumentToolSettings& toolSettings,
                                  bool newFile) {
    if (path.isEmpty())
        return false;
    ensureValidState();
    const auto settings = documentSettings(
        toolSettings.shapeKind, toolSettings.holdToShapeEnabled, toolSettings.smartGuidesEnabled,
        toolSettings.swapPenButtons, toolSettings.pressureProfile, m_themeId, m_defaultTemplate,
        viewport(), m_pageFormat, m_templateScale, m_cover.colorIndex, m_cover.iconIndex,
        m_customBackground, m_documentKind, toolSettings.pressureCurve, m_cover.designId);
    if (!serializeDocumentToFile(path, m_pages, m_currentPageIndex, settings, newFile))
        return false;
    // La portada (en un PDF, lo más lento de guardar) va aparte y solo si cambió la primera página.
    if (m_coverThumbDirty || path != m_filePath)
        queueCoverThumbnail(path, m_pages.first(), m_themeId, m_defaultTemplate, m_pageFormat,
                            m_templateScale, m_customBackground);
    else
        queueCoverThumbnailStillValid(path);
    m_filePath = path;
    m_savedRevision = m_revision;
    m_coverThumbDirty = false;
    return true;
}

bool NotebookDocument::loadFromFile(const QString& path, DocumentToolSettings* outToolSettings,
                                    bool isAutosaveRestore, QString* outError) {
    const QJsonObject root = loadDocumentFromFile(path, outError);
    if (root.isEmpty())
        return false;

    QVector<PageData> loadedPages;
    if (root.value("version").toInt() == 5) {
        const QJsonArray arr = root.value("pages").toArray();
        loadedPages.reserve(arr.size());
        const auto images = decodePageImages(arr);
        for (qsizetype i = 0; i < arr.size(); ++i)
            loadedPages.append(deserializePage(arr.at(i).toObject(), images.at(i)));
    } else {
        loadedPages.append(deserializePage(root, decodePageImages({root}).first()));
    }
    if (loadedPages.isEmpty())
        loadedPages.append(PageData{});

    m_pages = std::move(loadedPages);
    m_currentPageIndex = std::clamp(root.value("currentPageIndex").toInt(), 0, int(m_pages.size()) - 1);
    m_undoStack.clear();
    m_redoStack.clear();
    m_undoTotalBytes = 0;
    ++m_sessionEpoch;

    if (outToolSettings) {
        const int shapeKind = root.value("shapeKind").toInt(int(ShapeKind::Triangle));
        if (shapeKind >= 0 && shapeKind <= int(ShapeKind::AngleMarker)
            && shapeKind != int(ShapeKind::ShadedRegion)) {
            outToolSettings->shapeKind = ShapeKind(shapeKind);
        }
        outToolSettings->holdToShapeEnabled = root.value("holdToShapeEnabled").toBool(true);
        outToolSettings->smartGuidesEnabled = root.value("smartGuidesEnabled").toBool(true);
        outToolSettings->swapPenButtons = root.value("swapPenButtons").toBool(false);
        const int profile = root.value("pressureProfile").toInt(int(PressureProfile::Light));
        if (profile >= int(PressureProfile::Light) && profile <= int(PressureProfile::Custom)) {
            outToolSettings->pressureProfile = PressureProfile(profile);
            if (outToolSettings->pressureProfile == PressureProfile::Custom) {
                if (const auto curve = pressureCurveFromJson(root.value("pressureCurve")))
                    outToolSettings->pressureCurve = *curve;
                else
                    outToolSettings->pressureProfile = PressureProfile::Light;
            }
        }
    }

    m_pageFormat = storedPageFormat(root);
    const int docKind = root.value("docKind").toInt(int(DocumentKind::Notebook));
    m_documentKind = (docKind >= int(DocumentKind::Notebook)
                      && docKind <= int(DocumentKind::Presentation))
                   ? static_cast<DocumentKind>(docKind) : DocumentKind::Notebook;
    const int theme = root.value("theme").toInt(0);
    if (theme >= 0 && theme <= int(ThemeId::PaperCream))
        m_themeId = ThemeId(theme);
    const int tpl = root.value("template").toInt(int(BackgroundTemplate::Dots));
    if (isValidBackground(tpl))
        m_defaultTemplate = BackgroundTemplate(tpl);
    m_templateScale = clampTemplateScale(root.value("templateScale").toDouble(1.0));
    const int storedCover = root.value("coverColor").toInt(-1);
    m_cover.colorIndex = (storedCover >= 0 && storedCover < 8) ? storedCover : -1;
    m_cover.iconIndex = std::clamp(root.value("coverIcon").toInt(0), 0, 7);
    m_cover.designId = root.value("coverDesign").toString();
    const QString customBgStr = root.value("customBackground").toString();
    const QColor customBg = customBgStr.isEmpty() ? QColor() : QColor(customBgStr);
    m_customBackground = customBg.isValid() ? customBg : QColor();

    m_filePath = path;
    bool dirtyAfterLoad = false;
    if (isAutosaveRestore && root.contains("sessionFilePath")) {
        m_filePath = root.value("sessionFilePath").toString();
        dirtyAfterLoad = root.value("sessionDirty").toBool(false);
    }
    m_revision = dirtyAfterLoad ? 1 : 0;
    m_savedRevision = 0;
    m_coverThumbDirty = true;
    return true;
}

bool NotebookDocument::loadAutosave(DocumentToolSettings* outToolSettings) {
    const QString autosaveFile = autosavePath();
    if (!loadFromFile(autosaveFile, outToolSettings, true))
        return false;
    if (m_filePath == autosaveFile || (!m_filePath.isEmpty() && !QFileInfo::exists(m_filePath))) {
        m_filePath.clear();
        m_revision = std::max<uint64_t>(1, m_revision);
        m_savedRevision = 0;
    }
    return true;
}

NotebookDocument::AutosaveJob NotebookDocument::prepareAutosave(
    const DocumentToolSettings& toolSettings,
    const std::optional<DocumentSnapshot>& currentPageOverride,
    bool renderCoverThumb,
    bool deferCoverRender,
    bool forceNotebook) const {
    AutosaveJob job;
    job.autosaveFile = autosavePath();
    job.notebookFile = m_filePath;
    job.revision = m_revision;
    job.sessionEpoch = m_sessionEpoch;
    job.pages = m_pages;
    if (job.pages.isEmpty())
        job.pages.append(PageData{});
    job.currentPage = std::clamp(m_currentPageIndex, 0, int(job.pages.size()) - 1);
    if (currentPageOverride.has_value()) {
        auto& active = job.pages[job.currentPage];
        active.strokes = currentPageOverride->strokes;
        active.shapes = currentPageOverride->shapes;
        active.images = currentPageOverride->images;
        active.texts = currentPageOverride->texts;
        active.noteAnchors = currentPageOverride->noteAnchors;
        active.layers = currentPageOverride->layers;
        active.activeLayerId = currentPageOverride->activeLayerId;
        active.scenes = currentPageOverride->scenes;
    }
    job.writeNotebook = !job.notebookFile.isEmpty() && (isDirty() || forceNotebook);
    job.coverStillValid = !m_coverThumbDirty;
    job.sessionDirty = isDirty() && !job.writeNotebook;
    job.settings = documentSettings(toolSettings.shapeKind, toolSettings.holdToShapeEnabled,
                                    toolSettings.smartGuidesEnabled, toolSettings.swapPenButtons,
                                    toolSettings.pressureProfile, m_themeId, m_defaultTemplate,
                                    job.pages.at(job.currentPage).viewport, m_pageFormat,
                                    m_templateScale, m_cover.colorIndex, m_cover.iconIndex,
                                    m_customBackground, m_documentKind,
                                    toolSettings.pressureCurve, m_cover.designId);
    job.themeId = m_themeId;
    job.defaultTemplate = m_defaultTemplate;
    job.pageFormat = m_pageFormat;
    job.templateScale = m_templateScale;
    job.customBackground = m_customBackground;
    if (renderCoverThumb && job.writeNotebook && !job.pages.isEmpty()) {
        job.saveCoverThumb = true;
        job.deferCoverThumb = deferCoverRender;
        if (deferCoverRender) {
            // Desacoplar página 0 para que renderPageThumbnail en el worker no comparta
            // cachés mutables (`cachedPath`/`cachedShapeHash`) con el hilo de interfaz.
            job.pages[0].strokes.detach();
            for (Stroke& s : job.pages[0].strokes) {
                s.cachedPath = QPainterPath{};
                s.cachedShapeHash = 0;
            }
        } else {
            const auto& first = job.pages.first();
            if (pageHasVisibleContent(first))
                job.coverThumb = renderPageThumbnail(first, m_themeId, m_defaultTemplate,
                                                     m_pageFormat, coverThumbSize(m_pageFormat, first), m_templateScale,
                                                     m_customBackground);
        }
    }
    return job;
}

bool NotebookDocument::executeAutosaveJob(AutosaveJob job) {
    if (!job.autosaveFile.isEmpty())
        QDir().mkpath(QFileInfo(job.autosaveFile).absolutePath());

    // Las páginas se pasan a texto una sola vez y ese texto sirve para ambos destinos.
    SerializedPages serializedPages;
    const bool serializedOk = serializePages(job.pages, serializedPages);

    bool notebookSaved = true;
    if (job.writeNotebook) {
        notebookSaved = serializedOk
            && writeSerializedDocumentToFile(job.notebookFile, serializedPages, job.currentPage, job.settings);
        if (notebookSaved && job.saveCoverThumb) {
            if (job.deferCoverThumb && job.coverThumb.isNull() && !job.pages.isEmpty())
                queueCoverThumbnail(job.notebookFile, job.pages.first(), job.themeId, job.defaultTemplate,
                                    job.pageFormat, job.templateScale, job.customBackground);
            else
                saveCoverThumbnail(job.notebookFile, job.coverThumb);
        } else if (notebookSaved && job.coverStillValid) {
            queueCoverThumbnailStillValid(job.notebookFile);
        }
    }

    QJsonObject sessionSettings = job.settings;
    sessionSettings.insert("sessionFilePath", job.notebookFile);
    sessionSettings.insert("sessionDirty", notebookSaved ? job.sessionDirty : true);
    const bool recoverySaved = !job.autosaveFile.isEmpty() && serializedOk
        && writeSerializedDocumentToFile(job.autosaveFile, serializedPages, job.currentPage, std::move(sessionSettings));
    // Si no hay archivo propio, la copia de recuperación es el único destino.
    return job.writeNotebook ? notebookSaved : recoverySaved;
}

BackgroundSave::~BackgroundSave() {
    if (m_future.valid())
        m_future.wait();
}

bool BackgroundSave::isRunning() const {
    return m_future.valid() && m_future.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
}

void BackgroundSave::start(NotebookDocument::AutosaveJob job, bool requested,
                           std::function<void(quint64)> onDone) {
    if (m_future.valid())
        m_future.wait();
    m_job = job;
    m_job.pages.clear();
    m_job.coverThumb = QImage();
    m_requested = requested;
    const quint64 id = ++m_id;
    m_future = std::async(std::launch::async, [job = std::move(job), onDone = std::move(onDone), id]() mutable {
        const bool ok = NotebookDocument::executeAutosaveJob(std::move(job));
#ifdef __GLIBC__
        malloc_trim(0); // lo que ocupó el archivo al prepararlo vuelve al sistema, aquí y no en la interfaz
#endif
        if (onDone)
            onDone(id);
        return ok;
    });
}

std::optional<BackgroundSave::Result> BackgroundSave::finish(NotebookDocument& doc, quint64 id) {
    if (!m_future.valid() || (id != 0 && id != m_id))
        return std::nullopt;
    return apply(doc, m_job, m_requested, m_future.get());
}

BackgroundSave::Result BackgroundSave::apply(NotebookDocument& doc, const NotebookDocument::AutosaveJob& job,
                                             bool requested, bool ok) {
    Result result{ok, job.writeNotebook, requested, doc.sessionEpoch() == job.sessionEpoch};
    if (!result.current)
        return result;
    if (ok && job.writeNotebook) {
        // markSaved solo cuenta si nadie editó mientras tanto: si no, sigue pendiente de guardar.
        doc.markSaved(job.revision);
        if (job.saveCoverThumb)
            doc.markCoverThumbSaved(job.revision);
    } else if (!ok && requested && !doc.isDirty()) {
        doc.markDirty();
    }
    return result;
}

NotebookSession NotebookDocument::exportSession() const {
    NotebookSession session;
    session.filePath = m_filePath;
    session.pages = m_pages;
    if (session.pages.isEmpty())
        session.pages.append(PageData{});
    session.currentPageIndex = std::clamp(m_currentPageIndex, 0, int(session.pages.size()) - 1);
    session.themeId = m_themeId;
    session.tpl = m_defaultTemplate;
    session.pageFormat = m_pageFormat;
    session.docKind = m_documentKind;
    session.templateScale = m_templateScale;
    session.cover = m_cover;
    session.customBackground = m_customBackground;
    session.dirty = isDirty();
    return session;
}

NotebookSession NotebookDocument::leaveSession() {
    NotebookSession session = exportSession();
    if (canUndo() || canRedo())
        session.history = std::make_shared<History>(History{
            std::exchange(m_undoStack, {}), std::exchange(m_redoStack, {}), std::exchange(m_undoTotalBytes, 0)});
    return session;
}

void NotebookDocument::importSession(const NotebookSession& session) {
    m_pages = session.pages;
    ensureValidState();
    m_currentPageIndex = std::clamp(session.currentPageIndex, 0, int(m_pages.size()) - 1);
    m_themeId = session.themeId;
    m_defaultTemplate = session.tpl;
    m_pageFormat = session.pageFormat;
    m_documentKind = session.docKind;
    m_templateScale = clampTemplateScale(session.templateScale);
    m_cover = session.cover;
    m_customBackground = session.customBackground.isValid() ? session.customBackground : QColor();
    m_filePath = session.filePath;
    History history;
    if (auto* own = static_cast<History*>(session.history.get()))
        history = std::exchange(*own, {});
    m_undoStack = std::move(history.undo);
    m_redoStack = std::move(history.redo);
    m_undoTotalBytes = history.undoBytes;
    m_revision = session.dirty ? 1 : 0;
    m_savedRevision = 0;
    m_coverThumbDirty = true;
    ++m_sessionEpoch;
}

QImage NotebookDocument::pageThumbnail(int index, const QSize& size, double templateScale) const {
    if (size.isEmpty())
        return {};
    if (index < 0 || index >= m_pages.size()) {
        QImage blank(size * 2, QImage::Format_ARGB32_Premultiplied);
        blank.setDevicePixelRatio(2.0);
        blank.fill(effectiveThemeConfig(m_themeId, m_customBackground).background);
        return blank;
    }
    return renderPageThumbnail(m_pages.at(index), m_themeId, m_defaultTemplate,
                               m_pageFormat, size, templateScale, m_customBackground);
}

bool NotebookDocument::exportToPdf(const QString& path) const {
    return exportPagesToPdf(path, m_pages, effectiveThemeConfig(m_themeId, m_customBackground),
                              m_defaultTemplate, m_pageFormat, m_templateScale);
}

} // namespace finily
