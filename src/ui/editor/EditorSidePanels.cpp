#include "ui/editor/EditorSidePanels.h"

#include "core/Utils.h"
#include "engine/SlideBlocks.h"
#include "engine/SlideTemplates.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <algorithm>

namespace finily {

namespace {

class ElementTileWidget : public QWidget {
    Q_OBJECT

public:
    ElementTileWidget(const QString& title, const QPixmap& thumb, bool custom, QWidget* parent)
        : QWidget(parent),
          m_title(title),
          m_thumb(thumb),
          m_custom(custom) {
        setFixedSize(124, 78);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
        m_pal = editorPaletteFor(false);
    }

    void applyEditorTheme(bool dark) {
        m_pal = editorPaletteFor(dark);
        update();
    }

signals:
    void clicked();
    void contextMenuRequested(const QPoint& globalPos);

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r(rect());
        p.setPen(QPen(m_hovered ? m_pal.border : m_pal.borderSoft, 1.0));
        p.setBrush(m_hovered ? m_pal.hover : m_pal.subtle);
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 10.0, 10.0);

        if (!m_thumb.isNull()) {
            const QRectF target(8.0, 6.0, width() - 16.0, 44.0);
            const QSizeF scaled = QSizeF(m_thumb.size()).scaled(target.size(), Qt::KeepAspectRatio);
            const QRectF dst(target.center().x() - scaled.width() * 0.5,
                             target.center().y() - scaled.height() * 0.5,
                             scaled.width(), scaled.height());
            p.drawPixmap(dst.toRect(), m_thumb);
        }

        p.setFont(editorFont(10.5, QFont::Medium));
        p.setPen(m_pal.text);
        const QRectF textR(6.0, height() - 23.0, width() - 12.0, 18.0);
        const QString elided = QFontMetricsF(p.font()).elidedText(m_title, Qt::ElideRight, textR.width());
        p.drawText(textR, Qt::AlignCenter, elided);
    }

    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()))
            emit clicked();
        else if (e->button() == Qt::RightButton && m_custom)
            emit contextMenuRequested(e->globalPosition().toPoint());
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    QString m_title;
    QPixmap m_thumb;
    bool m_custom = false;
    bool m_hovered = false;
    EditorPalette m_pal;
};

class PageThumbWidget : public QWidget {
    Q_OBJECT

public:
    PageThumbWidget(int pageIdx, const QString& pageTitle, const CanvasWidget::PdfPageRef& pdfRef,
                    bool active, bool presentation, QWidget* parent)
        : QWidget(parent),
          m_index(pageIdx),
          m_title(pageTitle),
          m_pdfRef(pdfRef),
          m_active(active),
          m_presentation(presentation) {
        const double ar = std::clamp(
            (pdfRef.aspectRatio > 0.1) ? pdfRef.aspectRatio : (presentation ? (16.0 / 9.0) : 0.78),
            0.45, 2.4);
        // Encajar respetando la proporción exacta con aire limpio a los lados.
        const double maxW = 184.0;
        const double maxH = (ar >= 1.05) ? 136.0 : 168.0;
        if (maxW / maxH > ar) {
            m_cardH = maxH;
            m_cardW = maxH * ar;
        } else {
            m_cardW = maxW;
            m_cardH = maxW / ar;
        }
        setFixedSize(206, int(std::ceil(m_cardH)) + 36);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
        setAcceptDrops(true);
        m_pal = editorPaletteFor(false);
    }

    int pageIndex() const { return m_index; }
    const CanvasWidget::PdfPageRef& pdfRef() const { return m_pdfRef; }
    QSize requestedThumbPixels() const {
        return QSize(std::max(32, int(std::lround(m_cardW * 1.5))),
                     std::max(32, int(std::lround(m_cardH * 1.5))));
    }

    void setActive(bool active) {
        if (m_active == active)
            return;
        m_active = active;
        update();
    }

    void onPdfThumbnailReady(const QString& path, int pdfPage) {
        if (!m_pdfRef.valid() || m_pdfRef.pdfPageIndex != pdfPage || m_pdfRef.path != path)
            return;
        const QImage ready = PdfPageCache::instance().requestThumbnail(path, pdfPage, requestedThumbPixels());
        if (!ready.isNull()) {
            m_thumb = ready;
            m_thumbLoaded = true;
            update();
        }
    }

    void setLazyLoader(std::function<QImage(int)> loader) {
        m_loader = std::move(loader);
    }

    void applyEditorTheme(bool dark) {
        m_pal = editorPaletteFor(dark);
        update();
    }

signals:
    void clicked(int index);
    void menuButtonClicked(int index, QWidget* anchor);
    void contextMenuRequested(int index, const QPoint& globalPos);
    void pageDropped(int fromIndex, int toIndex);

protected:
    QRectF cardRect() const {
        return QRectF((width() - m_cardW) * 0.5, 6.0, m_cardW, m_cardH);
    }

    QRectF moreButtonRect() const {
        const QRectF c = cardRect();
        return QRectF(c.right() - 28.0, c.top() + 6.0, 22.0, 22.0);
    }

    void paintEvent(QPaintEvent*) override {
        if (!m_thumbLoaded) {
            if (m_pdfRef.valid()) {
                const QImage cached = PdfPageCache::instance().requestThumbnail(
                    m_pdfRef.path, m_pdfRef.pdfPageIndex, requestedThumbPixels());
                if (!cached.isNull()) {
                    m_thumb = cached;
                    m_thumbLoaded = true;
                }
            } else if (m_loader) {
                m_thumbLoaded = true;
                m_thumb = m_loader(m_index);
            }
        }
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        if (m_dropHighlight) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.accent);
            p.drawRoundedRect(QRectF(14.0, 1.0, width() - 28.0, 3.0), 1.5, 1.5);
        }

        const QRectF card = cardRect();
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 34));
        p.drawRoundedRect(card.translated(0.0, 2.5), 8.0, 8.0);

        QPainterPath clip;
        clip.addRoundedRect(card, 8.0, 8.0);
        p.save();
        p.setClipPath(clip);
        if (!m_thumb.isNull()) {
            p.drawImage(card, m_thumb);
        } else {
            p.fillRect(card, m_pdfRef.valid() ? QColor("#FFFFFF") : m_pal.surfaceSolid);
            // Placeholder sutil de líneas mientras termina el render asíncrono (~5 ms)
            if (m_pdfRef.valid()) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(15, 23, 42, 18));
                p.drawRoundedRect(QRectF(card.left() + 14, card.top() + 18, card.width() * 0.55, 6), 3, 3);
                p.drawRoundedRect(QRectF(card.left() + 14, card.top() + 32, card.width() * 0.78, 4), 2, 2);
                p.drawRoundedRect(QRectF(card.left() + 14, card.top() + 42, card.width() * 0.68, 4), 2, 2);
            }
        }
        p.restore();

        p.setPen(QPen(m_active ? m_pal.accent : m_pal.border, m_active ? 2.2 : 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(card, 8.0, 8.0);

        // Botón visible "⋯" en tarjeta activa o con hover (cómodo con lápiz Wacom)
        if (m_hovered || m_active) {
            const QRectF mr = moreButtonRect();
            p.setPen(Qt::NoPen);
            p.setBrush(m_moreHovered ? m_pal.accent : QColor(24, 25, 32, 215));
            p.drawRoundedRect(mr, 6.0, 6.0);
            const QColor dotCol = m_moreHovered ? m_pal.accentFg : QColor("#F4F4F5");
            p.setBrush(dotCol);
            for (int d = -1; d <= 1; ++d)
                p.drawEllipse(QPointF(mr.center().x() + d * 4.5, mr.center().y()), 1.35, 1.35);
        }

        // Número de página + etiqueta/título opcional
        const QFont f = editorFont(11.5, m_active ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        p.setPen(m_active ? m_pal.text : m_pal.muted);
        const QString rawLabel = m_title.isEmpty()
            ? QString::number(m_index + 1)
            : QStringLiteral("%1 · %2").arg(m_index + 1).arg(m_title);
        const QFontMetricsF fm(f);
        const QString elided = fm.elidedText(rawLabel, Qt::ElideRight, width() - 16.0);
        p.drawText(QRectF(8.0, card.bottom() + 6.0, width() - 16.0, 20.0), Qt::AlignCenter, elided);
    }

    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; m_moreHovered = false; update(); }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton)
            m_pressPos = e->position();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        const bool mh = (m_hovered || m_active) && moreButtonRect().contains(e->position());
        if (mh != m_moreHovered) {
            m_moreHovered = mh;
            update();
        }
        if ((e->buttons() & Qt::LeftButton) && !moreButtonRect().contains(m_pressPos)) {
            const QPointF delta = e->position() - m_pressPos;
            if (std::hypot(delta.x(), delta.y()) >= QApplication::startDragDistance()) {
                auto* drag = new QDrag(this);
                auto* mime = new QMimeData();
                mime->setData(QStringLiteral("application/x-finily-page-index"), QByteArray::number(m_index));
                drag->setMimeData(mime);
                if (!m_thumb.isNull())
                    drag->setPixmap(QPixmap::fromImage(m_thumb).scaled(72, 92, Qt::KeepAspectRatio, Qt::SmoothTransformation));
                drag->exec(Qt::MoveAction);
            }
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos())) {
            if ((m_hovered || m_active) && moreButtonRect().contains(e->position()))
                emit menuButtonClicked(m_index, this);
            else
                emit clicked(m_index);
        } else if (e->button() == Qt::RightButton) {
            emit contextMenuRequested(m_index, e->globalPosition().toPoint());
        }
    }
    void dragEnterEvent(QDragEnterEvent* e) override {
        if (e->mimeData()->hasFormat(QStringLiteral("application/x-finily-page-index"))) {
            e->acceptProposedAction();
            m_dropHighlight = true;
            update();
        }
    }
    void dragLeaveEvent(QDragLeaveEvent*) override {
        m_dropHighlight = false;
        update();
    }
    void dropEvent(QDropEvent* e) override {
        m_dropHighlight = false;
        update();
        const QByteArray raw = e->mimeData()->data(QStringLiteral("application/x-finily-page-index"));
        bool ok = false;
        const int fromIdx = raw.toInt(&ok);
        if (ok && fromIdx >= 0 && fromIdx != m_index) {
            e->acceptProposedAction();
            emit pageDropped(fromIdx, m_index);
        }
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    int m_index = 0;
    QString m_title;
    CanvasWidget::PdfPageRef m_pdfRef;
    QImage m_thumb;
    bool m_thumbLoaded = false;
    std::function<QImage(int)> m_loader;
    bool m_active = false;
    bool m_hovered = false;
    bool m_moreHovered = false;
    bool m_dropHighlight = false;
    bool m_presentation = false;
    qreal m_cardW = 138.0;
    qreal m_cardH = 174.0;
    QPointF m_pressPos;
    EditorPalette m_pal;
};

class IndexRowWidget : public QWidget {
    Q_OBJECT

public:
    IndexRowWidget(const QString& title, int pageIdx, int indentLevel, bool active, bool isCustom, QWidget* parent)
        : QWidget(parent),
          m_title(title),
          m_pageIndex(pageIdx),
          m_level(indentLevel),
          m_active(active),
          m_isCustom(isCustom) {
        setFixedHeight(34);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
        m_pal = editorPaletteFor(false);
    }

    int pageIndex() const { return m_pageIndex; }
    void setActive(bool active) {
        if (m_active == active)
            return;
        m_active = active;
        update();
    }

    void applyEditorTheme(bool dark) {
        m_pal = editorPaletteFor(dark);
        update();
    }

signals:
    void clicked(int pageIdx);
    void editRequested(int pageIdx);

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (m_active || m_hovered) {
            QColor bg = m_pal.hover;
            if (m_active) {
                bg = m_pal.accent;
                bg.setAlphaF(0.14);
            }
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(rect().adjusted(2, 1, -2, -1), 8.0, 8.0);
        }
        const qreal left = 10.0 + m_level * 12.0;
        const QFont f = editorFont(m_level == 0 ? 11.5 : 11.0, m_active ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        p.setPen(m_active ? m_pal.text : (m_level == 0 ? m_pal.text : m_pal.muted));
        const QFontMetricsF fm(f);
        const qreal rightPad = 36.0;
        const QString elided = fm.elidedText(m_title, Qt::ElideRight, std::max(40.0, width() - left - rightPad));
        p.drawText(QRectF(left, 0, width() - left - rightPad, height()), Qt::AlignLeft | Qt::AlignVCenter, elided);

        p.setFont(editorFont(10.5, QFont::Medium));
        p.setPen(m_pal.muted);
        p.drawText(QRectF(width() - 34.0, 0, 26.0, height()), Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(m_pageIndex + 1));
    }

    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()))
            emit clicked(m_pageIndex);
        else if (e->button() == Qt::RightButton && m_isCustom)
            emit editRequested(m_pageIndex);
    }

private:
    QString m_title;
    int m_pageIndex = 0;
    int m_level = 0;
    bool m_active = false;
    bool m_isCustom = false;
    bool m_hovered = false;
    EditorPalette m_pal;
};

class SlideBlockButton : public QWidget {
public:
    SlideBlockButton(const QString& label, const QString& icon, const QString& tip, bool dark, QWidget* parent)
        : QWidget(parent), m_label(label), m_icon(icon), m_pal(editorPaletteFor(dark)) {
        setFixedSize(78, 58);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(tip);
    }
    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(m_hovered ? m_pal.hover : m_pal.subtle);
        p.drawRoundedRect(rect(), 10.0, 10.0);
        const QColor fg = m_hovered ? m_pal.text : m_pal.icon;
        paintUiIcon(&p, QRectF((width() - 18.0) * 0.5, 7.0, 18.0, 18.0), m_icon, fg, QStringLiteral("ui"));
        p.setFont(editorFont(10.0, QFont::DemiBold));
        p.setPen(fg);
        p.drawText(QRectF(3.0, 28.0, width() - 6.0, 26.0), Qt::AlignCenter | Qt::AlignVCenter, m_label);
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    QString m_label;
    QString m_icon;
    bool m_hovered = false;
    EditorPalette m_pal;
};

class SlideBlocksSection : public EditorGlassCard {
public:
    explicit SlideBlocksSection(bool dark, QWidget* parent)
        : EditorGlassCard(parent) {
        setRole(Role::PopoverSolid);
        setCornerRadius(12.0);
        applyEditorTheme(dark);
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        EditorGlassCard::paintEvent(event);
        QPainter p(this);
        p.setFont(editorFont(11.5, QFont::DemiBold));
        p.setPen(m_pal.text);
        p.drawText(QRectF(10.0, 7.0, width() - 20.0, 20.0), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("Bloques de diapo"));
    }
};

} // namespace

// ---------------- EditorSlideLayoutPopover ----------------

EditorSlideLayoutPopover::EditorSlideLayoutPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::PopoverSolid);
    setCornerRadius(14.0);
    setFixedSize(286, 288);
    setMouseTracking(true);
    hide();
}

void EditorSlideLayoutPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
}

QRectF EditorSlideLayoutPopover::rowRect(int index) const {
    return QRectF(6.0, 6.0 + index * 46.0, width() - 12.0, 46.0);
}

void EditorSlideLayoutPopover::openAbove(const QRect& anchorInParent, const QSize& bounds) {
    m_hoverIndex = -1;
    const int margin = 10;
    const int x = std::clamp(anchorInParent.right() - width(), margin,
                             std::max(margin, bounds.width() - width() - margin));
    int y = anchorInParent.top() - height() - 8;
    if (y < margin)
        y = anchorInParent.bottom() + 8;
    y = std::clamp(y, margin, std::max(margin, bounds.height() - height() - margin));
    move(x, y);
    show();
    raise();
    emit visibilityChanged();
    update();
}

void EditorSlideLayoutPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const auto& layouts = slideLayoutCatalog();
    for (int i = 0; i < layouts.size(); ++i) {
        const QRectF row = rowRect(i);
        if (i == m_hoverIndex) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(row, 9.0, 9.0);
        }

        const QRectF slide(10.0, row.center().y() - 14.0, 50.0, 28.0);
        p.setPen(QPen(m_pal.border, 1.0));
        p.setBrush(m_pal.subtle);
        p.drawRoundedRect(slide, 3.0, 3.0);
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.accent);
        const int kind = int(layouts.at(i).kind);
        if (kind == int(SlideLayoutKind::TitleCover)) {
            p.drawRoundedRect(QRectF(slide.left() + 8, slide.top() + 7, 34, 3), 1.5, 1.5);
            p.setBrush(m_pal.muted);
            p.drawRoundedRect(QRectF(slide.left() + 13, slide.top() + 14, 24, 2), 1, 1);
            p.drawRoundedRect(QRectF(slide.left() + 17, slide.top() + 20, 16, 2), 1, 1);
        } else if (kind == int(SlideLayoutKind::ProblemHalfBoard)) {
            p.drawRect(QRectF(slide.left() + 1.5, slide.top() + 1.5, 21, 25));
            p.setBrush(m_pal.border);
            p.drawLine(QPointF(slide.center().x(), slide.top() + 2), QPointF(slide.center().x(), slide.bottom() - 2));
        } else if (kind == int(SlideLayoutKind::TopProblemFullBoard)) {
            p.drawRect(QRectF(slide.left() + 1.5, slide.top() + 1.5, 47, 7));
        } else if (kind == int(SlideLayoutKind::TheoryTwoColumns)) {
            p.drawRect(QRectF(slide.left() + 1.5, slide.top() + 1.5, 23, 25));
            p.setBrush(m_pal.border);
            p.drawLine(QPointF(slide.center().x(), slide.top() + 2), QPointF(slide.center().x(), slide.bottom() - 2));
        } else if (kind == int(SlideLayoutKind::ConceptFocus)) {
            p.drawRoundedRect(QRectF(slide.left() + 10, slide.top() + 4, 30, 3), 1.5, 1.5);
            for (int card = 0; card < 3; ++card)
                p.drawRoundedRect(QRectF(slide.left() + 5 + card * 14, slide.top() + 14, 11, 8), 1.5, 1.5);
        } else {
            p.drawRect(QRectF(slide.left() + 1.5, slide.top() + 1.5, 47, 4));
        }

        p.setFont(editorFont(11.5, QFont::DemiBold));
        p.setPen(m_pal.text);
        const QString title = QString::fromUtf8(layouts.at(i).title);
        p.drawText(QRectF(70.0, row.top() + 4.0, width() - 80.0, 17.0),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetricsF(p.font()).elidedText(title, Qt::ElideRight, width() - 80));
        p.setFont(editorFont(9.5, QFont::Medium));
        p.setPen(m_pal.muted);
        const QString subtitle = QString::fromUtf8(layouts.at(i).subtitle);
        p.drawText(QRectF(70.0, row.top() + 22.0, width() - 80.0, 18.0),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetricsF(p.font()).elidedText(subtitle, Qt::ElideRight, width() - 80));
    }
}

void EditorSlideLayoutPopover::mouseMoveEvent(QMouseEvent* event) {
    int hover = -1;
    for (int i = 0; i < slideLayoutCatalog().size(); ++i) {
        if (rowRect(i).contains(event->position())) {
            hover = i;
            break;
        }
    }
    if (hover != m_hoverIndex) {
        m_hoverIndex = hover;
        setCursor(hover >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorSlideLayoutPopover::leaveEvent(QEvent*) {
    if (m_hoverIndex != -1) {
        m_hoverIndex = -1;
        setCursor(Qt::ArrowCursor);
        update();
    }
}

void EditorSlideLayoutPopover::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    for (int i = 0; i < slideLayoutCatalog().size(); ++i) {
        if (rowRect(i).contains(event->position())) {
            const int kind = int(slideLayoutCatalog().at(i).kind);
            hide();
            emit visibilityChanged();
            emit layoutPicked(kind);
            return;
        }
    }
}

// ---------------- EditorElementsPanel (Panel Izquierdo de Stickers) ----------------

namespace {

class StickerImageTile : public QWidget {
public:
    StickerImageTile(const QPixmap& thumb, bool animated, bool favorite, bool dark, QWidget* parent)
        : QWidget(parent),
          m_thumb(thumb),
          m_animated(animated),
          m_favorite(favorite),
          m_dark(dark),
          m_pal(editorPaletteFor(dark)) {
        setFixedSize(74, 74);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
        setFocusPolicy(Qt::NoFocus);
    }

    std::function<void()> onClicked;
    std::function<void()> onRightClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const QRectF r = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
        // Estilo WhatsApp/Telegram: stickers sin caja ni borde en reposo; halo suave al pasar el puntero.
        if (m_hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(r, 12.0, 12.0);
        }

        if (!m_thumb.isNull()) {
            const qreal pad = m_hovered ? 4.0 : 6.0;
            const QRectF box = r.adjusted(pad, pad, -pad, -pad);
            const QSizeF scaled = QSizeF(m_thumb.size()).scaled(box.size(), Qt::KeepAspectRatio);
            const QRectF dst(box.center().x() - scaled.width() * 0.5,
                             box.center().y() - scaled.height() * 0.5,
                             scaled.width(), scaled.height());
            p.drawPixmap(dst.toRect(), m_thumb);
        }

        if (m_favorite) {
            paintUiIcon(&p, QRectF(r.left() + 4.0, r.top() + 4.0, 12.0, 12.0),
                        QStringLiteral("star"), QColor("#FACC15"), QStringLiteral("ui"));
        }

        if (m_animated) {
            const QRectF badge(r.right() - 28.0, r.bottom() - 16.0, 26.0, 14.0);
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(15, 23, 42, 200) : QColor(24, 24, 27, 185));
            p.drawRoundedRect(badge, 4.0, 4.0);
            p.setFont(editorFont(8.0, QFont::Bold));
            p.setPen(Qt::white);
            p.drawText(badge, Qt::AlignCenter, QStringLiteral("GIF"));
        }
    }

    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (!rect().contains(e->pos()))
            return;
        if (e->button() == Qt::LeftButton && onClicked)
            onClicked();
        else if (e->button() == Qt::RightButton && onRightClicked)
            onRightClicked();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    QPixmap m_thumb;
    bool m_animated = false;
    bool m_favorite = false;
    bool m_dark = false;
    EditorPalette m_pal;
    bool m_hovered = false;
};

class StickerPackIconBtn : public QWidget {
public:
    StickerPackIconBtn(const QString& packName, const QPixmap& icon, bool active, bool dark, QWidget* parent,
                       const QString& svgIconName = {})
        : QWidget(parent),
          m_icon(icon),
          m_svgIconName(svgIconName),
          m_active(active),
          m_dark(dark),
          m_pal(editorPaletteFor(dark)) {
        setFixedSize(34, 34);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(packName);
    }

    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const QRectF r(rect());
        if (m_active) {
            QColor bg = m_pal.accent;
            bg.setAlphaF(0.18);
            p.setPen(QPen(m_pal.accent, 1.3));
            p.setBrush(bg);
            p.drawRoundedRect(r.adjusted(1.0, 1.0, -1.0, -1.0), 9.0, 9.0);
        } else if (m_hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(r.adjusted(1.0, 1.0, -1.0, -1.0), 9.0, 9.0);
        }
        if (!m_svgIconName.isEmpty()) {
            const QColor fg = m_active ? m_pal.accent : m_pal.muted;
            paintUiIcon(&p, r.adjusted(8.0, 8.0, -8.0, -8.0), m_svgIconName, fg, QStringLiteral("ui"));
        } else if (!m_icon.isNull()) {
            const QRectF box = r.adjusted(5.0, 5.0, -5.0, -5.0);
            const QSizeF sc = QSizeF(m_icon.size()).scaled(box.size(), Qt::KeepAspectRatio);
            const QRectF dst(box.center().x() - sc.width() * 0.5,
                             box.center().y() - sc.height() * 0.5, sc.width(), sc.height());
            p.drawPixmap(dst.toRect(), m_icon);
        }
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    QPixmap m_icon;
    QString m_svgIconName;
    bool m_active = false;
    bool m_dark = false;
    EditorPalette m_pal;
    bool m_hovered = false;
};

QStringList stickerImageFilters() {
    return {QStringLiteral("*.webp"), QStringLiteral("*.gif"), QStringLiteral("*.png"),
            QStringLiteral("*.jpg"), QStringLiteral("*.jpeg")};
}

bool extractStickerArchive(const QString& src, const QString& dstDir) {
    // Los packs de WhatsApp (.wastickers / .enc / .zip) son archivos ZIP.
    // En Linux, GNU tar no soporta ZIP, así que probamos unzip primero y
    // luego bsdtar / tar como respaldo para otros formatos comprimidos.
    const QVector<QPair<QString, QStringList>> extractors = {
        {QStringLiteral("unzip"), {QStringLiteral("-o"), QStringLiteral("-q"), src, QStringLiteral("-d"), dstDir}},
        {QStringLiteral("bsdtar"), {QStringLiteral("-xf"), src, QStringLiteral("-C"), dstDir}},
        {QStringLiteral("tar"), {QStringLiteral("-xf"), src, QStringLiteral("-C"), dstDir}},
    };

    bool extracted = false;
    for (const auto& [prog, args] : extractors) {
        if (QProcess::execute(prog, args) == 0) {
            extracted = true;
            break;
        }
    }
    if (!extracted)
        return false;

    // Aplanar imágenes extraídas dentro de subcarpetas al directorio del pack.
    const QDir rootDir(dstDir);
    QDirIterator it(dstDir, stickerImageFilters(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString filePath = it.next();
        const QFileInfo fi(filePath);
        if (fi.absolutePath() == rootDir.absolutePath())
            continue;
        QString targetPath = rootDir.filePath(fi.fileName());
        int suffix = 1;
        while (QFile::exists(targetPath)) {
            targetPath = rootDir.filePath(
                QStringLiteral("%1_%2.%3").arg(fi.completeBaseName()).arg(suffix++).arg(fi.suffix()));
        }
        QFile::rename(filePath, targetPath);
    }

    return !rootDir.entryList(stickerImageFilters(), QDir::Files).isEmpty();
}

} // namespace

EditorElementsPanel::EditorElementsPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setRole(Role::SidePanel);
    setCornerRadius(16.0);
    setFixedWidth(340);
    hide();

    m_closeBtn = new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), this);
    m_closeBtn->setFixedSize(26, 26);
    m_closeBtn->setIconSizePx(14.0);
    connect(m_closeBtn, &EditorIconButton::clicked, this, &EditorElementsPanel::closeRequested);

    m_importBtn = new EditorChipButton(QStringLiteral("+ Importar"), this);
    m_importBtn->setToolTip(QStringLiteral("Importar pack de WhatsApp (.enc / .wastickers / .zip) o imágenes"));
    connect(m_importBtn, &EditorChipButton::clicked, this, &EditorElementsPanel::importPackDialog);

    m_filterSeg = new EditorSegControl(this);
    m_filterSeg->setOptions({QStringLiteral("Todos"), QStringLiteral("Stickers"), QStringLiteral("GIF")});
    m_filterSeg->setCurrentIndex(0);
    connect(m_filterSeg, &EditorSegControl::currentIndexChanged, this, [this](int idx) {
        m_filterMode = std::clamp(idx, 0, 2);
        rebuildGrid();
    });

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setStyleSheet(editorScrollAreaStyle(m_dark));
    m_gridHost = new QWidget();
    m_gridHost->setAttribute(Qt::WA_StyledBackground, false);
    m_gridHost->setStyleSheet(QStringLiteral("background: transparent;"));
    m_scroll->setWidget(m_gridHost);

    m_packDock = new QWidget(this);

    layoutChildren();
    rebuildGrid();
    rebuildPackDock();
}

QString EditorElementsPanel::packsRootDir() const {
    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/sticker-packs");
    QDir().mkpath(root);
    return root;
}

QStringList EditorElementsPanel::recentStickers() const {
    const QStringList raw = readAppSetting(QStringLiteral("stickers/recents")).toStringList();
    QStringList out;
    for (const QString& p : raw) {
        if (QFileInfo::exists(p) && !out.contains(p))
            out.append(p);
    }
    return out;
}

QStringList EditorElementsPanel::favoriteStickers() const {
    const QStringList raw = readAppSetting(QStringLiteral("stickers/favorites")).toStringList();
    QStringList out;
    for (const QString& p : raw) {
        if (QFileInfo::exists(p) && !out.contains(p))
            out.append(p);
    }
    return out;
}

void EditorElementsPanel::recordRecentSticker(const QString& path) {
    QStringList list = recentStickers();
    list.removeAll(path);
    list.prepend(path);
    while (list.size() > 12)
        list.removeLast();
    writeAppSetting(QStringLiteral("stickers/recents"), list);
}

void EditorElementsPanel::toggleFavoriteSticker(const QString& path) {
    QStringList list = favoriteStickers();
    if (list.contains(path))
        list.removeAll(path);
    else
        list.prepend(path);
    writeAppSetting(QStringLiteral("stickers/favorites"), list);
}

void EditorElementsPanel::setDropdownOpener(DropdownRequestFn fn) {
    m_dropdownOpener = std::move(fn);
}

void EditorElementsPanel::setStickerStyle(StickerStyle style) {
    m_style = style;
}

void EditorElementsPanel::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_closeBtn->applyEditorTheme(dark);
    m_importBtn->applyEditorTheme(dark);
    m_filterSeg->applyEditorTheme(dark);
    m_scroll->setStyleSheet(editorScrollAreaStyle(dark));
    rebuildGrid();
    rebuildPackDock();
}

void EditorElementsPanel::syncFromCanvas() {
    rebuildGrid();
    rebuildPackDock();
    layoutChildren();
}

void EditorElementsPanel::importPackDialog() {
    const QStringList files = QFileDialog::getOpenFileNames(
        window(),
        QStringLiteral("Importar stickers o pack de WhatsApp"),
        QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
        QStringLiteral("Stickers y packs (*.enc *.wastickers *.zip *.webp *.gif *.png *.jpg *.jpeg);;Todos (*)"));
    if (files.isEmpty())
        return;

    const QString root = packsRootDir();
    QString importedPack;
    for (const QString& src : files) {
        const QFileInfo fi(src);
        const QString ext = fi.suffix().toLower();
        if (ext == QLatin1String("enc") || ext == QLatin1String("wastickers") || ext == QLatin1String("zip")) {
            QString packName = fi.completeBaseName().trimmed();
            if (packName.isEmpty() || packName.startsWith(QStringLiteral("STK_PK-")))
                packName = QStringLiteral("Pack %1").arg(QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size() + 1);
            const QString dstDir = root + QLatin1Char('/') + packName;
            const bool existedBefore = QDir(dstDir).exists();
            QDir().mkpath(dstDir);
            if (extractStickerArchive(src, dstDir)) {
                importedPack = packName;
            } else if (!existedBefore) {
                QDir(dstDir).removeRecursively();
            }
        } else if (ext == QLatin1String("webp") || ext == QLatin1String("gif")
                   || ext == QLatin1String("png") || ext == QLatin1String("jpg") || ext == QLatin1String("jpeg")) {
            const QString packName = m_activePack.isEmpty() ? QStringLiteral("Mis stickers") : m_activePack;
            const QString dstDir = root + QLatin1Char('/') + packName;
            QDir().mkpath(dstDir);
            const QString dstPath = dstDir + QLatin1Char('/') + fi.fileName();
            if (QFile::exists(dstPath))
                QFile::remove(dstPath);
            QFile::copy(src, dstPath);
            importedPack = packName;
        }
    }
    if (!importedPack.isEmpty())
        m_activePack = importedPack;
    rebuildGrid();
    rebuildPackDock();
    layoutChildren();
}

void EditorElementsPanel::rebuildPackDock() {
    auto* oldLay = m_packDock->layout();
    if (oldLay) {
        QLayoutItem* it = nullptr;
        while ((it = oldLay->takeAt(0)) != nullptr) {
            if (it->widget())
                it->widget()->deleteLater();
            delete it;
        }
        delete oldLay;
    }

    const QString root = packsRootDir();
    const QStringList allPacks = QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    QStringList packs;
    for (const QString& pack : allPacks) {
        const QDir pdir(root + QLatin1Char('/') + pack);
        if (!pdir.entryList(stickerImageFilters(), QDir::Files).isEmpty())
            packs.append(pack);
    }
    const bool hasFav = m_packHeaders.contains(QStringLiteral("__fav__"));
    const bool hasRec = m_packHeaders.contains(QStringLiteral("__rec__"));
    if (packs.size() <= 1 && !hasFav && !hasRec) {
        m_packDock->hide();
        return;
    }

    auto* row = new QHBoxLayout(m_packDock);
    row->setContentsMargins(10, 4, 10, 4);
    row->setSpacing(6);

    auto jumpTo = [this](const QString& key) {
        m_activePack = key;
        if (QWidget* hdr = m_packHeaders.value(key))
            m_scroll->verticalScrollBar()->setValue(std::max(0, hdr->y() - 4));
        rebuildPackDock();
    };

    if (hasRec) {
        auto* recBtn = new StickerPackIconBtn(
            QStringLiteral("Recientes"), {}, m_activePack == QLatin1String("__rec__"),
            m_dark, m_packDock, QStringLiteral("clock"));
        recBtn->onClicked = [jumpTo] { jumpTo(QStringLiteral("__rec__")); };
        row->addWidget(recBtn);
    }
    if (hasFav) {
        auto* favBtn = new StickerPackIconBtn(
            QStringLiteral("Favoritos"), {}, m_activePack == QLatin1String("__fav__"),
            m_dark, m_packDock, QStringLiteral("star"));
        favBtn->onClicked = [jumpTo] { jumpTo(QStringLiteral("__fav__")); };
        row->addWidget(favBtn);
    }

    for (const QString& pack : packs) {
        const QDir pdir(root + QLatin1Char('/') + pack);
        const QStringList imgs = pdir.entryList(stickerImageFilters(), QDir::Files, QDir::Name);
        QPixmap iconPx;
        if (!imgs.isEmpty()) {
            const QString firstPath = pdir.filePath(imgs.first());
            if (auto it = m_thumbCache.constFind(firstPath); it != m_thumbCache.constEnd())
                iconPx = it->first;
        }
        auto* btn = new StickerPackIconBtn(pack, iconPx, pack == m_activePack, m_dark, m_packDock);
        btn->onClicked = [jumpTo, pack] { jumpTo(pack); };
        row->addWidget(btn);
    }
    row->addStretch(1);
    m_packDock->show();
}

void EditorElementsPanel::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    layoutChildren();
}

void EditorElementsPanel::layoutChildren() {
    const int innerW = width() - 24;
    m_closeBtn->move(width() - 36, 11);
    const QSize impSz = m_importBtn->sizeHint();
    m_importBtn->setGeometry(width() - 42 - impSz.width(), 10, impSz.width(), 27);

    m_filterSeg->setGeometry(12, 46, innerW, 28);

    const int dockH = (m_packDock && !m_packDock->isHidden()) ? 44 : 0;
    if (dockH > 0)
        m_packDock->setGeometry(0, height() - dockH, width(), dockH);
    m_scroll->setGeometry(12, 82, innerW, std::max(80, height() - 82 - dockH - 8));
}

void EditorElementsPanel::rebuildGrid() {
    m_packHeaders.clear();
    auto* oldLayout = m_gridHost->layout();
    if (oldLayout) {
        QLayoutItem* it = nullptr;
        while ((it = oldLayout->takeAt(0)) != nullptr) {
            if (it->widget())
                it->widget()->deleteLater();
            delete it;
        }
        delete oldLayout;
    }

    auto* vbox = new QVBoxLayout(m_gridHost);
    vbox->setContentsMargins(0, 0, 2, 10);
    vbox->setSpacing(10);

    const QString root = packsRootDir();
    const QStringList packs = QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    if (packs.isEmpty()) {
        auto* emptyLbl = new QLabel(
            QStringLiteral("Aún no tienes stickers.\nUsa «+ Importar» para añadir un pack de WhatsApp (.enc / .wastickers / .zip) o imágenes."),
            m_gridHost);
        emptyLbl->setWordWrap(true);
        emptyLbl->setAlignment(Qt::AlignCenter);
        emptyLbl->setFont(editorFont(12.0, QFont::Normal));
        emptyLbl->setStyleSheet(QStringLiteral("color: %1; padding: 28px 14px;").arg(m_pal.muted.name()));
        vbox->addWidget(emptyLbl);
        vbox->addStretch(1);
        return;
    }
    if (m_activePack.isEmpty() || !packs.contains(m_activePack))
        m_activePack = packs.first();

    const QStringList favs = favoriteStickers();
    const QStringList recs = recentStickers();
    const QSet<QString> favSet(favs.cbegin(), favs.cend());

    auto loadThumb = [this](const QString& fullPath, QPixmap& outThumb, bool& outAnim) -> bool {
        auto cached = m_thumbCache.constFind(fullPath);
        if (cached != m_thumbCache.constEnd()) {
            outThumb = cached->first;
            outAnim = cached->second;
            return !outThumb.isNull();
        }
        QImageReader reader(fullPath);
        reader.setAutoTransform(true);
        outAnim = reader.supportsAnimation() && reader.imageCount() > 1;
        const QSize srcSz = reader.size();
        if (srcSz.isValid())
            reader.setScaledSize(srcSz.scaled(120, 120, Qt::KeepAspectRatio));
        const QImage img = reader.read();
        if (!img.isNull())
            outThumb = QPixmap::fromImage(img);
        m_thumbCache.insert(fullPath, {outThumb, outAnim});
        return !outThumb.isNull();
    };

    int totalShown = 0;
    auto addSection = [&](const QString& key, const QString& title, const QStringList& paths) {
        QVector<QPair<QString, QPair<QPixmap, bool>>> filtered;
        for (const QString& fullPath : paths) {
            QPixmap thumb;
            bool isAnim = false;
            if (!loadThumb(fullPath, thumb, isAnim))
                continue;
            if (m_filterMode == 1 && isAnim)
                continue;
            if (m_filterMode == 2 && !isAnim)
                continue;
            filtered.append({fullPath, {thumb, isAnim}});
        }
        if (filtered.isEmpty())
            return;

        auto* hdr = new QLabel(title, m_gridHost);
        hdr->setFont(editorFont(11.0, QFont::DemiBold));
        hdr->setStyleSheet(QStringLiteral("color: %1; padding: 2px 4px;").arg(m_pal.muted.name()));
        vbox->addWidget(hdr);
        m_packHeaders.insert(key, hdr);

        auto* gridWrap = new QWidget(m_gridHost);
        auto* grid = new QGridLayout(gridWrap);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(4);

        int cell = 0;
        for (const auto& entry : filtered) {
            const QString fullPath = entry.first;
            const bool isFav = favSet.contains(fullPath);
            auto* tile = new StickerImageTile(entry.second.first, entry.second.second, isFav, m_dark, gridWrap);
            tile->onClicked = [this, fullPath] {
                if (m_canvas && m_canvas->insertStickerFile(fullPath)) {
                    recordRecentSticker(fullPath);
                    rebuildGrid();
                    rebuildPackDock();
                    layoutChildren();
                }
            };
            tile->onRightClicked = [this, fullPath, isFav, tile] {
                if (!m_dropdownOpener)
                    return;
                QVector<EditorDropdownItem> items = {
                    {1, isFav ? QStringLiteral("Quitar de favoritos") : QStringLiteral("Añadir a favoritos"),
                     {}, QStringLiteral("star"), QStringLiteral("ui")},
                    {2, QStringLiteral("Insertar en el lienzo"), {}, QStringLiteral("plus"), QStringLiteral("ui")},
                    {3, QStringLiteral("Eliminar sticker"), {}, QStringLiteral("trash"), QStringLiteral("ui"), true, true}
                };
                m_dropdownOpener(tile, items, [this, fullPath](int action) {
                    if (action == 1) {
                        toggleFavoriteSticker(fullPath);
                        rebuildGrid();
                        rebuildPackDock();
                        layoutChildren();
                    } else if (action == 2 && m_canvas) {
                        if (m_canvas->insertStickerFile(fullPath)) {
                            recordRecentSticker(fullPath);
                            rebuildGrid();
                            rebuildPackDock();
                            layoutChildren();
                        }
                    } else if (action == 3) {
                        QFile::remove(fullPath);
                        m_thumbCache.remove(fullPath);
                        rebuildGrid();
                        rebuildPackDock();
                        layoutChildren();
                    }
                });
            };
            grid->addWidget(tile, cell / 4, cell % 4);
            ++cell;
            ++totalShown;
        }
        vbox->addWidget(gridWrap);
    };

    // 1. Recientes y Favoritos arriba del todo (estilo WhatsApp / Telegram)
    if (!recs.isEmpty())
        addSection(QStringLiteral("__rec__"), QStringLiteral("Recientes"), recs);
    if (!favs.isEmpty())
        addSection(QStringLiteral("__fav__"), QStringLiteral("Favoritos"), favs);

    // 2. Packs instalados
    for (const QString& pack : packs) {
        const QDir packDir(root + QLatin1Char('/') + pack);
        const QStringList entries = packDir.entryList(
            {QStringLiteral("*.webp"), QStringLiteral("*.gif"), QStringLiteral("*.png"),
             QStringLiteral("*.jpg"), QStringLiteral("*.jpeg")},
            QDir::Files, QDir::Name);
        QStringList fullPaths;
        fullPaths.reserve(entries.size());
        for (const QString& fname : entries)
            fullPaths.append(packDir.filePath(fname));
        addSection(pack, pack, fullPaths);
    }

    if (totalShown == 0) {
        auto* emptyLbl = new QLabel(QStringLiteral("No hay elementos en este filtro."), m_gridHost);
        emptyLbl->setAlignment(Qt::AlignCenter);
        emptyLbl->setFont(editorFont(12.0, QFont::Normal));
        emptyLbl->setStyleSheet(QStringLiteral("color: %1; padding: 24px 12px;").arg(m_pal.muted.name()));
        vbox->addWidget(emptyLbl);
    }
    vbox->addStretch(1);
}

void EditorElementsPanel::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setFont(editorFont(13.5, QFont::Bold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(14, 12, 130, 24), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Stickers"));
}

// ---------------- EditorAddPagesPopover ----------------

EditorAddPagesPopover::EditorAddPagesPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::PopoverSolid);
    setCornerRadius(14.0);
    setFixedSize(216, 98);
    hide();

    // Fila 1: Stepper compacto editable [ − ] [ 3 ] [ + ]
    m_minusBtn = new EditorIconButton(QStringLiteral("minus"), QStringLiteral("ui"), this);
    m_minusBtn->setFixedSize(32, 30);
    m_minusBtn->setIconSizePx(13.0);
    m_minusBtn->move(26, 14);
    connect(m_minusBtn, &EditorIconButton::clicked, this, [this] { setCount(m_count - 1); });

    m_countEdit = new QLineEdit(this);
    m_countEdit->setAlignment(Qt::AlignCenter);
    m_countEdit->setValidator(new QIntValidator(1, 50, m_countEdit));
    m_countEdit->setGeometry(66, 14, 84, 30);
    connect(m_countEdit, &QLineEdit::textEdited, this, [this](const QString& txt) {
        bool ok = false;
        const int v = txt.trimmed().toInt(&ok);
        if (ok && v >= 1 && v <= 50)
            m_count = v;
    });
    connect(m_countEdit, &QLineEdit::returnPressed, this, [this] {
        hide();
        emit visibilityChanged();
        emit addPagesRequested(m_count, false);
    });

    m_plusBtn = new EditorIconButton(QStringLiteral("plus"), QStringLiteral("ui"), this);
    m_plusBtn->setFixedSize(32, 30);
    m_plusBtn->setIconSizePx(13.0);
    m_plusBtn->move(158, 14);
    connect(m_plusBtn, &EditorIconButton::clicked, this, [this] { setCount(m_count + 1); });

    // Fila 2: 2 acciones directas en 1 clic (Debajo | Al final)
    m_belowBtn = new EditorChipButton(QStringLiteral("Debajo"), this);
    m_belowBtn->setChecked(true);
    m_belowBtn->setGeometry(12, 54, 93, 32);
    connect(m_belowBtn, &EditorChipButton::clicked, this, [this] {
        hide();
        emit visibilityChanged();
        emit addPagesRequested(m_count, false);
    });

    m_endBtn = new EditorChipButton(QStringLiteral("Al final"), this);
    m_endBtn->setGeometry(111, 54, 93, 32);
    connect(m_endBtn, &EditorChipButton::clicked, this, [this] {
        hide();
        emit visibilityChanged();
        emit addPagesRequested(m_count, true);
    });
    setCount(3);
}

void EditorAddPagesPopover::setCount(int n) {
    m_count = std::clamp(n, 1, 50);
    if (m_countEdit && m_countEdit->text().toInt() != m_count)
        m_countEdit->setText(QString::number(m_count));
    update();
}

void EditorAddPagesPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_minusBtn->applyEditorTheme(dark);
    m_plusBtn->applyEditorTheme(dark);
    m_belowBtn->applyEditorTheme(dark);
    m_endBtn->applyEditorTheme(dark);
    if (m_countEdit) {
        m_countEdit->setStyleSheet(QStringLiteral(
            "QLineEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 8px; "
            "font-size: 13px; font-weight: 700; padding: 0 4px; }")
                                       .arg(m_pal.subtle.name(QColor::HexArgb),
                                            m_pal.text.name(),
                                            m_pal.border.name(QColor::HexArgb)));
    }
}

void EditorAddPagesPopover::openAbove(const QRect& anchorInParent, const QSize& bounds) {
    const int margin = 10;
    const int x = std::clamp(anchorInParent.right() - width(), margin,
                             std::max(margin, bounds.width() - width() - margin));
    const int y = std::clamp(anchorInParent.top() - height() - 8, margin,
                             std::max(margin, bounds.height() - height() - margin));
    move(x, y);
    show();
    raise();
    if (m_countEdit) {
        m_countEdit->setText(QString::number(m_count));
        m_countEdit->selectAll();
    }
    emit visibilityChanged();
}

void EditorAddPagesPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
}

// ---------------- EditorPagesGridOverlay ----------------

EditorPagesGridOverlay::EditorPagesGridOverlay(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setRole(Role::PopoverSolid);
    setCornerRadius(18.0);
    hide();

    m_addBtn = new EditorChipButton(QStringLiteral("+ Página"), this);
    connect(m_addBtn, &EditorChipButton::clicked, this, [this] {
        if (m_canvas) {
            m_canvas->addPage();
            syncFromCanvas();
        }
    });

    m_closeBtn = new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), this);
    m_closeBtn->setFixedSize(28, 28);
    m_closeBtn->setIconSizePx(15.0);
    connect(m_closeBtn, &EditorIconButton::clicked, this, &EditorPagesGridOverlay::closeRequested);

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setStyleSheet(editorScrollAreaStyle(m_dark));
    connect(m_scroll->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        emit transientDismissRequested();
    });
    m_gridHost = new QWidget();
    m_gridHost->setStyleSheet(QStringLiteral("background: transparent;"));
    m_scroll->setWidget(m_gridHost);

    connect(&PdfPageCache::instance(), &PdfPageCache::thumbnailRendered, this,
            [this](const QString& path, int pdfPage) {
                if (!isVisible())
                    return;
                for (auto* card : m_gridHost->findChildren<PageThumbWidget*>())
                    card->onPdfThumbnailReady(path, pdfPage);
            });
}

void EditorPagesGridOverlay::setDropdownOpener(DropdownRequestFn fn) {
    m_dropdownOpener = std::move(fn);
}

void EditorPagesGridOverlay::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_addBtn->applyEditorTheme(dark);
    m_closeBtn->applyEditorTheme(dark);
    m_scroll->setStyleSheet(editorScrollAreaStyle(dark));
    if (isVisible())
        rebuildGrid();
}

void EditorPagesGridOverlay::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    layoutChildren();
    if (isVisible())
        rebuildGrid();
}

void EditorPagesGridOverlay::hideEvent(QHideEvent* event) {
    EditorGlassCard::hideEvent(event);
    // Liberar las miniaturas de la cuadrícula completa al cerrarla para no retener RAM extra.
    if (auto* old = m_gridHost ? m_gridHost->layout() : nullptr) {
        QLayoutItem* it = nullptr;
        while ((it = old->takeAt(0)) != nullptr) {
            if (it->widget())
                it->widget()->deleteLater();
            delete it;
        }
        delete old;
    }
}

void EditorPagesGridOverlay::layoutChildren() {
    m_closeBtn->move(width() - 40, 13);
    m_addBtn->setGeometry(width() - 134, 13, 86, 28);
    m_scroll->setGeometry(14, 52, std::max(120, width() - 28), std::max(120, height() - 66));
}

void EditorPagesGridOverlay::syncFromCanvas() {
    layoutChildren();
    rebuildGrid();
}

void EditorPagesGridOverlay::syncActivePageOnly() {
    if (!m_canvas || !isVisible())
        return;
    const int cur = m_canvas->currentPageIndex();
    for (auto* card : m_gridHost->findChildren<PageThumbWidget*>())
        card->setActive(card->pageIndex() == cur);
}

void EditorPagesGridOverlay::rebuildGrid() {
    if (!m_canvas)
        return;
    if (auto* old = m_gridHost->layout()) {
        QLayoutItem* it = nullptr;
        while ((it = old->takeAt(0)) != nullptr) {
            if (it->widget())
                it->widget()->deleteLater();
            delete it;
        }
        delete old;
    }

    auto* grid = new QGridLayout(m_gridHost);
    grid->setContentsMargins(10, 10, 10, 10);
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(14);

    const bool presentation = m_canvas->isPresentationDocument();
    const int cardW = 224;
    const int cols = std::max(2, (std::max(320, width() - 48)) / cardW);
    const int count = m_canvas->pageCount();
    const int cur = m_canvas->currentPageIndex();

    for (int i = 0; i < count; ++i) {
        const auto pdfRef = m_canvas->pdfPageRef(i);
        auto* card = new PageThumbWidget(i, m_canvas->pageTitle(i), pdfRef, i == cur, presentation, m_gridHost);
        if (!pdfRef.valid()) {
            const QSize reqSz = card->requestedThumbPixels();
            card->setLazyLoader([canvas = m_canvas, reqSz](int idx) {
                return canvas ? canvas->pageThumbnail(idx, reqSz) : QImage();
            });
        }
        card->applyEditorTheme(m_dark);
        connect(card, &PageThumbWidget::clicked, this, [this](int idx) {
            if (m_canvas)
                m_canvas->goToPage(idx);
            emit closeRequested();
        });
        auto openMenu = [this, count](int idx, QWidget* anchor) {
            if (!m_dropdownOpener || !m_canvas)
                return;
            QVector<EditorDropdownItem> items = {
                {6, QStringLiteral("Nombrar / marcar página…"), {}, QStringLiteral("text"), QStringLiteral("ui")},
                {1, QStringLiteral("Nueva página debajo"), {}, QStringLiteral("plus"), QStringLiteral("ui"), true},
                {2, QStringLiteral("Duplicar página"), {}, QStringLiteral("copy"), QStringLiteral("ui")},
                {3, QStringLiteral("Subir"), {}, QStringLiteral("chevL"), QStringLiteral("ui"), true, false, false, idx > 0},
                {4, QStringLiteral("Bajar"), {}, QStringLiteral("chevR"), QStringLiteral("ui"), false, false, false, idx + 1 < count},
                {5, QStringLiteral("Eliminar página"), {}, QStringLiteral("trash"), QStringLiteral("ui"), true, true, false, count > 1}
            };
            m_dropdownOpener(anchor, items, [this, idx](int act) {
                if (!m_canvas)
                    return;
                if (act == 6) {
                    emit closeRequested();
                    emit renamePageRequested(idx);
                } else if (act == 1) m_canvas->insertPage(idx + 1);
                else if (act == 2) m_canvas->duplicatePages({idx});
                else if (act == 3) m_canvas->movePages({idx}, idx - 1);
                else if (act == 4) m_canvas->movePages({idx}, idx + 2);
                else if (act == 5) {
                    m_canvas->deletePages({idx});
                    emit pageDeletedToastRequested();
                }
            });
        };
        connect(card, &PageThumbWidget::menuButtonClicked, this, openMenu);
        connect(card, &PageThumbWidget::contextMenuRequested, this, [card, openMenu](int idx, const QPoint&) {
            openMenu(idx, card);
        });
        connect(card, &PageThumbWidget::pageDropped, this, [this](int fromIdx, int toIdx) {
            if (!m_canvas)
                return;
            const int dest = (toIdx > fromIdx) ? (toIdx + 1) : toIdx;
            m_canvas->movePages({fromIdx}, dest);
        });
        grid->addWidget(card, i / cols, i % cols, Qt::AlignHCenter);
    }
    grid->setRowStretch((count + cols - 1) / cols + 1, 1);
}

void EditorPagesGridOverlay::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setFont(editorFont(14.0, QFont::Bold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(18, 13, 240, 26), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Organizador de páginas"));
    p.setFont(editorFont(11.5, QFont::Normal));
    p.setPen(m_pal.muted);
    p.drawText(QRectF(214, 14, std::max(0, width() - 360), 24), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Arrastra para reordenar · clic para abrir · ⋯ para acciones"));
}

// ---------------- EditorPagesPanel ----------------

EditorPagesPanel::EditorPagesPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setRole(Role::PopoverSolid);
    setCornerRadius(16.0);
    setFixedWidth(252);
    hide();

    m_tabSeg = new EditorSegControl(this);
    m_tabSeg->setOptions({QStringLiteral("Páginas"), QStringLiteral("Índice")});
    connect(m_tabSeg, &EditorSegControl::currentIndexChanged, this, [this](int idx) {
        emit transientDismissRequested();
        m_tabIndex = idx;
        layoutChildren();
        rebuildContent();
    });

    m_gridBtn = new EditorIconButton(QStringLiteral("grid"), QStringLiteral("ui"), this);
    m_gridBtn->setFixedSize(28, 28);
    m_gridBtn->setIconSizePx(14.5);
    m_gridBtn->setToolTip(QStringLiteral("Organizador en cuadrícula completa"));
    connect(m_gridBtn, &EditorIconButton::clicked, this, &EditorPagesPanel::gridOrganizerRequested);

    m_closeBtn = new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), this);
    m_closeBtn->setFixedSize(28, 28);
    m_closeBtn->setIconSizePx(14.5);
    connect(m_closeBtn, &EditorIconButton::clicked, this, &EditorPagesPanel::closeRequested);

    m_prevBtn = new EditorIconButton(QStringLiteral("chevL"), QStringLiteral("ui"), this);
    m_prevBtn->setFixedSize(24, 24);
    m_prevBtn->setIconSizePx(11.5);
    connect(m_prevBtn, &EditorIconButton::clicked, this, [this] {
        emit transientDismissRequested();
        if (m_canvas) m_canvas->prevPage();
    });

    m_jumpEdit = new QLineEdit(this);
    m_jumpEdit->setAlignment(Qt::AlignCenter);
    m_jumpEdit->setFrame(false);
    connect(m_jumpEdit, &QLineEdit::returnPressed, this, &EditorPagesPanel::commitJumpEdit);

    m_nextBtn = new EditorIconButton(QStringLiteral("chevR"), QStringLiteral("ui"), this);
    m_nextBtn->setFixedSize(24, 24);
    m_nextBtn->setIconSizePx(11.5);
    connect(m_nextBtn, &EditorIconButton::clicked, this, [this] {
        emit transientDismissRequested();
        if (m_canvas) m_canvas->nextPage();
    });

    connect(&PdfPageCache::instance(), &PdfPageCache::thumbnailRendered, this,
            [this](const QString& path, int pdfPage) {
                if (!isVisible() || m_tabIndex != 0)
                    return;
                for (auto* card : m_listHost->findChildren<PageThumbWidget*>())
                    card->onPdfThumbnailReady(path, pdfPage);
            });

    // Barra inline para nombrar/marcar una página sin QInputDialog
    m_renameBar = new QWidget(this);
    m_renameBar->hide();
    m_renameEdit = new EditorLineEdit(m_renameBar);
    m_renameEdit->setPlaceholderText(QStringLiteral("Nombre en el índice…"));
    connect(m_renameEdit, &QLineEdit::returnPressed, this, [this] { commitInlineRename(true); });
    m_renameOkBtn = new EditorIconButton(QStringLiteral("check"), QStringLiteral("ui"), m_renameBar);
    m_renameOkBtn->setFixedSize(26, 26);
    m_renameOkBtn->setIconSizePx(13.0);
    connect(m_renameOkBtn, &EditorIconButton::clicked, this, [this] { commitInlineRename(true); });
    m_renameCancelBtn = new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), m_renameBar);
    m_renameCancelBtn->setFixedSize(26, 26);
    m_renameCancelBtn->setIconSizePx(12.0);
    connect(m_renameCancelBtn, &EditorIconButton::clicked, this, [this] { commitInlineRename(false); });

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setStyleSheet(editorScrollAreaStyle(m_dark));
    connect(m_scroll->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        emit transientDismissRequested();
    });
    m_listHost = new QWidget();
    m_listHost->setStyleSheet(QStringLiteral("background: transparent;"));
    m_scroll->setWidget(m_listHost);

    m_addPageBtn = new EditorChipButton(QStringLiteral("+ Página"), this);
    connect(m_addPageBtn, &EditorChipButton::clicked, this, [this] {
        emit transientDismissRequested();
        addSlide();
    });

    m_addMoreBtn = new EditorChipButton(QStringLiteral("▾"), this);
    m_addMoreBtn->setToolTip(QStringLiteral("Agregar varias páginas…"));
    connect(m_addMoreBtn, &EditorChipButton::clicked, this, [this] { openAddPagesPicker(); });

    m_layoutBtn = new EditorChipButton(QStringLiteral("Layout ▾"), this);
    connect(m_layoutBtn, &EditorChipButton::clicked, this, [this] { openLayoutPicker(); });
    m_layoutBtn->hide();

    m_bookmarkNowBtn = new EditorChipButton(QStringLiteral("+ Marcar página actual"), this);
    connect(m_bookmarkNowBtn, &EditorChipButton::clicked, this, [this] {
        if (m_canvas)
            startRenamePage(m_canvas->currentPageIndex());
    });
    m_bookmarkNowBtn->hide();

    QWidget* overlayHost = parent ? parent : parentWidget();
    m_layoutPopover = new EditorSlideLayoutPopover(overlayHost);
    connect(m_layoutPopover, &EditorSlideLayoutPopover::layoutPicked, this, [this](int kind) {
        m_lastSlideLayout = kind;
        if (m_canvas)
            m_canvas->addSlideWithLayout(kind);
        syncFromCanvas();
    });

    m_addPagesPopover = new EditorAddPagesPopover(overlayHost);
    connect(m_addPagesPopover, &EditorAddPagesPopover::addPagesRequested, this, [this](int count, bool atEnd) {
        if (!m_canvas)
            return;
        const int idx = atEnd ? m_canvas->pageCount() : (m_canvas->currentPageIndex() + 1);
        m_canvas->insertBlankPages(idx, count);
        syncFromCanvas();
    });
}

void EditorPagesPanel::setDropdownOpener(DropdownRequestFn fn) {
    m_dropdownOpener = std::move(fn);
}

void EditorPagesPanel::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_tabSeg->applyEditorTheme(dark);
    m_gridBtn->applyEditorTheme(dark);
    m_closeBtn->applyEditorTheme(dark);
    m_prevBtn->applyEditorTheme(dark);
    m_nextBtn->applyEditorTheme(dark);
    m_renameEdit->applyEditorTheme(dark);
    m_renameOkBtn->applyEditorTheme(dark);
    m_renameCancelBtn->applyEditorTheme(dark);
    m_scroll->setStyleSheet(editorScrollAreaStyle(dark));
    m_addPageBtn->applyEditorTheme(dark);
    m_addMoreBtn->applyEditorTheme(dark);
    m_layoutBtn->applyEditorTheme(dark);
    m_bookmarkNowBtn->applyEditorTheme(dark);
    if (m_jumpEdit) {
        m_jumpEdit->setStyleSheet(QStringLiteral(
            "QLineEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; "
            "font-size: 11.5px; font-weight: 600; padding: 0 2px; }")
                                      .arg(m_pal.subtle.name(QColor::HexArgb),
                                           m_pal.text.name(),
                                           m_pal.border.name(QColor::HexArgb)));
    }
    if (m_layoutPopover)
        m_layoutPopover->applyEditorTheme(dark);
    if (m_addPagesPopover)
        m_addPagesPopover->applyEditorTheme(dark);
    if (isVisible())
        rebuildContent();
}

void EditorPagesPanel::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    layoutChildren();
}

void EditorPagesPanel::layoutChildren() {
    // Cabecera limpia (y = 0..50)
    m_closeBtn->move(width() - 38, 11);
    m_gridBtn->move(width() - 70, 11);
    m_tabSeg->setGeometry(12, 10, width() - 90, 30);

    // Píldora compacta unificada de navegación (y = 56..86): [ ◄  [1] / 92  ► ]
    const int cx = width() / 2;
    m_prevBtn->move(cx - 72, 59);
    m_jumpEdit->setGeometry(cx - 42, 60, 38, 22);
    m_nextBtn->move(cx + 48, 59);

    int listTop = 94;
    if (m_renameBar->isVisible()) {
        m_renameBar->setGeometry(12, listTop + 2, width() - 24, 34);
        m_renameEdit->setGeometry(0, 2, width() - 24 - 58, 28);
        m_renameOkBtn->move(width() - 24 - 54, 3);
        m_renameCancelBtn->move(width() - 24 - 26, 3);
        listTop += 42;
    }

    const int innerW = width() - 24;
    const bool indexMode = (m_tabIndex == 1);
    m_addPageBtn->setVisible(!indexMode);
    m_addMoreBtn->setVisible(!indexMode && !m_presentation);
    m_layoutBtn->setVisible(!indexMode && m_presentation);
    m_bookmarkNowBtn->setVisible(indexMode);

    const int footY = height() - 44;
    if (indexMode) {
        m_bookmarkNowBtn->setGeometry(12, footY, innerW, 32);
    } else if (m_presentation) {
        m_layoutBtn->setGeometry(width() - 12 - 68, footY, 68, 32);
        m_addPageBtn->setGeometry(12, footY, innerW - 74, 32);
    } else {
        m_addMoreBtn->setGeometry(width() - 12 - 36, footY, 36, 32);
        m_addPageBtn->setGeometry(12, footY, innerW - 42, 32);
    }
    m_scroll->setGeometry(8, listTop, width() - 16, std::max(60, height() - listTop - 54));
}

QRect EditorPagesPanel::layoutButtonRect() const {
    if (!m_layoutBtn || !parentWidget())
        return QRect();
    return QRect(m_layoutBtn->mapTo(parentWidget(), QPoint(0, 0)), m_layoutBtn->size());
}

QRect EditorPagesPanel::addMoreButtonRect() const {
    if (!m_addMoreBtn || !parentWidget())
        return QRect();
    return QRect(m_addMoreBtn->mapTo(parentWidget(), QPoint(0, 0)), m_addMoreBtn->size());
}

void EditorPagesPanel::startRenamePage(int index) {
    if (!m_canvas || index < 0 || index >= m_canvas->pageCount())
        return;
    m_renamingPageIdx = index;
    m_renameEdit->setText(m_canvas->pageTitle(index));
    m_renameEdit->setPlaceholderText(QStringLiteral("Nombre de pág. %1…").arg(index + 1));
    m_renameBar->show();
    layoutChildren();
    m_renameEdit->setFocus();
    m_renameEdit->selectAll();
}

void EditorPagesPanel::commitInlineRename(bool accept) {
    if (accept && m_canvas && m_renamingPageIdx >= 0 && m_renamingPageIdx < m_canvas->pageCount())
        m_canvas->setPageTitle(m_renamingPageIdx, m_renameEdit->text());
    m_renamingPageIdx = -1;
    m_renameBar->hide();
    layoutChildren();
    rebuildContent();
}

void EditorPagesPanel::commitJumpEdit() {
    if (!m_canvas || !m_jumpEdit)
        return;
    bool ok = false;
    const int n = m_jumpEdit->text().trimmed().toInt(&ok);
    if (ok && n >= 1 && n <= m_canvas->pageCount())
        m_canvas->goToPage(n - 1);
    else
        m_jumpEdit->setText(QString::number(m_canvas->currentPageIndex() + 1));
    m_jumpEdit->clearFocus();
}

void EditorPagesPanel::addSlide() {
    if (!m_canvas)
        return;
    if (m_presentation) {
        const int kind = std::clamp(m_lastSlideLayout, 0, int(slideLayoutCatalog().size()) - 1);
        m_canvas->addSlideWithLayout(kind);
    } else {
        m_canvas->addPage();
    }
}

void EditorPagesPanel::openLayoutPicker() {
    if (!m_layoutPopover || !m_layoutPopover->parentWidget())
        return;
    if (m_layoutPopover->isVisible()) {
        m_layoutPopover->hide();
        return;
    }
    const QPoint anchor = m_layoutBtn->mapTo(m_layoutPopover->parentWidget(), QPoint(0, 0));
    m_layoutPopover->openAbove(QRect(anchor, m_layoutBtn->size()), m_layoutPopover->parentWidget()->size());
}

void EditorPagesPanel::openAddPagesPicker() {
    if (!m_addPagesPopover || !m_addPagesPopover->parentWidget())
        return;
    if (m_addPagesPopover->isVisible()) {
        m_addPagesPopover->hide();
        return;
    }
    const QPoint anchor = m_addMoreBtn->mapTo(m_addPagesPopover->parentWidget(), QPoint(0, 0));
    m_addPagesPopover->openAbove(QRect(anchor, m_addMoreBtn->size()), m_addPagesPopover->parentWidget()->size());
}

void EditorPagesPanel::openPageActionsMenu(QWidget* anchor, int idx) {
    if (!m_dropdownOpener || !m_canvas)
        return;
    const int count = m_canvas->pageCount();
    QVector<EditorDropdownItem> items = {
        {7, QStringLiteral("Abrir en vista dividida"), {}, QStringLiteral("pages"), QStringLiteral("ui")},
        {6, QStringLiteral("Nombrar / marcar página…"), {}, QStringLiteral("text"), QStringLiteral("ui"), true},
        {1, QStringLiteral("Nueva página debajo"), {}, QStringLiteral("plus"), QStringLiteral("ui"), true},
        {2, QStringLiteral("Duplicar página"), {}, QStringLiteral("copy"), QStringLiteral("ui")},
        {3, QStringLiteral("Subir"), {}, QStringLiteral("chevL"), QStringLiteral("ui"), true, false, false, idx > 0},
        {4, QStringLiteral("Bajar"), {}, QStringLiteral("chevR"), QStringLiteral("ui"), false, false, false, idx + 1 < count},
        {5, QStringLiteral("Eliminar página"), {}, QStringLiteral("trash"), QStringLiteral("ui"), true, true, false, count > 1}
    };
    m_dropdownOpener(anchor, items, [this, idx](int act) {
        if (!m_canvas)
            return;
        if (act == 7) emit openPageInSplitRequested(idx);
        else if (act == 6) startRenamePage(idx);
        else if (act == 1) m_canvas->insertPage(idx + 1);
        else if (act == 2) m_canvas->duplicatePages({idx});
        else if (act == 3) m_canvas->movePages({idx}, idx - 1);
        else if (act == 4) m_canvas->movePages({idx}, idx + 2);
        else if (act == 5) {
            m_canvas->deletePages({idx});
            emit pageDeletedToastRequested();
        }
    });
}

void EditorPagesPanel::syncFromCanvas() {
    const bool presentation = m_canvas && m_canvas->isPresentationDocument();
    if (presentation != m_presentation) {
        m_presentation = presentation;
        setFixedWidth(252);
        if (!presentation && m_layoutPopover)
            m_layoutPopover->hide();
    }
    m_addPageBtn->setText(presentation ? QStringLiteral("+ Nueva diapo") : QStringLiteral("+ Página"));
    if (m_canvas && m_jumpEdit && !m_jumpEdit->hasFocus())
        m_jumpEdit->setText(QString::number(m_canvas->currentPageIndex() + 1));
    layoutChildren();
    rebuildContent();
    update();
}

void EditorPagesPanel::syncActivePageOnly() {
    if (!m_canvas)
        return;
    const int cur = m_canvas->currentPageIndex();
    if (m_jumpEdit && !m_jumpEdit->hasFocus())
        m_jumpEdit->setText(QString::number(cur + 1));
    if (m_tabIndex == 0) {
        for (auto* card : m_listHost->findChildren<PageThumbWidget*>())
            card->setActive(card->pageIndex() == cur);
    } else {
        for (auto* row : m_listHost->findChildren<IndexRowWidget*>())
            row->setActive(row->pageIndex() == cur);
    }
    update();
}

void EditorPagesPanel::rebuildContent() {
    if (m_tabIndex == 1)
        rebuildIndexList();
    else
        rebuildThumbnails();
}

void EditorPagesPanel::rebuildThumbnails() {
    if (!m_canvas)
        return;
    if (auto* old = m_listHost->layout()) {
        QLayoutItem* it = nullptr;
        while ((it = old->takeAt(0)) != nullptr) {
            if (it->widget())
                it->widget()->deleteLater();
            delete it;
        }
        delete old;
    }

    auto* vbox = new QVBoxLayout(m_listHost);
    vbox->setContentsMargins(6, 12, 6, 12);
    vbox->setSpacing(14);

    const bool presentation = m_canvas->isPresentationDocument();
    const int count = m_canvas->pageCount();
    const int cur = m_canvas->currentPageIndex();
    for (int i = 0; i < count; ++i) {
        const auto pdfRef = m_canvas->pdfPageRef(i);
        auto* card = new PageThumbWidget(i, m_canvas->pageTitle(i), pdfRef, i == cur, presentation, m_listHost);
        if (!pdfRef.valid()) {
            const QSize reqSz = card->requestedThumbPixels();
            card->setLazyLoader([canvas = m_canvas, reqSz](int idx) {
                return canvas ? canvas->pageThumbnail(idx, reqSz) : QImage();
            });
        }
        card->applyEditorTheme(m_dark);
        connect(card, &PageThumbWidget::clicked, this, [this](int idx) {
            emit transientDismissRequested();
            if (m_canvas)
                m_canvas->goToPage(idx);
        });
        connect(card, &PageThumbWidget::menuButtonClicked, this, [this](int idx, QWidget* anchor) {
            openPageActionsMenu(anchor, idx);
        });
        connect(card, &PageThumbWidget::contextMenuRequested, this, [this, card](int idx, const QPoint&) {
            openPageActionsMenu(card, idx);
        });
        connect(card, &PageThumbWidget::pageDropped, this, [this](int fromIdx, int toIdx) {
            if (!m_canvas)
                return;
            const int dest = (toIdx > fromIdx) ? (toIdx + 1) : toIdx;
            m_canvas->movePages({fromIdx}, dest);
        });
        vbox->addWidget(card, 0, Qt::AlignHCenter);
    }
    vbox->addStretch(1);
}

void EditorPagesPanel::rebuildIndexList() {
    if (!m_canvas)
        return;
    if (auto* old = m_listHost->layout()) {
        QLayoutItem* it = nullptr;
        while ((it = old->takeAt(0)) != nullptr) {
            if (it->widget())
                it->widget()->deleteLater();
            delete it;
        }
        delete old;
    }

    auto* vbox = new QVBoxLayout(m_listHost);
    vbox->setContentsMargins(2, 4, 2, 4);
    vbox->setSpacing(3);

    const int count = m_canvas->pageCount();
    const int cur = m_canvas->currentPageIndex();
    int totalRows = 0;

    auto addSectionHeader = [&](const QString& text) {
        auto* lbl = new QLabel(text, m_listHost);
        lbl->setStyleSheet(QStringLiteral("color: %1; font-size: 10.5px; font-weight: 600; padding: 6px 8px 2px;")
                               .arg(m_pal.muted.name()));
        vbox->addWidget(lbl);
    };

    // 1. Etiquetas / marcadores propios del usuario (funcionan en cualquier cuaderno o PDF)
    QVector<std::pair<int, QString>> customMarks;
    for (int i = 0; i < count; ++i) {
        const QString title = m_canvas->pageTitle(i);
        if (!title.isEmpty())
            customMarks.append({i, title});
    }
    if (!customMarks.isEmpty()) {
        addSectionHeader(QStringLiteral("MIS MARCADORES"));
        for (const auto& [pageIdx, title] : customMarks) {
            auto* row = new IndexRowWidget(title, pageIdx, 0, pageIdx == cur, true, m_listHost);
            row->applyEditorTheme(m_dark);
            connect(row, &IndexRowWidget::clicked, this, [this](int p) {
                if (m_canvas) m_canvas->jumpToPageFromLink(p);
            });
            connect(row, &IndexRowWidget::editRequested, this, [this](int p) {
                startRenamePage(p);
            });
            vbox->addWidget(row);
            ++totalRows;
        }
    }

    // 2. Índice embebido del PDF (QPdfBookmarkModel)
    const auto pdfBms = m_canvas->pdfBookmarks();
    if (!pdfBms.isEmpty()) {
        addSectionHeader(QStringLiteral("ÍNDICE DEL PDF"));
        for (const auto& bm : pdfBms) {
            auto* row = new IndexRowWidget(bm.title, bm.page, bm.level, bm.page == cur, false, m_listHost);
            row->applyEditorTheme(m_dark);
            connect(row, &IndexRowWidget::clicked, this, [this](int p) {
                if (m_canvas) m_canvas->jumpToPageFromLink(p);
            });
            vbox->addWidget(row);
            ++totalRows;
        }
    }

    if (totalRows == 0) {
        auto* empty = new QLabel(
            QStringLiteral("Aún no hay marcadores.\n\nUsa «+ Marcar página actual» para crear tu propio índice de temas."),
            m_listHost);
        empty->setWordWrap(true);
        empty->setAlignment(Qt::AlignCenter);
        empty->setStyleSheet(QStringLiteral("color: %1; font-size: 11.5px; padding: 24px 12px;")
                                 .arg(m_pal.muted.name()));
        vbox->addWidget(empty);
    }
    vbox->addStretch(1);
}

void EditorPagesPanel::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // Divisores suaves de cabecera y pie
    p.setPen(QPen(m_pal.borderSoft, 1.0));
    p.drawLine(QPointF(12.0, 49.5), QPointF(width() - 12.0, 49.5));
    p.drawLine(QPointF(12.0, height() - 53.5), QPointF(width() - 12.0, height() - 53.5));

    // Píldora unificada de salto rápido [ ◄  1 / 92  ► ]
    const int cx = width() / 2;
    const QRectF pill(cx - 76, 56, 152, 30);
    p.setPen(QPen(m_pal.borderSoft, 1.0));
    p.setBrush(m_pal.subtle);
    p.drawRoundedRect(pill, 15.0, 15.0);

    const int count = m_canvas ? m_canvas->pageCount() : 1;
    p.setFont(editorFont(11.5, QFont::Medium));
    p.setPen(m_pal.muted);
    p.drawText(QRectF(cx + 1, 60, 44, 22), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("/ %1").arg(count));
}

} // namespace finily

#include "EditorSidePanels.moc"
