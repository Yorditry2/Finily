#pragma once

#include "ui/home/ObjectCard.h"

namespace finily {

// Una plantilla de la Tienda. Las que ya trae la app van con `included`; las demás son solo un avance.
struct StoreTemplate {
    using Paint = void (*)(class StorePen&);

    // Cómo pasa el dibujo, pensado de pie, a una hoja acostada.
    enum class Wide {
        Spread, // las columnas se ensanchan
        Crop,   // cuadrículas: mismo dibujo, más cerca
        Whole,  // lo redondo: entero y centrado
    };

    int category = 0;
    QString name;
    Paint paint = nullptr;
    bool included = false;
    Wide wide = Wide::Spread;
};

const QStringList& storeCategories();
const QVector<StoreTemplate>& storeTemplates();

class StoreCard : public ObjectCard {
    Q_OBJECT

public:
    explicit StoreCard(const StoreTemplate& item, QWidget* parent = nullptr);
    int category() const { return m_item.category; }

signals:
    void picked(bool included);

protected:
    void paintTile(QPainter& painter, const QRectF& tile) override;
    QString nameText() const override { return m_item.name; }
    QString detailText() const override;
    void activate() override { emit picked(m_item.included); }

private:
    const StoreTemplate& m_item;
};

} // namespace finily
