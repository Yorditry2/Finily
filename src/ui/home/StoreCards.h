#pragma once

#include "engine/StoreCatalog.h"
#include "ui/home/ObjectCard.h"

#include <QPixmap>
#include <QVector>

namespace finily {

class StoreCard : public ObjectCard {
    Q_OBJECT

public:
    explicit StoreCard(const StorePackInfo& pack, QWidget* parent = nullptr);

    const StorePackInfo& pack() const { return m_pack; }
    QString packId() const { return m_pack.id; }
    QString category() const { return m_pack.category; }
    void setStatus(bool installed, bool downloading, int progress);

signals:
    void picked(const QString& packId);

protected:
    void paintTile(QPainter& painter, const QRectF& tile) override;
    QString nameText() const override { return m_pack.name; }
    QString detailText() const override;
    void activate() override { emit picked(m_pack.id); }

private:
    void paintPieces(QPainter& painter, const QRectF& tile);

    StorePackInfo m_pack;
    QPixmap m_thumb;
    QVector<QPixmap> m_pieces;
    bool m_installed = false;
    bool m_downloading = false;
    int m_progress = -1;
};

} // namespace finily
