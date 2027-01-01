#pragma once

#include <QColor>
#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QString>
#include <QWidget>

namespace finily {

// Fundido entre la grilla anterior y la nueva al entrar o salir de una carpeta.
class FolderZoomOverlay : public QWidget {
    Q_OBJECT
public:
    static void play(QWidget* host, const QPixmap& oldGrid, const QPixmap& newGrid,
                     const QRect& gridRectInHost, const QPixmap& backdrop);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    FolderZoomOverlay(QWidget* host, const QPixmap& oldGrid, const QPixmap& newGrid,
                      const QRect& gridRectInHost, const QPixmap& backdrop);

    QPixmap m_oldGrid;
    QPixmap m_newGrid;
    QPixmap m_backdrop;
    qreal m_progress = 0.0;
};

// Zona punteada sobre la biblioteca al arrastrar PDF o imágenes desde fuera.
class DropZoneOverlay : public QWidget {
    Q_OBJECT
public:
    explicit DropZoneOverlay(QWidget* parent = nullptr);
    void setDark(bool dark);
    void setTargetName(const QString& targetName);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    bool m_dark = false;
    QString m_targetName;
};

// Copia pequeña junto al cursor al arrastrar documentos o carpetas.
class DragGhostOverlay : public QWidget {
    Q_OBJECT
public:
    explicit DragGhostOverlay(QWidget* parent = nullptr);
    void updateDrag(const QPixmap& snap, const QPoint& posInHost, int count, bool dark);
    void clear();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QPixmap m_snap;
    QPoint m_pos;
    int m_count = 0;
    bool m_dark = false;
};

} // namespace finily
