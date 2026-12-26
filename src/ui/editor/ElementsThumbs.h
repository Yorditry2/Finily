#pragma once

#include <QCache>
#include <QElapsedTimer>
#include <QImageReader>
#include <QPixmap>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <algorithm>
#include <functional>

namespace finily {

// Miniaturas a pedido: se crean poco a poco cuando algo visible las necesita (máximo unos
// milisegundos seguidos, para no frenar el desplazamiento) y se olvidan las menos usadas.
class ElementsThumbs {
public:
    std::function<QPixmap(const QString& key)> make;
    std::function<void()> ready;

    ElementsThumbs() : m_cache(6 * 1024) { // KB
        m_timer.setSingleShot(true);
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] { work(); });
    }
    const QPixmap* get(const QString& key) {
        if (const QPixmap* pm = m_cache.object(key))
            return pm;
        if (key.startsWith(QLatin1Char('z'))) { // un sello es un texto: sale al momento, sin hueco
            store(key);
            return m_cache.object(key);
        }
        if (!m_wanted.contains(key))
            m_wanted.append(key);
        if (!m_timer.isActive())
            m_timer.start(0);
        return nullptr;
    }
    void clear() { m_cache.clear(); }

    // La imagen de un archivo, sin abrirla más grande de `px`.
    static QPixmap fromFile(const QString& path, int px) {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        const QSize src = reader.size();
        if (src.isValid() && (src.width() > px || src.height() > px))
            reader.setScaledSize(src.scaled(px, px, Qt::KeepAspectRatio));
        return QPixmap::fromImage(reader.read());
    }

private:
    void store(const QString& key) {
        auto* pm = new QPixmap(make(key));
        m_cache.insert(key, pm, std::max(1, int(qint64(pm->width()) * pm->height() * 4 / 1024)));
    }
    void work() {
        QElapsedTimer t;
        t.start();
        while (!m_wanted.isEmpty() && t.elapsed() < 8)
            store(m_wanted.takeFirst());
        m_wanted.clear(); // al repintar se vuelve a pedir solo lo que siga a la vista
        ready();
    }

    QCache<QString, QPixmap> m_cache;
    QStringList m_wanted;
    QTimer m_timer;
};

} // namespace finily
