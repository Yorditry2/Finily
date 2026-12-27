#pragma once

#include "ui/ToolShortcuts.h"

#include "ui/home/HomeTheme.h"

#include <QImage>
#include <QPixmap>
#include <QRect>
#include <QVector>
#include <QWidget>

#include <functional>

class QPropertyAnimation;

namespace finily {

// Fila de un menú contextual. «Tiles», tres botones
// grandes en fila; «Pair», un nombre con dos botones a la derecha (los botones van en children).
struct HomeMenuItem {
    enum class Kind { Action, Separator, Header, Swatches, Check, Tiles, Pair };
    Kind kind = Kind::Action;
    QString icon;
    QString pack = QStringLiteral("ui"); // carpeta del icono
    QString label;
    QString shortcut;
    bool danger = false;
    bool enabled = true;
    bool checked = false;
    QColor dotColor;
    bool keepOpenOnTrigger = false;
    std::function<void()> action;
    std::function<void(bool)> checkToggled;
    QVector<HomeMenuItem> children; // submenú (se abre al pasar el cursor)
    int swatchCurrent = -1;
    std::function<void(int)> swatchPicked;

    static HomeMenuItem act(const QString& icon, const QString& label, std::function<void()> fn,
                            const QString& shortcut = {}) {
        HomeMenuItem i;
        i.icon = icon;
        i.label = label;
        i.action = std::move(fn);
        if (shortcuts::kKeyboard)
            i.shortcut = shortcut;
        return i;
    }
    static HomeMenuItem check(const QString& label, bool checked, const QColor& dot,
                              std::function<void(bool)> onToggle, bool keepOpen = true) {
        HomeMenuItem i;
        i.kind = Kind::Check;
        i.label = label;
        i.checked = checked;
        i.dotColor = dot;
        i.keepOpenOnTrigger = keepOpen;
        i.checkToggled = std::move(onToggle);
        return i;
    }
    static HomeMenuItem row(Kind kind, const QString& label, const QVector<HomeMenuItem>& buttons) {
        HomeMenuItem i;
        i.kind = kind;
        i.label = label;
        i.children = buttons;
        return i;
    }
    static HomeMenuItem sep() {
        HomeMenuItem i;
        i.kind = Kind::Separator;
        return i;
    }
    static HomeMenuItem header(const QString& label) {
        HomeMenuItem i;
        i.kind = Kind::Header;
        i.label = label;
        return i;
    }
};

// Menú contextual pintado, hijo directo de HomeScreen (nunca Qt::Popup ni QMenu):
// cubre el padre para cerrarse con un clic fuera o Esc.
class HomeMenu : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal progress READ progress WRITE setProgress)

public:
    static constexpr int kDefaultWidth = 266;

    explicit HomeMenu(QWidget* parent = nullptr);

    qreal progress() const { return m_progress; }
    void setProgress(qreal p);
    void applyTheme(bool dark);
    void popup(const QPoint& posInParent, const QVector<HomeMenuItem>& items, int width = kDefaultWidth);
    // La hoja tocada se queda en su sitio, lo demás se apaga y el menú sale a su lado.
    void popupBeside(const QPixmap& shot, const QRect& shotInParent, const QVector<HomeMenuItem>& items);
    void closeMenu();

signals:
    void visibilityChanged(bool visible);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool event(QEvent* event) override;

private:
    int m_width = kDefaultWidth;
    struct Panel {
        QVector<HomeMenuItem> items;
        QRect rect;
        int hovered = -1;
        int hoveredSwatch = -1;
        int hoveredRow = -1; // fila de ese botón o color
    };
    int itemHeight(const HomeMenuItem& it) const;
    QRect itemRect(const Panel& p, int index) const;
    static int swatchCount(const HomeMenuItem& it);
    QRect swatchRect(const HomeMenuItem& it, const QRect& row, int i) const;
    int panelHeight(const Panel& p) const;
    void start();
    void layoutPanel(Panel& p, const QPoint& at, bool preferLeftOf, int leftEdge);
    bool hitTest(const QPoint& pos, int* panel, int* item, int* swatch) const;
    void paintPanel(QPainter& painter, const Panel& p);
    void trigger(int panel, int item, int swatch);
    void openSubmenu(int item);

    QVector<Panel> m_panels; // 0 = principal, 1 = submenú
    int m_submenuOf = -1;
    bool m_dark = false;
    bool m_closing = false;
    qreal m_progress = 1.0;
    QPropertyAnimation* m_anim = nullptr;
    QPixmap m_shot;
    QRectF m_shotFrom, m_shotTo;
};

} // namespace finily
