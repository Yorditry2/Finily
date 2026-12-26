#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QCache>
#include <QColor>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QSize>
#include <QThreadPool>

namespace finily {

class CanvasWidget;

// Aspecto común a todas las páginas de un documento, para dibujarlas fuera del hilo de la interfaz.
struct PageLook {
    ThemeId theme = ThemeId::PaperLight;
    QColor customBackground;
    BackgroundTemplate tpl = BackgroundTemplate::Blank;
    PageFormat format = PageFormat::Infinite;
    double templateScale = 1.0;
};

PageLook pageLookOf(const CanvasWidget& canvas);
// Pizarra sin límites (ni hoja, ni PDF, ni diapositiva).
bool isEndlessPage(const CanvasWidget& canvas, int page);
double pageAspect(const CanvasWidget& canvas, int page); // ancho / alto de la hoja
QByteArray pageContentKey(const PageData& page);         // dos páginas iguales comparten miniatura
// Copia que se puede dibujar en otro hilo sin compartir las cachés de tinta con el lienzo.
PageData detachedPage(const PageData& page);
// Página entera a ese tamaño exacto en píxeles, con el PDF a esa misma nitidez.
QImage renderPageImage(PageData page, const PageLook& look, const QSize& px);

// Miniaturas de páginas: se dibujan en segundo plano, dos a la vez, y se olvidan las menos usadas.
class PageThumbs : public QObject {
    Q_OBJECT

public:
    explicit PageThumbs(QObject* parent = nullptr);
    ~PageThumbs() override;

    const QPixmap* get(const QByteArray& key) const { return m_cache.object(key); }
    bool idle() const { return m_running.size() < 2; }
    bool pending(const QByteArray& key) const { return m_running.contains(key); }
    // `radius` redondea las esquinas en la propia imagen, para pintarla después sin recortes.
    void render(const QByteArray& key, const PageData& page, const PageLook& look, const QSize& px, qreal radius);
    void setBudgetKb(int kb) { m_cache.setMaxCost(kb); }
    int usedKb() const { return int(m_cache.totalCost()); }
    void clear();

signals:
    void ready();

private:
    QCache<QByteArray, QPixmap> m_cache;
    QSet<QByteArray> m_running;
    int m_epoch = 0;
    QThreadPool m_pool;
};

} // namespace finily
