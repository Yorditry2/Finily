#pragma once

#include "core/PenLift.h"

#include <QObject>

namespace finily {

// Deslizadores, barras, listas y paneles reciben el lápiz como ratón. Aquí se descarta lo que se mueve
// la mano al levantarlo, para que al soltar queden donde estaban. El lienzo y la vista de al lado
// atienden el lápiz ellos mismos.
class PenLiftFilter : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    PenLift m_lift;
    double m_threshold = 0.0;
    bool m_down = false;
    bool m_releasing = false; // el siguiente «soltar» de ratón es el del lápiz
};

} // namespace finily
