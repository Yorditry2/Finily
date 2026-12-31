// La barra larga cuando hay algo elegido: todo lo que se le puede cambiar a eso.

#include "engine/MathOcrEngine.h"
#include "engine/GeometryEngine.h"
#include "engine/MathRenderEngine.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorOptionsBar.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace finily {

EditorBar::Item EditorOptionsBar::trash() {
    Item it = icon(QStringLiteral("trash"), {}, tr("Eliminar"), false, [this] { m_canvas->deleteSelection(); });
    it.paint = [this](QPainter& p, const QRectF& r, bool hovered) {
        paintUiIcon(&p, QRectF(r.center() - QPointF(11.0, 11.0), QSizeF(22.0, 22.0)), QStringLiteral("trash"),
                    hovered ? m_pal.danger : m_pal.text);
    };
    return it;
}

EditorOptionsBar::Items EditorOptionsBar::noteItems() {
    Items items;
    if (m_canvas->canSendCropToOtherSide())
        items.append(chip(QStringLiteral("pass"), QStringLiteral("send-page"), tr("Pasar al otro lado"), false,
                          [this] { m_canvas->sendCropToOtherSide(); }, QStringLiteral("editor")));
    items.append(chip(QStringLiteral("note"), QStringLiteral("paper"), tr("Crear apunte"), false,
                      [this] { m_canvas->createNoteFromPdfRegion(); }));
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::selectionItems(bool roomy) {
    CanvasWidget* const c = m_canvas;
    if (c->isCroppingImage())
        return {chip(QStringLiteral("cropDone"), QStringLiteral("check"), tr("Listo"), true, [c] { c->finishImageCrop(true); }),
                chip(QStringLiteral("cropCancel"), QStringLiteral("x"), tr("Cancelar"), false, [c] { c->finishImageCrop(false); })};
    if (c->isSelectionLocked())
        return {chip(QStringLiteral("unlock"), QStringLiteral("unlock"), tr("Desbloquear"), false,
                     [c] { c->toggleLockSelection(); }, QStringLiteral("editor"))};
    if (c->hasPdfRegionSelection()) { // un trozo del PDF rodeado con el lazo
        Items items = noteItems();
        items.append(chip(QStringLiteral("copyCrop"), QStringLiteral("copy"), tr("Copiar"), false, [c] { c->copyPdfRegionCrop(); }));
        items.append(icon(QStringLiteral("dismiss"), QStringLiteral("x"), tr("Dejarlo"), false, [c] { c->clearPdfRegionSelection(); }));
        return items;
    }

    const SelectionStyle style = c->selectionStyle();
    const int count = c->hasLassoSelection() ? c->selectedElementCount() : 1;
    const bool shape = c->hasSelectedShape(), image = c->hasExtractableImage(), strokes = c->hasLassoSelection() && c->hasSelectedStrokes();
    const bool text = c->hasSelectedText() && !shape && !strokes && !image;
    Items items;
    if (count > 1 && roomy)
        items.append(label(tr("%1 elementos").arg(count), 108.0, false));

    if (c->hasSelectedAxes()) {
        addGroup(items, {label(QStringLiteral("f(x) ="), 56.0, false), typed(m_function, 150.0, c->selectedAxesFunction())});
        addGroup(items, selectionColors(style.color.value_or(c->inkColor())));
    } else if (image) {
        addGroup(items, imageSelection(roomy));
    } else if (shape) {
        addGroup(items, shapeSelection(roomy, style));
    } else if (text) {
        const bool formula = c->inlineTextState().isLatex;
        if (formula) {
            if (auto f = formulaSelection(roomy); !f.isEmpty())
                addGroup(items, f);
        } else if (c->selectedTextIsHandwriting()) {
            Items hwActions;
            const int currentFont = c->inlineTextState().fontFamilyIndex;
            QVector<EditorDropdownItem> styleMenu;
            for (const auto& st : kHandwritingStyles) {
                EditorDropdownItem row;
                row.id = st.fontIndex + 1;
                row.label = QString::fromUtf8(st.label);
                row.checked = (st.fontIndex == currentFont);
                styleMenu.append(row);
            }
            Item styleChip = chip(QStringLiteral("hwStyle"), QStringLiteral("star"), tr("Estilo"), false, {});
            styleChip.tap = [this, styleMenu](const QRect& anchor) {
                emit menuRequested(anchor, styleMenu, [this](int id) {
                    m_canvas->applyHandwritingStyleToSelectedText(id - 1);
                });
            };
            hwActions.append(styleChip);

            const QStringList readings = c->selectedTextAlternatives();
            if (readings.size() > 1) {
                const QString currentText = c->selectedPlainText().trimmed();
                QVector<EditorDropdownItem> altMenu;
                for (int i = 0; i < readings.size(); ++i) {
                    EditorDropdownItem row;
                    row.id = i + 1;
                    row.label = readings.at(i);
                    row.checked = (readings.at(i).trimmed() == currentText);
                    altMenu.append(row);
                }
                Item altChip = icon(QStringLiteral("hwReadings"), QStringLiteral("text"), tr("Otras lecturas"), false, {});
                altChip.tap = [this, altMenu, readings](const QRect& anchor) {
                    emit menuRequested(anchor, altMenu, [this, readings](int id) {
                        m_canvas->applySelectedTextAlternative(readings.at(id - 1));
                    });
                };
                hwActions.append(altChip);
            }
            addGroup(items, hwActions);
        }
        addGroup(items, textItems(roomy, formula));
    } else {
        if (strokes) {
            Items strokeActions;
            auto paintAaSparkle = [](QPainter& p, const QRectF& box, const QColor& ink) {
                p.setPen(ink);
                p.setFont(editorFont(13.0, QFont::DemiBold));
                p.drawText(box.adjusted(-1.0, 2.0, 0.0, 0.0), Qt::AlignCenter, QStringLiteral("Aa"));
                const QPointF sp(box.right() - 4.0, box.top() + 5.0);
                QPainterPath star;
                star.moveTo(sp.x(), sp.y() - 4.0);
                star.quadTo(sp.x(), sp.y(), sp.x() + 4.0, sp.y());
                star.quadTo(sp.x(), sp.y(), sp.x(), sp.y() + 4.0);
                star.quadTo(sp.x(), sp.y(), sp.x() - 4.0, sp.y());
                star.quadTo(sp.x(), sp.y(), sp.x(), sp.y() - 4.0);
                p.setPen(Qt::NoPen);
                p.setBrush(ink);
                p.drawPath(star);
            };
            Item beautify = icon(QStringLiteral("beautify"), {}, tr("Embellecer"), false,
                                 [c] { c->beautifySelectedStrokes(); });
            if (roomy) {
                const QString textLabel = tr("Embellecer");
                const QFont font = editorFont(14.0, QFont::Medium);
                beautify.length = 42.0 + std::ceil(QFontMetricsF(editorFont(14.0, QFont::DemiBold)).horizontalAdvance(textLabel)) + 14.0;
                beautify.tip.clear();
                beautify.paint = [this, paintAaSparkle, textLabel, font](QPainter& p, const QRectF& r, bool) {
                    const QColor ink = m_pal.text2;
                    paintAaSparkle(p, QRectF(r.left() + 10.0, r.center().y() - 12.0, 26.0, 24.0), ink);
                    p.setFont(font);
                    p.setPen(ink);
                    p.drawText(r.adjusted(42.0, 0.0, -10.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, textLabel);
                };
            } else {
                beautify.paint = [this, paintAaSparkle](QPainter& p, const QRectF& r, bool) {
                    paintAaSparkle(p, r.adjusted(4.0, 4.0, -4.0, -4.0), m_pal.text);
                };
            }
            strokeActions.append(beautify);
            if (kMathOcrIncluded && !c->hasAnySelectedShape())
                strokeActions.append(chip(QStringLiteral("toFormula"), QStringLiteral("sigma"), tr("Pasar a fórmula"), false,
                                          [c] { c->convertSelectionToLatex(); }));
            addGroup(items, strokeActions);
        }
        if (style.opacity) {
            addGroup(items, {slider(QStringLiteral("opacity"), tr("Opacidad"), roomy, false, (*style.opacity - 0.15) / 0.75,
                                    [this](double v, bool finished) {
                SelectionStyle s;
                s.opacity = 0.15 + 0.75 * v;
                setSelection(s, !finished);
            })});
        } else if (style.width) {
            Items line{widthSlider(roomy, c->hasSelectedHighlighter(), *style.width, [this](double w, bool finished) {
                SelectionStyle s;
                s.width = w;
                setSelection(s, !finished);
            })};
            if (style.pattern && c->hasAnySelectedShape())
                line += patterns(style.pattern);
            addGroup(items, line);
        }
        if (style.color)
            addGroup(items, selectionColors(*style.color));
    }
    // Encima de un PDF siempre se puede hacer un apunte con lo que hay debajo.
    if (c->currentPageHasPdf() && (count > 1 || strokes || c->hasPdfRegionUnderSelection()))
        addGroup(items, noteItems());

    Item more = icon(QStringLiteral("selMore"), QStringLiteral("more"), tr("Más acciones"), false, {});
    more.tap = [this, c](const QRect& anchor) {
        enum { Dup = 1, Group, Ungroup, Lock, Front, Back, FlipH, FlipV, Cut, Copy, Seal };
        QVector<EditorDropdownItem> menu;
        const auto addItem = [&](int id, const QString& label, const QString& ic,
                                 const QString& pack, bool sep = false) {
            EditorDropdownItem row;
            row.id = id;
            row.label = label;
            row.iconName = ic;
            row.iconPack = pack;
            row.separatorBefore = sep;
            menu.append(row);
        };
        addItem(Dup, tr("Duplicar"), QStringLiteral("pages"), QStringLiteral("ui"));
        if (c->canGroupSelection())
            addItem(Group, tr("Agrupar"), QStringLiteral("group"), QStringLiteral("editor"));
        else if (c->canUngroupSelection())
            addItem(Ungroup, tr("Desagrupar"), QStringLiteral("group"), QStringLiteral("editor"));
        if (c->hasLockableSelection())
            addItem(Lock, tr("Bloquear"), QStringLiteral("lock"), QStringLiteral("editor"));

        addItem(Front, tr("Traer al frente"), QStringLiteral("front"), QStringLiteral("editor"), true);
        addItem(Back, tr("Enviar al fondo"), QStringLiteral("back"), QStringLiteral("editor"));
        const bool canFlip = c->hasAnySelectedShape() || c->hasSelectedStrokes() || c->hasAnySelectedImage();
        if (canFlip) {
            addItem(FlipH, tr("Voltear horizontal"), QStringLiteral("flip-h"), QStringLiteral("editor"));
            addItem(FlipV, tr("Voltear vertical"), QStringLiteral("flip-v"), QStringLiteral("editor"));
        }

        addItem(Cut, tr("Cortar"), QStringLiteral("cut"), QStringLiteral("editor"), true);
        addItem(Copy, tr("Copiar"), QStringLiteral("copy"), QStringLiteral("ui"));
        addItem(Seal, tr("Guardar como sello"), QStringLiteral("sello"), QStringLiteral("ui"), true);

        emit menuRequested(anchor, menu, [this, c](int id) {
            switch (id) {
            case Seal:
                if (c->saveSelectionAsSeal())
                    emit elementSaved();
                break;
            case Dup: c->duplicateSelection(); break;
            case Group: c->groupSelection(); break;
            case Ungroup: c->ungroupSelection(); break;
            case Lock: c->toggleLockSelection(); break;
            case Front: c->bringSelectionToFront(); break;
            case Back: c->sendSelectionToBack(); break;
            case FlipH: c->flipSelectionHorizontal(); break;
            case FlipV: c->flipSelectionVertical(); break;
            case Cut: c->cutSelection(); break;
            case Copy: c->copySelection(); break;
            default: break;
            }
        });
    };
    Items last{more, trash()};
    if (!tabletUi()) {
        const bool later = c->selectionHasStep();
        last.prepend(icon(QStringLiteral("step"), QStringLiteral("clock"), later ? tr("Mostrar siempre") : tr("Mostrar después"),
                          later, [this, c, later] {
            if (!later) // en diferido: al marcar se rehace la barra, y con ella este botón
                QMetaObject::invokeMethod(this, &EditorOptionsBar::stepMarked, Qt::QueuedConnection);
            c->toggleSelectionStep();
        }));
    }
    addGroup(items, last);
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::endings(const SelectionStyle& style) {
    struct End { const char* name; LineEnding ending; bool dimension; };
    constexpr End kEnds[] = {{"Línea", LineEnding::None, false}, {"Flecha", LineEnding::Arrow, false},
                             {"Flecha doble", LineEnding::DoubleArrow, false}, {"Cota", LineEnding::DoubleArrow, true}};
    const bool dimension = m_canvas->selectedShapeIsDimension();
    Items items;
    if (!style.ending && !dimension)
        return items;
    for (int i = 0; i < 4; ++i) {
        const End end = kEnds[i];
        const bool on = end.dimension ? dimension : !dimension && style.ending == end.ending;
        items.append(glyph(QStringLiteral("end%1").arg(i), QString::fromUtf8(end.name), on, [this, end] {
            m_canvas->setSelectedLineEnding(end.ending, end.dimension);
        }, [i](QPainter& p, const QRectF& r, const QColor& color) { paintLineEndingGlyph(p, r, i, color); }));
    }
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::circleItems(int variant) {
    CanvasWidget* const c = m_canvas;
    const bool ellipse = variant == 3, sector = !ellipse && c->selectedCircleSweepDegrees() < 359.5;
    const auto art = [](const char* name) {
        return [icon = QString::fromLatin1(name)](QPainter& p, const QRectF& r, const QColor& color) {
            paintUiIcon(&p, r, icon, color, QStringLiteral("editor"));
        };
    };
    return {glyph(QStringLiteral("circle"), tr("Círculo"), !ellipse && !sector, [c, ellipse, sector] {
                if (ellipse)
                    c->applySelectedShapeVariant(ShapeFamily::Circle, 0);
                else if (sector)
                    c->setSelectedCircleSweepDegrees(360.0);
            }, art("shp-circle")),
            glyph(QStringLiteral("ellipse"), tr("Elipse"), ellipse, [c, ellipse] {
                if (!ellipse)
                    c->applySelectedShapeVariant(ShapeFamily::Circle, 3);
            }, art("shp-ellipse")),
            glyph(QStringLiteral("sector"), tr("Sector"), sector, [c, ellipse, sector] {
                if (sector)
                    return;
                if (ellipse)
                    c->applySelectedShapeVariant(ShapeFamily::Circle, 0);
                c->setSelectedCircleSweepDegrees(90.0);
            }, art("shp-sector"))};
}

EditorOptionsBar::Items EditorOptionsBar::variantItems(ShapeFamily family, int variant) {
    struct Variant { const char* name; const char* icon; int value; };
    const QVector<Variant> all = family == ShapeFamily::Quad
        ? QVector<Variant>{{"Rectángulo", "shp-rect", 0}, {"Cuadrado", "shp-square", 1}, {"Rombo", "shp-rhombus", 2},
                           {"Romboide", "shp-parallelogram", 3}, {"Trapecio", "shp-trapezoid", 4}, {"Trapecio recto", "shp-right-trapezoid", 5}, {"Libre", "shp-free", kFreeQuad}}
        : family == ShapeFamily::Triangle
        ? QVector<Variant>{{"Isósceles", "shp-triangle", 1}, {"Recto", "shp-right", 2}, {"Equilátero", "shp-equilateral", 3},
                           {"Escaleno", "shp-scalene", 0}}
        : QVector<Variant>{{"Pentágono", "shp-pentagon", 5}, {"Hexágono", "shp-hexagon", 6}, {"Heptágono", "shp-heptagon", 7},
                           {"Octógono", "shp-octagon", 8}, {"Libre", "shp-free", kFreePolygon}};
    QVector<EditorDropdownItem> menu;
    for (const Variant& v : all) {
        EditorDropdownItem row;
        row.id = v.value + 1;
        row.label = QString::fromUtf8(v.name);
        row.iconName = QString::fromLatin1(v.icon);
        row.iconPack = QStringLiteral("editor");
        row.checked = v.value == variant;
        menu.append(row);
    }
    constexpr int kAngles = 100;
    EditorDropdownItem angles;
    angles.id = kAngles;
    angles.label = tr("Mostrar los ángulos");
    angles.iconName = QStringLiteral("shp-angle");
    angles.iconPack = QStringLiteral("editor");
    angles.separatorBefore = true;
    angles.checked = m_canvas->selectedShapeHasAngles();
    menu.append(angles);

    Item change = icon(QStringLiteral("variant"), QStringLiteral("shapes"), tr("Cambiar la forma"), false, {});
    change.tap = [this, family, menu](const QRect& anchor) {
        emit menuRequested(anchor, menu, [this, family](int id) {
            if (id == kAngles)
                m_canvas->toggleSelectedShapeAngles();
            else
                m_canvas->applySelectedShapeVariant(family, id - 1);
        });
    };
    return {change};
}

EditorOptionsBar::Items EditorOptionsBar::shapeSelection(bool roomy, const SelectionStyle& style) {
    int variant = 0;
    const ShapeFamily family = m_canvas->selectedShapeFamily(&variant);
    Items items;
    if (family == ShapeFamily::Circle)
        addGroup(items, circleItems(variant));
    else if (family != ShapeFamily::None)
        addGroup(items, variantItems(family, variant));
    else
        addGroup(items, endings(style));
    if (style.label) { // un ángulo o una cota: qué pone
        m_label->setPlaceholderText(m_canvas->selectedShapeIsDimension() ? tr("Medida") : tr("Auto"));
        addGroup(items, {typed(m_label, 84.0, *style.label)});
    }
    if (style.width) {
        Items line{widthSlider(roomy, false, *style.width, [this](double w, bool finished) {
            SelectionStyle s;
            s.width = w;
            setSelection(s, !finished);
        })};
        if (style.pattern && !style.label)
            line += patterns(style.pattern);
        addGroup(items, line);
    }
    if (style.color) {
        addGroup(items, selectionColors(*style.color));
    } else if (style.fillColor) { // lo que pintó el bote: su trama y su color
        addGroup(items, shades(style.fillPattern, [this](ShadePattern pattern) {
            SelectionStyle s;
            s.fillPattern = pattern;
            setSelection(s);
        }));
        addGroup(items, selectionColors(*style.fillColor));
    }
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::imageSelection(bool roomy) {
    CanvasWidget* const c = m_canvas;
    Items items;
    const double opPos = std::clamp((c->selectedImageOpacity() - 0.10) / 0.90, 0.0, 1.0);
    auto addOpacity = [&] {
        items.append(slider(QStringLiteral("imgOpacity"), tr("Opacidad"), roomy, false, opPos,
                            [c](double v, bool finished) {
                                c->setSelectedImageOpacity(0.10 + v * 0.90, !finished);
                            }));
    };
    if (c->selectedImageIsSticker()) {
        if (c->selectedImageIsAnimated()) {
            const bool paused = c->selectedImageAnimatedPaused();
            items.append(glyph(QStringLiteral("pause"), paused ? tr("Que se mueva") : tr("Que se quede quieto"), false,
                               [c] { c->toggleSelectedImageAnimatedPaused(); }, [paused](QPainter& p, const QRectF& r, const QColor& color) {
                p.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                const QPointF m = r.center();
                if (paused) {
                    p.drawPolygon(QPolygonF({m + QPointF(-4.5, -6.5), m + QPointF(6.5, 0.0), m + QPointF(-4.5, 6.5)}));
                } else {
                    p.drawLine(m + QPointF(-3.5, -6.0), m + QPointF(-3.5, 6.0));
                    p.drawLine(m + QPointF(3.5, -6.0), m + QPointF(3.5, 6.0));
                }
            }));
        }
        const bool favorite = c->selectedImageIsFavoriteSticker();
        items.append(icon(QStringLiteral("favorite"), favorite ? QStringLiteral("star-on") : QStringLiteral("star"),
                          favorite ? tr("Quitar de favoritos") : tr("Guardar en favoritos"), false, [this, c] {
            c->toggleSelectedImageFavoriteSticker();
            emit elementSaved();
        }));
        addOpacity();
        return items;
    }
    items.append(chip(QStringLiteral("crop"), QStringLiteral("crop"), tr("Recortar"), false,
                      [c] { c->startImageCrop(); }, QStringLiteral("editor")));
    items.append(icon(QStringLiteral("round"), QStringLiteral("corner-round"), tr("Esquinas redondas"), c->selectedImageRounded(),
                      [c] { c->toggleSelectedImageRounded(); }, QStringLiteral("editor")));
    addOpacity();
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::formulaSelection(bool roomy) {
    CanvasWidget* const c = m_canvas;
    Items items;
    // Otras lecturas de lo que se escribió a mano: se cambian de un toque.
    const QStringList readings = c->selectedLatexAlternatives();
    const QString now = c->selectedLatexText().trimmed();
    if (readings.size() > 1 && roomy) {
        constexpr double kPx = 17.5;
        for (int i = 0; i < readings.size(); ++i) {
            const QString latex = readings.at(i);
            const QSizeF size = measureLatexFormula(latex, kPx, false);
            if (size.isEmpty())
                continue;
            const double scale = std::min({1.0, 32.0 / size.height(), 150.0 / size.width()});
            Item it = icon(QStringLiteral("reading%1").arg(i), {}, latex, latex == now, [c, latex] { c->applySelectedLatexAlternative(latex); });
            it.length = std::max(46.0, std::ceil(size.width() * scale) + 24.0);
            it.paint = [this, latex, size, scale](QPainter& p, const QRectF& r, bool) {
                p.translate(r.center() - QPointF(size.width(), size.height()) * scale * 0.5);
                p.scale(scale, scale);
                drawLatexFormula(p, QPointF(), latex, kPx, m_pal.text, false);
            };
            items.append(it);
        }
    } else if (readings.size() > 1) {
        QVector<EditorDropdownItem> menu;
        for (int i = 0; i < readings.size(); ++i) {
            EditorDropdownItem row;
            row.id = i + 1;
            row.label = readings.at(i);
            row.checked = readings.at(i) == now;
            menu.append(row);
        }
        Item it = icon(QStringLiteral("readings"), QStringLiteral("sigma"), tr("Otras lecturas"), false, {});
        it.tap = [this, menu, readings](const QRect& anchor) {
            emit menuRequested(anchor, menu, [this, readings](int id) { m_canvas->applySelectedLatexAlternative(readings.at(id - 1)); });
        };
        items.append(it);
    }
    return items;
}

} // namespace finily
