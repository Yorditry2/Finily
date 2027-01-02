#include "ui/editor/EditorHandwritingPanel.h"

#include "core/FontCatalog.h"
#include "engine/OcrModelDownloader.h"
#include "engine/TextOcrEngine.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

constexpr int kPanelW = 312;
constexpr int kPad = 10;
constexpr int kRowH = 40;
constexpr int kStyleRowH = 38;
constexpr int kSegY = kPad + kRowH + 8;
constexpr int kSegH = 36;
constexpr int kBodyY = kSegY + kSegH + 10;

void paintSwitch(QPainter& p, const QRectF& r, bool on, const EditorPalette& pal) {
    p.setPen(Qt::NoPen);
    p.setBrush(on ? pal.selectionBlue : pal.fill2);
    p.drawRoundedRect(r, r.height() * 0.5, r.height() * 0.5);
    const qreal kr = r.height() * 0.5 - 2.0;
    paintEditorKnob(p, QPointF(on ? r.right() - 2.0 - kr : r.left() + 2.0 + kr, r.center().y()), kr);
}

} // namespace

EditorHandwritingPanel::EditorHandwritingPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    m_modeSeg = new EditorSegControl(this);
    m_modeSeg->setOptions({tr("Fuente bonita"), tr("Pulir trazos")});
    m_modeSeg->setGeometry(kPad, kSegY, kPanelW - 2 * kPad, kSegH);
    connect(m_modeSeg, &EditorSegControl::currentIndexChanged, this, [this](int idx) {
        HandwritingBeautifyConfig next = m_config;
        next.mode = (idx == 1) ? HandwritingMode::PolishStrokes : HandwritingMode::Font;
        setConfig(next);
    });

    setMouseTracking(true);
    updateLayout();
    hide();
}

void EditorHandwritingPanel::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    if (m_modeSeg)
        m_modeSeg->applyEditorTheme(dark);
    update();
}

void EditorHandwritingPanel::syncFromCanvas() {
    if (!m_canvas)
        return;
    m_config = m_canvas->handwritingConfig();
    m_runtimeAvailable = TextOcrEngine::instance().isRuntimeAvailable();
    m_modelReady = TextOcrEngine::instance().isModelReady();
    m_downloading = OcrModelDownloader::instance().isDownloading(OcrModelPack::TextLatin);
    if (m_modeSeg) {
        const QSignalBlocker blocker(m_modeSeg);
        m_modeSeg->setCurrentIndex(m_config.mode == HandwritingMode::PolishStrokes ? 1 : 0);
    }
    updateLayout();
    update();
}

void EditorHandwritingPanel::setConfig(const HandwritingBeautifyConfig& next) {
    const auto apply = [this, next] {
        m_config = next;
        if (m_canvas)
            m_canvas->setHandwritingConfig(next);
        updateLayout();
        update();
    };
    const bool reads = next.autoEnabled && next.mode == HandwritingMode::Font;
    if (!reads || (m_config.autoEnabled && m_config.mode == HandwritingMode::Font) || !m_canvas)
        apply();
    else if (!m_canvas->whenReaderReady(OcrModelPack::TextLatin, apply))
        syncFromCanvas(); // por ahora no cambia
}

void EditorHandwritingPanel::updateLayout() {
    int h = kBodyY;
    if (m_config.mode == HandwritingMode::Font) {
        h += 22; // "Estilo de letra"
        h += int(kHandwritingStyles.size()) * kStyleRowH;
        h += 12; // separador + espacio
        h += kRowH; // "Seguir mi tamaño y espacio"
        if (!m_config.followWriting)
            h += 2 * kRowH + 4; // Tamaño + Interlineado
        if (!m_modelReady || !m_runtimeAvailable)
            h += 30;
        h += kPad;
    } else {
        h += kRowH; // "Alinear a las rayas del papel"
        h += 44;    // nota breve
        h += kPad;
    }
    if (width() != kPanelW || height() != h) {
        setFixedSize(kPanelW, h);
        emit sizeChanged();
    }
}

QRectF EditorHandwritingPanel::autoRowRect() const {
    return QRectF(kPad, kPad, width() - 2 * kPad, kRowH);
}

QRectF EditorHandwritingPanel::styleRowRect(int index) const {
    return QRectF(kPad, kBodyY + 22 + index * kStyleRowH, width() - 2 * kPad, kStyleRowH - 2);
}

QRectF EditorHandwritingPanel::followRowRect() const {
    const int y = kBodyY + 22 + int(kHandwritingStyles.size()) * kStyleRowH + 12;
    return QRectF(kPad, y, width() - 2 * kPad, kRowH);
}

QRectF EditorHandwritingPanel::sizeRowRect() const {
    return QRectF(kPad, followRowRect().bottom() + 2.0, width() - 2 * kPad, kRowH);
}

QRectF EditorHandwritingPanel::sizeMinusRect() const {
    const QRectF r = sizeRowRect();
    return QRectF(r.right() - 102.0, r.center().y() - 14.0, 28.0, 28.0);
}

QRectF EditorHandwritingPanel::sizePlusRect() const {
    const QRectF r = sizeRowRect();
    return QRectF(r.right() - 34.0, r.center().y() - 14.0, 28.0, 28.0);
}

QRectF EditorHandwritingPanel::lineRowRect() const {
    return QRectF(kPad, sizeRowRect().bottom(), width() - 2 * kPad, kRowH);
}

QRectF EditorHandwritingPanel::lineMinusRect() const {
    const QRectF r = lineRowRect();
    return QRectF(r.right() - 102.0, r.center().y() - 14.0, 28.0, 28.0);
}

QRectF EditorHandwritingPanel::linePlusRect() const {
    const QRectF r = lineRowRect();
    return QRectF(r.right() - 34.0, r.center().y() - 14.0, 28.0, 28.0);
}

QRectF EditorHandwritingPanel::snapRowRect() const {
    return QRectF(kPad, kBodyY, width() - 2 * kPad, kRowH);
}

EditorHandwritingPanel::Zone EditorHandwritingPanel::zoneAt(const QPointF& pos) const {
    if (autoRowRect().contains(pos))
        return Zone::AutoToggle;
    if (m_config.mode == HandwritingMode::Font) {
        for (int i = 0; i < int(kHandwritingStyles.size()); ++i) {
            if (styleRowRect(i).contains(pos))
                return Zone(int(Zone::StyleBase) + i);
        }
        if (followRowRect().contains(pos))
            return Zone::FollowToggle;
        if (!m_config.followWriting) {
            if (sizeMinusRect().contains(pos))
                return Zone::SizeMinus;
            if (sizePlusRect().contains(pos))
                return Zone::SizePlus;
            if (lineMinusRect().contains(pos))
                return Zone::LineMinus;
            if (linePlusRect().contains(pos))
                return Zone::LinePlus;
        }
    } else {
        if (snapRowRect().contains(pos))
            return Zone::SnapToggle;
    }
    return Zone::None;
}

void EditorHandwritingPanel::paintSwitchRow(QPainter& p, const QRectF& r,
                                            const QString& label, bool on, bool hovered) const {
    if (hovered) {
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.hover);
        p.drawRoundedRect(r, 12.0, 12.0);
    }
    p.setFont(editorFont(14.0, QFont::Medium));
    p.setPen(m_pal.text);
    p.drawText(r.adjusted(8.0, 0.0, -56.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, label);
    paintSwitch(p, QRectF(r.right() - 44.0, r.center().y() - 11.5, 38.0, 23.0), on, m_pal);
}

void EditorHandwritingPanel::paintStepperRow(QPainter& p, const QRectF& r,
                                             const QString& label, const QString& value,
                                             const QRectF& minusR, const QRectF& plusR,
                                             int hoverSide) const {
    p.setFont(editorFont(13.5, QFont::Medium));
    p.setPen(m_pal.text2);
    p.drawText(r.adjusted(8.0, 0.0, -110.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, label);

    const auto drawBtn = [&](const QRectF& br, const QString& iconName, bool hov) {
        p.setPen(Qt::NoPen);
        p.setBrush(hov ? m_pal.fill2 : m_pal.fill1);
        p.drawRoundedRect(br, 9.0, 9.0);
        paintUiIcon(&p, QRectF(br.center() - QPointF(7.5, 7.5), QSizeF(15.0, 15.0)),
                    iconName, m_pal.text);
    };
    drawBtn(minusR, QStringLiteral("minus"), hoverSide < 0);
    drawBtn(plusR, QStringLiteral("plus"), hoverSide > 0);

    p.setFont(editorTabularFont(13.5, QFont::DemiBold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(minusR.right(), r.top(), plusR.left() - minusR.right(), r.height()),
               Qt::AlignCenter, value);
}

void EditorHandwritingPanel::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    paintSwitchRow(p, autoRowRect(), tr("Corregir al escribir"),
                   m_config.autoEnabled, m_hover == Zone::AutoToggle);

    const QColor sepCol = m_dark ? QColor(255, 255, 255, 30) : QColor(0, 0, 0, 22);

    if (m_config.mode == HandwritingMode::Font) {
        p.setFont(editorFont(12.0, QFont::DemiBold));
        p.setPen(m_pal.text2);
        p.drawText(QRectF(kPad + 8.0, kBodyY, width() - 2 * kPad, 18.0),
                   Qt::AlignLeft | Qt::AlignVCenter, tr("Estilo de letra"));

        for (int i = 0; i < int(kHandwritingStyles.size()); ++i) {
            const auto& preset = kHandwritingStyles[size_t(i)];
            const QRectF r = styleRowRect(i);
            const bool active = (m_config.fontIndex == preset.fontIndex);
            const bool hov = (int(m_hover) == int(Zone::StyleBase) + i);
            if (active || hov) {
                p.setPen(Qt::NoPen);
                p.setBrush(active ? m_pal.fill2 : m_pal.hover);
                p.drawRoundedRect(r, 11.0, 11.0);
            }
            const BundledFontInfo& info = bundledFontAt(preset.fontIndex);
            p.setFont(makeCatalogFont(preset.fontIndex, 18.0 * info.previewScale));
            p.setPen(m_pal.text);
            p.drawText(r.adjusted(10.0, 0.0, -34.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter,
                       QString::fromUtf8(preset.label));
            if (active) {
                paintUiIcon(&p, QRectF(r.right() - 26.0, r.center().y() - 8.5, 17.0, 17.0),
                            QStringLiteral("check"), m_pal.selectionBlue);
            }
        }

        const qreal sepY = followRowRect().top() - 6.5;
        p.setPen(QPen(sepCol, 1.0));
        p.drawLine(QPointF(kPad + 8.0, sepY), QPointF(width() - kPad - 8.0, sepY));

        paintSwitchRow(p, followRowRect(), tr("Seguir mi tamaño y espacio"),
                       m_config.followWriting, m_hover == Zone::FollowToggle);

        if (!m_config.followWriting) {
            const int sizeHov = (m_hover == Zone::SizeMinus) ? -1 : (m_hover == Zone::SizePlus ? 1 : 0);
            paintStepperRow(p, sizeRowRect(), tr("Tamaño"),
                            QString::number(qRound(m_config.uniformFontSize)),
                            sizeMinusRect(), sizePlusRect(), sizeHov);

            const int lineHov = (m_hover == Zone::LineMinus) ? -1 : (m_hover == Zone::LinePlus ? 1 : 0);
            const QString lhText = QString::number(m_config.uniformLineHeight, 'f', 1).replace(u'.', u',');
            paintStepperRow(p, lineRowRect(), tr("Interlineado"), lhText,
                            lineMinusRect(), linePlusRect(), lineHov);
        }

        if (!m_modelReady || !m_runtimeAvailable) {
            QString note;
            if (!m_runtimeAvailable)
                note = tr("Este equipo no puede leer tu letra.");
            else if (m_downloading)
                note = tr("Descargando el lector de letra…");
            else
                note = tr("Se descarga una sola vez.");
            const qreal noteY = m_config.followWriting ? followRowRect().bottom() + 4.0 : lineRowRect().bottom() + 4.0;
            p.setFont(editorFont(11.5, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(QRectF(kPad + 8.0, noteY, width() - 2 * kPad - 16.0, 22.0),
                       Qt::AlignLeft | Qt::AlignVCenter, note);
        }
    } else {
        paintSwitchRow(p, snapRowRect(), tr("Alinear a las rayas del papel"),
                       m_config.snapToPaperLines, m_hover == Zone::SnapToggle);
        p.setFont(editorFont(12.0, QFont::Medium));
        p.setPen(m_pal.text2);
        p.drawText(QRectF(kPad + 8.0, snapRowRect().bottom() + 4.0, width() - 2 * kPad - 16.0, 38.0),
                   Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap,
                   tr("Conserva tu propia letra: endereza renglones y limpia el temblor."));
    }
}

void EditorHandwritingPanel::mouseMoveEvent(QMouseEvent* event) {
    const Zone z = zoneAt(event->position());
    if (z != m_hover) {
        m_hover = z;
        setCursor(z != Zone::None ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorHandwritingPanel::leaveEvent(QEvent*) {
    if (m_hover != Zone::None) {
        m_hover = Zone::None;
        update();
    }
}

void EditorHandwritingPanel::mousePressEvent(QMouseEvent* event) {
    event->accept();
}

void EditorHandwritingPanel::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    const Zone z = zoneAt(event->position());
    HandwritingBeautifyConfig next = m_config;
    if (z == Zone::AutoToggle) {
        next.autoEnabled = !next.autoEnabled;
        setConfig(next);
    } else if (z == Zone::FollowToggle) {
        next.followWriting = !next.followWriting;
        setConfig(next);
    } else if (z == Zone::SnapToggle) {
        next.snapToPaperLines = !next.snapToPaperLines;
        setConfig(next);
    } else if (z == Zone::SizeMinus) {
        next.uniformFontSize = std::max(12.0, next.uniformFontSize - 2.0);
        setConfig(next);
    } else if (z == Zone::SizePlus) {
        next.uniformFontSize = std::min(72.0, next.uniformFontSize + 2.0);
        setConfig(next);
    } else if (z == Zone::LineMinus) {
        next.uniformLineHeight = std::max(1.0, std::round((next.uniformLineHeight - 0.1) * 10.0) / 10.0);
        setConfig(next);
    } else if (z == Zone::LinePlus) {
        next.uniformLineHeight = std::min(2.0, std::round((next.uniformLineHeight + 0.1) * 10.0) / 10.0);
        setConfig(next);
    } else if (int(z) >= int(Zone::StyleBase) && int(z) < int(Zone::StyleBase) + int(kHandwritingStyles.size())) {
        const int idx = int(z) - int(Zone::StyleBase);
        next.fontIndex = kHandwritingStyles[size_t(idx)].fontIndex;
        setConfig(next);
    }
}

} // namespace finily
