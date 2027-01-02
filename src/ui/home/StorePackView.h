#pragma once

#include "ui/home/HomeTheme.h"

#include <QRectF>
#include <QSet>
#include <QString>
#include <QVector>
#include <QWidget>

#include <memory>

namespace finily {

class ElementsThumbs;

// Todo lo que trae un paquete de la Tienda, antes de descargarlo. Un toque marca una pieza para llevarse solo esa.
class StorePackView : public QWidget {
    Q_OBJECT

public:
    explicit StorePackView(QWidget* parent = nullptr);
    ~StorePackView() override;

    void setPack(const QString& packId); // vacío: ninguno
    QString packId() const { return m_packId; }
    void sync(); // qué piezas ya están en Elementos
    bool isLoaded() const { return !m_cells.isEmpty(); }
    bool hasAll() const;
    QVector<int> picked() const; // en su orden
    int layoutFor(int width); // coloca todo y devuelve el alto
    void applyTheme(bool dark);

signals:
    void pickedChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    struct Cell {
        QRectF rect;
        bool owned = false;
    };
    struct Title {
        QRectF rect;
        QString text;
    };
    int cellAt(const QPointF& pos) const; // -1: nada que marcar

    QString m_packId;
    QVector<Cell> m_cells; // una por pieza
    QVector<Title> m_titles;
    QSet<int> m_picked;
    int m_hover = -1;
    int m_pressed = -1;
    bool m_dark = false;
    std::unique_ptr<ElementsThumbs> m_thumbs;
};

} // namespace finily
