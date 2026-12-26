#pragma once

#include "core/Types.h"
#include "ui/DesignTokens.h"

#include <QColor>
#include <QDateTime>
#include <QIcon>
#include <QImage>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QPainter;
class QWheelEvent;

namespace finily {

struct HomePalette {
    QColor bg;
    QColor sidebar;
    QColor sidebarBorder;
    QColor surface;
    QColor surfaceAlt;
    QColor border;
    QColor text;
    QColor muted;
    QColor accent;
    QColor accentHover;
    QColor hover;
    QColor danger;
    QColor accentFg;
    QColor icon;
    QColor faint;
};

HomePalette homePaletteFor(bool dark);

// Los mismos tokens, con los nombres que usan las ventanas y los menús.
struct SheetColors {
    QColor group;   // grupo de filas
    QColor menu;    // ventanas, menús y avisos
    QColor fill;    // botones y campos en reposo
    QColor fill2;   // lo mismo al pasar el cursor
    QColor knob;    // pastilla que se desliza
    QColor sep;     // separador fino
    QColor edge;    // borde de la hoja
    QColor text, text2, text3;
    QColor accent, accentFg;
    QColor danger, dangerFg;
    QColor scrim;
};
SheetColors sheetColors(bool dark);

// Tema guardado de la app: solo claro u oscuro.
enum HomeThemeMode { ThemeLight = 0, ThemeDark = 1 };
int savedThemeMode();
void saveThemeMode(int mode);
QString homeScreenStylesheet(const HomePalette& pal, bool dark);

const QVector<QColor>& coverColors();
const QStringList& coverColorNames();
const QStringList& symbolNames();

QString relativeDateLabel(const QDateTime& when);
QIcon homeGlyph(const QString& kind, const QColor& color);
// Símbolo de portada (0 = ninguno): mismo orden que symbolNames(), con los dibujos de las carpetas.
QString coverSymbol(int index);
QIcon symbolGlyph(int index, const QColor& color);

// Todo lo que flota: relleno liso y un borde fino que lo separa. Sin sombras.
void paintSheetPanel(QPainter& painter, const QRectF& rect, qreal radius, const QColor& fill, bool dark);
void paintMiniTemplate(QPainter& painter, const QRectF& area, const ThemeConfig& theme,
                       BackgroundTemplate tpl, double scale = 1.0);
// Lo que avanza una lista con este giro de rueda (180 px por paso) o gesto del panel táctil.
QPointF wheelScroll(const QWheelEvent& event);
constexpr int kScrollStep = 60; // para las listas de Qt, que avanzan tres de estos por paso

class FinilyBadge : public QWidget {
public:
    explicit FinilyBadge(QWidget* parent = nullptr);
    void setDark(bool dark);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    bool m_dark = false;
};

} // namespace finily
