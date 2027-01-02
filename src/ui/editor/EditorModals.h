#pragma once

#include "engine/Watermark.h"
#include "core/Types.h"
#include "ui/editor/EditorSheet.h"
#include "ui/editor/EditorTheme.h"

#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <optional>
#include <utility>

namespace finily {

class CanvasWidget;
class EditorColorPopover;
class EditorDropdownMenu;
class SettingsNav;

bool calculatorInstalled(); // ¿está el componente que lee las operaciones?

// ⚙ Ajustes: una sola hoja con los temas a la izquierda y sus opciones a la derecha.
class EditorSettingsModal : public EditorSheet {
    Q_OBJECT

public:
    explicit EditorSettingsModal(QWidget* parent = nullptr);

    // apariencia | lapiz | guias | puntero | rapida | marca | atajos | avanzado
    void openSection(const QString& section = QStringLiteral("apariencia"));
    // Se apretó un botón del lápiz o de la tableta (lower, upper, eraserTip, pad0…): si se está en «Lápiz», queda elegido.
    void pressedButton(const QString& button);
    void syncFromCanvas(CanvasWidget* canvas);
    void setAtHome(bool atHome) { m_atHome = atHome; } // la de Inicio lleva sus colores
    void applyEditorTheme(bool dark) override;
    bool goBack(); // cierra lo que esté abierto encima o sale de una lista; false si no había nada

signals:
    void openDocsModeChanged(int mode);
    void welcomeRequested();
    void recoverRequested();
    void themeModeChanged(int mode); // 0 claro, 1 oscuro (ThemeLight/ThemeDark)
    void barDimmingChanged();
    void barsChanged(); // tamaño o fijadas
    void toolKeysChanged();
    void presentRequested();
    void message(const QString& text);

protected:
    void layoutBody(const QRect& body) override;
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void rebuild(bool keepScroll = true);
    QVector<EditorFormRow> sectionRows() const;
    TabletAction buttonAction(const QString& button) const;
    QString chosenButton() const; // el que se ve en la fila de abajo; vacío si no se conoce ninguno
    void openActionMenu(bool others);
    void setButtonAction(const QString& button, TabletAction action);
    void onTapped(const QString& id);
    void onToggled(const QString& id, bool on);
    void onPicked(const QString& id, int index);
    void openChoices(const QString& id);
    void placeBack();
    void changeWatermark(const Watermark& mark, bool store = true);
    void openNewMark(); // menú: de texto o de imagen
    void leaveMark(); // una que quedó vacía no se guarda
    qint64 pickMarkImage(); // 0 si no se eligió ninguna
    void dragMark(const QPointF& at, EditorForm::DragPhase phase);
    void paintMark(QPainter& p, const QRectF& r, QPixmap& page, const EditorPalette& pal) const;
    void addPointer(int tool);
    void editPointer(int style);
    void setQuickPaper(const QColor& color);
    void pickColor(const QColor& now); // abre el selector; lo elegido va al papel o a la marca, según la página

    struct MarkDrag {
        enum What { Nothing, Move, Grow, Turn };
        What what = Nothing;
        QPointF from, center, pivot;
        int size = 0;
        double spinSide = -1.0;
    };
    MarkDrag m_markDrag;
    std::optional<std::pair<int, Watermark>> m_removedMark; // se puede traer de vuelta mientras siga abierta

    QPointer<CanvasWidget> m_canvas;
    bool m_atHome = false;
    QString m_section = QStringLiteral("apariencia");
    QString m_sectionName;
    QString m_button; // página abierta dentro de un tema
    QString m_chosen; // botón del lápiz o de la tableta elegido
    int m_pointerTool = 0; // 0 escribir, 1 resaltar, 2 figuras, 3 borrar
    bool m_pointerMore = false; // se ve el tamaño exacto
    int m_ownPointer = -1; // el que se está editando
    int m_padButtons = 0; // los que se sabe que tiene la tableta
    Qt::MouseButtons m_penButtons; // los del lápiz que siguen apretados
    QStringList m_previousKeys;
    QVector<QPointF> m_samplePoints;
    int m_captureTool = -1; // herramienta que espera su tecla nueva
    SettingsNav* m_nav = nullptr;
    EditorForm* m_form = nullptr;
    EditorPillButton* m_backBtn = nullptr;
    EditorColorPopover* m_colors = nullptr;
    EditorDropdownMenu* m_menu = nullptr;
};

} // namespace finily
