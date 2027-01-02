#pragma once

#include "engine/LibraryStore.h"
#include "ui/home/HomeTheme.h"

#include <QColor>
#include <QImage>
#include <QLineEdit>
#include <QPointF>
#include <QRect>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QLabel;
class QPropertyAnimation;
class QScrollArea;
class QVariantAnimation;
class QVBoxLayout;

namespace finily {

// ---------------------------------------------------------------- piezas iOS
// Base de los controles de las hojas. Se pintan opacos sobre el color de la hoja:
// al animarse no obligan a repintar la biblioteca que hay detrás.
class SheetPiece : public QWidget {
    Q_OBJECT
public:
    explicit SheetPiece(QWidget* parent = nullptr);
    virtual void setDark(bool dark);
    void setUnder(const QColor& under) { m_under = under; } // fuera de una hoja: color de lo que tiene detrás

protected:
    void begin(QPainter& p) const;       // suavizado + fondo
    void paintGroup(QPainter& p) const;  // grupo redondeado a todo el tamaño
    void slideTo(int from, int to, bool animated);
    qreal phase() const;                 // 0..1 (muelle, puede pasarse un poco)
    SheetColors m_c;
    bool m_dark = false;
    int m_prev = -1, m_current = -1, m_hover = -1;

private:
    QVariantAnimation* m_anim = nullptr;
    QColor m_under;
};

// Segmentado con pastilla que se desliza.
class SegControl : public SheetPiece {
    Q_OBJECT
public:
    explicit SegControl(const QStringList& labels, QWidget* parent = nullptr);
    void setLabels(const QStringList& labels);
    void setCurrent(int index, bool animated = true);
    int current() const { return m_current; }
    void setActive(bool on); // apagado: se ve tenue y no responde

signals:
    void picked(int index);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;

private:
    QStringList m_labels;
    bool m_active = true;
};

// Colores redondos dentro de un grupo, con «+» opcional para un color libre.
class ColorDots : public SheetPiece {
    Q_OBJECT
public:
    explicit ColorDots(QWidget* parent = nullptr);
    void setColors(const QVector<QColor>& colors, const QStringList& names = {});
    void setCurrent(int index, bool animated = true); // -1: el color libre
    void setMore(bool show, const QColor& custom = {});
    QRect moreRectIn(const QWidget* ancestor) const; // el punto «Otro color»

signals:
    void picked(int index);
    void moreClicked();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    bool event(QEvent* e) override;

private:
    int count() const { return int(m_colors.size()) + (m_showMore ? 1 : 0); }
    int hit(const QPointF& pos) const;
    QRectF cell(int i) const;
    QVector<QColor> m_colors;
    QStringList m_names;
    bool m_showMore = false;
    QColor m_custom;
};

// Símbolos en círculos; el nombre vacío es «sin símbolo».
class SymbolDots : public SheetPiece {
    Q_OBJECT
public:
    SymbolDots(const QStringList& icons, int columns, int width, QWidget* parent = nullptr);
    void setCurrent(int index, bool animated = true);

signals:
    void picked(int index);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;

private:
    int hit(const QPointF& pos) const;
    QRectF cell(int i) const;
    QStringList m_icons;
    int m_cols;
};

// Las cuatro plantillas de hoja: lisa, cuadrícula, puntos y rayada.
class TemplateTiles : public SheetPiece {
    Q_OBJECT
public:
    explicit TemplateTiles(int width, QWidget* parent = nullptr);
    void setCurrent(BackgroundTemplate tpl, bool animated = true);
    void setPaper(const QColor& paper);

signals:
    void picked(finily::BackgroundTemplate tpl);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;

private:
    QRectF cell(int i) const;

    QColor m_paper = Qt::white;
};

// Grupo de filas: título a la izquierda y valor con flecha, o un control, a la derecha.
class FormGroup : public SheetPiece {
    Q_OBJECT
public:
    explicit FormGroup(QWidget* parent = nullptr);
    int addRow(const QString& title);
    int addRow(const QString& title, SheetPiece* control, int controlWidth);
    void setValue(int row, const QString& value);
    void setDanger(bool on) { m_danger = on; } // acción suelta en rojo («Eliminar etiqueta»)
    QRect rowRectIn(const QWidget* ancestor, int row) const; // para anclar menús
    void setDark(bool dark) override;

signals:
    void rowClicked(int row);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;

private:
    struct Row {
        QString title, value;
        SheetPiece* control = nullptr;
        int controlWidth = 0;
    };
    QVector<Row> m_rows;
    bool m_danger = false;
};

// Cuadrícula, puntos o renglones con la separación en píxeles (vistas previas).
void paintPattern(QPainter& p, const QRectF& area, BackgroundTemplate tpl, qreal step, bool darkPaper);
bool isDarkPaper(const QColor& paper);
ThemeId themeForPaper(const QColor& paper);
QString tagSummary(const QVector<TagInfo>& tags, const QStringList& ids); // «Ninguna», «Física», «2 etiquetas»

// Rótulo de sección y campo de nombre de las hojas.
QLabel* makeSheetLabel(const QString& text, QWidget* parent);
QString nextUntitledName(const QString& kind); // «Cuaderno sin título (27)»
QLineEdit* makeSheetName(const QString& placeholder, QWidget* parent);
// Zona desplazable de una hoja; `width` es el ancho útil de sus grupos.
QScrollArea* makeSheetScroll(int width, QWidget* parent, QVBoxLayout** column);

// Reaplica el tema claro/oscuro a las piezas de una hoja.
void refreshSheetWidgetsTheme(QWidget* root, bool dark);

struct LocationEntry {
    QString relativePath; // "" = raíz «Carpetas»
    QString name;
    int depth = 0;
    int colorIndex = 0;
};

QVector<LocationEntry> locationEntries(const QVector<FolderMeta>& folders, const QString& rootLabel);

// Menú flotante del selector «Dentro de»: árbol con sangría y marca de selección.
class LocationPopover : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal progress READ progress WRITE setProgress)

public:
    explicit LocationPopover(QWidget* parent);
    qreal progress() const { return m_progress; }
    void setProgress(qreal p);
    void setEntries(const QVector<LocationEntry>& entries);
    void setCurrent(const QString& relativePath);
    void setDark(bool dark);
    void popup(const QRect& anchorInParent);
    void closePopover();
    bool isClosing() const { return m_closing; }

signals:
    void picked(const QString& relativePath);

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void leaveEvent(QEvent*) override;

private:
    int hit(const QPointF& pos) const;
    void updateCardSize();
    int contentHeight() const;
    int maxScroll() const;

    QVector<LocationEntry> m_entries;
    QString m_current;
    QRect m_cardRect;
    QPropertyAnimation* m_anim = nullptr;
    qreal m_progress = 1.0;
    int m_scrollY = 0;
    int m_hover = -1;
    bool m_dark = false;
    bool m_closing = false;
};

// Popover Liquid Glass para asignar etiquetas o crear una inline desde una hoja.
class TagPickPopover : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal progress READ progress WRITE setProgress)

public:
    explicit TagPickPopover(QWidget* parent);
    qreal progress() const { return m_progress; }
    void setProgress(qreal p);
    void setTags(const QVector<TagInfo>& tags);
    void setSelectedTags(const QStringList& ids);
    void setDark(bool dark);
    void popup(const QRect& anchorInParent);
    void closePopover();
    bool isClosing() const { return m_closing; }

signals:
    void selectionChanged(const QStringList& selectedIds);
    void newTagRequested(const QString& name);

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void leaveEvent(QEvent*) override;
    void keyPressEvent(QKeyEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    int hitRow(const QPointF& pos) const;
    void updateGeometryAndInput();
    void updateInputStyle();
    int listHeight() const;
    int totalListHeight() const;
    int maxScroll() const;

    QVector<TagInfo> m_tags;
    QStringList m_selected;
    QRect m_cardRect;
    QRect m_lastAnchor;
    QLineEdit* m_newEdit = nullptr;
    QPropertyAnimation* m_anim = nullptr;
    qreal m_progress = 1.0;
    int m_scrollY = 0;
    int m_hover = -1;
    bool m_dark = false;
    bool m_closing = false;
    bool m_hasAnchor = false;
};

} // namespace finily
