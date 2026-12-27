#pragma once

#include "core/Types.h"
#include "ui/editor/EditorTheme.h"

#include <QColor>
#include <QPointer>
#include <QRect>
#include <QVector>

namespace finily {

class CanvasWidget;

// Los paneles solo ofrecen lo que no está en la barra: los grosores y colores nunca se repiten aquí.

// 2. Borrador: trazo entero o solo lo que toco + qué borra + borrar toda la página.
class EditorEraserPanel : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorEraserPanel(CanvasWidget* canvas, QWidget* parent = nullptr);
    void syncFromCanvas();

signals:
    void clearPageRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;
    void mouseReleaseEvent(QMouseEvent* e) override;

private:
    QRectF targetRect(int idx) const;
    QRectF clearRect() const;
    int zoneAt(const QPointF& pos) const; // 0..3 = qué borra, 4 = toda la página

    QPointer<CanvasWidget> m_canvas;
    std::array<bool, 4> m_targets{};
    int m_hover = -1;
};

// 3. Texto: tamaño, negrita, cursiva y todas las letras escritas en su propio estilo.
class EditorFontList;
class EditorTextPanel : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorTextPanel(CanvasWidget* canvas, QWidget* parent = nullptr);
    void prepareToOpen(); // recientes al día y buscador vacío
    void fitHeight(int maxHeight);
    void syncFromCanvas();
    void applyEditorTheme(bool dark) override;

signals:
    void closeRequested();

private:
    void applyStyle();
    QVector<int> recentFonts() const; // posiciones en bundledFonts()

    QPointer<CanvasWidget> m_canvas;
    EditorSearchField* m_search = nullptr;
    EditorFontList* m_list = nullptr;
    int m_family = 0;
    double m_size = 22.0;
    bool m_bold = false;
    bool m_italic = false;
};

// 4. Figuras: panel lateral con las más usadas y todas las demás, en tarjetas.
class FigureList;
class EditorShapesPanel : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorShapesPanel(CanvasWidget* canvas, QWidget* parent = nullptr);
    void useFigure(int figure);
    void prepareToOpen();
    void syncFromCanvas();
    static int figureOf(const CanvasWidget* canvas); // -1: ninguna de la tabla
    static QString figureName(int figure);
    static QString figureIcon(int figure);
    // Las que más se usan, cada una siempre en su sitio: una nueva entra cuando supera a la menos usada.
    // `figure` sale siempre, aunque no sea de ellas: es la que se está dibujando.
    QVector<int> quickFiguresWith(int figure) const;
    static int figureCount();
    QPointF showFigure(int figure); // la deja a la vista y dice dónde está
    void applyEditorTheme(bool dark) override;

signals:
    void shapeCommitted();
    void quickFiguresChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void applyFamilyVariantToCanvas(int family, int varVal);
    void remember(int figure);
    int leastUsed(const QVariantMap& counts) const;

    QVector<int> m_quick; // sus sitios en la barra

    QPointer<CanvasWidget> m_canvas;
    FigureList* m_list = nullptr;
    EditorIconButton* m_close = nullptr;
    bool m_applying = false;
};

// 8. Fondo de la hoja: una fila de colores, con uno a tu gusto al final, y otra de tramas.
class EditorPaperPanel : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorPaperPanel(CanvasWidget* canvas, QWidget* parent = nullptr);
    void syncFromCanvas();

signals:
    void otherColorRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;
    void mouseReleaseEvent(QMouseEvent* e) override;

private:
    int cellAt(const QPointF& pos) const;

    QPointer<CanvasWidget> m_canvas;
    QColor m_currentBg{"#FFFFFF"};
    BackgroundTemplate m_tpl = BackgroundTemplate::Grid;
    int m_hover = -1;
};

} // namespace finily
