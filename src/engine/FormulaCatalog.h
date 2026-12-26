#pragma once

#include <QColor>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

namespace finily {

// Una entrada del panel Fórmulas: o bien una fórmula LaTeX editable, o una ficha
// vectorial reutilizada de StickerLibrary (templateId no vacío).
struct FormulaEntry {
    QString id;
    QString courseId;
    QString topic;
    QString name;
    QString latex;      // LaTeX editable (vacío si es ficha vectorial)
    QString templateId; // ID en StickerLibrary (vacío si es fórmula LaTeX)
    QStringList keywords;
    bool wide = false;  // ocupa 2 columnas (.fo.an en v6)
};

struct FormulaCourse {
    QString id;
    QString name;
    QString badge;
    QColor color;
};

// Los cursos, en orden fijo.
const QVector<FormulaCourse>& allFormulaCourses();

// Las fórmulas de los cursos y las fichas de Geometría y Física (dibujos de StickerLibrary).
QVector<FormulaEntry> allFormulaEntries();

// Dibujos para insertar como imagen, por paquete.
QVector<QPair<QString, QVector<FormulaEntry>>> drawingPacks();

// Entradas de un curso concreto, agrupadas por tema en orden.
QVector<QPair<QString, QVector<FormulaEntry>>> formulaTopicsForCourse(const QString& courseId);

// Recuento real de entradas de un curso.
int formulaCountForCourse(const QString& courseId);

// Búsqueda sin distinguir tildes ni mayúsculas en todos los cursos, agrupada por curso.
QVector<QPair<FormulaCourse, QVector<FormulaEntry>>> searchFormulaEntries(const QString& query);

// Busca una entrada por su ID estable (para «Usadas hace poco»).
bool formulaMatches(const FormulaEntry& entry, const QString& query);

std::optional<FormulaEntry> findFormulaEntry(const QString& id);

} // namespace finily
