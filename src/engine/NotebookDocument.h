#pragma once

#include <algorithm>

#include "core/Types.h"

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QSize>
#include <QString>
#include <QVector>

#include <cstdint>
#include <functional>
#include <future>
#include <optional>

namespace finily {

class NotebookDocument {
public:
    struct DocumentToolSettings {
        ShapeKind shapeKind = ShapeKind::Triangle;
        bool holdToShapeEnabled = true;
        bool smartGuidesEnabled = true;
        bool swapPenButtons = false;
        PressureProfile pressureProfile = PressureProfile::Light;
        PressureCurve pressureCurve; // solo si pressureProfile == Custom
    };

    struct HistoryRestoreResult {
        bool applied = false;
        bool structureChanged = false;
        int pageIndex = 0;
    };

    struct AutosaveJob {
        QString autosaveFile;
        QString notebookFile;
        bool writeNotebook = false;
        bool saveCoverThumb = false;
        bool deferCoverThumb = false;
        bool coverStillValid = false; // la primera página no cambió desde la última portada
        uint64_t revision = 0;
        uint64_t sessionEpoch = 0;
        bool sessionDirty = false;
        QVector<PageData> pages;
        int currentPage = 0;
        QJsonObject settings;
        QImage coverThumb;
        ThemeId themeId = ThemeId::DarkBoard;
        BackgroundTemplate defaultTemplate = BackgroundTemplate::Dots;
        PageFormat pageFormat = PageFormat::Infinite;
        double templateScale = 1.0;
        QColor customBackground;
    };

    NotebookDocument();

    PageData& currentPage() { return m_pages[m_currentPageIndex]; }
    const PageData& currentPage() const { return m_pages[m_currentPageIndex]; }

    QVector<Stroke>& strokes() { return currentPage().strokes; }
    const QVector<Stroke>& strokes() const { return currentPage().strokes; }

    QVector<ShapeItem>& shapes() { return currentPage().shapes; }
    const QVector<ShapeItem>& shapes() const { return currentPage().shapes; }

    QVector<ImageItem>& images() { return currentPage().images; }
    const QVector<ImageItem>& images() const { return currentPage().images; }

    QVector<TextItem>& texts() { return currentPage().texts; }
    const QVector<TextItem>& texts() const { return currentPage().texts; }

    QVector<NoteAnchor>& noteAnchors() { return currentPage().noteAnchors; }
    const QVector<NoteAnchor>& noteAnchors() const { return currentPage().noteAnchors; }

    Viewport& viewport() { return currentPage().viewport; }
    const Viewport& viewport() const { return currentPage().viewport; }

    const PageData& page(int index) const { return m_pages.at(index); }
    PageData& mutablePage(int index) { return m_pages[index]; }
    const QVector<PageData>& pages() const { return m_pages; }
    int pageIndexById(const QString& pageId) const {
        if (pageId.isEmpty())
            return -1;
        for (int i = 0; i < m_pages.size(); ++i) {
            if (m_pages.at(i).id == pageId)
                return i;
        }
        return -1;
    }
    // Páginas con PDF vuelven al encuadre por defecto: se ajustan al abrirlas, sin heredar zooms viejos.
    void resetPdfPageViewports() {
        for (auto& page : m_pages)
            if (std::any_of(page.images.cbegin(), page.images.cend(),
                            [](const ImageItem& image) { return image.isPdfPage; }))
                page.viewport = {};
    }
    int pageCount() const { return std::max(1, int(m_pages.size())); }
    int currentPageIndex() const { return m_currentPageIndex; }

    DocumentSnapshot currentSnapshot() const;
    void restoreSnapshot(const DocumentSnapshot& snapshot);

    ThemeId themeId() const { return m_themeId; }
    void setThemeId(ThemeId themeId);

    const QColor& customBackground() const { return m_customBackground; }
    void setCustomBackground(const QColor& color);

    BackgroundTemplate defaultTemplate() const { return m_defaultTemplate; }
    BackgroundTemplate pageTemplate(int index) const;
    BackgroundTemplate currentTemplate() const;
    bool setBackgroundTemplate(BackgroundTemplate tpl);
    bool setCurrentPageStyle(const QColor& color, BackgroundTemplate tpl);
    void clearPageStyleOverrides();

    PageFormat pageFormat() const { return m_pageFormat; }
    void setPageFormat(PageFormat format);

    DocumentKind documentKind() const { return m_documentKind; }

    double templateScale() const { return m_templateScale; }
    void setTemplateScale(double scale);

    CoverStyle coverStyle() const { return m_cover; }
    void setCoverStyle(CoverStyle cover);

    QString filePath() const { return m_filePath; }
    void setFilePath(const QString& path) { m_filePath = path; }

    bool isDirty() const { return m_revision != m_savedRevision; }
    bool isCoverThumbDirty() const { return m_coverThumbDirty; }
    uint64_t revision() const { return m_revision; }
    uint64_t sessionEpoch() const { return m_sessionEpoch; }
    void markDirty() {
        ++m_revision;
        if (m_currentPageIndex == 0)
            m_coverThumbDirty = true;
    }
    void markSaved(uint64_t rev);
    void markCoverThumbSaved(uint64_t rev);

    bool currentPageHasContent() const;
    bool hasAnyContent() const;
    bool hasUnsavedChanges() const;
    int pdfPageCount() const;
    int documentPdfPageCount() const;

    bool goToPage(int index);
    bool insertPages(int index, const QVector<PageData>& pages);
    QString pageTitle(int index) const;
    bool setPageTitle(int index, const QString& title);
    bool pageMarked(int index) const;
    bool setPageMarked(int index, bool marked);
    bool movePages(QVector<int> indices, int destination);
    bool duplicatePages(QVector<int> indices);
    QVector<PageData> copyPages(QVector<int> indices) const;
    bool deletePages(QVector<int> indices, const Viewport& blankFallbackViewport = {});
    int insertPdfPages(const QVector<ImageItem>& imported, bool replaceBlankIfEligible = true);
    bool clearCurrentPage();
    void resetNew(const Viewport& initialViewport = {});
    void configureBlank(ThemeId theme, BackgroundTemplate tpl, PageFormat format,
                        double templateScale, CoverStyle cover,
                        const Viewport& initialViewport = {},
                        const QColor& customBackground = {});

    bool canUndo() const { return !m_undoStack.isEmpty(); }
    bool canRedo() const { return !m_redoStack.isEmpty(); }
    void pushUndoSnapshot(const DocumentSnapshot& before);
    void appendStrokeWithUndo(Stroke stroke);
    void pushPageHistory();
    HistoryRestoreResult undo();
    HistoryRestoreResult redo();

    bool createNotebook(const QString& path, ThemeId theme, BackgroundTemplate tpl,
                        PageFormat format, const Viewport& initialViewport,
                        const DocumentToolSettings& toolSettings,
                        double templateScale = 1.0, CoverStyle cover = {},
                        const QColor& customBackground = {},
                        DocumentKind kind = DocumentKind::Notebook);
    bool saveToFile(const QString& path, const DocumentToolSettings& toolSettings,
                    bool newFile = false);
    bool loadFromFile(const QString& path, DocumentToolSettings* outToolSettings = nullptr,
                      bool isAutosaveRestore = false, QString* outError = nullptr);
    bool loadAutosave(DocumentToolSettings* outToolSettings = nullptr);

    AutosaveJob prepareAutosave(const DocumentToolSettings& toolSettings,
                                const std::optional<DocumentSnapshot>& currentPageOverride = std::nullopt,
                                bool renderCoverThumb = true,
                                bool deferCoverRender = false,
                                bool forceNotebook = false) const;
    static bool executeAutosaveJob(AutosaveJob job);

    NotebookSession exportSession() const;
    // Como exportSession, pero se lleva también el historial: el documento se va a cambiar por otro.
    NotebookSession leaveSession();
    // Si la sesión trae historial se lo queda (la sesión se queda sin él).
    void importSession(const NotebookSession& session);

    QImage pageThumbnail(int index, const QSize& size, double templateScale = 1.0) const;
    bool exportToPdf(const QString& path) const;

private:
    struct HistoryEntry {
        int pageIndex = 0;
        DocumentSnapshot content;
        QVector<PageData> pages;
        bool isStrokeAppend = false;
        QString appendedStrokeId;
        std::optional<Stroke> deltaStroke;
        qint64 estimatedBytes = 0;
    };

    struct History {
        QVector<HistoryEntry> undo;
        QVector<HistoryEntry> redo;
        qint64 undoBytes = 0;
    };

    qint64 entryBytes(const HistoryEntry& entry, const DocumentSnapshot* current) const;
    void settleNewestUndo(const DocumentSnapshot* current = nullptr);
    void enforceUndoBudget();
    HistoryRestoreResult restoreHistoryEntry(QVector<HistoryEntry>& source,
                                             QVector<HistoryEntry>& destination);
    void ensureValidState();

    QVector<PageData> m_pages;
    int m_currentPageIndex = 0;
    QVector<HistoryEntry> m_undoStack;
    QVector<HistoryEntry> m_redoStack;
    qint64 m_undoTotalBytes = 0;
    QString m_filePath;
    uint64_t m_revision = 0;
    uint64_t m_savedRevision = 0;
    uint64_t m_sessionEpoch = 1;
    bool m_coverThumbDirty = true;
    ThemeId m_themeId = ThemeId::DarkBoard;
    BackgroundTemplate m_defaultTemplate = BackgroundTemplate::Dots;
    PageFormat m_pageFormat = PageFormat::Infinite;
    double m_templateScale = 1.0;
    CoverStyle m_cover;
    QColor m_customBackground;
    DocumentKind m_documentKind = DocumentKind::Notebook;
};

// Guardado en segundo plano. Solo hay uno en marcha: quien quiera guardar o cambiar de documento
// llama antes a finish(), así que un guardado viejo nunca pisa a uno nuevo.
class BackgroundSave {
public:
    struct Result {
        bool ok = false;
        bool wroteNotebook = false;
        bool requested = false; // lo pidió el usuario (no es el autoguardado)
        bool current = false;   // el documento abierto sigue siendo el que se guardó
    };

    BackgroundSave() = default;
    ~BackgroundSave();
    BackgroundSave(const BackgroundSave&) = delete;
    BackgroundSave& operator=(const BackgroundSave&) = delete;

    bool isRunning() const; // el disco sigue trabajando
    // onDone se llama desde el otro hilo con el número de este guardado, para pasárselo a finish().
    void start(NotebookDocument::AutosaveJob job, bool requested, std::function<void(quint64)> onDone = {});
    // Espera lo pendiente y anota en el documento lo que llegó al disco. Con número, solo si sigue siendo ese.
    std::optional<Result> finish(NotebookDocument& doc, quint64 id = 0);
    static Result apply(NotebookDocument& doc, const NotebookDocument::AutosaveJob& job, bool requested, bool ok);

private:
    std::future<bool> m_future;
    NotebookDocument::AutosaveJob m_job; // sin páginas: solo lo necesario para anotar el resultado
    bool m_requested = false;
    quint64 m_id = 0;
};

} // namespace finily
