#pragma once

#include "core/Utils.h"
#include "core/Types.h"
#include "ui/DesignTokens.h"

#include <QColor>
#include <QEasingCurve>
#include <QFont>
#include <QImage>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QPoint>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

class QPainter;
class QTabletEvent;
class QVariantAnimation;

namespace finily {

// Los tokens de siempre (DesignTokens.h) con los nombres que usa el editor.
struct EditorPalette {
    QColor bg;           // la mesa, alrededor de la hoja
    QColor surfaceSolid; // barras, menús y ventanas
    QColor fixedBarSurface() const { return surfaceSolid.lightness() > 220 ? QColor("#F7F7F9") : surfaceSolid; }
    QColor panel;        // lo mismo, en los paneles
    QColor subtle;       // grupos, campos y botones dentro
    QColor grouped;      // panel lateral lleno de tarjetas
    QColor card;         // esas tarjetas
    QColor border;       // borde de lo que flota
    QColor borderSoft;
    QColor checkOff;     // borde de casilla desmarcada
    QColor text;
    QColor text2;        // texto secundario
    QColor muted;
    QColor icon;
    QColor hover;        // al pasar por encima
    QColor fill1;        // lo mismo, como fondo de una pista
    QColor fill2;        // lo elegido
    QColor sep;          // separadores finos
    QColor segThumb;     // pastilla del segmentado
    QColor accent;
    QColor accentFg;
    QColor accentText;   // el acento escrito sobre un panel
    QColor danger;
    QColor unsavedAmber; // cambios sin guardar
    QColor selectionBlue;// interruptores encendidos y lo marcado
    QColor veil;         // velo detrás de una ventana
};

EditorPalette editorPaletteFor(bool dark);

// Ajustes también se abre en Inicio: mientras viva, lo que se vista toma los colores de allí.
class HomeLook {
public:
    explicit HomeLook(bool on);
    ~HomeLook();
    Q_DISABLE_COPY_MOVE(HomeLook)

private:
    bool m_before;
};
QFont editorFont(qreal px, int weight = QFont::Normal);
QFont editorTabularFont(qreal px, int weight = QFont::Normal);
QColor resolveAdaptableInkColor(const QColor& stored, bool sheetDark);

// Color de tinta que siempre se distingue sobre el panel (negro en oscuro, blanco en claro).
QColor inkOnPanel(const QColor& ink, const EditorPalette& pal);
// Texto en minúsculas y sin tildes, para buscar.
QString editorSearchKey(const QString& text);

struct EditorDropdownItem {
    int id = 0;
    QString label;
    QString shortcut;
    QString iconName;
    QString iconPack = QStringLiteral("ui");
    bool separatorBefore = false;
    bool danger = false;
    bool checked = false;
    bool enabled = true;
};

using DropdownRequestFn = std::function<void(
    QWidget* anchor,
    const QVector<EditorDropdownItem>& items,
    std::function<void(int)> onPicked)>;

// Utilidades compartidas de pintado QPainter (inmunes al tema del sistema).
void paintEditorSwatch(QPainter& p, const QRectF& circleRect, const QColor& color,
                       bool active, const EditorPalette& pal);
// Flechita de «se abre un menú», del grosor de la maqueta.
void paintMenuChevron(QPainter& p, const QPointF& center, qreal size, const QColor& color);

void paintLineEndingGlyph(QPainter& p, const QRectF& box, int endingVariant, const QColor& color);
// Muestra real del trazo del pincel con la fuerza elegida.
void paintPenBrushSample(QPainter& p, const QRectF& box, int tipId, qreal mm, const QColor& color,
                         double pressureSensitivity);
void paintEditorKnob(QPainter& p, const QPointF& center, qreal radius); // bola blanca de los deslizadores

// Superficie flotante / panel / cápsula pintada con QPainter (Wayland + Wacom safe).
class EditorGlassCard : public QWidget {
    Q_OBJECT

public:
    explicit EditorGlassCard(QWidget* parent = nullptr);

    void setCornerRadius(qreal radius);
    void setGrouped(bool grouped) { m_grouped = grouped; } // fondo para tarjetas
    qreal cornerRadius() const { return m_radius; }
    QColor floorColor() const { return m_grouped ? m_pal.grouped : m_pal.panel; }

    void setDark(bool dark);
    bool isDark() const { return m_dark; }
    const EditorPalette& palette() const { return m_pal; }

    virtual void applyEditorTheme(bool dark);

    // Oculta (no virtual) la de QWidget: algo cambió y lo guardado por paintKept ya no vale.
    void update() {
        m_face = {};
        QWidget::update();
    }

protected:
    // Para lo que flota sobre la hoja: al moverse la hoja se repinta con ella, pero casi nunca cambia.
    // Todo lo que se dibuje aquí tiene que avisar con update().
    template <typename Paint>
    void paintKept(qreal opacity, Paint paint) {
        if (!tabletUi()) { // el PC dibuja siempre de nuevo
            m_face = {};
            if (opacity >= 1.0) {
                QPainter p(this);
                paint(p);
                return;
            }
        }
        const qreal dpr = devicePixelRatioF();
        const QSize pixels = (QSizeF(size()) * dpr).toSize();
        if (m_face.size() != pixels || m_face.devicePixelRatio() != dpr) {
            m_face = QPixmap(pixels);
            m_face.setDevicePixelRatio(dpr);
            m_face.fill(Qt::transparent);
            QPainter p(&m_face);
            paint(p);
        }
        QPainter p(this);
        p.setOpacity(opacity);
        p.drawPixmap(0, 0, m_face);
    }

    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;
    void paintCard(QPainter& p) const;

    EditorPalette m_pal;
    bool m_dark = false;
    qreal m_radius = tokens::radius::Panel;
    bool m_grouped = false;

private:
    QPixmap m_face;
};

// QLineEdit que consume atajos de una sola tecla mientras tiene el foco.
class EditorLineEdit : public QLineEdit {
    Q_OBJECT

public:
    explicit EditorLineEdit(QWidget* parent = nullptr);
    void applyEditorTheme(bool dark);

protected:
    bool event(QEvent* e) override;
};

// Buscador de los paneles: lupa, texto y una × para limpiar.
class EditorSearchField : public EditorLineEdit {
    Q_OBJECT

public:
    explicit EditorSearchField(const QString& placeholder, QWidget* parent = nullptr);
    void applySearchTheme(bool dark);
    // Sitio y tamaño de la lupa (0: sin lupa) y curva del borde.
    void setLook(qreal iconX, qreal iconSize, int radius);
    void setSolid(bool solid); // sobre el fondo de la pantalla, no sobre un panel

signals:
    void escapePressed();

protected:
    void paintEvent(QPaintEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;

private:
    QRectF clearRect() const;
    EditorPalette m_pal;
    qreal m_iconX = 14.0, m_iconSize = 16.0;
    int m_radius = 14;
    bool m_solid = false;
    bool m_dark = false;
};

// Botón de icono estilizado con QPainter (34x34 por defecto).
class EditorIconButton : public QWidget {
    Q_OBJECT

public:
    explicit EditorIconButton(const QString& iconName = {},
                              const QString& iconPack = QStringLiteral("ui"),
                              QWidget* parent = nullptr);

    void setIcon(const QString& name, const QString& pack = QStringLiteral("ui"));
    void setActive(bool active);
    void setDanger(bool danger);
    void setIconSizePx(qreal px);
    void setRound(bool round); // siempre con su círculo gris, no solo al pasar
    void applyEditorTheme(bool dark);

    bool isActive() const { return m_active; }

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
    QString m_iconName;
    QString m_iconPack = QStringLiteral("ui");
    bool m_active = false;
    bool m_hovered = false;
    bool m_pressed = false;
    bool m_danger = false;
    bool m_enabled = true;
    bool m_round = false;
    qreal m_iconPx = 17.0;
    bool m_dark = false;
    EditorPalette m_pal;
};

// Segmentado (.seg) de N opciones con botón activo elevado.
class EditorSegControl : public QWidget {
    Q_OBJECT

public:
    explicit EditorSegControl(QWidget* parent = nullptr);

    void setOptions(const QStringList& labels);
    void setStrong(bool strong) { m_strong = strong; } // fondo más marcado, fuera de un panel
    void setLabels(const QStringList& labels); // mismo número de opciones, otro texto
    void setCurrentIndex(int index);
    int currentIndex() const { return m_current; }
    void applyEditorTheme(bool dark);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void currentIndexChanged(int index);

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void tabletEvent(QTabletEvent* e) override;

private:
    int indexAt(const QPointF& pos) const;

    QStringList m_labels;
    int m_current = 0;
    qreal m_animPos = 0.0;
    QVariantAnimation* m_anim = nullptr;
    int m_hovered = -1;
    bool m_strong = false;
    bool m_dark = false;
    EditorPalette m_pal;
};

// Botón con texto de las cápsulas, con ícono o punto de color si hace falta.
class EditorChipButton : public QWidget {
    Q_OBJECT

public:
    explicit EditorChipButton(const QString& text = {}, QWidget* parent = nullptr);

    void setText(const QString& text);
    QString text() const { return m_text; }
    void setChecked(bool checked);
    bool isChecked() const { return m_checked; }
    void setCheckable(bool checkable) { m_checkable = checkable; }
    void setIcon(const QString& name, const QString& pack = QStringLiteral("ui"));
    void setDanger(bool danger);
    void applyEditorTheme(bool dark);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void clicked();
    void toggled(bool checked);

protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void tabletEvent(QTabletEvent* e) override;

private:
    QString m_text;
    QString m_iconName;
    QString m_iconPack = QStringLiteral("ui");
    bool m_checked = false;
    bool m_checkable = false;
    bool m_hovered = false;
    bool m_danger = false;
    bool m_dark = false;
    EditorPalette m_pal;
};

// Deslizador limpio (.ed-range) pintado con QPainter.
class EditorSlider : public QWidget {
    Q_OBJECT

public:
    explicit EditorSlider(QWidget* parent = nullptr);

    void setRange(double minVal, double maxVal, double step = 1.0);
    void setValue(double value);
    double value() const { return m_value; }
    bool isDragging() const { return m_dragging; }
    void setFillColor(const QColor& color); // sin color: acento
    void applyEditorTheme(bool dark);

signals:
    void valueChanged(double value);
    void released(double value);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void tabletEvent(QTabletEvent* e) override;

private:
    void updateFromX(qreal x);
    qreal knobRadius() const;

    double m_min = 0.0;
    double m_max = 100.0;
    double m_step = 1.0;
    double m_value = 50.0;
    QColor m_fill;
    bool m_dragging = false;
    bool m_dark = false;
    EditorPalette m_pal;
};

// Los tres lápices, en el orden de la barra (y de las teclas 1, 2 y 3).
struct PenSpec {
    int tip;
    const char* name;
};
inline constexpr PenSpec kPens[] = {
    {int(PenTip::Fountain), "Pluma"},
    {int(PenTip::Ballpoint), "Bolígrafo"},
    {int(PenTip::Calligraphy), "Caligrafía"},
};

// Lista larga que solo pinta lo que se ve. Se arrastra con el lápiz o el dedo y también usa la rueda.
class EditorScrollView : public QWidget {
    Q_OBJECT

public:
    explicit EditorScrollView(QWidget* parent = nullptr);

    void setContentHeight(qreal h);
    qreal contentHeight() const { return m_contentH; }
    qreal offset() const { return m_offset; }
    void scrollTo(qreal y, bool animate);
    void slideIn(int dir); // el contenido nuevo entra desde la derecha (1) o la izquierda (-1)
    void stopSlide();
    virtual void applyEditorTheme(bool dark);

signals:
    void scrolled(qreal offset);

protected:
    // Todo en coordenadas del contenido.
    virtual void paintContent(QPainter& p, const QRectF& visible) = 0;
    virtual int itemAt(const QPointF& pos) const = 0;
    virtual void itemTapped(int index) = 0;
    virtual void itemMenu(int index) { Q_UNUSED(index); }
    void cancelScrollDrag();

    void paintEvent(QPaintEvent*) override;
    void showEvent(QShowEvent* e) override;
    void resizeEvent(QResizeEvent*) override;
    void wheelEvent(QWheelEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;
    void tabletEvent(QTabletEvent* e) override;

    EditorPalette m_pal;
    bool m_dark = false;
    bool m_showBar = true;
    int m_hover = -1;

private:
    void setOffset(qreal y);
    qreal maxOffset() const;
    void flashBar(); // se ve al deslizar y se va sola
    void paintEdges(QPainter& p) const;
    QColor floorColor() const;

    qreal m_contentH = 0.0;
    qreal m_offset = 0.0;
    QVariantAnimation* m_anim = nullptr;
    QVariantAnimation* m_slide = nullptr;
    qreal m_slideX = 0.0;
    QWidget* m_edges = nullptr; // encima de todo, también de los controles
    QVariantAnimation* m_barAnim = nullptr;
    qreal m_barOpacity = 0.0;
    bool m_pressed = false;
    bool m_dragging = false;
    qreal m_pressY = 0.0;
    qreal m_pressOffset = 0.0;
    qreal m_lastY = 0.0;
    qreal m_velocity = 0.0; // px por ms
    qint64 m_lastMs = 0;
};

} // namespace finily
