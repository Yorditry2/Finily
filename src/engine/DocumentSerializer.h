#pragma once

#include "core/Types.h"

#include <QColor>
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QSize>
#include <QString>
#include <QVector>

namespace finily {

QString autosavePath();

// PressureCurve <-> JSON [min, max, gamma]. Campo opcional: ausente/ inválido => nullopt.
inline QJsonArray pressureCurveToJson(const PressureCurve& c) {
    return QJsonArray{double(c.minP), double(c.maxP), double(c.gamma)};
}
inline std::optional<PressureCurve> pressureCurveFromJson(const QJsonValue& v) {
    const QJsonArray a = v.toArray();
    if (a.size() != 3)
        return std::nullopt;
    PressureCurve c{float(a[0].toDouble(-1.0)), float(a[1].toDouble(-1.0)),
                    float(a[2].toDouble(-1.0))};
    if (!c.isValid())
        return std::nullopt;
    return c;
}

QJsonObject documentSettings(ShapeKind kind, bool hold, bool guides, bool swap,
                             PressureProfile profile, ThemeId theme,
                             BackgroundTemplate tpl, Viewport viewport,
                             PageFormat pageFormat,
                             double templateScale = 1.0,
                             int coverColorIndex = -1,
                             int coverIconIndex = 0,
                             const QColor& customBackground = {},
                             DocumentKind docKind = DocumentKind::Notebook,
                             const PressureCurve& pressureCurve = {});

QJsonObject serializePage(const PageData& document, bool& valid);

bool serializePagesArray(const QVector<PageData>& pages, QJsonArray& out);
bool writeSerializedDocumentToFile(const QString& path, const QJsonArray& serializedPages,
                                   int currentPage, QJsonObject root, bool newFile = false);

bool serializeDocumentToFile(const QString& path, const QVector<PageData>& pages,
                             int currentPage, QJsonObject root, bool newFile = false);

QJsonObject loadDocumentFromFile(const QString& path);

PageData deserializePage(const QJsonObject& root,
                         QHash<QString, QVector<ImageItem>>& pdfSources);

// Renderiza una miniatura real de cualquier PageData (2x HiDPI).
QImage renderPageThumbnail(const PageData& page, ThemeId themeId,
                           BackgroundTemplate fallbackTpl, PageFormat pageFormat,
                           const QSize& size, double templateScale = 1.0,
                           const QColor& customBackground = {});

struct NotebookFileMeta {
    ThemeId themeId = ThemeId::DarkBoard;
    BackgroundTemplate tpl = BackgroundTemplate::Dots;
    PageFormat pageFormat = PageFormat::Infinite;
    double templateScale = 1.0;
    int coverColorIndex = -1;
    int coverIconIndex = 0;
    QColor customBackground;
    DocumentKind kind = DocumentKind::Notebook;
    bool found = false;
};

NotebookFileMeta readNotebookMetadata(const QString& path);

// Caché en disco de miniaturas de portada para la Biblioteca (HomeScreen).
QString coverThumbnailPath(const QString& notebookPath);
void saveCoverThumbnail(const QString& notebookPath, const QImage& thumbnail);
void updateCoverThumbnailForPages(const QString& notebookPath, const QVector<PageData>& pages,
                                  ThemeId themeId, BackgroundTemplate fallbackTpl,
                                  PageFormat pageFormat, double templateScale = 1.0,
                                  const QColor& customBackground = {});
void moveCoverThumbnail(const QString& oldNotebookPath, const QString& newNotebookPath);
void removeCoverThumbnail(const QString& notebookPath);
QImage loadOrGenerateCoverThumbnail(const QString& notebookPath, const QDateTime& notebookModified);

} // namespace finily
