// Solo desarrollo (FINILY_DEV_SNAPSHOTS): cronometra el lienzo real con un documento real.
// FINILY_BENCH=salida.json finily documento.finily
#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/LibraryStore.h"
#include "engine/NotebookDocument.h"
#include "ui/CanvasWidget.h"
#include "ui/FloatingToolbar.h"
#include "ui/MainWindow.h"
#include "ui/SplitReferencePane.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPointingDevice>
#include <QScreen>
#include <QStandardPaths>
#include <QTabletEvent>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <malloc.h>

namespace finily {
namespace {

struct Series {
    QVector<double> ms;
    QJsonObject json() const {
        QVector<double> v = ms;
        std::sort(v.begin(), v.end());
        double s = 0;
        for (double x : v) s += x;
        const auto at = [&](double q) { return v.isEmpty() ? 0.0 : v[qsizetype(q * double(v.size() - 1))]; };
        const auto r = [](double x) { return std::round(x * 100) / 100; };
        return {{"n", int(v.size())}, {"media", r(v.isEmpty() ? 0 : s / double(v.size()))},
                {"p95", r(at(0.95))}, {"max", r(at(1.0))}};
    }
};

int rssMb() {
    QFile f(QStringLiteral("/proc/self/smaps_rollup"));
    if (!f.open(QIODevice::ReadOnly)) return 0;
    for (const QByteArray& l : f.readAll().split('\n'))
        if (l.startsWith("Private_Dirty:")) return l.simplified().split(' ').value(1).toInt() / 1024;
    return 0;
}

// Lápiz con presión simulado; el reloj propio hace que cada pasada dé los mismos puntos.
struct FakePen {
    CanvasWidget* c;
    QPointingDevice dev{QStringLiteral("lapiz-banco"), 77, QInputDevice::DeviceType::Stylus,
                        QPointingDevice::PointerType::Pen,
                        QInputDevice::Capability::Position | QInputDevice::Capability::Pressure
                            | QInputDevice::Capability::XTilt | QInputDevice::Capability::YTilt,
                        1, 3};
    quint64 ts = 5000;
    void send(QEvent::Type ty, QPointF p, double pressure) {
        const bool up = ty == QEvent::TabletRelease;
        QTabletEvent e(ty, &dev, p, c->mapToGlobal(p), up ? 0.0 : pressure, 12, -8, 0, 0, 0, Qt::NoModifier,
                       ty == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton, up ? Qt::NoButton : Qt::LeftButton);
        e.setTimestamp(ts += 5);
        QApplication::sendEvent(c, &e);
    }
};

// FINILY_GOLDEN=carpeta: guarda lo que de verdad queda en pantalla tras cada paso, para comparar
// dos versiones píxel a píxel. FINILY_GOLDEN_FULL=1 repinta todo antes de cada captura.
void runGolden(MainWindow& window, CanvasWidget* c, const QString& dir) {
    QDir().mkpath(dir);
    const bool full = qEnvironmentVariableIsSet("FINILY_GOLDEN_FULL");
    if (auto* bar = window.findChild<FloatingToolbar*>())
        bar->hide();
    const auto flush = [&] {
        for (int i = 0; i < 3; ++i) {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::UpdateRequest);
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        }
    };
    const auto settle = [&](int ms) {
        QElapsedTimer w; w.start();
        while (w.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    };
    int n = 0;
    const auto shot = [&](const char* name) {
        flush();
        if (full) {
            c->invalidateStaticCacheForBench();
            flush();
        }
        const QPoint o = c->mapTo(&window, QPoint(0, 0));
        const QImage img = window.screen()->grabWindow(window.winId(), o.x(), o.y(), c->width(), c->height()).toImage();
        img.save(QStringLiteral("%1/%2_%3.png").arg(dir).arg(++n, 3, 10, QLatin1Char('0')).arg(QLatin1String(name)), "PNG", 60);
    };
    quint64 mts = 1000;
    const auto mouse = [&](QEvent::Type ty, QPointF p) {
        QMouseEvent e(ty, p, c->mapToGlobal(p), ty == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      ty == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        e.setTimestamp(mts += 8);
        QApplication::sendEvent(c, &e);
    };
    const auto wheel = [&](QPoint d, Qt::KeyboardModifiers m) {
        const QPointF p(c->width() / 2.0, c->height() / 2.0);
        QWheelEvent e(p, c->mapToGlobal(p), m ? QPoint() : d, m ? d : QPoint(), Qt::NoButton, m, Qt::NoScrollPhase, false);
        QApplication::sendEvent(c, &e);
    };
    FakePen pen{c};
    const auto stroke = [&](const char* name, QPointF p, bool tablet) {
        const auto at = [&](int i) { return p + QPointF(i * 3.7, 30 * std::sin(i * 0.23)); };
        const auto press = [&](int i) { return 0.25 + 0.4 * std::abs(std::sin(i * 0.11)); };
        tablet ? pen.send(QEvent::TabletPress, p, 0.3) : mouse(QEvent::MouseButtonPress, p);
        shot(name);
        for (int i = 1; i <= 70; ++i) {
            tablet ? pen.send(QEvent::TabletMove, at(i), press(i)) : mouse(QEvent::MouseMove, at(i));
            flush();
            if (i == 1 || i == 2 || i % 14 == 0) shot(name);
        }
        tablet ? pen.send(QEvent::TabletRelease, at(70), 0.0) : mouse(QEvent::MouseButtonRelease, at(70));
        shot(name);
    };
    const double w = c->width(), h = c->height();
    settle(1500);
    shot("abrir");
    for (int i = 0; i < 6; ++i) { wheel(QPoint(i % 2 ? 9 : -7, -34), {}); shot("desplazar"); }
    c->setTool(ToolType::Pen);
    stroke("raton_tras_desplazar", {w * 0.2, h * 0.25}, false);
    for (int tip = 0; tip < 5; ++tip) {
        c->setPenTip(tip);
        stroke(QByteArray("lapiz_punta" + QByteArray::number(tip)).constData(), {w * 0.3, h * (0.3 + tip * 0.1)}, true);
    }
    c->setPenTip(1);
    c->setTool(ToolType::Highlighter);
    stroke("resaltador", {w * 0.4, h * 0.3}, true);
    stroke("resaltador2", {w * 0.4, h * 0.5}, true);
    c->setTool(ToolType::Pen);
    stroke("lapiz_tras_resaltador", {w * 0.45, h * 0.45}, true);
    for (int i = 0; i < 9; ++i) { c->undo(); if (i % 4 == 0) shot("deshacer"); }
    for (int i = 0; i < 9; ++i) c->redo();
    shot("rehacer");
    const Viewport vp0 = c->currentViewport();
    for (int i = 0; i < 14; ++i) { wheel(QPoint(0, i < 5 ? -120 : 120), Qt::ControlModifier); settle(150); shot("zoom"); }
    c->setViewport(vp0);
    settle(400);
    shot("zoom_vuelta");
    for (const EraserMode em : {EraserMode::Partial, EraserMode::Stroke}) {
        c->setTool(ToolType::Eraser);
        c->setEraserMode(em);
        const QPointF e0(w * 0.25, h * 0.25);
        const char* name = em == EraserMode::Partial ? "borrar_parte" : "borrar_trazo";
        mouse(QEvent::MouseButtonPress, e0);
        shot(name);
        for (int i = 1; i <= 60; ++i) {
            mouse(QEvent::MouseMove, e0 + QPointF(i * 11, 160 * std::sin(i * 0.3)));
            flush();
            if (i % 6 == 0) shot(name);
        }
        mouse(QEvent::MouseButtonRelease, e0 + QPointF(660, 0));
        shot(name);
        c->undo();
        shot("borrar_deshacer");
    }
    c->setTool(ToolType::Select);
    for (const double part : {0.45, 1.0}) {
        mouse(QEvent::MouseButtonPress, QPointF(6, 90));
        for (int i = 1; i <= 20; ++i) mouse(QEvent::MouseMove, QPointF(6 + (w * part - 12) * i / 20.0, 90 + (h - 100) * i / 20.0));
        shot("lazo");
        mouse(QEvent::MouseButtonRelease, QPointF(w * part - 6, h - 10));
        shot("seleccionar");
        QPointF s0;
        for (const auto& s : c->strokesForBench()) {
            if (s.points.isEmpty()) continue;
            const Viewport v = c->currentViewport();
            const auto& m = s.points[s.points.size() / 2];
            const QPointF q(m.x * v.zoom + v.x, m.y * v.zoom + v.y);
            if (QRectF(30, 120, w * part - 60, h - 240).contains(q)) { s0 = q; break; }
        }
        if (!s0.isNull()) {
            mouse(QEvent::MouseButtonPress, s0);
            for (int i = 1; i <= 40; ++i) {
                mouse(QEvent::MouseMove, s0 + QPointF(i * 3, i * 2));
                flush();
                if (i % 8 == 0 || i == 1) shot("mover");
            }
            mouse(QEvent::MouseButtonRelease, s0 + QPointF(120, 80));
            shot("mover_soltar");
            c->undo();
        }
        c->clearSelection();
        shot("mover_deshacer");
    }
    for (int i = 0; i < std::min(3, c->pageCount()); ++i) { c->goToPage(i); settle(900); shot("pagina"); }
}

} // namespace

void runBench(MainWindow& window, const QString& doc, const QString& out) {
    auto* c = window.findChild<CanvasWidget*>();
    if (const QString dir = qEnvironmentVariable("FINILY_GOLDEN"); !dir.isEmpty()) {
        runGolden(window, c, dir);
        return;
    }
    QJsonObject res;
    QElapsedTimer t;
    const auto flush = [&] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::UpdateRequest);
        QCoreApplication::sendPostedEvents(c, 0);
        c->repaint(0, 0, 1, 1);
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    };
    const auto settle = [&](int ms) {
        QElapsedTimer w; w.start();
        while (w.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    };
    const auto timed = [&](Series& s, auto&& fn) { t.start(); fn(); flush(); s.ms.append(double(t.nsecsElapsed()) / 1e6); };
    const auto mouse = [&](QEvent::Type ty, QPointF p) {
        QMouseEvent e(ty, p, c->mapToGlobal(p), ty == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      ty == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(c, &e);
    };
    const auto wheel = [&](QPoint d, Qt::KeyboardModifiers m) {
        const QPointF p(c->width() / 2.0, c->height() / 2.0);
        QWheelEvent e(p, c->mapToGlobal(p), m ? QPoint() : d, m ? d : QPoint(), Qt::NoButton, m, Qt::NoScrollPhase, false);
        QApplication::sendEvent(c, &e);
    };
    // Dónde se va la memoria: privada total, pedida al sistema, en uso de verdad y retenida libre.
    QJsonObject phases;
    const auto mem = [&](const char* name) {
        const auto m = mallinfo2();
        qint64 pb = 0;
        for (int i = 0; i < c->pageCount(); ++i)
            for (const auto& s : c->pageDataAt(i)->strokes) pb += s.cachedPath.elementCount() * 44LL;
        phases[QLatin1String(name)] = QStringLiteral("%1 MB | uso %2 | libre retenido %3 | bloques grandes %4 | lienzo %5 | contornos %6")
            .arg(rssMb()).arg(m.uordblks >> 20).arg(m.fordblks >> 20).arg(m.hblkhd >> 20).arg(c->canvasLayerBytes() >> 20).arg(double(pb >> 10) / 1024.0, 0, 'f', 1);
    };
    settle(900);
    mem("1 abierto");
    res["documento"] = doc.section('/', -1);
    res["trazos"] = int(c->strokesForBench().size());
    qsizetype pts = 0;
    for (const auto& s : c->strokesForBench()) pts += s.points.size();
    res["puntos"] = int(pts);
    res["ram_abierto_mb"] = rssMb();

    Series full, pan, zin, zout, zset, pen, penUp, er, sel, mv, un, pg, sv, svDisk, svPen, svWait, ld;
    Series first, stylus, stylusUp; // con presión: el primer punto aparte
    for (int i = 0; i < 6; ++i) timed(full, [&] { c->invalidateStaticCacheForBench(); });
    for (int i = 0; i < 40; ++i) timed(pan, [&] { wheel(QPoint(i % 2 ? 9 : -7, i < 20 ? -34 : 34), {}); });
    settle(250);
    const Viewport vp0 = c->currentViewport();
    for (int i = 0; i < 14; ++i) timed(zout, [&] { wheel(QPoint(0, -120), Qt::ControlModifier); });
    settle(400);
    timed(zset, [&] { c->invalidateStaticCacheForBench(); });
    for (int i = 0; i < 14; ++i) timed(zin, [&] { wheel(QPoint(0, 120), Qt::ControlModifier); });
    settle(400);
    c->setViewport(vp0);
    settle(200);

    mem("2 tras zoom");
    c->setTool(ToolType::Pen);
    flush();
    for (int k = 0; k < 6; ++k) {
        QPointF p(c->width() * 0.35, c->height() * 0.3 + k * 40);
        mouse(QEvent::MouseButtonPress, p);
        for (int i = 1; i <= 90; ++i)
            timed(pen, [&] { mouse(QEvent::MouseMove, p + QPointF(i * 4.2, 26 * std::sin(i * 0.22))); });
        timed(penUp, [&] { mouse(QEvent::MouseButtonRelease, p + QPointF(90 * 4.2, 0)); });
        settle(30);
    }
    for (int i = 0; i < 4; ++i) timed(un, [&] { c->undo(); });
    FakePen fake{c};
    for (int k = 0; k < 6; ++k) {
        const QPointF p(c->width() * 0.35, c->height() * 0.3 + k * 40);
        timed(first, [&] { fake.send(QEvent::TabletPress, p, 0.3); });
        for (int i = 1; i <= 90; ++i)
            timed(stylus, [&] { fake.send(QEvent::TabletMove, p + QPointF(i * 4.2, 26 * std::sin(i * 0.22)), 0.4); });
        timed(stylusUp, [&] { fake.send(QEvent::TabletRelease, p + QPointF(90 * 4.2, 0), 0.0); });
        settle(30);
    }
    for (int i = 0; i < 6; ++i) c->undo();
    flush();

    mem("3 tras escribir");
    c->setTool(ToolType::Eraser);
    flush();
    const QPointF e0(c->width() * 0.25, c->height() * 0.25);
    mouse(QEvent::MouseButtonPress, e0);
    for (int i = 1; i <= 60; ++i) timed(er, [&] { mouse(QEvent::MouseMove, e0 + QPointF(i * 11, 160 * std::sin(i * 0.3))); });
    mouse(QEvent::MouseButtonRelease, e0 + QPointF(660, 0));
    flush();
    timed(un, [&] { c->undo(); });

    c->setTool(ToolType::Select);
    flush();
    mouse(QEvent::MouseButtonPress, QPointF(6, 90));
    for (int i = 1; i <= 20; ++i) mouse(QEvent::MouseMove, QPointF(6 + (c->width() - 12) * i / 20.0, 90 + (c->height() - 100) * i / 20.0));
    timed(sel, [&] { mouse(QEvent::MouseButtonRelease, QPointF(c->width() - 6, c->height() - 10)); });
    res["seleccionados"] = c->selectedElementCount();
    if (c->selectedElementCount() > 0) {
        QPointF s0;
        for (const auto& s : c->strokesForBench())
            if (!s.points.isEmpty()) {
                const Viewport v = c->currentViewport();
                const QPointF q(s.points[s.points.size() / 2].x * v.zoom + v.x, s.points[s.points.size() / 2].y * v.zoom + v.y);
                if (c->rect().adjusted(40, 120, -40, -120).contains(q.toPoint())) { s0 = q; break; }
            }
        if (!s0.isNull()) {
            mouse(QEvent::MouseButtonPress, s0);
            for (int i = 1; i <= 40; ++i) timed(mv, [&] { mouse(QEvent::MouseMove, s0 + QPointF(i * 3, i * 2)); });
            mouse(QEvent::MouseButtonRelease, s0 + QPointF(120, 80));
            flush();
            c->undo();
        }
    }
    mem("4 seleccionado");
    c->clearSelection();
    flush();
    mem("5 sin seleccion");

    const int pages = std::min(12, c->pageCount());
    for (int i = 0; i < pages; ++i) timed(pg, [&] { c->goToPage(i); });

    mem("6 tras paginas");
    QTemporaryDir tmp;
    const QString f = tmp.filePath(QStringLiteral("b.finily"));
    // Guardar tras escribir en la primera página, como en el uso real:
    // guardar = interfaz bloqueada; guardar_disco = hasta tenerlo en disco; escribir_guardando = cada punto mientras tanto.
    c->goToPage(0);
    c->setTool(ToolType::Pen);
    c->setCurrentFilePath(f);
    const auto stroke = [&](double y) {
        mouse(QEvent::MouseButtonPress, QPointF(c->width() * 0.4, y));
        for (int i = 1; i <= 12; ++i) mouse(QEvent::MouseMove, QPointF(c->width() * 0.4 + i * 9, y + i));
        mouse(QEvent::MouseButtonRelease, QPointF(c->width() * 0.4 + 110, y + 12));
        flush();
    };
    const int saves = std::max(6, qEnvironmentVariableIntValue("FINILY_BENCH_SAVES")); // más, para ver si la memoria crece
    for (int i = 0; i < saves; ++i) {
        stroke(c->height() * 0.3 + (i % 6) * 30);
        bool done = false;
        const auto link = QObject::connect(c, &CanvasWidget::autosaveCompleted, c, [&] { done = true; });
        QElapsedTimer total; total.start();
        timed(sv, [&] { c->saveInBackground(); });
        const bool write = i % 2;
        const QPointF p(c->width() * 0.3, c->height() * 0.3 + (i % 6) * 30);
        if (write && !done) mouse(QEvent::MouseButtonPress, p);
        for (int k = 1; !done && total.elapsed() < 20000; ++k) {
            if (write) timed(svPen, [&] { mouse(QEvent::MouseMove, p + QPointF((k % 300) * 2, 20 * std::sin(k * 0.2))); });
            else QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
        }
        svDisk.ms.append(double(total.nsecsElapsed()) / 1e6);
        if (write) mouse(QEvent::MouseButtonRelease, p);
        QObject::disconnect(link);
        settle(60);
    }
    waitForCoverThumbnails();
    res["ram_tras_guardar_mb"] = rssMb();
    // guardar_espera = la vía que sí espera al disco (cerrar pestaña, cambiar de documento, ir a Inicio).
    for (int i = 0; i < 3; ++i) { stroke(c->height() * 0.6 + i * 30); timed(svWait, [&] { c->saveToFile(f, false, true); }); }
    res["archivo_kb"] = int(QFileInfo(f).size() / 1024);
    mem("7 tras guardar");
    const int opens = std::max(3, qEnvironmentVariableIntValue("FINILY_BENCH_OPENS"));
    for (int i = 0; i < opens; ++i) timed(ld, [&] { c->loadFromFile(f); });
    res["ram_final_mb"] = rssMb();
    mem("8 tras abrir");
    for (int k = 0; qEnvironmentVariableIsSet("FINILY_BENCH_REABRIR") && k < 6; ++k) {
        c->loadFromFile(f);
        flush();
        settle(1500);
        mem(QByteArray("8" + QByteArray(1, char('a' + k)) + " reabrir").constData());
    }
    if (qEnvironmentVariableIsSet("FINILY_BENCH_REPOSO")) {
        settle(9500);
        mem("9 en reposo");
        res["ram_reposo_mb"] = rssMb();
    } else {
        t.start();
        malloc_trim(0);
        res["devolver_ms"] = double(t.nsecsElapsed()) / 1e6;
    }
    res["memoria"] = phases;
    const std::pair<const char*, const Series*> all[] = {{"redibujar_todo", &full}, {"desplazar", &pan}, {"zoom_alejar", &zout},
        {"redibujar_lejos", &zset}, {"zoom_acercar", &zin}, {"escribir_punto", &pen}, {"soltar_trazo", &penUp}, {"borrar_paso", &er},
        {"lapiz_primer_punto", &first}, {"lapiz_punto", &stylus}, {"lapiz_soltar", &stylusUp},
        {"seleccionar", &sel}, {"mover_seleccion", &mv}, {"deshacer", &un}, {"cambiar_pagina", &pg}, {"guardar", &sv}, {"guardar_disco", &svDisk},
        {"escribir_guardando", &svPen}, {"guardar_espera", &svWait}, {"abrir", &ld}};
    for (const auto& [k, s] : all)
        if (!s->ms.isEmpty()) res[QLatin1String(k)] = s->json();
    QFile o(out);
    if (o.open(QIODevice::WriteOnly)) o.write(QJsonDocument(res).toJson());
}

// FINILY_SAVE_CHECK=salida.txt: ejercita Ctrl+S en la app real sobre una copia del documento.
// Deja en la salida una línea por comprobación y, al final, los trazos que debe tener el archivo.
void runSaveCheck(MainWindow& window, const QString& doc, const QString& out) {
    auto* c = window.findChild<CanvasWidget*>();
    auto* bar = window.findChild<FloatingToolbar*>();
    QFile o(out);
    if (!c || !bar || !o.open(QIODevice::WriteOnly)) return;
    QStringList toasts;
    const auto listen = QObject::connect(c, &CanvasWidget::toastRequested, c, [&toasts](const QString& m) { toasts << m; });
    const auto check = [&](const char* what, bool ok) { o.write(ok ? "BIEN " : "MAL "); o.write(what); o.write("\n"); o.flush(); };
    const auto settle = [&](int ms) {
        QElapsedTimer w; w.start();
        while (w.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    };
    const auto onDisk = [&] {
        qsizetype n = 0;
        const QJsonObject root = loadDocumentFromFile(doc);
        for (const auto& page : root.value("pages").toArray()) n += page.toObject().value("strokes").toArray().size();
        return n;
    };
    double y = 0;
    const auto stroke = [&] {
        const QPointF p(c->width() * 0.4, c->height() * 0.35 + (y += 14));
        for (int i = 0; i <= 13; ++i) {
            const auto ty = i == 0 ? QEvent::MouseButtonPress : i == 13 ? QEvent::MouseButtonRelease : QEvent::MouseMove;
            const QPointF q = p + QPointF(i * 9, i);
            QMouseEvent e(ty, q, c->mapToGlobal(q), ty == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          ty == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(c, &e);
        }
    };
    settle(900);
    c->setTool(ToolType::Pen);
    if (qEnvironmentVariableIsSet("FINILY_SAVE_CHECK_UNNAMED")) {
        // Documento sin archivo que se deja en otra pestaña: al cerrar debe acabar en la biblioteca.
        const auto count = [] { return LibraryStore::listAllNotebooksRecursive().size(); };
        const auto before = count();
        c->newDocument();
        settle(300);
        stroke();
        stroke();
        check("sin nombre: todavía no tiene archivo", c->currentFilePath().isEmpty());
        window.openInitialFile(doc);
        settle(300);
        check("sin nombre: se dejó en otra pestaña", c->currentFilePath() == doc);
        window.close();
        qsizetype strokes = 0;
        for (const auto& m : LibraryStore::listAllNotebooksRecursive())
            if (m.path != doc)
                for (const auto& page : loadDocumentFromFile(m.path).value("pages").toArray())
                    strokes += page.toObject().value("strokes").toArray().size();
        check("sin nombre: al cerrar quedó en la biblioteca con sus 2 trazos", count() == before + 1 && strokes == 2);
        QObject::disconnect(listen);
        return;
    }
    const qsizetype base = onDisk();
    stroke();
    bar->saveNotebookAction();
    check("al pulsar guardar no dice todavía que está guardado", c->hasUnsavedChanges() && !toasts.contains("Cuaderno guardado"));
    stroke();
    settle(2500);
    check("editar durante el guardado: en disco queda lo de antes", onDisk() == base + 1);
    check("editar durante el guardado: sigue marcado como modificado", c->hasUnsavedChanges());
    check("avisa de que guardó", toasts.contains("Cuaderno guardado"));
    bar->saveNotebookAction();
    stroke();
    bar->saveNotebookAction();
    settle(3000);
    check("dos guardados seguidos: en disco queda lo último", onDisk() == base + 3 && !c->hasUnsavedChanges());

    const QString dir = QFileInfo(doc).absolutePath();
    toasts.clear();
    stroke();
    QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::ExeOwner);
    bar->saveNotebookAction();
    settle(2500);
    check("carpeta sin permiso: avisa", toasts.contains("No se pudo guardar el cuaderno") && !toasts.contains("Cuaderno guardado"));
    check("carpeta sin permiso: sigue modificado", c->hasUnsavedChanges());
    check("carpeta sin permiso: el archivo anterior sigue entero", onDisk() == base + 3);
    check("carpeta sin permiso: saveToFile dice que no", !c->saveToFile(doc));
    window.close();
    check("carpeta sin permiso: cerrar avisa y no cierra", window.isVisible() && c->hasUnsavedChanges());
    settle(500);
    if (qEnvironmentVariableIsSet("FINILY_SAVE_SHOT"))
        window.grab().save(qEnvironmentVariable("FINILY_SAVE_SHOT"));
    QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);

    stroke();
    bar->saveNotebookAction();
    stroke();
    if (qEnvironmentVariableIntValue("FINILY_SAVE_CHECK_CLOSE")) {
        window.close();
        check("cerrar con guardado pendiente: todo en disco", onDisk() == base + 6);
    } // si no, la app sale sin cerrar la ventana y el destructor debe terminar el trabajo
    QObject::disconnect(listen);
    o.write("trazos " + QByteArray::number(base + 6) + "\n");
}

// FINILY_SPLIT_CHECK=salida.txt finily A.finily, con B.finily en FINILY_SPLIT_CHECK_B: alterna los dos lados
// con lápiz y ratón (los eventos entran por la ventana, como los de verdad), mide el traslado y deja los
// trazos que cada archivo debe tener, para compararlos al reabrir.
void runSplitCheck(MainWindow& window, const QString& givenA, const QString& out) {
    auto* c = window.findChild<CanvasWidget*>();
    auto* pane = window.findChild<SplitReferencePane*>();
    const QString givenB = qEnvironmentVariable("FINILY_SPLIT_CHECK_B");
    // Un PDF suelto se guarda en la biblioteca con su nombre en cuanto se escribe encima.
    const auto notebookOf = [](const QString& path) {
        return path.endsWith(QLatin1String(".pdf")) ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                + QStringLiteral("/Finily/") + QFileInfo(path).completeBaseName() + QStringLiteral(".finily") : path;
    };
    const QString docA = notebookOf(givenA), docB = notebookOf(givenB);
    QFile o(out);
    if (!c || !pane || !o.open(QIODevice::WriteOnly)) return;
    int bad = 0;
    const auto say = [&](const QByteArray& line) { o.write(line + '\n'); o.flush(); };
    const auto check = [&](const QByteArray& what, bool ok) { bad += !ok; say((ok ? "BIEN " : "MAL ") + what); };
    const auto settle = [](int ms) {
        QElapsedTimer w; w.start();
        while (w.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    };
    const QPointingDevice pen(QStringLiteral("lápiz"), 77, QInputDevice::DeviceType::Stylus, QPointingDevice::PointerType::Pen,
                              QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
    quint64 stamp = 100000;
    const auto tablet = [&](QEvent::Type ty, const QPointF& at, double pressure) {
        QTabletEvent e(ty, &pen, at, window.mapToGlobal(at), pressure, 0, 0, 0, 0, 0, Qt::NoModifier,
                       ty == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton,
                       ty == QEvent::TabletRelease ? Qt::NoButton : Qt::LeftButton);
        e.setTimestamp(stamp += 5);
        QApplication::sendEvent(window.windowHandle(), &e);
    };
    const auto mouse = [&](QEvent::Type ty, const QPointF& at) {
        QMouseEvent e(ty, at, window.mapToGlobal(at), ty == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      ty == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(window.windowHandle(), &e);
    };
    // Puntos de una página, en orden: id y coordenadas, para comparar exactamente.
    const auto pageKey = [](const PageData& page) {
        QStringList k;
        for (const Stroke& s : page.strokes) {
            QString t = s.id;
            for (const auto& q : s.points) t += QStringLiteral(" %1,%2").arg(q.x, 0, 'g', 12).arg(q.y, 0, 'g', 12);
            k << t;
        }
        return k;
    };
    const auto fileKey = [&](const QString& path) {
        NotebookDocument d;
        QStringList k;
        if (d.loadFromFile(path))
            for (int i = 0; i < d.pageCount(); ++i) k << pageKey(d.page(i));
        return k;
    };
    const auto canvasKey = [&] {
        QStringList k;
        for (int i = 0; i < c->pageCount(); ++i) k << pageKey(*c->pageDataAt(i));
        return k;
    };
    const auto origin = [&](const QWidget* w) { return QPointF(w->mapTo(&window, QPoint(0, 0))); };

    const auto paint = [&] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::UpdateRequest);
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    };
    settle(900);
    c->setTool(ToolType::Pen);
    window.snapshotSplit(givenB);
    settle(1500);
    say("ram_dos_documentos_mb " + QByteArray::number(rssMb()));
    const QString nameA = QFileInfo(docA).fileName(), nameB = QFileInfo(docB).fileName();
    const auto open = [&] {
        return QFileInfo(c->currentFilePath().isEmpty() ? notebookOf(c->pdfPageRef(0).path) : c->currentFilePath()).fileName();
    };
    check("el lienzo empieza en A", open() == nameA);
    const qsizetype baseA = fileKey(docA).size(), baseB = fileKey(docB).size();

    // Alternar: cada trazo empieza en el lado de referencia, sin pulsar nada antes.
    Series first, shown, move;
    QHash<QString, int> drawn;
    bool exact = true, sameSide = true;
    const int turns = std::max(12, qEnvironmentVariableIntValue("FINILY_SPLIT_TURNS"));
    for (int k = 0; k < turns; ++k) {
        const bool byPen = k % 3 != 2;
        const QPointF p = origin(pane) + QPointF(pane->width() * 0.35, pane->height() * 0.4 + (k % 9) * 22);
        const Viewport vp = pane->currentViewport();
        const QPointF world = (p - origin(pane) - QPointF(vp.x, vp.y)) / vp.zoom;
        const double paneX = origin(pane).x();
        const QString target = open() == nameA ? nameB : nameA;
        QElapsedTimer t;
        if (byPen) {
            tablet(QEvent::TabletPress, p, 0.03); // apoyo todavía sin presión de tinta
            t.start();
            tablet(QEvent::TabletMove, p + QPointF(1, 0), 0.4);
        } else {
            t.start();
            mouse(QEvent::MouseButtonPress, p);
        }
        first.ms.append(double(t.nsecsElapsed()) / 1e6);
        paint();
        shown.ms.append(double(t.nsecsElapsed()) / 1e6);
        for (int i = 1; i <= 24; ++i) {
            const QPointF q = p + QPointF(i * 6, 10 * std::sin(i * 0.5));
            t.start();
            byPen ? tablet(QEvent::TabletMove, q, 0.5) : mouse(QEvent::MouseMove, q);
            paint();
            move.ms.append(double(t.nsecsElapsed()) / 1e6);
        }
        byPen ? tablet(QEvent::TabletRelease, p + QPointF(144, 0), 0.0) : mouse(QEvent::MouseButtonRelease, p + QPointF(144, 0));
        ++drawn[target];
        sameSide = sameSide && open() == target && std::abs(origin(c).x() - paneX) < 1.0;
        const auto& strokes = c->pageDataAt(c->currentPageIndex())->strokes;
        if (strokes.isEmpty()) { exact = false; continue; }
        const auto& pts = strokes.last().points;
        const double slip = std::hypot(pts.first().x - world.x(), pts.first().y - world.y()) * vp.zoom;
        exact = exact && slip < 2.5 && pts.size() > 12;
        if (slip >= 2.5) say("desvío " + QByteArray::number(slip) + " px en el turno " + QByteArray::number(k));
        // Unas veces enseguida, otras dejando que el guardado empiece o termine.
        settle(k % 4 == 0 ? 10 : (k % 4 == 1 ? 920 : 250));
    }
    check("cada trazo fue al documento tocado y el lienzo quedó en ese lado", sameSide);
    check("cada trazo empieza donde se apoyó (menos de 2,5 px) y está completo", exact);
    const auto line = [](const char* name, const Series& s) {
        return name + QByteArray(" ") + QJsonDocument(s.json()).toJson(QJsonDocument::Compact);
    };
    say(line("traslado_ms", first));
    say(line("traslado_y_pintado_ms", shown));
    say(line("puntos_siguientes_pintados_ms", move));

    // Un apoyo fantasma (presión de aire) no traslada nada.
    const QString before = open();
    const QPointF g = origin(pane) + QPointF(120, 300);
    tablet(QEvent::TabletPress, g, 0.02);
    for (int i = 1; i < 20; ++i) tablet(QEvent::TabletMove, g + QPointF(i * 9, 0), 0.04);
    tablet(QEvent::TabletRelease, g + QPointF(190, 0), 0.0);
    check("un apoyo fantasma no cambia de lado", open() == before);

    // Deshacer sigue siendo de cada uno, después de tantos traslados.
    settle(9000); // tras 8 s de calma el lienzo suelta memoria: el historial no puede irse con ella
    say("ram_tras_alternar_mb " + QByteArray::number(rssMb()));
    const auto onlyMine = [&](const QString& name, qsizetype base) {
        const QStringList now = canvasKey();
        int undone = 0;
        while (c->canUndo() && undone < 500) { c->undo(); ++undone; }
        check("Deshacer en " + name.toUtf8() + " quita sus trazos y nada más",
              undone == drawn.value(name) + (name == nameA && givenA != docA) && canvasKey().size() == base); // +1: importar el PDF
        while (c->canRedo()) c->redo();
        check("Rehacer en " + name.toUtf8() + " los devuelve iguales", canvasKey() == now);
        return now;
    };
    const auto cross = [&] {
        tablet(QEvent::TabletPress, origin(pane) + QPointF(100, 500), 0.4);
        tablet(QEvent::TabletRelease, origin(pane) + QPointF(100, 500), 0.0);
        ++drawn[open()];
    };
    QHash<QString, QStringList> want;
    for (int i = 0; i < 2; ++i) {
        const QString name = open();
        want[name] = onlyMine(name, name == nameA ? baseA : baseB);
        cross();
        settle(30);
    }
    want[open()] = canvasKey();
    settle(4500); // el del otro lado se guarda solo
    const QString other = open() == nameA ? nameB : nameA;
    check("el lado de referencia se guardó solo", fileKey(other == nameA ? docA : docB).size() == (other == nameA ? baseA : baseB) + drawn.value(other));
    want[other] = fileKey(other == nameA ? docA : docB);
    // Sin permiso para escribir: nada se pierde, no se puede cerrar sin aviso y al volver el permiso se guarda.
    const QString dir = QFileInfo(docA).absolutePath();
    cross();
    QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::ExeOwner);
    cross();
    settle(2500);
    const auto onDisk = [&] { return fileKey(docA).size() + fileKey(docB).size(); };
    const qsizetype full = baseA + baseB + drawn.value(nameA) + drawn.value(nameB);
    check("sin permiso: los archivos siguen enteros y falta lo último", onDisk() == full - 2);
    window.close();
    check("sin permiso: cerrar avisa y no cierra", window.isVisible());
    QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    want[open()] = canvasKey();
    want[open() == nameA ? nameB : nameA] = {};
    for (int i = 0; i < pane->pageCount(); ++i)
        if (const PageData* page = pane->pageAt(i))
            want[open() == nameA ? nameB : nameA] << pageKey(*page);
    check("cerrar guarda los dos", window.close());
    check("A en el disco es exactamente lo dibujado", fileKey(docA) == want.value(nameA) && fileKey(docA).size() == baseA + drawn.value(nameA));
    check("B en el disco es exactamente lo dibujado", fileKey(docB) == want.value(nameB) && fileKey(docB).size() == baseB + drawn.value(nameB));
    say("trazos A " + QByteArray::number(fileKey(docA).size()) + " B " + QByteArray::number(fileKey(docB).size()));
    say("ram_final_mb " + QByteArray::number(rssMb()));
    say(bad == 0 ? "TODO BIEN" : "FALLOS " + QByteArray::number(bad));
}

} // namespace finily
