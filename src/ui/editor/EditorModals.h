#pragma once

#include "core/Types.h"
#include "ui/editor/EditorSheet.h"
#include "ui/editor/EditorTheme.h"

#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

namespace finily {

class CanvasWidget;
class SettingsNav;

// ⚙ Ajustes: una sola hoja con los temas a la izquierda y sus opciones a la derecha.
class EditorSettingsModal : public EditorSheet {
    Q_OBJECT

public:
    explicit EditorSettingsModal(QWidget* parent = nullptr);

    // lapiz | calculadora | barra | atajos
    void openSection(const QString& section = QStringLiteral("lapiz"));
    void syncFromCanvas(CanvasWidget* canvas, ToolbarDockMode dockMode);
    void applyEditorTheme(bool dark) override;
    bool goBack(); // sale de la lista de acciones de un botón; false si no estaba en ella

signals:
    void optionsModeChanged(ToolbarDockMode mode);
    void dockModeChanged(ToolbarDockMode mode);
    void openDocsModeChanged(int mode);
    void themeModeChanged(int mode); // 0 claro, 1 oscuro (ThemeLight/ThemeDark)
    void padActionsChanged();
    void toolKeysChanged();
    void message(const QString& text);

protected:
    void layoutBody(const QRect& body) override;
    bool event(QEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void rebuild(bool keepScroll = true);
    QVector<EditorFormRow> sectionRows() const;
    TabletAction buttonAction(const QString& button) const;
    void setButtonAction(const QString& button, TabletAction action);
    void onTapped(const QString& id);
    void onToggled(const QString& id, bool on);

    QPointer<CanvasWidget> m_canvas;
    ToolbarDockMode m_dockMode = ToolbarDockMode::Top;
    QString m_section = QStringLiteral("lapiz");
    QString m_button; // botón del lápiz o de la tableta cuya acción se está eligiendo
    int m_captureTool = -1; // herramienta que espera su tecla nueva
    SettingsNav* m_nav = nullptr;
    EditorForm* m_form = nullptr;
    EditorPillButton* m_backBtn = nullptr;
};

} // namespace finily
