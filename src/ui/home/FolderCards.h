#pragma once

#include "engine/LibraryStore.h"
#include "ui/home/ObjectCard.h"

#include <QImage>
#include <QVector>

namespace finily {

// Carpeta o subcarpeta en la rejilla: asoman sus primeras hojas y se abren al pasar el cursor.
class FolderCard : public ObjectCard {
    Q_OBJECT

public:
    explicit FolderCard(const FolderMeta& meta, QWidget* parent = nullptr);

    const FolderMeta& meta() const { return m_meta; }
    void setMeta(const FolderMeta& meta);
    void setSheets(const QVector<QImage>& sheets); // hasta tres vistas previas
    bool matchesSearch(const QString& needle) const;

signals:
    void openRequested(const QString& relativePath);

protected:
    void paintTile(QPainter& painter, const QRectF& tile) override;
    QString nameText() const override { return m_meta.name; }
    QString detailText() const override;
    void activate() override { emit openRequested(m_meta.relativePath); }

private:
    FolderMeta m_meta;
    QVector<QImage> m_sheets;
};

} // namespace finily
