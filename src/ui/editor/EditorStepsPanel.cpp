#include "ui/editor/EditorStepsPanel.h"

#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorSheet.h"

#include <QHash>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace finily {

namespace {
constexpr int kTitle = 48, kHeader = 90, kHint = 40, kKeep = 44;
int playRoom() { return tabletUi() ? 58 : 0; }
double partSize() { return tabletUi() ? 42.0 : 30.0; } // con el dedo hace falta más sitio
} // namespace

// Miniaturas numeradas que se arrastran para cambiarlas de sitio.
class EditorStepsPanel::OrderList : public EditorScrollView {
public:
    OrderList(CanvasWidget* canvas, qreal rowHeight, QWidget* parent)
        : EditorScrollView(parent), m_canvas(canvas), m_rowHeight(rowHeight) {
        setMouseTracking(true);
        m_hold.setSingleShot(true);
        m_hold.setInterval(200);
        connect(&m_hold, &QTimer::timeout, this, [this] {
            m_lifted = m_pressRow >= 0;
            update();
        });
    }

    void sync() {
        const int before = m_shownRows;
        load();
        m_shownRows = rows();
        const quint64 revision = m_canvas->contentRevision();
        if (revision != m_revision || m_page != m_canvas->currentPageIndex()) {
            m_thumbs.clear();
            m_revision = revision;
            m_page = m_canvas->currentPageIndex();
        }
        setContentHeight(m_shownRows * m_rowHeight);
        if (m_shownRows == before + 1) // lo recién añadido, a la vista
            scrollTo(contentHeight(), true);
        update();
    }
    bool isEmpty() const { return rows() == 0; }
    void clearThumbs() { m_thumbs.clear(); }

protected:
    enum Part { Body, Join, Remove, Repeat, kParts };

    virtual void load() {}
    virtual int rows() const = 0;
    virtual bool canMove() const { return true; }
    virtual void moveRow(int from, int to) = 0;
    virtual void rowTapped(int row, Part part) = 0;
    virtual Part partAt(int row, const QPointF& pos) const = 0;
    virtual QString partTip(Part part) const = 0;
    virtual void paintRow(QPainter& p, int row) = 0;
    virtual void drawThumb(QPainter& p, int row, const QRectF& area) = 0;

    QRectF rowRect(int row) const { return {0.0, row * m_rowHeight + 3.0, double(width()), m_rowHeight - 6.0}; }
    QRectF partRect(int row, Part part) const {
        const QRectF r = rowRect(row);
        const double size = partSize();
        return {r.right() - 4.0 - size * (part == Join ? 2.0 : 1.0), r.center().y() - size / 2.0, size, size};
    }

    QRectF glyph(int row, Part part, double size) const {
        return {partRect(row, part).center() - QPointF(size / 2.0, size / 2.0), QSizeF(size, size)};
    }

    int itemAt(const QPointF& pos) const override {
        const int row = int(std::floor(pos.y() / m_rowHeight));
        return row < 0 || row >= rows() ? -1 : row * kParts + partAt(row, pos);
    }
    void itemTapped(int code) override {
        if (code / kParts < rows())
            rowTapped(code / kParts, Part(code % kParts));
    }

    void mousePressEvent(QMouseEvent* event) override {
        const int code = itemAt(event->position() + QPointF(0.0, offset()));
        m_pressRow = event->button() == Qt::LeftButton && canMove() && code >= 0 && code % kParts == Body ? code / kParts : -1;
        m_pressY = event->position().y();
        m_lifted = false;
        if (tabletUi() && m_pressRow >= 0) // con el dedo se desliza; para mover una, se mantiene pulsada
            m_hold.start();
        EditorScrollView::mousePressEvent(event);
    }

    void wheelEvent(QWheelEvent* event) override {
        if (m_lifted) {
            event->ignore(); // si no, el dedo pasaría de arrastrar la fila a deslizar la lista
            return;
        }
        EditorScrollView::wheelEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const qreal y = event->position().y();
        if (m_hold.isActive() && std::abs(y - m_pressY) > 8.0)
            m_hold.stop();
        if (m_pressRow >= 0 && rows() > 1 && (tabletUi() ? m_lifted : std::abs(y - m_pressY) > 6.0)) {
            m_drop = std::clamp(int(std::lround((y + offset()) / m_rowHeight)), 0, rows());
            if (y < 24.0 || y > height() - 24.0)
                scrollTo(offset() + (y < 24.0 ? -14.0 : 14.0), false);
            update();
            return;
        }
        if (m_drop < 0)
            EditorScrollView::mouseMoveEvent(event);
        const int code = itemAt(event->position() + QPointF(0.0, offset()));
        setToolTip(code < 0 || code % kParts == Body ? QString() : partTip(Part(code % kParts)));
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        m_hold.stop();
        const bool lifted = std::exchange(m_lifted, false);
        const int from = std::exchange(m_pressRow, -1), gap = std::exchange(m_drop, -1);
        if (lifted && gap < 0) { // solo se levantó
            cancelScrollDrag();
            update();
            return;
        }
        if (gap < 0) {
            EditorScrollView::mouseReleaseEvent(event);
            return;
        }
        cancelScrollDrag();
        const int to = gap > from ? gap - 1 : gap;
        if (to != from)
            moveRow(from, to);
        update();
    }

    void paintContent(QPainter& p, const QRectF& visible) override {
        for (int row = 0; row < rows(); ++row)
            if (rowRect(row).intersects(visible))
                paintRow(p, row);
        if (m_drop >= 0) {
            const qreal y = std::clamp(m_drop * m_rowHeight, 2.0, rows() * m_rowHeight - 2.0);
            p.setPen(QPen(m_pal.selectionBlue, 2.2, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(8.0, y), QPointF(width() - 8.0, y));
        }
    }

    // La fila con su número (o la marca de ya visto) y su miniatura en `thumb`.
    void paintBase(QPainter& p, int row, const QRectF& thumb, bool focused, bool done) {
        const QRectF r = rowRect(row);
        p.setPen(focused ? QPen(m_pal.selectionBlue, 1.5) : QPen(Qt::NoPen));
        p.setBrush(m_pal.fill1);
        p.drawRoundedRect(r.adjusted(1.0, 0.0, -1.0, 0.0), 12.0, 12.0);
        const QRectF number(r.left(), r.top(), 34.0, r.height());
        if (done) {
            paintUiIcon(&p, QRectF(number.center() - QPointF(8.0, 8.0), QSizeF(16.0, 16.0)), QStringLiteral("check"), m_pal.text2);
        } else {
            p.setFont(editorTabularFont(14.0, QFont::DemiBold));
            p.setPen(m_pal.text);
            p.drawText(number, Qt::AlignCenter, QString::number(row + 1));
        }
        QPixmap& pix = m_thumbs[row];
        const double dpr = devicePixelRatioF();
        if (const QSize pixels = (thumb.size() * dpr).toSize(); pix.size() != pixels) {
            pix = QPixmap(pixels);
            pix.setDevicePixelRatio(dpr);
            pix.fill(Qt::transparent);
            QPainter painter(&pix);
            painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
            drawThumb(painter, row, QRectF(QPointF(), thumb.size()));
        }
        p.drawPixmap(thumb.topLeft(), pix);
    }
    bool isDragged(int row) const { return (m_drop >= 0 || m_lifted) && row == m_pressRow; }

    CanvasWidget* m_canvas;

private:
    qreal m_rowHeight;
    int m_shownRows = 0;
    QHash<int, QPixmap> m_thumbs; // por fila: cualquier cambio de la página las vacía
    quint64 m_revision = 0;
    int m_page = -1;
    int m_pressRow = -1;
    int m_drop = -1; // hueco donde caería: 0 antes del primero
    qreal m_pressY = 0.0;
    bool m_lifted = false;
    QTimer m_hold;
};

class EditorStepsPanel::StepList : public OrderList {
public:
    StepList(CanvasWidget* canvas, QWidget* parent) : OrderList(canvas, 66.0, parent) {}

protected:
    void load() override { m_steps = m_canvas->steps(); }
    int rows() const override { return int(m_steps.size()); }
    void moveRow(int from, int to) override { m_canvas->moveStep(from, to); }

    Part partAt(int row, const QPointF& pos) const override {
        if (m_canvas->canRepeatStep(m_steps.at(row).step)) // lo ya visto en clase se repite, no se reordena
            return partRect(row, Repeat).contains(pos) ? Repeat : Body;
        for (const Part part : {Join, Remove})
            if (partRect(row, part).contains(pos) && !(part == Join && row == 0))
                return part;
        return Body;
    }
    QString partTip(Part part) const override {
        return part == Repeat ? EditorStepsPanel::tr("Repetir")
             : part == Join ? EditorStepsPanel::tr("Que salga junto al anterior") : EditorStepsPanel::tr("Mostrar siempre");
    }
    void rowTapped(int row, Part part) override {
        const int step = m_steps.at(row).step;
        switch (part) {
        case Join: m_canvas->joinStep(row); break;
        case Remove: m_canvas->removeStep(step); break;
        case Repeat: m_canvas->repeatStep(step); break;
        default:
            if (m_canvas->isStepPending(step))
                m_canvas->showStep(step);
            else
                m_canvas->focusStep(step);
        }
    }

    void paintRow(QPainter& p, int row) override {
        const int step = m_steps.at(row).step;
        const bool shown = m_canvas->isAudienceWatching() && !m_canvas->isStepPending(step);
        const bool repeat = m_canvas->canRepeatStep(step);
        p.save();
        if (isDragged(row) || shown)
            p.setOpacity(0.45);
        paintBase(p, row, rowRect(row).adjusted(34.0, 5.0, -8.0 - 2.0 * partSize(), -5.0), step == m_canvas->focusedStep(), shown);
        if (row > 0 && !repeat)
            paintUiIcon(&p, glyph(row, Join, 18.0), QStringLiteral("group"),
                        m_pal.text2, QStringLiteral("editor"));
        if (!repeat)
            paintUiIcon(&p, glyph(row, Remove, 16.0), QStringLiteral("x"), m_pal.text2);
        p.restore();
        if (repeat)
            paintUiIcon(&p, glyph(row, Repeat, 18.0), QStringLiteral("refresh"), m_pal.text);
    }

    void drawThumb(QPainter& p, int row, const QRectF& area) override {
        const auto& info = m_steps.at(row);
        p.setPen(Qt::NoPen);
        p.setBrush(m_canvas->paperColor());
        p.drawRoundedRect(area, 7.0, 7.0);
        // Lo pequeño no se agranda: una letra sigue pareciendo una letra.
        const QRectF world = info.bounds.adjusted(-6.0, -6.0, 6.0, 6.0);
        const QSizeF room = area.size() - QSizeF(8.0, 6.0);
        const double scale = std::min({1.0, room.width() / world.width(), room.height() / world.height()});
        QRectF target(QPointF(), world.size() * scale);
        target.moveCenter(area.center());
        m_canvas->renderStep(p, world, target, info.step, std::numeric_limits<int>::max());
    }

private:
    QVector<CanvasWidget::StepInfo> m_steps;
};

class EditorStepsPanel::SceneList : public OrderList {
public:
    SceneList(CanvasWidget* canvas, QWidget* parent) : OrderList(canvas, 88.0, parent) {}

protected:
    int rows() const override { return int(m_canvas->scenes().size()); }
    bool canMove() const override { return m_canvas->isPickingScenes(); }
    void moveRow(int from, int to) override { m_canvas->moveScene(from, to); }
    Part partAt(int row, const QPointF& pos) const override {
        return m_canvas->isPickingScenes() && partRect(row, Remove).contains(pos) ? Remove : Body;
    }
    QString partTip(Part) const override { return EditorStepsPanel::tr("Quitar la escena"); }
    void rowTapped(int row, Part part) override {
        if (part == Remove)
            m_canvas->removeScene(row);
        else
            m_canvas->goToScene(row);
    }

    void paintRow(QPainter& p, int row) override {
        const bool picking = m_canvas->isPickingScenes();
        const QRectF r = rowRect(row);
        const QSizeF size(134.0, 134.0 * 9.0 / 16.0);
        p.save();
        if (isDragged(row))
            p.setOpacity(0.45);
        paintBase(p, row, QRectF(QPointF(r.left() + 34.0, r.center().y() - size.height() / 2.0), size),
                  row == (picking ? m_canvas->focusedScene() : m_canvas->currentScene()), false);
        if (picking)
            paintUiIcon(&p, glyph(row, Remove, 16.0), QStringLiteral("x"), m_pal.text2);
        p.restore();
    }

    void drawThumb(QPainter& p, int row, const QRectF& area) override {
        const QRectF world = m_canvas->scenes().at(row);
        QPainterPath round;
        round.addRoundedRect(area, 7.0, 7.0);
        p.setClipPath(round);
        p.fillRect(area, m_canvas->paperColor());
        QRectF target(QPointF(), world.size().scaled(area.size(), Qt::KeepAspectRatio));
        target.moveCenter(area.center());
        m_canvas->renderWorldRegion(p, world, target, false);
    }
};

EditorStepsPanel::EditorStepsPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent), m_canvas(canvas), m_tabs(new EditorSegControl(this)),
      m_list(new StepList(canvas, this)), m_scenes(new SceneList(canvas, this)),
      m_close(new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), this)),
      m_order(new EditorPillButton(tr("Ordenar como lo hice"), true, this)),
      m_keep(new EditorPillButton(tr("Guardar lo que veo"), !tabletUi(), this)),
      m_play(new EditorPillButton(tr("Reproducir"), true, this)) {
    setObjectName(QStringLiteral("stepsPanel"));
    setCornerRadius(tabletUi() ? 0.0 : 18.0);
    m_tabs->setOptions({tr("Lo que aparece"), tr("Escenas")});
    connect(m_tabs, &EditorSegControl::currentIndexChanged, this, [this] {
        applyTab();
        syncFromCanvas();
    });
    connect(m_keep, &EditorPillButton::clicked, canvas, &CanvasWidget::addSceneFromView);
    connect(canvas, &CanvasWidget::scenesChanged, this, &EditorStepsPanel::syncFromCanvas);
    connect(m_close, &EditorIconButton::clicked, this, &EditorStepsPanel::closeRequested);
    connect(m_play, &EditorPillButton::clicked, this, &EditorStepsPanel::playRequested);
    m_play->hide();
    connect(m_order, &EditorPillButton::clicked, canvas, &CanvasWidget::orderStepsAsMade);
    connect(canvas, &CanvasWidget::stepsChanged, this, &EditorStepsPanel::syncFromCanvas);
    connect(canvas, &CanvasWidget::stepFocused, this, &EditorStepsPanel::syncFromCanvas);
    connect(canvas, &CanvasWidget::stepShown, this, &EditorStepsPanel::syncFromCanvas);
    hide();
}

bool EditorStepsPanel::onScenes() const {
    return m_tabs->currentIndex() == 1;
}

void EditorStepsPanel::applyTab() {
    if (!m_canvas)
        return;
    m_canvas->setPreparingScenes(isVisible() && onScenes());
    m_canvas->setPreparingSteps(isVisible() && !onScenes());
}

void EditorStepsPanel::syncFromCanvas() {
    if (!isVisible() || !m_canvas)
        return;
    m_list->setVisible(!onScenes());
    m_scenes->setVisible(onScenes());
    if (onScenes())
        m_scenes->sync();
    else
        m_list->sync();
    m_order->setVisible(!onScenes() && m_canvas->canOrderSteps());
    m_keep->setVisible(onScenes() && m_canvas->isPickingScenes());
    m_play->setVisible(tabletUi() && (!m_canvas->scenes().isEmpty() || !m_canvas->steps().isEmpty()));
    update();
}

void EditorStepsPanel::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_tabs->applyEditorTheme(dark);
    m_list->applyEditorTheme(dark);
    m_scenes->applyEditorTheme(dark);
    m_keep->applyEditorTheme(dark);
    m_close->applyEditorTheme(dark);
    m_order->applyEditorTheme(dark);
    m_play->applyEditorTheme(dark);
}

void EditorStepsPanel::showEvent(QShowEvent* event) {
    EditorGlassCard::showEvent(event);
    applyTab();
    syncFromCanvas();
}

void EditorStepsPanel::hideEvent(QHideEvent* event) {
    if (m_list)
        m_list->clearThumbs();
    if (m_scenes)
        m_scenes->clearThumbs();
    EditorGlassCard::hideEvent(event);
    applyTab();
}

void EditorStepsPanel::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    m_close->move(width() - m_close->width() - 10, (kTitle - m_close->height()) / 2 + 2);
    m_order->resize(m_order->sizeHint());
    m_order->move((width() - m_order->width()) / 2, 250);
    m_tabs->setGeometry(12, kTitle, width() - 24, 32);
    const int bottom = height() - playRoom();
    m_play->setGeometry(12, bottom + 4, width() - 24, m_play->sizeHint().height());
    m_list->setGeometry(10, kHeader, width() - 20, std::max(0, bottom - kHeader - kHint));
    m_scenes->setGeometry(10, kHeader, width() - 20, std::max(0, bottom - kHeader - kHint - kKeep));
    m_keep->resize(m_keep->sizeHint());
    m_keep->move((width() - m_keep->width()) / 2, bottom - kHint - kKeep + (kKeep - m_keep->height()) / 2 + 4);
}

void EditorStepsPanel::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    const EditorPalette& pal = palette();
    if (tabletUi())
        p.fillRect(0, 0, 1, height(), pal.border);
    p.setFont(editorFont(15.0, QFont::DemiBold));
    p.setPen(pal.text);
    p.drawText(QRect(18, 2, width() - 70, kTitle), Qt::AlignLeft | Qt::AlignVCenter,
               tabletUi() ? tr("Animar") : tr("Orden de la clase"));
    const int bottom = height() - playRoom();
    p.setFont(editorFont(12.5));
    p.setPen(pal.text2);
    const bool picking = m_canvas && m_canvas->isPickingSteps();
    const bool arrow = m_canvas && (m_canvas->tool() == ToolType::Select || m_canvas->tool() == ToolType::Lasso);
    if (onScenes()) {
        const bool preparing = m_canvas && m_canvas->isPickingScenes();
        if (m_scenes->isEmpty())
            p.drawText(rect().adjusted(28, 126, -28, -kHint - kKeep - playRoom()), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                       preparing ? tr("Acerca una parte de la hoja como quieres dictarla y guárdala. Luego la siguiente, y así.\n\n"
                                      "En clase, Siguiente te lleva de una a otra.")
                                 : tr("Esta página no tiene escenas. Pausa lo que ven para añadirlas."));
        if (preparing || !m_scenes->isEmpty())
            p.drawText(QRect(10, bottom - kHint, width() - 20, kHint - 4), Qt::AlignCenter,
                       !preparing ? tr("Toca para ir a una escena")
                       : arrow ? tr("O enciérrala en la hoja") : tr("O enciérrala con la flecha"));
        return;
    }
    if (m_list->isEmpty()) {
        p.drawText(rect().adjusted(28, 126, -28, -90), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                   tr("Toca en la hoja lo primero que quieres que aparezca. Luego lo segundo, y así.\n\n"
                      "Para que varias cosas salgan juntas, enciérralas."));
        return;
    }
    p.drawText(QRect(10, bottom - kHint, width() - 20, kHint - 4), Qt::AlignCenter,
               !picking ? tr("Toca para mostrar o resaltar")
               : arrow ? tr("Toca o encierra para añadir") : tr("Con la flecha, toca para añadir"));
}

} // namespace finily
