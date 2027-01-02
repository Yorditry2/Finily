#pragma once

#include "ui/editor/EditorTheme.h"

#include <QColor>
#include <QHash>
#include <QPixmap>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>

class QVariantAnimation;

namespace finily {

// Botón de pastilla de las hojas y del visor de páginas: Cancelar, Guardar, Listo, Seleccionar.
class EditorPillButton : public QWidget {
    Q_OBJECT

public:
    explicit EditorPillButton(const QString& text, bool accent = false, QWidget* parent = nullptr);

    void setText(const QString& text);
    void setActive(bool active); // apagado: se ve tenue y no responde
    bool isActive() const { return m_active; }
    void setDanger(bool danger) { m_danger = danger; update(); }
    void applyEditorTheme(bool dark);
    QSize sizeHint() const override;

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void tabletEvent(QTabletEvent* e) override;

private:
    QString m_text;
    bool m_accent = false;
    bool m_danger = false;
    bool m_active = true;
    bool m_hovered = false;
    bool m_pressed = false;
    EditorPalette m_pal;
};

// Una fila de un formulario. Las seguidas del mismo tipo de grupo comparten tarjeta con separadores finos.
struct EditorFormRow {
    enum Kind { Title, Note, Gap, Check, Switch, Link, Segments, Info, Key, Action, Field, Tiles, Picture, Slider, Photo, Numbers, Swatches, Pick };
    Kind kind = Title;
    QString id = {};
    QString text = {};
    QString value = {};         // texto gris a la derecha o tecla (Key)
    bool on = false;       // Check elegido, Switch encendido, Action que elimina, Key esperando la tecla, Link desplegado o Picture que se arrastra
    bool enabled = true;
    QStringList options = {}; // Segments y Tiles
    int index = 0;         // lo elegido en Segments y Tiles
    int columns = 4;       // Tiles: por línea
    qreal height = 0.0;    // Tiles (cada casilla) y Picture; 0, el de siempre
    bool half = false;     // Key: a media línea, junto a la siguiente
    // Tiles: qué se ve en cada casilla (entera, si su opción no lleva nombre); Picture: un solo dibujo a todo el ancho. `value` de Field es lo escrito y `hint`, lo que se lee vacío.
    std::function<void(QPainter&, const QRectF&, int, const EditorPalette&)> tile = {};
    QString hint = {};
    // Numbers: un cuadrito por cada opción, con el elegido en azul (`index`, o -1). Swatches: lo mismo, pero cada uno lo pinta `tile`.
    // Pick: su valor se cambia en un menú (el de `options`, si las tiene). Link con `tile`: un dibujito junto al valor.
    QPixmap picture = {}; // Photo: la elegida (con `on`), que se cambia tocándola o se quita
    double min = 0.0, max = 100.0, step = 1.0; // Slider: `index` es su valor y `value`, lo que se lee a la derecha
};

// Lista de filas estilo iOS pintada de una vez; solo los segmentados, deslizadores y campos son controles aparte.
class EditorForm : public EditorScrollView {
    Q_OBJECT

public:
    enum class DragPhase { Begin, Move, End };

    explicit EditorForm(QWidget* parent = nullptr);

    void setRows(const QVector<EditorFormRow>& rows, bool keepScroll = true);
    void applyEditorTheme(bool dark) override;
    QRectF rowRect(const QString& id) const; // en coordenadas del contenido
    QRectF tileRect(const QString& id, int tile) const; // una casilla de Tiles

signals:
    void pictureDragged(const QString& id, const QPointF& at, DragPhase phase); // Picture con `on`; en coordenadas del dibujo
    void tapped(const QString& id);                 // Check, Link, Key, Action y Pick
    void toggled(const QString& id, bool on);       // Switch
    void segmentPicked(const QString& id, int index); // Segments, Tiles, Numbers, Swatches y Photo (0 elegir, 1 quitar)
    void slid(const QString& id, double value);          // Slider, mientras se mueve
    void edited(const QString& id, const QString& text); // Field, a cada letra
    void editDone(const QString& id);                    // Field, al salir o con Intro

protected:
    void paintContent(QPainter& p, const QRectF& visible) override;
    int itemAt(const QPointF& pos) const override;
    void itemTapped(int index) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    static bool inCard(EditorFormRow::Kind kind);
    void relayout();
    void placeControls();
    QRectF tileRect(int row, int tile) const;
    QRectF numberRect(int row, int number) const;
    QRectF photoRect(int row, int part) const; // 0 elegir o miniatura, 1 quitar
    void paintTiles(QPainter& p, int row);
    qreal segmentsWidth(const EditorFormRow& row, qreal rowWidth) const;

    QVector<EditorFormRow> m_rows;
    QString m_dragId; // dibujo que se está arrastrando
    QVector<QRectF> m_rects;
    QHash<QString, EditorSegControl*> m_segs;
    QHash<QString, EditorLineEdit*> m_fields;
    QHash<QString, EditorSlider*> m_sliders;
    QString m_flipId; // interruptor que se está moviendo
    qreal m_flip = 1.0;
    QVariantAnimation* m_flipAnim = nullptr;
};

// Hoja centrada con Cancelar / título / acción. Tapa el editor con un velo; tocar fuera la cierra.
class EditorSheet : public QWidget {
    Q_OBJECT

public:
    EditorSheet(const QSize& size, const QString& title, const QString& action, bool cancel, QWidget* parent);

    void openSheet();
    void closeSheet();
    void setImeBottomInset(int px);
    virtual void applyEditorTheme(bool dark);
    EditorGlassCard* card() const { return m_card; }

signals:
    void closed();
    void accepted();

protected:
    virtual void layoutBody(const QRect& body) = 0; // zona bajo la cabecera, en coordenadas de la tarjeta
    void setSheetTitle(const QString& title);
    void setTitleCenter(int x);

    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;

    static constexpr int kHeader = 62;
    EditorPalette m_pal;
    bool m_dark = false;
    EditorGlassCard* m_card = nullptr;
    EditorPillButton* m_cancelBtn = nullptr;
    EditorPillButton* m_actionBtn = nullptr;

private:
    void layoutCard();

    QSize m_size;
    int m_imeBottomPx = 0;
    bool m_pressOutside = false;
    qreal m_veil = 1.0;
};

} // namespace finily
