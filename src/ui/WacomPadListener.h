#pragma once

#include <QObject>
#include <QVector>

class QSocketNotifier;
class QTimer;

namespace finily {

// Qué botón de la tableta (desde 0) es cada uno de la lista del sistema; -1 si es del lápiz o táctil.
QVector<int> padButtonNumbers(const QVector<int>& codes);

// Escucha los botones del Pad Wacom en Linux leyendo /dev/input/js* (sin root).
// Detecta el dispositivo por nombre ("Wacom ... Pad"), y si no existe o se
// desconecta reintenta cada 3 s. Avisa al apretar y al soltar;
// decidir qué hacer con ellas es tarea de quien lo usa. Los botones se cuentan desde 0 y son solo los de
// la tableta: el sistema anuncia en la misma lista uno del lápiz que aquí no existe. En otras plataformas
// no hace nada.
class WacomPadListener : public QObject {
    Q_OBJECT
public:
    explicit WacomPadListener(QObject* parent = nullptr);
    ~WacomPadListener() override;

    void start();
    static int buttonCount(); // los de la tableta conectada; 0 si no hay o no se sabe

signals:
    void buttonPressed(int buttonNumber);
    void buttonReleased(int buttonNumber);

private:
    void tryConnect();
    void onReadable();
    void disconnectDevice();

    int m_fd = -1;
    QVector<int> m_numbers; // número del sistema -> botón de la tableta, o -1
    QSocketNotifier* m_notifier = nullptr;
    QTimer* m_reconnectTimer = nullptr;
};

} // namespace finily
