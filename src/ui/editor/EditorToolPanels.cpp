#include "ui/editor/EditorToolPanels.h"

#include "core/FontCatalog.h"
#include "core/ShapeProtocols.h"
#include "core/Utils.h"
#include "engine/InkEngine.h"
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

// Interruptor compacto suave.
void paintPanelSwitch(QPainter& p, const QRectF& r, bool on, const EditorPalette& pal) {
    p.setPen(Qt::NoPen);
    p.setBrush(on ? pal.selectionBlue : pal.fill2);
    p.drawRoundedRect(r, r.height() * 0.5, r.height() * 0.5);
    const qreal kr = r.height() * 0.5 - 2.0;
    paintEditorKnob(p, QPointF(on ? r.right() - 2.0 - kr : r.left() + 2.0 + kr, r.center().y()), kr);
}

void paintPanelLabel(QPainter& p, const QRectF& r, const QString& text, const EditorPalette& pal) {
    p.setFont(editorFont(15.0, QFont::Normal));
    p.setPen(pal.text2);
    p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, text);
}

} // namespace

// ---------------- 2. EditorEraserPanel ----------------

namespace {
const char* const kEraserTargetNames[] = {"Escritura", "Resaltado", "Figuras", "Imágenes"};
}

EditorEraserPanel::EditorEraserPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent), m_canvas(canvas) {
    setFixedSize(216, 229);
    setMouseTracking(true);
    hide();
}

void EditorEraserPanel::syncFromCanvas() {
    if (!m_canvas)
        return;
    const auto t = m_canvas->eraserTargets();
    m_targets = {t.ink, t.highlighter, t.shapes, t.images};
    update();
}

QRectF EditorEraserPanel::targetRect(int idx) const {
    return QRectF(8.0, 8.0 + idx * 40.0, width() - 16.0, 40.0);
}

QRectF EditorEraserPanel::clearRect() const {
    return QRectF(8.0, 181.0, width() - 16.0, 40.0);
}

int EditorEraserPanel::zoneAt(const QPointF& pos) const {
    for (int i = 0; i < 4; ++i)
        if (targetRect(i).contains(pos))
            return i;
    return clearRect().contains(pos) ? 4 : -1;
}

void EditorEraserPanel::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setFont(editorFont(14.0, QFont::Medium));
    const QColor dangerCol = m_dark ? QColor("#ff6961") : QColor("#d70015");
    for (int i = 0; i <= 4; ++i) {
        const auto r = i == 4 ? clearRect() : targetRect(i);
        if (m_hover == i) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(r, 12.0, 12.0);
        }
        p.setPen(i == 4 ? dangerCol : m_pal.text);
        p.drawText(r.adjusted(12.0, 0.0, 0.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter,
                   i == 4 ? tr("Borrar toda la página") : QString::fromUtf8(kEraserTargetNames[i]));
        if (i < 4)
            paintPanelSwitch(p, QRectF(r.right() - 48.0, r.center().y() - 11.5, 38.0, 23.0), m_targets[i], m_pal);
    }
    const QColor sepCol = m_dark ? QColor(255, 255, 255, 33) : QColor(0, 0, 0, 26);
    p.setPen(QPen(sepCol, 1.0));
    p.drawLine(QPointF(18.0, 174.5), QPointF(width() - 18.0, 174.5));
}

void EditorEraserPanel::mouseMoveEvent(QMouseEvent* e) {
    const int h = zoneAt(e->position());
    if (h != m_hover) {
        m_hover = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorEraserPanel::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

void EditorEraserPanel::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton)
        return;
    const int z = zoneAt(e->position());
    if (z == 4) {
        emit clearPageRequested();
        return;
    }
    if (z < 0)
        return;
    // Siempre queda al menos una cosa por borrar.
    if (m_targets[size_t(z)] && std::count(m_targets.begin(), m_targets.end(), true) <= 1)
        return;
    m_targets[size_t(z)] = !m_targets[size_t(z)];
    update();
    if (m_canvas) {
        EraserTargets t;
        t.ink = m_targets[0];
        t.highlighter = m_targets[1];
        t.shapes = m_targets[2];
        t.images = m_targets[3];
        m_canvas->setEraserTargets(t);
    }
}

// ---------------- 3. EditorTextPanel ----------------

// Lista de letras: solo se dibujan las filas visibles, así da igual que haya diez o trescientas.
class EditorFontList : public EditorScrollView {
public:
    explicit EditorFontList(QWidget* parent) : EditorScrollView(parent) {}

    std::function<void(int fontIndex)> onPicked;

    void setCurrent(int fontIndex) {
        if (m_current == fontIndex)
            return;
        m_current = fontIndex;
        update();
    }

    // Las usadas hace poco van primero.
    void rebuild(const QVector<int>& recents, const QString& query) {
        const QString q = editorSearchKey(query.trimmed());
        const auto& fonts = bundledFonts();
        QVector<int> order = recents;
        for (int i = 0; i < fonts.size(); ++i)
            if (!recents.contains(i))
                order.append(i);
        m_rows.clear();
        for (int f : std::as_const(order)) {
            const QString hay = QString::fromUtf8(fonts.at(f).displayName) + QLatin1Char(' ')
                + QString::fromUtf8(fonts.at(f).categoryName);
            if (q.isEmpty() || editorSearchKey(hay).contains(q))
                m_rows.append({QRectF(8.0, m_rows.size() * 50.0, width() - 16.0, 50.0), f});
        }
        setContentHeight(std::max<qreal>(m_rows.size() * 50.0 + 8.0, 80.0));
        update();
    }

protected:
    void paintContent(QPainter& p, const QRectF& visible) override {
        if (m_rows.isEmpty()) {
            p.setFont(editorFont(14.0, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(QRectF(18.0, 28.0, width() - 36.0, 24.0), Qt::AlignCenter, QStringLiteral("Ninguna letra se llama así."));
        }
        for (int i = 0; i < m_rows.size(); ++i) {
            const Row& row = m_rows.at(i);
            if (!row.rect.intersects(visible))
                continue;
            const QRectF r = row.rect;
            const BundledFontInfo& info = bundledFonts().at(row.font);
            if (i == m_hover) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.hover);
                p.drawRoundedRect(r, 14.0, 14.0);
            }
            p.setFont(editorFont(13.0, QFont::Medium));
            p.setPen(m_pal.text2);
            const QRectF use(r.right() - 42.0 - 150.0, r.top(), 150.0, r.height());
            const QString cat = p.fontMetrics().elidedText(QString::fromUtf8(info.categoryName), Qt::ElideRight, 150);
            p.drawText(use, Qt::AlignRight | Qt::AlignVCenter, cat);
            const qreal nameW = use.right() - p.fontMetrics().horizontalAdvance(cat) - 12.0 - r.left() - 14.0;
            p.setFont(makeCatalogFont(info.index, 20.0 * info.previewScale));
            p.setPen(m_pal.text);
            p.drawText(QRectF(r.left() + 14.0, r.top(), nameW, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(QString::fromUtf8(info.displayName), Qt::ElideRight, int(nameW)));
            if (info.index == m_current)
                paintUiIcon(&p, QRectF(r.right() - 30.0, r.center().y() - 9.0, 18.0, 18.0),
                            QStringLiteral("check"), m_pal.selectionBlue);
        }
    }
    int itemAt(const QPointF& pos) const override {
        for (int i = 0; i < m_rows.size(); ++i)
            if (m_rows.at(i).rect.contains(pos))
                return i;
        return -1;
    }
    void itemTapped(int i) override {
        if (onPicked)
            onPicked(bundledFonts().at(m_rows.at(i).font).index);
    }

private:
    struct Row {
        QRectF rect;
        int font = 0; // posición en bundledFonts()
    };
    QVector<Row> m_rows;
    int m_current = -1;
};

namespace {
const QString kRecentFontsKey = QStringLiteral("text/recentFonts");
constexpr int kTextPanelW = 346, kTextPanelH = 484, kTextListY = 56;
}

EditorTextPanel::EditorTextPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setFixedSize(kTextPanelW, kTextPanelH);
    setMouseTracking(true);
    hide();

    m_search = new EditorSearchField(QStringLiteral("Buscar letra"), this);
    m_search->setGeometry(8, 8, kTextPanelW - 16, 42);
    m_search->setLook(18.0, 22.0, 21);
    m_list = new EditorFontList(this);
    m_list->setGeometry(0, kTextListY, kTextPanelW, kTextPanelH - kTextListY - 8);
    connect(m_search, &EditorSearchField::escapePressed, this, &EditorTextPanel::closeRequested);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& q) {
        m_list->scrollTo(0.0, false);
        m_list->rebuild(recentFonts(), q);
    });
    m_list->onPicked = [this](int font) {
        m_family = font;
        applyStyle();
        // Se guarda por nombre: los números podrían cambiar cuando haya más letras.
        QStringList ids = readAppSetting(kRecentFontsKey).toStringList();
        const QString id = QString::fromLatin1(bundledFontAt(font).id);
        ids.removeAll(id);
        ids.prepend(id);
        writeAppSetting(kRecentFontsKey, QStringList(ids.mid(0, 3)));
        m_list->setCurrent(font);
    };
}

QVector<int> EditorTextPanel::recentFonts() const {
    QVector<int> out;
    const auto& fonts = bundledFonts();
    for (const QString& id : readAppSetting(kRecentFontsKey).toStringList())
        for (int i = 0; i < fonts.size(); ++i)
            if (id == QLatin1String(fonts.at(i).id))
                out.append(i);
    return out;
}

void EditorTextPanel::prepareToOpen() {
    {
        const QSignalBlocker blocker(m_search);
        m_search->clear();
    }
    m_list->scrollTo(0.0, false);
    m_list->rebuild(recentFonts(), {});
    syncFromCanvas();
}

void EditorTextPanel::fitHeight(int maxHeight) {
    setFixedHeight(std::clamp(maxHeight, 240, kTextPanelH));
    m_list->setGeometry(0, kTextListY, width(), height() - kTextListY - 8);
}

void EditorTextPanel::syncFromCanvas() {
    if (!m_canvas)
        return;
    const InlineTextState st = m_canvas->inlineTextState();
    m_family = st.fontFamilyIndex;
    m_size = st.fontSize;
    m_bold = st.bold;
    m_italic = st.italic;
    m_list->setCurrent(m_family);
    update();
}

void EditorTextPanel::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_search->applySearchTheme(dark);
    m_list->applyEditorTheme(dark);
}

void EditorTextPanel::applyStyle() {
    if (m_canvas)
        m_canvas->setInlineTextStyle(m_family, m_size, m_bold, m_italic);
    update();
}

} // namespace finily
