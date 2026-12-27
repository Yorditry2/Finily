#pragma once

#include "core/Types.h"
#include "ui/editor/EditorSheet.h"

#include <QColor>
#include <QPointer>
#include <QString>

namespace finily {

class CanvasWidget;
class EditorColorPopover;
class PaperGalleryView;

// Diseñador de papel estilo galería Apple / Finily:
// cuadrícula 4×2 con vista previa en vivo de tu tinta real adaptada a fondos claros/oscuros,
// seguido de controles segmentados de trama, milimetraje, alcance, orientación y tamaño.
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
    void syncGallery();
    void syncDockControls();
    void rebuildSubForm(bool keepScroll = false);
    void onSubTapped(const QString& id);
    void onSubPicked(const QString& id, int index);
    void onGalleryCardPicked(int cardIndex);
    void openCustomColor();
    void importUserTemplate();
    void setSubView(const QString& subView);

    QPointer<CanvasWidget> m_canvas;
    PaperGalleryView* m_gallery = nullptr;
    EditorSegControl* m_tplSeg = nullptr;
    EditorSegControl* m_mmSeg = nullptr;
    EditorSegControl* m_scopeSeg = nullptr;
    EditorSegControl* m_orientSeg = nullptr;
    EditorPillButton* m_formatBtn = nullptr;
    EditorForm* m_form = nullptr;
    EditorPillButton* m_backBtn = nullptr;
    EditorColorPopover* m_colors = nullptr;

    QString m_subView;
    bool m_currentPageOnly = false;
    bool m_usingCustomColor = false;
    QColor m_color{QStringLiteral("#FFFFFF")};
    QColor m_customColor{QStringLiteral("#FEF3C7")};
    BackgroundTemplate m_tpl = BackgroundTemplate::Grid;
    double m_scale = 1.0;
    PageFormat m_format = PageFormat::A4;
    ThemeId m_themeId = ThemeId::PaperLight;
};

} // namespace finily
