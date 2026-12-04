#include "ui/SplitReferencePane.h"

#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/PdfEngine.h"
#include "engine/PdfImport.h"
#include "engine/PdfPageCache.h"
#include "engine/SlideTemplates.h"
#include "engine/TextEngine.h"
#include "ui/CanvasWidget.h"

#include <QDesktopServices>
#include <QFileInfo>
#include <QGridLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QTabletEvent>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace finily {

// ---------------- SplitDividerHandle ----------------

SplitDividerHandle::SplitDividerHandle(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    m_pal = editorPaletteFor(false);
}

void SplitDividerHandle::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    update();
}

void SplitDividerHandle::setDeskColor(const QColor& color) {
    if (color.isValid() && m_deskColor != color) {
        m_deskColor = color;
        update();
    }
}

void SplitDividerHandle::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.fillRect(rect(), m_deskColor);

    const qreal cx = width() * 0.5;
    const QColor lineCol = (m_hovered || m_dragging)
        ? m_pal.accent
        : (m_dark ? QColor(255, 255, 255, 24) : QColor(15, 23, 42, 24));
    p.setPen(QPen(lineCol, (m_hovered || m_dragging) ? 1.8 : 1.0));
    p.drawLine(QPointF(cx, 0.0), QPointF(cx, double(height())));

    const QRectF grip(cx - 1.5, height() * 0.5 - 16.0, 3.0, 32.0);
    p.setPen(Qt::NoPen);
    p.setBrush((m_hovered || m_dragging)
                   ? m_pal.accent
                   : (m_dark ? QColor(255, 255, 255, 52) : QColor(15, 23, 42, 42)));
    p.drawRoundedRect(grip, 1.5, 1.5);
}

void SplitDividerHandle::enterEvent(QEnterEvent*) {
    m_hovered = true;
    setCursor(Qt::SplitHCursor);
    update();
}

void SplitDividerHandle::leaveEvent(QEvent*) {
    m_hovered = false;
    if (!m_dragging)
        unsetCursor();
    update();
}

void SplitDividerHandle::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        m_dragging = true;
        update();
        event->accept();
    }
}

void SplitDividerHandle::mouseMoveEvent(QMouseEvent* event) {
    if (m_dragging) {
        if (!(event->buttons() & Qt::LeftButton)) {
            m_dragging = false;
            unsetCursor();
            update();
            return;
        }
        if (parentWidget()) {
            const QPoint inParent = mapTo(parentWidget(), event->position().toPoint());
            emit draggedToParentX(inParent.x());
            event->accept();
        }
    }
}

void SplitDividerHandle::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && m_dragging) {
        m_dragging = false;
        if (!rect().contains(event->position().toPoint()))
            unsetCursor();
        update();
        event->accept();
    }
}

void SplitDividerHandle::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        m_dragging = false;
        emit resetRatioRequested();
        event->accept();
    }
}

// ---------------- SplitReferencePane ----------------

namespace {

class SplitControlBar : public EditorGlassCard {
public:
    explicit SplitControlBar(QWidget* parent = nullptr) : EditorGlassCard(parent) {
        setRole(Role::PopoverSolid);
        setCornerRadius(12.0);
    }
    void setTotalText(const QString& txt) {
        if (m_totalText != txt) {
            m_totalText = txt;
            update();
        }
    }
    void setTotalTextRect(const QRectF& r) { m_totalRect = r; }

protected:
    void paintEvent(QPaintEvent* event) override {
        EditorGlassCard::paintEvent(event);
        if (m_totalText.isEmpty() || m_totalRect.isEmpty())
            return;
        QPainter p(this);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        p.setFont(editorFont(11.5, QFont::Medium));
        p.setPen(m_pal.muted);
        p.drawText(m_totalRect, Qt::AlignLeft | Qt::AlignVCenter, m_totalText);
    }

private:
    QString m_totalText;
    QRectF m_totalRect;
};

class SplitIndexRow : public QWidget {
public:
    SplitIndexRow(const QString& title, int pageIdx, bool active, bool dark, QWidget* parent)
        : QWidget(parent), m_title(title), m_pageIdx(pageIdx), m_active(active),
          m_pal(editorPaletteFor(dark)) {
        setFixedHeight(30);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
    }
    std::function<void(int)> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r(rect());
        if (m_active) {
            QColor bg = m_pal.accent;
            bg.setAlphaF(0.15);
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(r.adjusted(2, 1, -2, -1), 7.0, 7.0);
        } else if (m_hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(r.adjusted(2, 1, -2, -1), 7.0, 7.0);
        }
        p.setFont(editorFont(11.5, m_active ? QFont::DemiBold : QFont::Normal));
        p.setPen(m_active ? m_pal.accent : m_pal.text);
        const QString elided = p.fontMetrics().elidedText(m_title, Qt::ElideRight, width() - 48);
        p.drawText(QRectF(10, 0, width() - 48, height()), Qt::AlignLeft | Qt::AlignVCenter, elided);

        p.setFont(editorFont(11.0, QFont::Medium));
        p.setPen(m_pal.muted);
        p.drawText(QRectF(width() - 36, 0, 28, height()), Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(m_pageIdx + 1));
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked(m_pageIdx);
    }

private:
    QString m_title;
    int m_pageIdx = 0;
    bool m_active = false;
    bool m_hovered = false;
    EditorPalette m_pal;
};

// Miniatura compacta asíncrona para el selector visual de páginas del visor.
class SplitMiniThumb : public QWidget {
public:
    SplitMiniThumb(int pageIdx, const QString& pdfPath, int pdfPage, double aspectRatio,
                   bool active, bool dark, QWidget* parent)
        : QWidget(parent), m_pageIdx(pageIdx), m_pdfPath(pdfPath), m_pdfPage(pdfPage),
          m_aspect(std::clamp(aspectRatio, 0.55, 2.0)), m_active(active),
          m_pal(editorPaletteFor(dark)) {
        const int cardW = 112;
        const int thumbH = std::clamp(int(std::lround((cardW - 10) / m_aspect)), 56, 134);
        setFixedSize(cardW, thumbH + 22);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
    }
    std::function<void(int)> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const QRectF thumbR(5.0, 4.0, width() - 10.0, height() - 24.0);
        if (m_thumb.isNull() && !m_pdfPath.isEmpty() && m_pdfPage >= 0) {
            const QSize reqSz(int(thumbR.width() * 2), int(thumbR.height() * 2));
            m_thumb = PdfPageCache::instance().requestThumbnail(m_pdfPath, m_pdfPage, reqSz);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawRoundedRect(thumbR, 6.0, 6.0);
        if (!m_thumb.isNull()) {
            QPainterPath clip;
            clip.addRoundedRect(thumbR, 6.0, 6.0);
            p.save();
            p.setClipPath(clip);
            p.drawImage(thumbR, m_thumb);
            p.restore();
        }
        if (m_active || m_hovered) {
            p.setPen(QPen(m_active ? m_pal.accent : m_pal.border, m_active ? 2.0 : 1.2));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(thumbR, 6.0, 6.0);
        }
        p.setFont(editorFont(10.5, m_active ? QFont::Bold : QFont::Medium));
        p.setPen(m_active ? m_pal.accent : m_pal.muted);
        p.drawText(QRectF(0, height() - 18.0, width(), 16.0), Qt::AlignCenter,
                   QString::number(m_pageIdx + 1));
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked(m_pageIdx);
    }

private:
    int m_pageIdx = 0;
    QString m_pdfPath;
    int m_pdfPage = -1;
    double m_aspect = 0.78;
    bool m_active = false;
    bool m_hovered = false;
    EditorPalette m_pal;
    QImage m_thumb;
};

} // namespace

SplitReferencePane::SplitReferencePane(CanvasWidget* canvas, QWidget* parent)
    : QWidget(parent),
      m_canvas(canvas) {
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    m_pal = editorPaletteFor(false);

    auto* bar = new SplitControlBar(this);
    m_bar = bar;

    m_sourceBtn = new EditorChipButton(QStringLiteral("Otro PDF"), m_bar);
    m_sourceBtn->setToolTip(QStringLiteral("Abrir otro PDF para comparar o volver al documento actual"));
    connect(m_sourceBtn, &EditorChipButton::clicked, this, [this] {
        cancelActivePointer();
        closeIndexPopup();
        if (m_source == SourceKind::ExternalPdf) {
            showSameDocumentPage(m_canvas ? m_canvas->currentPageIndex() : 0);
        } else {
            emit openExternalPdfRequested();
        }
    });

    m_notesBtn = new EditorChipButton(QStringLiteral("Apuntes"), m_bar);
    m_notesBtn->setToolTip(QStringLiteral("Abrir la hoja de apuntes de la página actual aquí al costado"));
    connect(m_notesBtn, &EditorChipButton::clicked, this, [this] {
        cancelActivePointer();
        closeIndexPopup();
        if (!m_canvas)
            return;
        const int notesIdx = m_canvas->notesPageIndexForPage(m_canvas->currentPageIndex());
        if (notesIdx >= 0)
            showSameDocumentPage(notesIdx);
    });
    m_notesBtn->hide();

    m_prevBtn = new EditorIconButton(QStringLiteral("chevL"), QStringLiteral("ui"), m_bar);
    m_prevBtn->setFixedSize(26, 26);
    m_prevBtn->setIconSizePx(13.0);
    connect(m_prevBtn, &EditorIconButton::clicked, this, [this] {
        cancelActivePointer();
        goToPage(m_pageIndex - 1);
    });

    m_pageEdit = new QLineEdit(m_bar);
    m_pageEdit->setAlignment(Qt::AlignCenter);
    m_pageEdit->setValidator(new QIntValidator(1, 9999, m_pageEdit));
    m_pageEdit->setToolTip(QStringLiteral("Escribe el número de página y presiona Enter"));
    connect(m_pageEdit, &QLineEdit::returnPressed, this, &SplitReferencePane::commitPageJump);
    connect(m_pageEdit, &QLineEdit::editingFinished, this, &SplitReferencePane::commitPageJump);

    m_nextBtn = new EditorIconButton(QStringLiteral("chevR"), QStringLiteral("ui"), m_bar);
    m_nextBtn->setFixedSize(26, 26);
    m_nextBtn->setIconSizePx(13.0);
    connect(m_nextBtn, &EditorIconButton::clicked, this, [this] {
        cancelActivePointer();
        goToPage(m_pageIndex + 1);
    });

    m_indexBtn = new EditorChipButton(QStringLiteral("Páginas"), m_bar);
    m_indexBtn->setToolTip(QStringLiteral("Explorar páginas en miniatura o índice"));
    connect(m_indexBtn, &EditorChipButton::clicked, this, [this] {
        cancelActivePointer();
        toggleIndexPopup();
    });

    m_editHereBtn = new EditorChipButton(QStringLiteral("Editar aquí"), m_bar);
    m_editHereBtn->setIcon(QStringLiteral("pen"), QStringLiteral("tools"));
    m_editHereBtn->setToolTip(QStringLiteral("Activar todas las herramientas de escritura, figuras y atajos en este lado"));
    connect(m_editHereBtn, &EditorChipButton::clicked, this, [this] {
        cancelActivePointer();
        closeIndexPopup();
        emit activateEditHereRequested();
    });

    m_swapBtn = new EditorChipButton(QStringLiteral("⇄"), m_bar);
    m_swapBtn->setToolTip(QStringLiteral("Intercambiar panel izquierdo y derecho"));
    connect(m_swapBtn, &EditorChipButton::clicked, this, [this] {
        cancelActivePointer();
        closeIndexPopup();
        emit swapRequested();
    });

    m_closeBtn = new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), m_bar);
    m_closeBtn->setFixedSize(26, 26);
    m_closeBtn->setIconSizePx(12.0);
    m_closeBtn->setToolTip(QStringLiteral("Cerrar vista dividida"));
    connect(m_closeBtn, &EditorIconButton::clicked, this, [this] {
        cancelActivePointer();
        closeIndexPopup();
        emit closeRequested();
    });

    m_indexCard = new EditorGlassCard(this);
    m_indexCard->setRole(EditorGlassCard::Role::PopoverSolid);
    m_indexCard->setCornerRadius(14.0);
    m_indexCard->hide();

    m_indexTabSeg = new EditorSegControl(m_indexCard);
    m_indexTabSeg->setOptions({QStringLiteral("Páginas"), QStringLiteral("Índice")});
    connect(m_indexTabSeg, &EditorSegControl::currentIndexChanged, this, [this](int idx) {
        if (m_indexTab != idx) {
            m_indexTab = idx;
            rebuildIndexPopup();
        }
    });

    m_indexScroll = new QScrollArea(m_indexCard);
    m_indexScroll->setWidgetResizable(true);
    m_indexScroll->setFrameShape(QFrame::NoFrame);
    m_indexScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_indexHost = new QWidget();
    m_indexHost->setStyleSheet(QStringLiteral("background: transparent;"));
    m_indexScroll->setWidget(m_indexHost);

    connect(&PdfPageCache::instance(), &PdfPageCache::thumbnailRendered, this,
            [this](const QString&, int) {
                if (m_indexCard && m_indexCard->isVisible() && m_indexHost)
                    m_indexHost->update();
            });

    connect(&PdfPageCache::instance(), &PdfPageCache::pageRendered, this,
            [this](const QString& path, int page) {
                if (!isVisible())
                    return;
                const PageData* pg = activePage();
                if (!pg)
                    return;
                for (const auto& img : pg->images) {
                    if (img.isPdfPage && img.pdfSourcePath == path && img.pdfPageIndex == page) {
                        invalidateCache();
                        update();
                        return;
                    }
                }
            });

    setCursor(Qt::ArrowCursor);
    updateControlsUi();
}

SplitReferencePane::~SplitReferencePane() = default;

void SplitReferencePane::cancelActivePointer() {
    m_panning = false;
    m_tabletDown = false;
    unsetCursor();
    setCursor(Qt::ArrowCursor);
}

int SplitReferencePane::pageCount() const {
    if (m_source == SourceKind::ExternalPdf)
        return std::max(1, int(m_externalPages.size()));
    return m_canvas ? std::max(1, m_canvas->pageCount()) : 1;
}

const PageData* SplitReferencePane::activePage() const {
    if (m_source == SourceKind::ExternalPdf) {
        if (m_externalPages.isEmpty())
            return nullptr;
        const int idx = std::clamp(m_pageIndex, 0, int(m_externalPages.size()) - 1);
        return &m_externalPages.at(idx);
    }
    if (!m_canvas)
        return nullptr;
    const int idx = std::clamp(m_pageIndex, 0, std::max(0, m_canvas->pageCount() - 1));
    return m_canvas->pageDataAt(idx);
}

QRectF SplitReferencePane::activeSheetRect(const PageData& page) const {
    for (const auto& img : page.images) {
        if (img.isPdfPage && !img.rect.isEmpty())
            return img.rect;
    }
    if (!page.notesSheetRect.isEmpty())
        return page.notesSheetRect;
    if (m_canvas)
        return sheetRectForPageFormat(m_canvas->pageFormat());
    return QRectF(0.0, 0.0, 960.0, 540.0);
}

void SplitReferencePane::setTopBarInset(int px) {
    if (m_topBarInset == px)
        return;
    m_topBarInset = std::max(0, px);
    layoutControls();
}

void SplitReferencePane::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    if (m_bar) m_bar->applyEditorTheme(dark);
    if (m_sourceBtn) m_sourceBtn->applyEditorTheme(dark);
    if (m_notesBtn) m_notesBtn->applyEditorTheme(dark);
    if (m_prevBtn) m_prevBtn->applyEditorTheme(dark);
    if (m_nextBtn) m_nextBtn->applyEditorTheme(dark);
    if (m_indexBtn) m_indexBtn->applyEditorTheme(dark);
    if (m_editHereBtn) m_editHereBtn->applyEditorTheme(dark);
    if (m_swapBtn) m_swapBtn->applyEditorTheme(dark);
    if (m_closeBtn) m_closeBtn->applyEditorTheme(dark);
    if (m_indexCard) m_indexCard->applyEditorTheme(dark);
    if (m_indexTabSeg) m_indexTabSeg->applyEditorTheme(dark);
    if (m_indexScroll) m_indexScroll->setStyleSheet(editorScrollAreaStyle(dark));
    if (m_pageEdit) {
        m_pageEdit->setStyleSheet(QStringLiteral(
            "QLineEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; "
            "font-size: 11.5px; font-weight: 600; padding: 0 2px; }")
                                      .arg(m_pal.subtle.name(QColor::HexArgb),
                                           m_pal.text.name(),
                                           m_pal.border.name(QColor::HexArgb)));
    }
    invalidateCache();
    update();
}

void SplitReferencePane::showSameDocumentPage(int index) {
    cancelActivePointer();
    closeIndexPopup();
    const bool sourceChanged = (m_source != SourceKind::SameDocument);
    m_source = SourceKind::SameDocument;
    m_externalPdfPath.clear();
    m_externalPages.clear();
    m_pageIndex = std::clamp(index, 0, std::max(0, pageCount() - 1));
    if (sourceChanged || !m_userZoomed) {
        m_userZoomed = false;
        fitPageToView();
    } else {
        invalidateCache();
        update();
    }
    updateControlsUi();
}

bool SplitReferencePane::openExternalPdf(const QString& pdfPath) {
    if (pdfPath.isEmpty())
        return false;
    const auto imported = importPdfPages(pdfPath, 0.0);
    if (imported.isEmpty())
        return false;
    QVector<PageData> pages;
    pages.reserve(imported.size());
    for (const auto& img : imported) {
        PageData p;
        p.images.append(img);
        pages.append(std::move(p));
    }
    setExternalPages(pdfPath, std::move(pages), 0);
    return true;
}

void SplitReferencePane::setExternalPages(const QString& labelPath, QVector<PageData> pages,
                                          int initialPage) {
    cancelActivePointer();
    closeIndexPopup();
    m_source = SourceKind::ExternalPdf;
    m_externalPdfPath = labelPath;
    m_externalPages = std::move(pages);
    if (m_externalPages.isEmpty())
        m_externalPages.append(PageData{});
    m_pageIndex = std::clamp(initialPage, 0, int(m_externalPages.size()) - 1);
    m_userZoomed = false;
    fitPageToView();
    updateControlsUi();
}

void SplitReferencePane::setViewport(const Viewport& vp) {
    m_vp = vp;
    m_userZoomed = true;
    invalidateCache();
    update();
}

void SplitReferencePane::enterEvent(QEnterEvent* event) {
    QWidget::enterEvent(event);
    unsetCursor();
    setCursor(Qt::ArrowCursor);
}

void SplitReferencePane::syncFromCanvas() {
    if (!isVisible())
        return;
    if (m_source == SourceKind::SameDocument && m_canvas)
        m_pageIndex = std::clamp(m_pageIndex, 0, std::max(0, m_canvas->pageCount() - 1));
    updateControlsUi();
    invalidateCache();
    update();
}

void SplitReferencePane::goToPage(int index) {
    const int clamped = std::clamp(index, 0, std::max(0, pageCount() - 1));
    if (clamped == m_pageIndex) {
        if (m_pageEdit && !m_pageEdit->hasFocus())
            m_pageEdit->setText(QString::number(m_pageIndex + 1));
        return;
    }
    m_pageIndex = clamped;
    if (!m_userZoomed) {
        fitPageToView();
    } else {
        const PageData* pg = activePage();
        if (pg) {
            const QRectF sheet = activeSheetRect(*pg);
            if (!sheet.isEmpty()) {
                const int topPad = m_topBarInset + 52;
                m_vp.x = (width() - sheet.width() * m_vp.zoom) * 0.5 - sheet.left() * m_vp.zoom;
                m_vp.y = topPad + 12.0 - sheet.top() * m_vp.zoom;
            }
        }
        invalidateCache();
        update();
    }
    updateControlsUi();
}

void SplitReferencePane::commitPageJump() {
    if (!m_pageEdit)
        return;
    bool ok = false;
    const int n = m_pageEdit->text().trimmed().toInt(&ok);
    if (ok && n >= 1 && n <= pageCount())
        goToPage(n - 1);
    else
        m_pageEdit->setText(QString::number(m_pageIndex + 1));
    m_pageEdit->clearFocus();
}

void SplitReferencePane::clearIndexPopupWidgets() {
    if (!m_indexHost)
        return;
    if (QLayout* old = m_indexHost->layout()) {
        QLayoutItem* it = nullptr;
        while ((it = old->takeAt(0)) != nullptr) {
            if (QWidget* w = it->widget())
                w->deleteLater();
            delete it;
        }
        delete old;
    }
}

void SplitReferencePane::toggleIndexPopup() {
    if (!m_indexCard)
        return;
    if (m_indexCard->isVisible()) {
        closeIndexPopup();
        return;
    }
    rebuildIndexPopup();
    const int cardW = std::min(266, std::max(220, width() - 20));
    const int cardH = std::min(400, std::max(160, height() - (m_topBarInset + 64)));
    const int cardX = std::clamp(m_bar->x() + m_indexBtn->x() - 60, 10, std::max(10, width() - cardW - 10));
    const int cardY = m_bar->geometry().bottom() + 6;
    m_indexCard->setGeometry(cardX, cardY, cardW, cardH);
    if (m_indexTabSeg)
        m_indexTabSeg->setGeometry(10, 10, cardW - 20, 28);
    m_indexScroll->setGeometry(6, 44, cardW - 12, cardH - 50);
    m_indexCard->show();
    m_indexCard->raise();
    m_indexBtn->setChecked(true);
}

void SplitReferencePane::closeIndexPopup() {
    if (m_indexCard && m_indexCard->isVisible()) {
        m_indexCard->hide();
        // Liberar miniaturas de inmediato al cerrar el selector (0 RAM residual).
        clearIndexPopupWidgets();
    }
    if (m_indexBtn)
        m_indexBtn->setChecked(false);
}

void SplitReferencePane::rebuildIndexPopup() {
    if (!m_indexHost)
        return;
    clearIndexPopupWidgets();

    if (m_indexTab == 0) {
        auto* grid = new QGridLayout(m_indexHost);
        grid->setContentsMargins(6, 4, 6, 8);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(8);
        const int total = pageCount();
        for (int i = 0; i < total; ++i) {
            QString pdfPath;
            int pdfPage = -1;
            double aspect = 0.78;
            if (m_source == SourceKind::SameDocument && m_canvas) {
                const auto ref = m_canvas->pdfPageRef(i);
                pdfPath = ref.path;
                pdfPage = ref.pdfPageIndex;
                if (ref.aspectRatio > 0.1)
                    aspect = ref.aspectRatio;
            } else if (m_source == SourceKind::ExternalPdf && i < m_externalPages.size()) {
                for (const auto& img : m_externalPages[i].images) {
                    if (img.isPdfPage && img.pdfPageIndex >= 0 && !img.pdfSourcePath.isEmpty()) {
                        pdfPath = img.pdfSourcePath;
                        pdfPage = img.pdfPageIndex;
                        if (img.rect.height() > 1.0)
                            aspect = img.rect.width() / img.rect.height();
                        break;
                    }
                }
            }
            auto* thumb = new SplitMiniThumb(i, pdfPath, pdfPage, aspect, i == m_pageIndex, m_dark, m_indexHost);
            thumb->onClicked = [this](int p) {
                closeIndexPopup();
                goToPage(p);
            };
            grid->addWidget(thumb, i / 2, i % 2);
        }
        return;
    }

    auto* vbox = new QVBoxLayout(m_indexHost);
    vbox->setContentsMargins(4, 4, 4, 4);
    vbox->setSpacing(2);

    auto addHeader = [&](const QString& text) {
        auto* lbl = new QLabel(text, m_indexHost);
        lbl->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: 700; padding: 6px 8px 2px 8px;")
                               .arg(m_pal.muted.name()));
        vbox->addWidget(lbl);
    };
    auto addRow = [&](const QString& title, int pageIdx) {
        auto* row = new SplitIndexRow(title, pageIdx, pageIdx == m_pageIndex, m_dark, m_indexHost);
        row->onClicked = [this](int p) {
            closeIndexPopup();
            goToPage(p);
        };
        vbox->addWidget(row);
    };

    int rowsAdded = 0;
    if (m_source == SourceKind::SameDocument && m_canvas) {
        bool hasCustom = false;
        for (int i = 0; i < m_canvas->pageCount(); ++i) {
            const QString t = m_canvas->pageTitle(i).trimmed();
            if (!t.isEmpty()) {
                if (!hasCustom) {
                    addHeader(QStringLiteral("MIS MARCADORES Y APUNTES"));
                    hasCustom = true;
                }
                addRow(t, i);
                ++rowsAdded;
            }
        }
        const auto bms = m_canvas->pdfBookmarks();
        if (!bms.isEmpty()) {
            addHeader(QStringLiteral("ÍNDICE DEL PDF"));
            for (const auto& bm : bms) {
                addRow(bm.title, bm.page);
                ++rowsAdded;
            }
        }
    } else if (m_source == SourceKind::ExternalPdf && !m_externalPdfPath.isEmpty()) {
        const auto bms = PdfPageCache::bookmarksFor(m_externalPdfPath);
        if (!bms.isEmpty()) {
            addHeader(QStringLiteral("ÍNDICE DEL PDF"));
            for (const auto& bm : bms) {
                addRow(bm.title, bm.page);
                ++rowsAdded;
            }
        }
    }

    if (rowsAdded == 0) {
        addHeader(QStringLiteral("PÁGINAS"));
        const int total = std::min(pageCount(), 120);
        for (int i = 0; i < total; ++i)
            addRow(QStringLiteral("Página %1").arg(i + 1), i);
    }
    vbox->addStretch(1);
}

void SplitReferencePane::fitPageToView() {
    const PageData* pg = activePage();
    if (!pg || width() <= 16 || height() <= 16)
        return;
    const QRectF sheet = activeSheetRect(*pg);
    const int topPad = m_topBarInset + 52;
    const int availW = std::max(60, width() - 28);
    const int availH = std::max(60, height() - topPad - 20);
    if (!sheet.isEmpty() && sheet.width() > 1.0 && sheet.height() > 1.0) {
        const double z = std::clamp(std::min(availW / sheet.width(), availH / sheet.height()), 0.15, 4.0);
        m_vp.zoom = z;
        m_vp.x = (width() - sheet.width() * z) * 0.5 - sheet.left() * z;
        m_vp.y = topPad + (availH - sheet.height() * z) * 0.5 - sheet.top() * z;
    } else {
        m_vp = {width() * 0.5, topPad + availH * 0.5, 1.0};
    }
    invalidateCache();
    update();
}

QPointF SplitReferencePane::screenToWorld(const QPointF& screen) const {
    const double z = std::max(0.05, m_vp.zoom);
    return {(screen.x() - m_vp.x) / z, (screen.y() - m_vp.y) / z};
}

void SplitReferencePane::invalidateCache() {
    m_cacheDirty = true;
}

void SplitReferencePane::layoutControls() {
    if (!m_bar)
        return;
    const bool showNotes = (m_canvas && m_canvas->notesPageIndexForPage(m_canvas->currentPageIndex()) >= 0);
    m_notesBtn->setVisible(showNotes);

    int x = 8;
    const int h = 36;
    const int cy = (h - 26) / 2;

    const int srcW = (m_source == SourceKind::ExternalPdf) ? 78 : 70;
    m_sourceBtn->setGeometry(x, cy, srcW, 26);
    x += srcW + 4;

    if (showNotes) {
        m_notesBtn->setGeometry(x, cy, 66, 26);
        x += 70;
    }

    m_prevBtn->move(x, cy);
    x += 26;

    m_pageEdit->setGeometry(x, cy + 2, 36, 22);
    x += 40;

    const int totalW = 36;
    static_cast<SplitControlBar*>(m_bar)->setTotalTextRect(QRectF(x, 0, totalW, h));
    x += totalW;

    m_nextBtn->move(x, cy);
    x += 28;

    m_indexBtn->setGeometry(x, cy, 62, 26);
    x += 66;

    m_editHereBtn->setGeometry(x, cy, 102, 26);
    x += 106;

    m_swapBtn->setGeometry(x, cy, 28, 26);
    x += 32;

    m_closeBtn->move(x, cy);
    x += 32;

    const int barW = std::min(x, std::max(220, width() - 16));
    const int barX = std::max(8, (width() - barW) / 2);
    const int barY = m_topBarInset + 10;
    m_bar->setGeometry(barX, barY, barW, h);
    m_bar->raise();
}

void SplitReferencePane::updateControlsUi() {
    if (!m_bar)
        return;
    m_sourceBtn->setText(m_source == SourceKind::ExternalPdf
                             ? QStringLiteral("Mismo doc")
                             : QStringLiteral("Otro PDF"));
    const int total = pageCount();
    const int cur = std::clamp(m_pageIndex, 0, total - 1);
    if (m_pageEdit && !m_pageEdit->hasFocus())
        m_pageEdit->setText(QString::number(cur + 1));
    static_cast<SplitControlBar*>(m_bar)->setTotalText(QStringLiteral("/ %1").arg(total));
    m_prevBtn->setEnabled(cur > 0);
    m_nextBtn->setEnabled(cur + 1 < total);
    layoutControls();
}

void SplitReferencePane::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    layoutControls();
    closeIndexPopup();
    if (m_cache.isNull() && !m_userZoomed)
        fitPageToView();
    else
        invalidateCache();
}

void SplitReferencePane::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    cancelActivePointer();
    closeIndexPopup();
    m_cache = QImage();
    m_cacheDirty = true;
}

void SplitReferencePane::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    if (!m_tabletDown && m_panning)
        cancelActivePointer();
}

void SplitReferencePane::rebuildCache() {
    const double dpr = devicePixelRatioF();
    const QSize pixels(std::max(1, int(std::ceil(width() * dpr))),
                       std::max(1, int(std::ceil(height() * dpr))));
    if (m_cache.size() != pixels || m_cache.devicePixelRatio() != dpr) {
        m_cache = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        m_cache.setDevicePixelRatio(dpr);
    }

    const ThemeConfig theme = m_canvas
        ? effectiveThemeConfig(m_canvas->themeId(), m_canvas->customBackground())
        : getThemeConfig(m_dark ? ThemeId::DarkBoard : ThemeId::PaperLight);
    const QColor deskColor = theme.isDark ? theme.background.darker(135) : QColor("#e4e7ee");
    m_cache.fill(deskColor);

    const PageData* pg = activePage();
    if (!pg) {
        m_cacheDirty = false;
        return;
    }

    QPainter p(&m_cache);
    p.translate(m_vp.x, m_vp.y);
    p.scale(m_vp.zoom, m_vp.zoom);
    const QRectF visible(screenToWorld(QPointF(0, 0)), screenToWorld(QPointF(width(), height())));

    bool hasPdf = false;
    for (const auto& img : pg->images) {
        if (img.isPdfPage && !img.rect.isEmpty()) {
            hasPdf = true;
            break;
        }
    }
    const QRectF sheet = hasPdf ? QRectF() : activeSheetRect(*pg);
    const BackgroundTemplate tpl = pg->background.value_or(
        m_canvas ? m_canvas->backgroundTemplate() : BackgroundTemplate::Dots);
    const double tplScale = m_canvas ? m_canvas->templateScale() : 1.0;

    if (!hasPdf && !sheet.isEmpty()) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(sheet.translated(0, 4.0 / m_vp.zoom), QColor(0, 0, 0, theme.isDark ? 65 : 28));
        p.fillRect(sheet, theme.background);
        if (pg->backdrop && pg->backdrop->isValid())
            drawPageBackdrop(p, sheet, *pg->backdrop);
        const bool lightBackdrop = pg->backdrop && pg->backdrop->isValid()
            && pg->backdrop->solidColor.lightness() > 140;
        const ThemeConfig& gridTheme = (lightBackdrop && theme.isDark)
            ? getThemeConfig(ThemeId::PaperLight)
            : theme;
        p.save();
        p.setClipRect(sheet, Qt::IntersectClip);
        drawBackgroundTemplate(p, tpl, gridTheme, m_vp, sheet.intersected(visible), tplScale, sheet);
        p.restore();
        p.setPen(QPen(theme.isDark ? QColor(255, 255, 255, 38) : QColor(15, 23, 42, 36), 1.2 / m_vp.zoom));
        p.setBrush(Qt::NoBrush);
        p.drawRect(sheet);
        p.restore();
        p.setClipRect(sheet, Qt::IntersectClip);
    } else if (!hasPdf) {
        p.fillRect(visible, theme.background);
        drawBackgroundTemplate(p, tpl, theme, m_vp, visible, tplScale);
    }

    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& img : pg->images) {
            if (img.isPdfPage != (pass == 0) || !img.rect.intersects(visible))
                continue;
            if (img.isPdfPage) {
                p.fillRect(img.rect.translated(4.0 / m_vp.zoom, 5.0 / m_vp.zoom), QColor(0, 0, 0, 38));
                p.fillRect(img.rect, Qt::white);
                drawPdfPage(p, img, m_vp, dpr, visible);
            } else if (!img.image.isNull()) {
                p.save();
                if (img.opacity < 0.999)
                    p.setOpacity(p.opacity() * img.opacity);
                if (img.flippedH || std::abs(img.rotationDeg) > 1e-3) {
                    const QPointF c = img.rect.center();
                    p.translate(c);
                    if (std::abs(img.rotationDeg) > 1e-3)
                        p.rotate(img.rotationDeg);
                    if (img.flippedH)
                        p.scale(-1.0, 1.0);
                    p.translate(-c);
                }
                p.drawImage(img.rect, img.image);
                p.restore();
            }
        }
    }

    const bool lightBackdrop = pg->backdrop && pg->backdrop->isValid()
        && pg->backdrop->solidColor.lightness() > 140;
    const bool lightHlBg = !theme.isDark || hasPdf || lightBackdrop;

    for (const auto& sh : pg->shapes) {
        if (sh.kind == ShapeKind::ShadedRegion && sh.bounds.intersects(visible))
            drawShape(p, sh);
    }
    for (const auto& st : pg->strokes) {
        if (st.tool == ToolType::Highlighter && st.bounds.intersects(visible))
            drawStroke(p, st, lightHlBg);
    }
    for (const auto& sh : pg->shapes) {
        if (sh.kind != ShapeKind::ShadedRegion && sh.bounds.intersects(visible))
            drawShape(p, sh);
    }
    for (const auto& st : pg->strokes) {
        if (st.tool != ToolType::Highlighter && st.bounds.intersects(visible))
            drawStroke(p, st, lightHlBg);
    }
    for (const auto& tx : pg->texts) {
        if (tx.bounds.isEmpty() || tx.bounds.intersects(visible))
            drawRichTextItem(p, tx, theme.isDark);
    }
    for (const auto& na : pg->noteAnchors) {
        drawNoteAnchor(p, na, false);
    }

    m_cacheVp = m_vp;
    m_cacheDirty = false;
}

void SplitReferencePane::paintEvent(QPaintEvent*) {
    const double dpr = devicePixelRatioF();
    const QSize pixels(std::max(1, int(std::ceil(width() * dpr))),
                       std::max(1, int(std::ceil(height() * dpr))));
    if (m_cacheDirty || m_cache.size() != pixels || m_cache.devicePixelRatio() != dpr)
        rebuildCache();

    QPainter p(this);
    p.drawImage(QPointF(0, 0), m_cache);
}

void SplitReferencePane::wheelEvent(QWheelEvent* event) {
    const QPointF pos = event->position();
    if (m_indexCard && m_indexCard->isVisible() && m_indexCard->geometry().contains(pos.toPoint())) {
        event->ignore();
        return;
    }
    if (m_bar && m_bar->geometry().contains(pos.toPoint())) {
        const int dy = event->angleDelta().y();
        if (dy != 0)
            goToPage(m_pageIndex + (dy < 0 ? 1 : -1));
        event->accept();
        return;
    }
    const double delta = event->angleDelta().y();
    if (std::abs(delta) < 1e-3)
        return;
    const double factor = std::pow(1.0015, delta);
    const double nextZoom = std::clamp(m_vp.zoom * factor, 0.15, 8.0);
    const QPointF worldBefore = screenToWorld(pos);
    m_vp.zoom = nextZoom;
    m_vp.x = pos.x() - worldBefore.x() * nextZoom;
    m_vp.y = pos.y() - worldBefore.y() * nextZoom;
    m_userZoomed = true;
    invalidateCache();
    update();
    event->accept();
}

bool SplitReferencePane::tryActivateLinkAt(const QPointF& world) {
    const PageData* pg = activePage();
    if (!pg)
        return false;

    const double pad = 4.0 / std::max(0.2, m_vp.zoom);
    for (const auto& na : pg->noteAnchors) {
        if (noteAnchorBadgeRect(na).adjusted(-pad, -pad, pad, pad).contains(world)) {
            if (m_source == SourceKind::SameDocument && m_canvas) {
                for (int i = 0; i < m_canvas->pageCount(); ++i) {
                    const PageData* p = m_canvas->pageDataAt(i);
                    if (p && p->id == na.targetPageId) {
                        goToPage(i);
                        return true;
                    }
                }
            }
        }
    }

    for (const auto& img : pg->images) {
        if (!img.isPdfPage || img.pdfPageIndex < 0 || img.pdfSourcePath.isEmpty()
            || !img.rect.contains(world))
            continue;
        const QPointF norm((world.x() - img.rect.left()) / img.rect.width(),
                           (world.y() - img.rect.top()) / img.rect.height());
        const auto links = PdfPageCache::linksForPage(img.pdfSourcePath, img.pdfPageIndex);
        for (const auto& lnk : links) {
            if (!lnk.rectNorm.contains(norm))
                continue;
            if (lnk.targetPage >= 0) {
                if (m_source == SourceKind::ExternalPdf) {
                    goToPage(lnk.targetPage);
                } else if (m_canvas) {
                    const int nbIdx = m_canvas->notebookPageIndexForPdfPage(img.pdfSourcePath, lnk.targetPage);
                    if (nbIdx >= 0)
                        goToPage(nbIdx);
                }
                return true;
            }
            if (lnk.url.isValid() && !lnk.url.isEmpty()) {
                QDesktopServices::openUrl(lnk.url);
                return true;
            }
        }
    }
    return false;
}

void SplitReferencePane::beginPan(const QPointF& screenPos) {
    closeIndexPopup();
    if (m_pageEdit && m_pageEdit->hasFocus())
        m_pageEdit->clearFocus();
    m_panning = true;
    m_panStartScreen = screenPos;
    m_panStartVp = QPointF(m_vp.x, m_vp.y);
    setCursor(Qt::ClosedHandCursor);
}

void SplitReferencePane::movePan(const QPointF& screenPos) {
    if (!m_panning)
        return;
    const QPointF delta = screenPos - m_panStartScreen;
    m_vp.x = m_panStartVp.x() + delta.x();
    m_vp.y = m_panStartVp.y() + delta.y();
    invalidateCache();
    update();
}

void SplitReferencePane::endPan(const QPointF& screenPos) {
    if (!m_panning)
        return;
    m_panning = false;
    unsetCursor();
    setCursor(Qt::ArrowCursor);
    if (pointDistance(screenPos, m_panStartScreen) < 6.0)
        tryActivateLinkAt(screenToWorld(screenPos));
}

void SplitReferencePane::mousePressEvent(QMouseEvent* event) {
    if (m_tabletDown)
        return;
    if ((m_bar && m_bar->geometry().contains(event->pos()))
        || (m_indexCard && m_indexCard->isVisible() && m_indexCard->geometry().contains(event->pos()))) {
        event->ignore();
        return;
    }
    beginPan(event->position());
    event->accept();
}

void SplitReferencePane::mouseMoveEvent(QMouseEvent* event) {
    if (m_tabletDown)
        return;
    if (m_panning && event->buttons() == Qt::NoButton) {
        endPan(event->position());
        return;
    }
    movePan(event->position());
    event->accept();
}

void SplitReferencePane::mouseReleaseEvent(QMouseEvent* event) {
    if (m_tabletDown)
        return;
    endPan(event->position());
    event->accept();
}

void SplitReferencePane::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton
        && !(m_bar && m_bar->geometry().contains(event->pos()))) {
        m_userZoomed = false;
        fitPageToView();
        event->accept();
    }
}

void SplitReferencePane::tabletEvent(QTabletEvent* event) {
    const QPoint pt = event->position().toPoint();
    if ((m_bar && m_bar->geometry().contains(pt))
        || (m_indexCard && m_indexCard->isVisible() && m_indexCard->geometry().contains(pt))) {
        cancelActivePointer();
        event->ignore();
        return;
    }
    if (event->type() == QEvent::TabletPress) {
        m_tabletDown = true;
        beginPan(event->position());
        event->accept();
    } else if (event->type() == QEvent::TabletMove && m_tabletDown) {
        movePan(event->position());
        event->accept();
    } else if (event->type() == QEvent::TabletRelease) {
        m_tabletDown = false;
        endPan(event->position());
        event->accept();
    } else {
        event->ignore();
    }
}

} // namespace finily
