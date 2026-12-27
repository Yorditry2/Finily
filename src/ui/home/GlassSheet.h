#pragma once

#include "ui/home/HomeTheme.h"

#include <QMargins>
#include <QRect>
#include <QWidget>

class QLabel;
class QPropertyAnimation;
class QToolButton;
class QVBoxLayout;

namespace finily {

class EntryEffect;

// Hoja flotante base (Cancelar / título / acción), hija directa de
// HomeScreen (nunca QDialog ni Qt::Popup) para mantener compatibilidad Wayland+Wacom.
class GlassSheet : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal progress READ progress WRITE setProgress)

public:
    explicit GlassSheet(QWidget* parent = nullptr);

    qreal progress() const { return m_progress; }
    void setProgress(qreal p);
    QRect cardRect() const { return m_cardRect; }
    bool isClosing() const { return m_closing; }
    void setImeBottomInset(int px);
    void repositionOnResize();
    void closeSheet(bool accepted = false);

signals:
    void cancelled();
    void closed();

protected:
    void setConfirmEnabled(bool enabled);
    void configureHeader(const QString& title, const QString& confirmText);
    void setCardWidth(int width);
    void setCardHeight(int height); // 0: el alto del contenido
    void setBodyMargins(int l, int t, int r, int b);
    QVBoxLayout* bodyLayout() const { return m_bodyLayout; }
    QWidget* cardWidget() const { return m_cardWidget; }
    const HomePalette& palette() const { return m_pal; }
    bool isDarkMode() const { return m_dark; }

    void openSheet(const HomePalette& pal, bool dark);
    virtual bool validateBeforeAccept() { return true; }
    virtual void onConfirmed() = 0;
    virtual void onClosing() {}

    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void updateCardGeometry();
    bool coversScreen() const;
    QMargins m_margins{22, 4, 22, 20};
    QString sheetStylesheet() const;

    HomePalette m_pal = homePaletteFor(false);
    bool m_dark = false;
    bool m_closing = false;
    bool m_pendingAccept = false;
    int m_cardWidth = 430;
    int m_cardHeight = 0;
    int m_imeBottomPx = 0;
    QRect m_cardRect;
    qreal m_progress = 1.0;

    QWidget* m_cardWidget = nullptr;
    EntryEffect* m_entry = nullptr;
    QToolButton* m_cancelBtn = nullptr;
    QLabel* m_titleLabel = nullptr;
    QToolButton* m_confirmBtn = nullptr;
    QVBoxLayout* m_bodyLayout = nullptr;
    QPropertyAnimation* m_anim = nullptr;
};

} // namespace finily
