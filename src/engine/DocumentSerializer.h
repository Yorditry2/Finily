#pragma once

#include "core/Types.h"

#include <QColor>
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QSet>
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
                             const PressureCurve& pressureCurve = {},
                             const QString& coverDesign = {});

QJsonObject serializePage(const PageData& document, bool& valid);

// Texto JSON de todas las páginas, listo para escribirse en uno o varios archivos.
struct SerializedPages {
    QByteArray json;
    int count = 0;
    QSet<int> userTemplates; // las hojas propias que piden las páginas
};
bool serializePages(const QVector<PageData>& pages, SerializedPages& out);
bool writeSerializedDocumentToFile(const QString& path, const SerializedPages& pages,
                                   int currentPage, QJsonObject root, bool newFile = false);

bool serializeDocumentToFile(const QString& path, const QVector<PageData>& pages,
                             int currentPage, QJsonObject root, bool newFile = false);

QJsonObject loadDocumentFromFile(const QString& path, QString* outError = nullptr);

// Imágenes de cada página ya descomprimidas (varias a la vez), en el orden de su arreglo "images".
struct DecodedImage {
    QImage image;
    QByteArray png; // bytes originales, para no recodificarla al guardar
};
QVector<QVector<DecodedImage>> decodePageImages(const QJsonArray& pages);
PageData deserializePage(const QJsonObject& root,
                         const QVector<DecodedImage>& decodedImages = {});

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
    QString coverDesign;
    QColor customBackground;
    DocumentKind kind = DocumentKind::Notebook;
    bool found = false;
};

NotebookFileMeta readNotebookMetadata(const QString& path);

// Caché en disco de miniaturas de portada para la Biblioteca (HomeScreen).
// Todas las funciones de portada esperan antes a las que estén en segundo plano: nadie ve ni mueve una a medias.
QString coverThumbnailPath(const QString& notebookPath);
QSize coverThumbSize(PageFormat format, const PageData& page);
void saveCoverThumbnail(const QString& notebookPath, const QImage& thumbnail);
void updateCoverThumbnailForPages(const QString& notebookPath, const QVector<PageData>& pages,
                                  ThemeId themeId, BackgroundTemplate fallbackTpl,
                                  PageFormat pageFormat, double templateScale = 1.0,
                                  const QColor& customBackground = {});
// Dibuja y guarda la portada en otro hilo, en orden; si llega otra del mismo cuaderno, la vieja se descarta.
void queueCoverThumbnail(const QString& notebookPath, PageData firstPage, ThemeId themeId,
                         BackgroundTemplate fallbackTpl, PageFormat pageFormat,
                         double templateScale = 1.0, const QColor& customBackground = {});
// El cuaderno cambió pero su portada no: la da por vigente sin volver a dibujarla.
void queueCoverThumbnailStillValid(const QString& notebookPath);
void waitForCoverThumbnails();
void moveCoverThumbnail(const QString& oldNotebookPath, const QString& newNotebookPath);
void removeCoverThumbnail(const QString& notebookPath);
QImage loadOrGenerateCoverThumbnail(const QString& notebookPath, const QDateTime& notebookModified);

// Las hojas de tableta (0.6.3) no las conoce un Finily anterior: verá una Legal, donde cabe todo lo
// escrito, en vez de una pizarra sin fin. La de verdad va aparte, en «pageFormatExact».
PageFormat olderPageFormat(PageFormat format);
PageFormat storedPageFormat(const QJsonObject& root);

} // namespace finily
