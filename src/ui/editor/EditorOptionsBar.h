#pragma once

#include "ui/CanvasWidget.h"
#include "ui/editor/EditorBar.h"

#include <QPointer>

#include <array>

namespace finily {

class EditorShapesPanel;

// Un ajuste que se arrastra en una ventanita: los tres tamaños y, con la barra de pie, todos los deslizadores.
struct EditorSliderSpec {
    bool wedge = true; // pista de grosor; si no, de opacidad
    double value = 0.0; // de 0 a 1
    std::function<void(double value, bool finished)> set;
};

// La barra larga: todo lo de la herramienta que se está usando o, si hay algo elegido, todo lo de eso.
class EditorOptionsBar : public EditorBar {
    Q_OBJECT

public:
    static constexpr int kCaseMax = 7;

    EditorOptionsBar(CanvasWidget* canvas, EditorShapesPanel* shapes, QWidget* parent = nullptr);
    ~EditorOptionsBar() override;

    void applyEditorTheme(bool dark) override;
    void syncFromCanvas(ToolbarDockMode side);
    void setToolButton(bool shown); // con la barra de arriba escondida, desde aquí se cambia de herramienta
    void showSliding(); // a medio arrastrar un deslizador
    ToolType tool() const { return m_tool; }
    void usePen(int index);
    void addPen(const InkPreset& preset);
    const QVector<InkPreset>& penCase(bool marker) const { return m_case[marker]; }
    int penInUse(bool marker) const { return m_using[marker]; }
    // Lo que se está usando, para colgar de ahí su ventanita.
    QRect widthRect() const { return itemRect(m_widthKey); }
    QRect colorRect() const { return itemRect(QStringLiteral("color-on")); }

signals:
    void message(const QString& text);
    void stepMarked();
    void popoversShouldClose();
    void colorRequested(ToolType tool, const QRect& anchor);
    void selectionColorRequested(const QRect& anchor);
    void sliderRequested(const EditorSliderSpec& spec, const QRect& anchor);
    void newPenRequested(const QRect& anchor);
    void eraserPanelRequested(const QRect& anchor);
    void handwritingPanelRequested(const QRect& anchor);
    void figuresRequested();
    void fontsRequested(const QRect& anchor);
    void menuRequested(const QRect& anchor, const QVector<EditorDropdownItem>& items, const std::function<void(int)>& picked);
    void elementSaved();
    void toolsRequested(const QRect& anchor);

protected:
    QVector<Item> build(bool roomy) override;

private:
    using Items = QVector<Item>;
    void addGroup(Items& to, Items group) const; // con su rayita delante

    Items toolItems(bool roomy);
    bool m_toolButton = false;
    // Según la herramienta
    Items penItems(bool roomy);
    Items widthDots();
    Items eraserItems(bool roomy);
    Items fillItems(bool roomy);
    Items shapeItems(bool roomy);
    Items laserItems();
    Items pointItems(bool roomy);
    Items textItems(bool roomy, bool formula); // también mientras se escribe
    // Según lo elegido
    Items selectionItems(bool roomy);
    Items shapeSelection(bool roomy, const SelectionStyle& style);
    Items imageSelection(bool roomy);
    Items formulaSelection(bool roomy);
    Items noteItems();
    Item typed(EditorLineEdit* field, qreal length, const QString& text);
    Items circleItems(int variant);
    Items variantItems(ShapeFamily family, int variant);

    // Piezas que se repiten
    Item slider(const QString& key, const QString& tip, bool roomy, bool wedge, double value, std::function<void(double, bool)> set);
    Item widthSlider(bool roomy, bool broad, double width, std::function<void(double, bool)> set);
    Item glyph(const QString& key, const QString& tip, bool on, std::function<void()> tap,
               std::function<void(QPainter&, const QRectF&, const QColor&)> paint);
    Items patterns(std::optional<LinePattern> now);
    Items endings(const SelectionStyle& style);
    Items shades(std::optional<ShadePattern> now, std::function<void(ShadePattern)> pick);
    Items colors(ToolType palette, const QColor& now, std::function<void(int, const QColor&)> pick,
                 std::function<void(const QRect&)> change);
    Items selectionColors(const QColor& now);
    Items toolColors();
    Item swatch(const QColor& color, bool on, int index);
    Item trash();
    void setSelection(const SelectionStyle& style, bool live = false);
    void pickTextSize(double size);

    void loadCase();
    void saveCase() const;
    QTimer* m_saveCase = nullptr; // al arrastrar un deslizador cambia muchas veces: se guarda al parar
    void rememberPen(); // lo que se cambia en la barra se lo queda el lápiz que se está usando
    void penMenu(int index, const QRect& anchor);

    QPointer<CanvasWidget> m_canvas;
    EditorShapesPanel* m_shapes;
    ToolType m_tool = ToolType::Select;
    QString m_widthKey;
    std::array<QVector<InkPreset>, 2> m_case; // lápices y resaltadores
    std::array<int, 2> m_using{0, 0};
    std::array<QVariantAnimation*, 2> m_liftAnim{}; // el que sube y el que baja
    std::array<int, 2> m_lifting{-1, -1};
    void liftPen(int from, int to);

    EditorLineEdit* m_size = nullptr;     // tamaño de la letra
    EditorLineEdit* m_function = nullptr; // f(x) de unos ejes
    EditorLineEdit* m_label = nullptr;    // lo que pone en un ángulo o en una cota
};

} // namespace finily
