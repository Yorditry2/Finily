#pragma once

#include <QObject>

class QSocketNotifier;
class QTimer;

namespace finily {

// Escucha los botones del Pad Wacom en Linux leyendo /dev/input/js* (sin root).
// Detecta el dispositivo por nombre ("Wacom ... Pad"), y si no existe o se
// desconecta reintenta cada 3 s. Solo emite pulsaciones reales (value == 1);
// decidir qué hacer con ellas es tarea de quien lo usa. En otras plataformas
// no hace nada.
class WacomPadListener : public QObject {
    Q_OBJECT
public:
    explicit WacomPadListener(QObject* parent = nullptr);
    ~WacomPadListener() override;

    void start();

signals:
    void buttonPressed(int buttonNumber);

private:
    void tryConnect();
    void onReadable();
    void disconnectDevice();

    int m_fd = -1;
    QSocketNotifier* m_notifier = nullptr;
    QTimer* m_reconnectTimer = nullptr;
};

} // namespace finily
