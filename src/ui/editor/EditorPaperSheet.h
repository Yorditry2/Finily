#pragma once

#include "core/Types.h"
#include "ui/editor/EditorSheet.h"

#include <QColor>
#include <QPointer>
#include <QString>

namespace finily {

class CanvasWidget;
class EditorColorPopover;
class PaperLivePreview;

// Diseñador de papel a pantalla completa / hoja grande estilo iPadOS:
// vista previa en vivo con la tinta real en caché a la izquierda y controles a la derecha.
class EditorPaperSheet : public EditorSheet {
    Q_OBJECT

public:
    explicit EditorPaperSheet(CanvasWidget* canvas, QWidget* parent = nullptr);

    void openPaper();
    bool goBack();
    void applyEditorTheme(bool dark) override;

signals:
    void applied();

protected:
    void layoutBody(const QRect& body) override;
    void hideEvent(QHideEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuild(bool keepScroll = true);
    void updatePreview();
    void onTapped(const QString& id);
    void onPicked(const QString& id, int index);
    void openCustomColor();
    void importUserTemplate();
    void setSubView(const QString& subView);

    QPointer<CanvasWidget> m_canvas;
    PaperLivePreview* m_preview = nullptr;
    EditorForm* m_form = nullptr;
    EditorPillButton* m_backBtn = nullptr;
    EditorColorPopover* m_colors = nullptr;

    QString m_subView;
    bool m_currentPageOnly = false;
    QColor m_color{QStringLiteral("#FFFFFF")};
    BackgroundTemplate m_tpl = BackgroundTemplate::Grid;
    double m_scale = 1.0;
    PageFormat m_format = PageFormat::A4;
    ThemeId m_themeId = ThemeId::PaperLight;
};

} // namespace finily
