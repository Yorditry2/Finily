#pragma once

#include <QPointF>
#include <QSizeF>

class QPainter;

namespace finily::welcome {

inline constexpr int lastStop = 7;
inline constexpr double rideSeconds(int to) { return to == lastStop ? 4.6 : 2.7; }

struct Stop {
    QPointF tip;
    QPointF camera;
    bool night = false;
    const char* title = "";
    const char* description = "";
};

const Stop& stop(int index);
bool paintRide(QPainter& painter, QSizeF size, int from, int to, double elapsed);
double sceneEnd(int index);
void paintInstallerInk(QPainter& painter, QSizeF size, QSizeF desktop, double progress);

} // namespace finily::welcome
